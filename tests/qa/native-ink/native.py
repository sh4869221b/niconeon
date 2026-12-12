"""Fail closed on unmatched pairs, missing work or first-visible failures. Run inside the kit."""
import argparse
import contextlib
import io
import json
from pathlib import Path
import re
import sys
from xml.etree import ElementTree
import audit
import check
import window


def rows(text, marker):
    return [json.loads(s.split(marker+' ',1)[1]) for s in text.splitlines() if marker+' ' in s]


def verify_device(meta, hosted):
    check.require(meta['ok'] is True and meta['qpa']=='windows' and meta['quick']=='OpenGL'
                  and meta['qt']=='6.12.1' and meta['version'], 'invalid Qt runtime')
    vendor, renderer = meta['vendor'].lower(), meta['renderer'].lower()
    if hosted:
        check.require(meta['device']=='hosted' and 'llvmpipe' in renderer,'wrong hosted renderer')
    else:
        check.require(meta['device']=='intel' and 'intel' in vendor and 'intel' in renderer and
                      not any(x in renderer for x in ('llvmpipe','software','warp','swiftshader')), 'not the Intel target')


def load(folder,label,n,hosted):
    result=ElementTree.parse(folder/(label+'.xml')).getroot()
    check.require(int(result.attrib['tests'])==n+2 and all(int(result.attrib[k])==0
                  for k in ('errors','failures','skipped')), 'QtTest incomplete '+label)
    text=(folder/(label+'.log')).read_text(encoding='utf8')
    check.require('fallback=' not in text and 'FAIL!' not in text and 'SKIP' not in text,'invalid backend '+label)
    metadata=rows(text,'NATIVE_GL')
    check.require(len(metadata)==n and all(x==metadata[0] for x in metadata),'incomplete/unmatched context '+label)
    verify_device(metadata[0],hosted)
    return text,metadata[0]


def scene_pair(gui, worker, known):
    for arm in (gui,worker):
        check.require(arm['known']==known and arm['firstSyncs']==1 and arm['appendNs']>=0 and
                      arm['appendNs']<=arm['firstGrabNs']<=arm['stableCheckNs'], 'fixture identity or time')
        g=arm['geometry']
        check.require([v[0] for v in g]==list('ABCD') and len({v[1] for v in g})==3 and g[0][1]==g[2][1],
                      'missing or incorrectly shared sprite')
        check.require(all(re.fullmatch('[a-f0-9]{64}',arm[k]) for k in ('stable','first','empty'))
                      and arm['stable']!=arm['empty'], 'no independent foreground')
    check.require(gui['hits']==0 and (worker['hits']==3 if known else worker['hits']==0),'ineffective prewarm control')
    check.require(gui['firstMask']==15 and gui['first']==gui['stable'],'incomplete GUI reference')
    check.require(all(gui[k]==worker[k] for k in ('empty','stable','geometry')), 'pose, pixels or scene mismatch')
    return worker['firstMask']==15 and worker['first']==gui['first']


def run(folder,hosted):
    failures=[]
    result={'hosted':hosted,'failures':failures}
    def guard(name,action):
        try:
            ok=action()
            if not ok:
                failures.append(name)
        except (ValueError,KeyError,IndexError,TypeError,OSError,ElementTree.ParseError) as error:
            failures.append(name+' '+type(error).__name__)
    def cpu():
        out=io.StringIO()
        with contextlib.redirect_stdout(out):
            status=audit.inspect(folder)
        report=json.loads(out.getvalue())
        (folder/'audit.json').write_text(out.getvalue(),encoding='utf8')
        result['cpu']={k:[v.get('strict'),v.get('complete'),v.get('checks')] for k,v in report.items()}
        return status==0
    guard('CPU',cpu)
    def get(label,count):
        text,device=load(folder,label,count,hosted)
        check.require(device==result.setdefault('device',device),'changed renderer')
        return text
    def pose(known):
        key='known' if known else 'cold'
        pair={}
        for arm in ('gui','worker'):
            samples=rows(get(key+'-'+arm,1),'NATIVE_SCENE')
            check.require(len(samples)==1,'scene count')
            pair[arm]=samples[0]
        result[key]=pair
        pair['firstEqual']=scene_pair(pair['gui'],pair['worker'],known)
        return pair['firstEqual']
    def first():
        data=check.compare(*(check.read(get(arm,40)) for arm in ('gui','worker')))
        result['coldOracle']=data
        return data['first_frame_equivalent_in_sample']
    def timeline():
        report=window.compare(*(window.read(get('timeline-'+arm,44)) for arm in ('gui','worker')))
        (folder/'timeline.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
        result['windows']={k:[v['hits'],v['first_receipt'],v['first_visible'],v['ids'],v['matching_images'],v['frames']]
                           for k,v in report.items()}
        check.require(sum(v['hits'] for k,v in report.items() if k.startswith('known-'))>0, 'no known hits')
        return all(not g['missed_ids'] and g['matching_images']==g['frames'] for g in report.values())
    for known in (True,False):
        guard('window-known' if known else 'window-cold',lambda:pose(known))
    guard('firstInk',first)
    guard('windowInk',timeline)
    (folder/'native.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf8')
    print(json.dumps(result))
    return 3 if failures else 0


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('folder',type=Path)
    parser.add_argument('--hosted',action='store_true')
    args=parser.parse_args()
    sys.exit(run(args.folder,args.hosted))

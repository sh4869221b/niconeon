"""Require the original oracles plus exact fail-before and matched desktop controls."""
from pathlib import Path
from xml.etree import ElementTree as ET
import argparse
import json
import sys
import native
from check import require


def regressions(folder):
    before=['matchingReservation','readyOverlap','inFlightOverlap']
    common=before+['lanePressure','cancelJoined']
    expected={'contracts-prior':(common,before),
              'contracts-worker':(common+['retryInvalidResult','boundaryAndFilters'],[]),
              'service-prior':(['openingResponse'],['openingResponse']),
              'service-worker':(['openingResponse'],[]),
              'service-refresh':(['servicePreparesBetweenEmptyTickAndDelivery'],[])}
    for label,(names,failed) in expected.items():
        t=ET.parse(folder/(label+'.xml')).getroot()
        require([e.get('name') for e in t.findall('testcase')]==['initTestCase',*names,'cleanupTestCase'],label)
        require([e.get('name') for e in t.findall('testcase[failure]')]==failed,label)
        require(int(t.get('tests'))==len(names)+2 and int(t.get('failures'))==len(failed)
                and int(t.get('errors'))==int(t.get('skipped'))==0,label)


def inspect(scene,mode,arm,gui):
    e=scene['events']
    known=mode!='cold'
    early=arm=='worker' and mode in ('lead','landed')
    require(scene['known']==known and scene['scenario']==mode and scene['firstSyncs']==1,'bad pose')
    require(scene['initialOffer']==(3 if early else 0),'source offer')
    require(scene['stable']==gui['stable'] and scene['empty']==gui['empty'] and scene['geometry']==gui['geometry']
            and gui['firstMask']==15 and gui['first']==gui['stable'] and gui['stable']!=gui['empty'],'unstable')
    for k in ('request','start','sized','paint','publish','claim','handoff','actual','cancelled'):
        ts,n=e[k]
        require((ts==-1 and n==0) or (ts>=0 and n>0),'missing timing')
    require(e['request'][1]==e['start'][1]==e['publish'][1]==int(known),'missing or duplicate preview')
    require(e['handoff'][1]==3 and 0<=scene['hits']<=scene['grabHits']<=scene['finalHits']<=3,'bad receipts')
    if known:
        require(e['request'][0]<=e['start'][0]<=e['publish'][0] and e['request'][0]<=scene['admissionNs'],'event order')
        require(0<=scene['previewCount']<=3,'bad preview')
    else:
        require(not scene['finalHits'] and e['actual'][1]==1,'invented cold hit')
    return bool(scene['firstMask']==15 and scene['first']==gui['first'] and
                (not known or (scene['grabHits']==3 and not scene['mismatch'] and not scene['preempt'])))


def run(folder,hosted):
    status=native.run(folder,hosted)
    raw=json.loads((folder/'native.json').read_bytes())
    failures=list(raw['failures'])
    report=dict(control=raw['failures'],strict_failures=failures,scenes={})
    regressions(folder)
    for mode in ('known','cold','lead','landed'):
        for arm in ('prior','worker'):
            label=mode+'-'+arm
            text,gpu=native.load(folder,label,1,hosted)
            require(gpu==raw['device'],'changed renderer')
            scene,=native.rows(text,'NATIVE_SCENE')
            gui=raw['cold' if mode=='cold' else 'known']['gui']
            passed=inspect(scene,mode,arm,gui)
            report['scenes'][label]=dict(**scene,firstEqual=passed)
            if not passed and arm=='worker':
                failures.append(label)
    (folder/'early-results.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
    print('EARLY_STRICT',failures)
    return 3 if failures or status else 0


if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('folder',type=Path)
    p.add_argument('--hosted',action='store_true')
    a=p.parse_args()
    sys.exit(run(a.folder,a.hosted))

"""Offline, fail-closed inspection of synthetic image equality. Prints numerical summaries only."""
from pathlib import Path
from collections import Counter
from xml.etree import ElementTree as ET
import json
import sys

NAMES = ['CPU','audit-full','burst-1','burst-2','gui-first','worker-first','controls']
NEG = ['negative-alpha','negative-color','negative-zero-alpha-invalid','negative-space','negative-dpr',
       'negative-format','negative-size','negative-logical','neutral-dpm','neutral-padding']
ORDER = ['first-cross','second-cross','gui-repeat','worker-repeat','ref-vs-gui']
TESTS = {'CPU':31,'audit-full':34}


def required(k):
    burst = [('burst', i) for i in range(32)]
    order = [(name, i) for i in range(46) for name in ORDER]
    controls = [(name, -1) for name in NEG]
    if k == 'CPU':
        return []
    if k == 'audit-full':
        return burst + controls + order*2
    if k == 'controls':
        return controls
    return burst if k.startswith('burst-') else order


def inspect(folder):
    passed = True
    rows = {}
    summary = {}
    for label in NAMES:
        x, t = folder/(label+'.xml'), folder/(label+'.log')
        if not x.exists() or not t.exists():
            summary[label] = {'incomplete':True}
            passed = False
            continue
        suite = ET.parse(x).getroot()
        ok = int(suite.attrib['tests']) == TESTS.get(label,3) and all(int(suite.attrib[k]) == 0 for k in ('failures','errors','skipped'))
        cases = [json.loads(line.split('PIXEL_AUDIT ',1)[1]) for line in t.read_text(encoding='utf-8',errors='replace').splitlines()
                 if 'PIXEL_AUDIT ' in line]
        rows[label] = cases
        complete = [(r['test'],r['index']) for r in cases] == required(label)
        bad = [r for r in cases if r['test'] not in NEG and not r['equal']]
        for r in cases:
            if r['test'] in NEG:
                ok &= r['equal'] == r['test'].startswith('neutral-')
            if 'changed' in r:
                ok &= (r['changed']==0) == (r['actual']['rgba']==r['reference']['rgba'])
                ok &= (r['alpha']==0) == (r['actual']['a']==r['reference']['a'])
                ok &= (r['rgb']==0) == (r['actual']['rgb']==r['reference']['rgb'])
        summary[label] = {'checks':len(cases), 'strict':ok, 'complete':complete,
                          'mismatches':dict(Counter(x['test'] for x in bad)), 'first':bad[:1]}
        passed &= ok and complete and not bad
    # Compare equivalent synthetic key positions across independent launches.
    # Baseline is the first instrumented full-burst GUI oracle, not another machine.
    ref = {r['index']:r['reference'].get('rgba') for r in rows.get('audit-full',[]) if r['test']=='burst'}
    for label in ('burst-1','burst-2','gui-first','worker-first'):
        samples = [r for r in rows.get(label,[]) if r['index'] in ref and r['test'] in ('burst','first-cross')]
        summary[label]['cross_run'] = dict(paired=len(samples), **{
            arm+'_different':sum(r[arm].get('rgba')!=ref[r['index']] for r in samples)
            for arm in ('reference','actual')})
    print(json.dumps(summary,indent=2))
    return 0 if passed else 3


if __name__=='__main__':
    sys.exit(inspect(Path(sys.argv[1])))

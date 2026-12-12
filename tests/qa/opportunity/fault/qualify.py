"""Keep deterministic causality, live measurements, and outstanding failures separate."""
from pathlib import Path
import argparse, json, re, sys
from audit import check,inspect
from dense import account
from opportunity import evidence
from reservations import report

STAGES=['after-ack','before-ack','after-pull','before-pull','after-direct','before-presync','lead']
CASES=['fresh-confirmed-timing','late-direct-timing','fresh-lead-pixels','late-lead-pixels']

def probes(root,hosted):
    def read(name,size):
        lines=(root/(name+'.log')).read_text(encoding='utf-8-sig').splitlines()
        check(sum(l.startswith('PASS ') for l in lines)==size and
              sum(l.startswith(f'Totals: {size} passed, 0 failed, 0 skipped,') for l in lines)==1,
              'missing or failed tests '+name)
        return lines
    tests={}
    for name,count in [('early_contract_test',40),('early_strict_test',31)]:
        lines=(root/(name+'.log')).read_text(encoding='utf-8-sig').splitlines()
        n=sum(l.startswith('PASS ') for l in lines)
        check(n==count,'missing contract tests')
        read(name,n)
        tests[name]=n
    poses={}
    adapter=None
    for arm,n in [('gui',2),('worker',28)]:
        lines=read('fault-'+arm,n+2)
        def records(tag):
            return [json.loads(line.split(' '+tag+' ',1)[1]) for line in lines if ' '+tag+' ' in line]
        devices=records('NATIVE_GL')
        rows=records('FAULT_JSON')
        check(len(devices)==len(rows)==n,'no executable proof '+arm)
        for dev,row in zip(devices,rows):
            if adapter is None: adapter=dev
            check(dev==adapter and dev['ok'] and dev['device']==('hosted' if hosted else 'intel') and
                  dev['qpa']=='windows' and dev['qt']=='6.12.1','wrong driver or QPA')
            key=(row['position'],row['stage'],row['one'])
            check(key not in poses and ((row['stage']=='gui')==(arm=='gui')),'duplicate or swapped probe')
            poses[key]=row
    return verify(poses),adapter,tests

def verify(poses):
    out={}
    for p,ids in [(1266,[1,2,3,4,5]),(25033,[12,13])]:
        gui=poses[p,'gui',False]
        blank,_,_,solid=gui['hashes']
        check(blank!=solid and all(re.fullmatch('[a-f0-9]{64}',s) for s in (blank,solid)),'no visible ink')
        check([x[0] for x in gui['poses']]==ids,'wrong ids')
        n=4 if p==1266 else 2
        for s,flag in [('gui',False)]+[(s,f) for s in STAGES for f in [False,True]]:
            r=poses[p,s,flag]
            before=s.startswith('before') or s in ('lead','gui')
            second=before or flag or s=='after-direct'
            check(r['poses']==gui['poses'] and r['bytes']==gui['bytes'] and
                  sorted(r['received'])==list(range(1,n+1)),'changed cohort or duplicate transfer')
            check((r['first'],r['next'],r['final'])==(ids if before else [],ids if second else [],ids),
                  f'unexpected first/second/final GL order {p} {s} {flag}')
            check(r['hashes']==[blank,solid if before else blank,solid if second else blank,solid],
                  'wrong GL pixels')
            a,b,c=r['draw']
            check(0<a<b<c,'no independent draws')
            if s!='gui':
                check(r['builds']==1 and not r['dispatches'],'reissued work')
                check(r['handoffs']==([] if s=='lead' else [int(s.endswith('ack') or s=='after-direct')]),
                      'incorrect wake/pull')
                check(r['nudges']==int(flag),'unexercised or repeated recovery')
                if not before:
                    check((r['sync'][1]>r['sync'][0])==second,'second sync opportunity')
            out[f'{p}-{s}-{flag}']=r
    return out

def natural(root,hosted,dev):
    rejected=[]; dormant=[]; invalid={}; samples={}; ref=None
    for arm in ['prior','one']:
        for case in CASES:
            k=arm+'/'+case
            try:
                data=json.loads((root/(k+'.json')).read_bytes())
                scenario,mode,kind=case.split('-')
                r=inspect(data,scenario,mode,kind,hosted)
                basis=r['device'],r['viewport'],data['oracle']
                if ref is None: ref=basis
                check(basis==ref and dev['renderer']==data['renderer'],'different renderer, viewport or pixels')
                log=data['events']
                check([e[2] for e in log if e[1]=='rescue']==[int(arm=='one')],'wrong policy')
                pulses=[e for e in log if e[1]=='heldPulse']
                check((not pulses or arm=='one') and len({e[2] for e in pulses})==len(pulses),'repeated intervention')
                ev=evidence(data,r)
                taken=report(data,r['ids'])
                dense=account(data,json.loads(json.dumps(r)),'entry')
                if any(r[key] for key in ('first_miss','sync_miss','later_holes','unobserved',
                                          'unproven_pixels','first_visible_sync_replaced','activation_unobserved')):
                    rejected.append(k)
                if mode=='direct' and not ev['direct']: dormant.append(k+'/direct')
                if mode=='lead' and not taken['seek']['claimed']: dormant.append(k+'/seek')
                if scenario=='late' and mode=='lead' and not taken['opening']['claimed']: dormant.append(k+'/opening')
                for item in taken.values():
                    if item['reserved'] and (not item['claimed'] or item['replacement']): rejected.append(k+'/reuse')
                r.update(reservations=taken,windows=ev,dense=dense,held=len(pulses),
                         incremental_requests=sum(not e[3] for e in pulses))
                samples[k]=r
                print(k,'first',25-len(r['first_miss']),'misses',r['first_miss'],'held',r['held'],
                      'requests beyond split or pull',r['incremental_requests'],'activation_unobserved',r['activation_unobserved'])
            except (KeyError,ValueError,OSError,IndexError,TypeError,StopIteration) as ex:
                invalid[k]=str(ex)
    return dict(invalid=invalid,rejected=rejected,unexercised=dormant,samples=samples)

def main():
    p=argparse.ArgumentParser()
    p.add_argument('results',type=Path)
    p.add_argument('--hosted',action='store_true')
    a=p.parse_args()
    fixture,dev,tests=probes(a.results,a.hosted)
    print('CAUSAL CONTROLS verified',len(fixture),tests,dev)
    data=natural(a.results,a.hosted,dev)
    (a.results/'qualification.json').write_text(json.dumps(dict(fixture=fixture,device=dev,tests=tests,
        historical='Red forced cold, offscreen and 43b39dba remain separate',**data),indent=2),encoding='utf8')
    print('invalid',data['invalid'],'rejected',data['rejected'],'unexercised',data['unexercised'])
    return 2 if data['invalid'] else 3 if data['rejected'] or data['unexercised'] else 0

if __name__=='__main__':
    sys.exit(main())

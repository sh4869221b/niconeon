"""Keep deterministic causality, live measurements, and outstanding failures separate."""
from pathlib import Path
import argparse, json, re, sys
from audit import check,inspect
from dense import account
from opportunity import evidence
from reservations import report

STAGES=['after-ack','before-ack','after-pull','before-pull','after-direct','before-presync','lead']
CASES=['late-lead-timing','late-lead-pixels']

def probes(root,hosted):
    def read(name,size):
        lines=(root/(name+'.log')).read_text(encoding='utf-8-sig').splitlines()
        check(sum(l.startswith('PASS ') for l in lines)==size and
              sum(l.startswith(f'Totals: {size} passed, 0 failed, 0 skipped,') for l in lines)==1,
              'missing or failed tests '+name)
        return lines
    tests={}
    for name,count in [('early_contract_test',43),('early_strict_test',31)]:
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
            d0,s0=r['initial']
            check(d0<a<b<c and r['sync'][0]>s0 and r['drawSync']==r['sync'],'no independent draws')
            check(r['firstSync']==ids and r['observed']==[ids]*3,'blank input or stale pose')
            if s!='gui':
                check(r['builds']==1 and not r['dispatches'],'reissued work')
                check(r['handoffs']==([] if s=='lead' else [int(s.endswith('ack') or s=='after-direct')]),
                      'incorrect wake/pull')
                check(r['nudges']==int(flag),'unexercised or repeated recovery')
                if not before:
                    check((r['sync'][1]>r['sync'][0])==second,'second sync opportunity')
            out[f'{p}-{s}-{flag}']=r
    return out

def receipts(data,ids):
    # The counterfactual outcome of an ordinary QML repaint is unknowable.
    # Classify only observed unopposed request => receipt => actual GL.
    rows=sorted(data['events'],key=lambda e:e[0])
    result=[]
    for i,pulse in enumerate(rows):
        if pulse[1]!='heldPulse':
            continue
        prev=next((j for j in range(i-1,-1,-1) if rows[j][1]=='syncEnter'),-1)
        cut=next((j for j in range(i+1,len(rows)) if rows[j][1] in ('syncEnter','preSync')),len(rows))
        notified=[e[1] for e in rows[prev+1:cut] if e[1] in ('queuedUpdate','rasterUpdate')]
        end=next((j for j in range(cut+1,len(rows)) if rows[j][1]=='syncEnter'),len(rows))
        claimed=[]; rendered=[]
        if cut<len(rows) and rows[cut][1]=='syncEnter':
            batch=[e for e in rows[cut:end] if e[1]=='receive']
            for e in batch:
                for id,detail in ids.items():
                    if detail['sprite']==e[2] and detail['receipt_sync']==e[3]:
                        claimed.append(id)
                        if any(d[1]=='draw' and d[2]==detail['first_gl'] and d[3]==e[3] for d in rows[cut:end]):
                            rendered.append(id)
        result.append(dict(ticket=pulse[2],preexisting_pull_or_split=bool(pulse[3]),
                           other_notifications=notified,received=claimed,first_gl_here=rendered,
                           unopposed=not pulse[3] and not notified and bool(rendered)))
    return result

def natural(root,hosted,dev):
    rejected=[]; dormant=[]; invalid={}; samples={}; observations={}; ref=None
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
                check([e[2] for e in log if e[1]=='rescue']==[1] and
                      [e[2] for e in log if e[1]=='alignOpening']==[int(arm=='one')],'wrong policy')
                pulses=[e for e in log if e[1]=='heldPulse']
                check(len({e[2] for e in pulses})==len(pulses),'repeated intervention')
                ev=evidence(data,r)
                taken=report(data,r['ids'])
                metadata=[e for e in log if e[1]=='openingMetadata']
                picks=[e for e in log if e[1]=='openingPick']
                check(len(metadata)==len(picks)==1,'opening not measured')
                material=next(e for e in log if e[1]=='material')
                start=next(e for e in log if e[1]=='admit')
                chosen=picks[0]
                n,at_sample=metadata[0][2:4]
                check(0<=chosen[2]<=n<=8 and 0<=at_sample==material[2]<=n and
                      chosen[3]==start[3]+1,'metadata bound or wrong landing')
                actual=len({r['ids'][i]['sprite'] for i in taken['opening']['ids'] if i in r['ids']})
                observations[k]=dict(material=material[3],atSample=at_sample,metadata=n,landing=chosen[3],
                        chosen=chosen[2],actual=actual,changed=chosen[2]!=at_sample,first_miss=r['first_miss'],
                        received=sum(e[1]=='receive' for e in log),claims=sum(e[2] for e in log if e[1]=='claim'),
                        unobserved=r['unobserved'],pixels_missing=r['unproven_pixels'],
                        opening=taken['opening'],seek=taken['seek'])
                if chosen[2] and chosen[2]!=actual:
                    rejected.append(k+'/mismatch')
                if not pulses: dormant.append(k+'/held')
                if r['activation_unobserved']: dormant.append(k+'/confirmed')
                if any(r[key] for key in ('first_miss','sync_miss','later_holes','unobserved',
                                          'unproven_pixels','first_visible_sync_replaced','activation_unobserved')):
                    rejected.append(k)
                if mode=='direct' and not ev['direct']: dormant.append(k+'/direct')
                if mode=='lead' and not taken['seek']['claimed']: dormant.append(k+'/seek')
                if scenario=='late' and mode=='lead' and not taken['opening']['claimed']: dormant.append(k+'/opening')
                for item in taken.values():
                    if item['reserved'] and (not item['claimed'] or item['replacement']): rejected.append(k+'/reuse')
                dense=account(data,json.loads(json.dumps(r)),'entry')
                details=receipts(data,r['ids'])
                r.update(reservations=taken,windows=ev,dense=dense,held=len(pulses),
                         pulse_receipts=details,unopposed=sum(x['unopposed'] for x in details),
                         requests_outside_pull_or_split=sum(not e[3] for e in pulses))
                samples[k]=r
                print(k,'first',25-len(r['first_miss']),'misses',r['first_miss'],'held',r['held'],
                      'requests beyond split or pull',r['requests_outside_pull_or_split'],'activation_unobserved',r['activation_unobserved'])
            except (KeyError,ValueError,OSError,IndexError,TypeError,StopIteration) as ex:
                invalid[k]=str(ex)
    drift=[k for k,o in observations.items() if k.startswith('one/') and o['changed'] and o['chosen']]
    if not drift: dormant.append('one/live-opening-change')
    print('Live cohort adjustments',drift,'(a lack of adjustment is not a successful repair)')
    return dict(invalid=invalid,rejected=rejected,unexercised=dormant,samples=samples,
                live_adjustments=drift,observations=observations)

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

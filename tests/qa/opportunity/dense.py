"""Paired Windows qualification. The fixed replay scores receipt opportunity only."""
import argparse
from collections import defaultdict
from pathlib import Path
import json
import subprocess
import sys
from audit import GROUPS, check, inspect, ms

HERE=Path(__file__).resolve().parent
DENSE=GROUPS['dense']
MISSES={'fresh-lead-timing':[23,25], 'fresh-confirmed-pixels':[22,23,25]}


def read(path):
    return json.loads(path.read_bytes())


def split_cost(arm,leaders):
    check(len(set(leaders))==len(leaders)==8 and set(leaders)<=set(DENSE),'invalid leader set')
    # Hold both transfer syncs and every actual alpha edge fixed. Do not
    # estimate frame times or call this a new GL or pixel observation.
    return [i for i,d in zip(DENSE,arm['deadlines']) if arm['sync'][int(i not in leaders)]>d]


def freeze(root):
    source=read(root/'summary.json')
    check(source['invalid']=={} and set(source['rejected'])==set(MISSES) and len(source['arms'])==12,'prior gate')
    previous={}
    for name in source['arms']:
        data=read(root/(name+'.json'))
        result=inspect(data,*name.split('-'),True)
        ids=result['ids']
        syncs=sorted(set(ids[i]['receipt_sync'] for i in DENSE))
        check(len(syncs)==2,'prior receipts')
        leaders=[i for i in DENSE if ids[i]['receipt_sync']==syncs[0]]
        arm=dict(sync=syncs,deadlines=[ids[i]['first_ink_sync'] for i in DENSE],leaders=leaders)
        check(split_cost(arm,leaders)==result['sync_miss']==result['first_miss']==MISSES.get(name,[]),'prior misses')
        previous[name]=arm
    (root/'original.json').write_text(json.dumps(previous,sort_keys=True)+'\n',encoding='utf8')
    print('Frozen 29331ee5 negative control: 139/144 dense initial submissions.',MISSES)


def account(data,r,order):
    log=defaultdict(list)
    for e in sorted(data['events'],key=lambda e:e[0]):
        log[e[1]].append(e)
    check([e[2] for e in log['order']]==[int(order=='entry')],'wrong arm')
    # Only one worker slot. A cancellation retains it through acknowledgement.
    # For this bounded fixture no oversized leading sprite is expected.
    names=['reserveSlot','work','built','publish','claim']
    n=len(log['work'])
    check(n and all(len(log[k])==n for k in names),'incomplete worker ledger')
    last=0
    for reserve,work,built,pub,claim in zip(*(log[k] for k in names)):
        check(last<=reserve[0]<=work[0]<=built[0]<=pub[0]<=claim[0], 'overlapping jobs')
        last=claim[0]
        check(0<=pub[2]==claim[2]<=built[2]<=work[2]==reserve[2]<=8 and reserve[3]==work[3]==pub[3] and
              0<=built[4]<=reserve[4]<=524288 and reserve[5]==built[5],'reservation bounds')
    check(all(0<e[2]<=8 and 0<e[4]<=524288 for e in log['transfer']), 'transfer bounds')
    check(sum(e[4] for e in log['transfer'])==sum(e[5] for e in log['receive']) and
          sum(e[2] for e in log['transfer'])==len(log['receive']), 'node totals')
    ids=r['ids']
    cohort={ids[str(i)]['sprite']:i for i in DENSE}
    batches=defaultdict(list)
    for e in log['receive']:
        if e[2] in cohort:
            batches[e[3]].append(cohort[e[2]])
    check(sorted(i for batch in batches.values() for i in batch)==DENSE,'incomplete dense receipts')
    leaders=next(iter(batches.values()))
    check(len(log['orderedTake'])+len(log['orderedReal'])<=int(order=='entry'),'unexpected intervention')
    active=bool(log['orderedTake'] or log['orderedReal'])
    forecast=bool(log['orderedTake'])
    # The renderer can skip offscreen quads. It must retain snapshot order
    # for all actually submitted instances in this single-page scene.
    pose,drawn=defaultdict(list),defaultdict(list)
    for row in log['pose']:
        pose[row[3]].append(row[2])
    for row in log['gl']:
        drawn[row[3]].append(row[2])
    check(all([i for i in pose[k] if i in ids]==ids for k,ids in drawn.items()),'draw order')
    start=log['admit'][13][0]
    receipt=log['tailReceipt']
    if active:
        check(len(receipt)==1 and receipt[0][3]==8 and len(log['resumeTail'])<=1 and
              (not log['resumeTail'] or receipt[0][2]==log['resumeTail'][0][2]),'transfer ticket')
        check([e[3] for e in log['orderedKey']]==list(range(8)) and
              leaders==[cohort[e[2]] for e in log['orderedKey']], 'wrong first receipt')
        check([len(b) for b in batches.values()]==[8,4],'tail split')
        reserve=[e for e in log['reserveSlot'] if e[0]>=start]
        check(len(reserve)==(1 if forecast else 2) and reserve[-1][2]==4 and reserve[-1][0]>=receipt[0][0],
              'overlap or reissue')
        check(log['readySync'] and start<=log['readySync'][0][0]<=receipt[0][0],'missing ready sync')
        hits=[e[2] for e in log['hits'] if e[0]>=start]
        if forecast:
            check(len(log['orderedOffer'])==1 and log['orderedOffer'][0][0]<=start and
                  hits==[8], 'no complete dense hit')
        else:
            check(not hits and not log['orderedOffer'] and reserve[0][2:4]==[8,0] and
                  start<=reserve[0][0]<receipt[0][0],'real request misattributed as forecast')
    check([len(b) for b in batches.values()]==[8,4], 'unexpected batches')
    check(sum(e[2] for e in log['work']+log['hits'] if e[0]>=start)==12,'dense job count')
    check(len(log['receive'])==sum(e[2] for e in log['claim']),'claimed vs transferred')
    def relative(name):
        return [ms(e[0]-start) for e in log[name] if e[0]>=start-300000000]
    return dict(active=active,forecast=forecast,batches=batches,jobs=n,
                resumed=bool(log['resumeTail']),ready_pulses=len(log['readySync']),
                interrupted_at_build=sum(e[3] for e in log['built']),
                discarded_at_publish=sum(e[2] for e in log['built'])-sum(e[2] for e in log['publish']),
                # CPU accounting can be coarser than any individual task.
                worker_cpu_ns=[e[6] for e in log['built']],
                peak_reservation=max(e[4] for e in log['reserveSlot']),
                peak_images=max(e[2] for e in log['built']),peak_bytes=max(e[4] for e in log['built']),
                peak_transfer=max(e[4] for e in log['transfer']),
                near_admission_ms={k:relative(k) for k in ['orderedOffer','orderedTake','orderedReal','readySync','orderDeclined','reserveSlot',
                                                          'work','publish','claim','transfer','tailReceipt','resumeTail']})


def paired(root,hosted):
    frozen=read(HERE/'original.json')
    totals,controls,errors={},{},[]
    basis=None
    leaders=[]
    for order in ['fifo','entry']:
        folder=root/order
        rc=subprocess.run([sys.executable,'-B',str(HERE/'opportunity.py'),str(folder)]+(['--hosted'] if hosted else [])).returncode
        check(rc in [0,3], 'invalid '+order)
        result=read(folder/'summary.json')
        check(result['arms'].keys()==frozen.keys() and len(frozen)==12,'missing pair')
        arms={}
        for name,r in result['arms'].items():
            data=read(folder/(name+'.json'))
            ref=(r['viewport'],r['device'],data['oracle'])
            if basis is None:
                basis=ref
            check(basis==ref,'unequal geometry, backend or oracle')
            audit=arms[name]=account(data,r,order)
            if audit['active']:
                leaders.append(next(iter(audit['batches'].values())))
            for k in ['opening','seek']:
                v=r['reservations'][k]
                if v['reserved'] and (v['replacement'] or not v['claimed']):
                    errors.append([order,name,k,'reservation not adopted once'])
        totals[order]=dict(status=result['status'],groups={g:[sum(r['groups'][g][i] for r in result['arms'].values())
                  for i in range(3)] for g in GROUPS},cohorts=arms)
        print(order,'strict',rc,totals[order]['groups'])
        if rc:
            errors.append([order,result['rejected'],result['unexercised']])
    if not leaders or any(l!=leaders[0] for l in leaders):
        errors.append('no consistent ordered cohort')
    else:
        for name,arm in frozen.items():
            original=split_cost(arm,arm['leaders'])
            check(original==MISSES.get(name,[]),'negative control drift')
            controls[name]=dict(original=original,ranked=split_cost(arm,leaders[0]))
            if controls[name]['ranked']:
                errors.append([name,'fixed replay miss'])
    if len(leaders)!=12:
        errors.append(['selection not exercised',len(leaders)])
    detail=dict(orders=totals,replay=controls,observed_leaders=leaders,errors=errors)
    (root/'paired.json').write_text(json.dumps(detail,indent=2)+'\n',encoding='utf8')
    print('ranked',len(leaders),'errors',errors)
    return 3 if errors else 0


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('folder',type=Path)
    parser.add_argument('--hosted',action='store_true')
    parser.add_argument('--freeze',action='store_true')
    args=parser.parse_args()
    if args.freeze:
        freeze(args.folder)
    else:
        sys.exit(paired(args.folder,args.hosted))

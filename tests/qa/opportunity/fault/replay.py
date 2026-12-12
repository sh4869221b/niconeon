"""Reclassify the two failure windows using the original, immutable observers."""
from pathlib import Path
import json,sys
from audit import check, inspect, ms
from opportunity import evidence
from reservations import report
from dense import account

def load(folder,name):
    return json.loads((folder/(name+'.json')).read_bytes())

def window(data,r,ids,gui):
    rows=sorted(data['events'],key=lambda e:e[0])
    def first(kind,id=None,lo=-1):
        return next(e for e in rows if e[1]==kind and (id is None or e[2]==id) and e[0]>=lo)
    key=ids[0]
    a=first('admit',key)
    t=a[0]
    target=25033 if key==12 else 1266
    check(a[3:6]==[target-1,target,len(ids)],'restore time')
    check(all(r['ids'][i]['missed_poses']==(0 if gui else 2 if key==12 else 1) for i in ids),'pose accounting')
    def stamp(e):
        return ms(e[0]-t)
    sync=first('sync',key)
    check(all(first('sync',i)[3]==sync[3] for i in ids),'non-uniform first batch')
    result=dict(ids=ids,media=target,viewport=r['viewport'],available=stamp(first('available')),
                opened=stamp(first('opened')),append=stamp(first('appendEnd',key)),sync=stamp(sync),
                draw=stamp(first('pose',key)),gl=stamp(first('gl',key)),
                misses=[i for i in ids if i in r['first_miss']])
    if key==12:
        result.update(seek=stamp(first('seek')),landed=stamp(first('landed')))
    if gui:
        return result
    check(result['misses']==ids,'prior negative drift')
    n=len(set(r['ids'][i]['sprite'] for i in ids))
    reserve=first('reserveSlot',lo=t)
    work=first('work',lo=t)
    built=first('built',lo=t)
    pub=first('publish',lo=t)
    pre=first('preSync',lo=t)
    claim=first('claim',lo=t)
    handoff=first('handoff',lo=t)
    node=first('receive',r['ids'][key]['sprite'])
    check(all(v[2]==n for v in [reserve,work,built,pub,claim,handoff]) and not built[3],'wrong job')
    check(t<=reserve[0]<=work[0]<pre[0]<=sync[0]<built[0]<=pub[0]<=claim[0]<=handoff[0]<=node[0],
          'post-admission failure no longer reproduced')
    available=first('available' if key==1 else 'landed')
    check(not any(e[1] in ('reserved','intent','query') for e in rows),'not a confirmed-only issue')
    result.update(slot=stamp(reserve),work=stamp(work),built=stamp(built),publication_marker=stamp(pub),
                  preSync=stamp(pre),claim=stamp(claim),handoff=stamp(handoff),node=stamp(node),
                  work_to_publication=ms(pub[0]-work[0]),thread_cpu_ns=built[6],
                  slot_to_publication=ms(pub[0]-reserve[0]),bytes=built[4],
                  release_to_sync_deficit=ms(pub[0]-sync[0]),
                  release_to_cut_deficit=ms(pub[0]-pre[0]),
                  availability_to_cut=ms(pre[0]-available[0]),
                  # Pure sensitivity calculation. Holds this job's measured elapsed
                  # work fixed and grants zero transport overhead; no extra GL claim.
                  full_slot_slack=ms(pre[0]-available[0]-(pub[0]-reserve[0])),
                  no_startup_slack=ms(pre[0]-available[0]-(pub[0]-work[0])))
    check(result['full_slot_slack']<0, 'observed slot would have fit')
    if key==12:
        check(result['no_startup_slack']<0 and result['seek']<-100,'seek lead')
        again=first('preSync',lo=handoff[0])
        pose=first('pose',key,lo=again[0])
        check(first('draw',pose[3])[3]==sync[3] and again[0]<pose[0]<node[0] and
              not any(e[1] in ('syncEnter','queuedUpdate','rasterUpdate','transfer')
                      for e in rows if handoff[0]<=e[0]<=pose[0]), 'not a stale render')
        result.update(unused_pulse=stamp(again),repeated_draw=stamp(pose),queued=stamp(first('queuedUpdate',lo=pose[0])))
    return result

def replay(root,baseline):
    out={}
    for order in ['fifo','entry']:
        folder=root/order
        old=load(folder,'summary')
        check(not old['invalid'] and len(old['arms'])==12,'incomplete fixture')
        misses,unobserved,noaction={},[],[]
        count=0
        for name in old['arms']:
            scenario,arm,sample=name.split('-')
            data=load(folder,name)
            r=inspect(data,scenario,arm,sample,True)
            e=evidence(data,r)
            reservations=report(data,r['ids'])
            for k,v in reservations.items():
                if v['reserved']:
                    check(v['claimed'] and not v['replacement'],'reservation')
            account(data,json.loads(json.dumps(r)),order)
            check(not any(r[k] for k in ['unproven_pixels','later_holes','unobserved','first_visible_sync_replaced']),
                  'incomplete or unstable')
            if r['activation_unobserved']: unobserved.append(name)
            if arm=='direct' and not e['direct']: noaction.append(name)
            if r['first_miss']: misses[name]=r['first_miss']
            count+=25-len(r['first_miss'])
            if order=='entry' and name in ('fresh-confirmed-timing','late-direct-timing'):
                gui=load(baseline,scenario+'-gui-timing')
                base=inspect(gui,scenario,'gui','timing',True)
                check(gui['oracle']==data['oracle'] and base['viewport']==r['viewport'],'GUI comparability')
                ids=[12,13] if scenario=='fresh' else [1,2,3,4,5]
                out[scenario]=dict(worker=window(data,r,ids,False),gui=window(gui,base,ids,True))
        check(count==(293 if order=='entry' else 288) and noaction==['late-direct-pixels'] and
              unobserved==(['late-lead-pixels'] if order=='entry' else []),'execution evidence changed')
        out[order]=dict(first=count,total=300,misses=misses,no_direct=noaction,no_confirmed=unobserved)
    return out

if __name__=='__main__':
    result=replay(Path(sys.argv[1]),Path(sys.argv[2]))
    Path(sys.argv[3]).write_text(json.dumps(result,indent=2),encoding='utf8')
    print(json.dumps(result))

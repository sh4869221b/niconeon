"""Distinguish request, execution, transfer, actual use and draw. No success by timing alone."""
from audit import check, ms
from collections import defaultdict


def reservation(log, ids, origin):
    start=log['available' if origin==1 else 'seek'][0][0]
    first=1 if origin==1 else 12
    a=log['admit'][first-1][0]
    batch=[e[2] for e in log['admit'] if e[0]==a]
    finish=next(e[0] for e in log['appendEnd'] if e[2]==first)
    boundary=next(e[0] for e in log['admit'] if e[0]>a)
    check(start<=a<=finish<=boundary,'reservation span')
    def events(name,lo=start,hi=a):
        return [e for e in log[name] if lo<=e[0]<=hi]
    def one(name,lo=start,hi=a):
        hits=events(name,lo,hi)
        check(len(hits)<=1,'multiple '+name)
        return hits[0] if hits else None
    q=one('query') if origin==2 else None
    r=one('reserved')
    if r:
        check(r[2]==origin,'wrong reservation origin')
    posted=bool(q and q[3])
    accepted=bool(r and r[3])
    issued=one('proposal',a,finish)
    check(issued and issued[2]==first,'missing actual batch')
    carry=one('carry')
    decline=one('decline')
    check(not carry or (accepted and not decline),'unowned carry')
    check(not decline or accepted,'unowned decline')
    check(not accepted or (posted if origin==2 else log['material'][0][2]>0),'unissued reservation')
    info=dict(ids=batch,posted=posted,reserved=accepted,confirmed=issued[3],
              carried=carry[2] if carry else 0,declined=bool(decline),claimed=False,
              replacement=None,attempts=[])
    intent=one('intent') if origin==2 else None
    info['blocked_by_commands']=intent[3] if intent else None
    info['query_ms']=ms(q[0]-a) if q else None
    keep=one('keep')
    joined=one('join',a,finish)
    info['joined']=joined[2] if joined else 0
    check(not keep or (accepted and not carry and not decline),'unowned keep')
    check(not joined or keep,'unowned join')
    if not accepted:
        return info
    previews=events('preview')
    check(len(previews)==1 and previews[0][2]==r[4] and previews[0][0]<=r[0],'reservation/preview mismatch')
    stamp=previews[0][0]
    if origin==2:
        check(q[0]<=stamp and r[0]<=log['landed'][0][0], 'invalid seek lead')
    latest=events('preview',stamp+1,boundary-1)
    # Follow only the first batch. A later prediction for different keys ends attribution.
    limit=min([e[0] for e in latest if e[0]>finish]+[boundary])
    submissions=[previews[0]]+[e for e in latest if e[0]<=finish]
    submissions+=events('dispatch',stamp,limit-1)
    submissions.sort(key=lambda e:e[0])
    keys=len(batch)-int(first==1 and 2 in batch)
    for index,submit in enumerate(submissions):
        begin=submit[0]
        end=submissions[index+1][0] if index+1<len(submissions) else limit
        names=['work','interrupted','publish','claim','preempt']
        timing={name:one(name,begin,end-1) for name in names}
        w,p=timing['work'],timing['publish']
        info['attempts'].append(dict(kind=submit[1],issued_ms=ms(begin-a),
                started=w[2] if w else None,published=p[2] if p else None,
                **{name+'_ms':ms(ev[0]-a) if ev else None for name,ev in timing.items()}))
    if carry:
        n=carry[2]
        check(n==keys==r[4] and issued[3]==-2, 'wrong carried set')
        work,pub,claim=one('work'),one('publish'),one('claim')
        check(work and pub and claim and stamp<=work[0]<=pub[0]<=claim[0]<=carry[0] and
              n==work[2]==pub[2]==claim[2] and work[3] and pub[3] and
              not events('interrupted') and not events('preempt'), 'no matching completed job')
        hits=one('hits',a,finish)
        check(hits and hits[2]==n and len(submissions)==1,'carry not used exactly once')
        info['claimed']=True
    if joined:
        check(joined[2]==keep[2]==r[4]==keys and issued[3]==-2, 'wrong joined set')
        # Later admissions may arrive before this single worker is released.
        # The next actual submission, not just admission, ends attribution.
        end=min([e[0] for name in ('dispatch','preview') for e in log[name] if e[0]>stamp]+[log['end'][0][0]])
        work,pub,claim,hits=[one(name,stamp,end-1) for name in ('work','publish','claim','hits')]
        if hits:
            check(work and pub and claim and stamp<=work[0]<=pub[0]<=claim[0]<=hits[0] and
                  joined[0]<=claim[0] and hits[2]==work[2]==pub[2]==claim[2]==keys and work[3] and pub[3] and
                  not events('interrupted',stamp,end-1),'invalid matched in-flight completion')
            info['claimed']=True
            info['joined_publish_ms']=ms(pub[0]-a)
            info['joined_claim_ms']=ms(claim[0]-a)
    if decline and len(submissions)>1:
        # An actual dispatch is a reissue only if it follows the declined hint,
        # in the same isolated first cohort, with matching work and no other hint.
        job=info['attempts'][1]
        second=submissions[1]
        if (len(submissions)==2 and decline[0]<=second[0] and r[4]==keys==job['started'] and
            (second[1]=='dispatch' or issued[3]==keys)):
            info['replacement']=second[1]
    info['first_receipt']=all(i in ids and ids[i]['receipt_sync']<=ids[i]['first_ink_sync'] for i in batch)
    info['first_gl']=all(i in ids and ids[i]['first_gl']==ids[i]['first_pose'] for i in batch)
    return info


def report(data,ids):
    log=defaultdict(list)
    for e in sorted(data['events'],key=lambda row:row[0]):
        log[e[1]].append(e)
    return {field:reservation(log,ids,i) for i,field in enumerate(('opening','seek'),1)}

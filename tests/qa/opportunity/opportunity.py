"""Analyze the unchanged natural eligibility and pixel gates plus handoff boundaries."""
from audit import check, inspect, ms, summary
from collections import defaultdict
from reservations import report
from pathlib import Path
import argparse
import json
import sys


def evidence(data, result):
    rows=sorted(data['events'],key=lambda e:e[0])
    log=defaultdict(list)
    for e in rows:
        log[e[1]].append(e)
    arm=data['arm']
    start=log['startup'][0][0]
    seek=log['seek'][0][0]
    available=log['available'][0][0]
    check(len(log['material'])==1 and available<=log['material'][0][0]<=log['opened'][0][0],'payload boundary')
    check(not log['reserved'] or arm in ('lead','warm'),'unexpected reservation')
    check(not log['query'] or arm in ('lead','warm'),'unexpected service query')
    check(len(log['intent'])<=1 and len(log['query'])<=1 and len(log['reserved'])<=2, 'unbounded query')
    check(all(e[0]>=available and 0<e[4]<=8 for e in log['reserved']), 'unbounded reservation')
    check(all(e[0]>=available and 0<e[2]<=8 for e in log['carry']), 'unbounded carry')
    check(len(log['rasterUpdate'])==(0 if arm=='confirmed' else sum(e[3] for e in log['handoff'])),
          'wrong notification path')
    first=next(e[0] for e in log['pos'] if 0<e[2]<10000)
    first_video=next(e[0] for e in log['video'] if e[0]>=first and 0<e[2]<10000)
    check(len(log['fontStart'])==len(log['fontEnd'])<=int(arm=='warm'),'unbalanced font work')
    if log['fontStart']:
        check(first<=log['fontStart'][0][0]<log['fontEnd'][0][0] and log['fontEnd'][0][2]==1, 'early font work')
    def progress(t):
        return next((ms(e[0]-start) for e in log['pos'] if e[0]<seek and e[2]>=t),None)
    def gaps(name):
        stamps=[e[0] for e in log[name] if first<=e[0]<seek]
        return summary([b-a for a,b in zip(stamps,stamps[1:])])
    def elapsed(k):
        return [ms(e[0]-start) for e in log[k]]
    def window(i):
        # Record the whole observed window. Publication is a marker just
        # before the release-store. Never assign a prior cancelled job to an ID.
        a=log['admit'][i-1][0]
        after=seek if i==1 else next(e[0] for e in log['admit'] if e[2]==14)
        limit=next((e[0] for e in log['receive'] if e[2]==result['ids'].get(i,{}).get('sprite')), after)
        lo=available if i==1 else seek
        hi=min(limit,after)
        keys={'preview','reserved','intent','query','carry','keep','join','abandon','dispatch','decline','work','interrupted','preempt',
              'wake','claim','hits','handoff','publish','rasterUpdate','queuedUpdate','syncEnter','preSync',
              'landed','opened','material','partialGuard','appendEnd','proposal','receive','emit','swap'}
        events=[[e[1],ms(e[0]-a),*e[2:5]] for e in rows if e[1] in keys and lo<=e[0]<=hi]
        return dict(start_ms=ms(lo-a),markers=events)
    return dict(progress_ms=ms(first-start),first_video_progress_ms=ms(first_video-start),
                at1200_ms=progress(1200),at3000_ms=progress(3000),pos_gaps=gaps('pos'),video_gaps=gaps('video'),
                conditioning_ms=ms(log['fontEnd'][0][0]-log['fontStart'][0][0]) if log['fontStart'] else None,
                font_start=elapsed('fontStart'),font_end=elapsed('fontEnd'),font_declined=elapsed('fontDeclined'),
                seek_lead_ms=ms(log['admit'][11][0]-seek),landed_lead_ms=ms(log['admit'][11][0]-log['landed'][0][0]),
                direct=len(log['rasterUpdate']),queued=len(log['queuedUpdate']),queries=len(log['query']),
                carried=[e[2] for e in log['carry']],declined=[e[2] for e in log['decline']],
                interrupted=len(log['interrupted']),ordinary_dispatch_markers=elapsed('dispatch'),
                opening=window(1),restore=window(12))


def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('folder',type=Path)
    ap.add_argument('--hosted',action='store_true')
    args=ap.parse_args()
    results,invalid,rejected,unexercised={},{},[],[]
    equal=None
    for mode in ['timing','pixels']:
        for scenario in ['fresh','late']:
            for arm in (['confirmed','lead'] if scenario=='fresh' else ['confirmed','direct','lead','warm']):
                label=f'{scenario}-{arm}-{mode}'
                try:
                    data=json.loads((args.folder/(label+'.json')).read_bytes())
                    result=inspect(data,scenario,arm,mode,args.hosted)
                    results[label]=result
                    basis=result['device'],result['viewport'],data['oracle']
                    if equal is None:
                        equal=basis
                    check(basis==equal,'unequal backend, viewport or reference')
                    result['windows']=info=evidence(data,result)
                    result['reservations']=reservations=report(data,result['ids'])
                    if any(result[k] for k in ['first_miss','sync_miss','later_holes','unobserved','unproven_pixels',
                                                'first_visible_sync_replaced','activation_unobserved']):
                        rejected.append(label)
                    if ((arm=='warm' and not info['font_start']) or (arm=='direct' and not info['direct']) or
                        (arm in ('lead','warm') and not reservations['seek']['claimed'])):
                        unexercised.append(label)
                    print(label,'miss',result['first_miss'],'sync',result['sync_miss'],
                          'warm',info['conditioning_ms'],'carry',info['carried'],'direct',info['direct'],
                          'take',[(k,r['claimed'],r['replacement']) for k,r in reservations.items()])
                except (IndexError,KeyError,ValueError,TypeError,OSError,StopIteration) as exc:
                    invalid[label]=type(exc).__name__+' '+str(exc)
    out=dict(arms=results,invalid=invalid,rejected=rejected,unexercised=unexercised,
             status='invalid' if invalid else 'miss' if rejected else 'unexercised' if unexercised else 'natural-only')
    (args.folder/'summary.json').write_text(json.dumps(out,indent=2)+'\n',encoding='utf8')
    print('invalid',invalid,'rejected',rejected,'unexercised',unexercised)
    return 2 if invalid else 3 if rejected or unexercised else 0


if __name__=='__main__':
    sys.exit(main())

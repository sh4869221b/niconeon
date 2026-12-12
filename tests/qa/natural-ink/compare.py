"""Independent Windows natural-entry accounting. Preserve failures and missing evidence."""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import sys

IDS = list(range(1, 26))
TIMES = [0, 0] + [i * 1000 // 3 for i in range(1, 10)] + [23500, 24000] + [26500]*12
GROUPS = {'start': IDS[:2], 'rolling': IDS[2:11], 'restore': IDS[11:13], 'dense': IDS[13:]}


def check(condition, message):
    if not condition:
        raise ValueError(message)


def ms(ns):
    return round(ns / 1e6, 4)


def summary(data):
    x = sorted(data)
    if not x:
        return None
    return [len(x), *(ms(x[math.ceil(len(x)*p)-1]) for p in (.5, .95, .99, 1))]


def eligible(ev, oracle, viewport):
    # Non-zero source texel support projected to the actual logical viewport.
    # Right entry is a vertical cut. Neither the advance nor quad edge is ink.
    x, y = ev[4:6]
    _, _, w, h, l, r, t, b, pw, ph, _ = oracle
    vw, vh, _ = viewport
    return x+w*l/pw < vw and x+w*r/pw > 0 and y+h*t/ph < vh and y+h*b/ph > 0


def inspect(data, scenario, arm, mode, hosted):
    check(data['arm']==arm and data['late']==(scenario=='late') and data['pixels']==(mode=='pixels'), 'wrong arm')
    check(not data['invalid'] and data['qpa']=='windows' and data['qt']=='6.12.1', 'window/profile/trace')
    device = data['vendor']+' '+data['renderer']+' '+data['gl']
    check(('llvmpipe' in device.lower()) if hosted else
          ('intel' in device.lower() and 'llvmpipe' not in device.lower()), 'wrong GL '+device)
    rows = data['events']
    check(0 < len(rows) < 131072, 'missing or overflowing clock')
    log = defaultdict(list)
    for row in sorted(rows, key=lambda e:e[0]):
        check(len(row)==8 and row[0]>=0 and all(math.isfinite(x) for x in row[2:]),'event shape')
        log[row[1]].append(row)
    for name in ['startup','end','available','fetch','opened','seek','landed']:
        check(len(log[name])==1, 'count '+name+' '+str(len(log[name])))
    start, available = log['startup'][0][0], log['available'][0][0]
    check(start<=log['fetch'][0][0]<=available<=log['opened'][0][0] and
          log['opened'][0][2]==log['available'][0][2]==25, 'data boundary')
    check(log['end'][0][2]>=28500 and log['end'][0][3]==25 and abs(log['end'][0][4]-52000)<100,
          'end position or clip')
    check(len(log['releaseFetch'])==int(scenario=='late') and (not log['releaseFetch'] or
          (log['releaseFetch'][0][2]>=1200 and log['releaseFetch'][0][0]<=available)), 'fetch trigger')
    check(4500<=log['seek'][0][2]<10000 and abs(log['landed'][0][2]-25000)<=250 and
          log['seek'][0][0] < log['landed'][0][0] < log['end'][0][0], 'landing')
    check(all(not any(e[2:4]) for e in log['batch']), 'QoS/coalesced')
    check([e[2] for e in log['emit']]==[e[2] for e in log['admit']]==IDS and
          [e[4] for e in log['emit']]==TIMES, 'ID order '+str([e[2] for e in log['admit']]))
    check(all(e[5] and e[0]>=log['landed'][0][0] for e in log['emit'] if e[2] in (12,13)), 'not restored')
    check(log['video'] and log['swap'] and log['pos'], 'no playback')
    ordered = data['oracle']
    check([o[0] for o in ordered]==IDS and [o[1] for o in ordered]==TIMES, 'oracle IDs')
    views = {e[2]:tuple(e[4:7]) for e in log['view']}
    poses = {e[2]:e for e in log['draw']}
    check(len(poses)==len(log['draw']) and len(views)==len(log['view']), 'frame sequence')
    active_views = {views[e[3]] for e in log['sync']}
    check(len(active_views)==1, 'viewport changed '+str(active_views))
    viewport = next(iter(active_views))
    check(min(viewport)>0,'viewport')
    by_key = {}
    for name in ['snapshot','sync','pose','gl','pixels']:
        for e in log[name]:
            key=(name,e[2],e[3])
            check(e[2] in IDS and key not in by_key,'foreign or duplicate '+str(key))
            by_key[key]=e
            if name=='pose':
                same=by_key.get(('sync',e[2],poses[e[3]][3]))
                check(same and same[4:]==e[4:], 'draw without same pose')
            if name=='gl':
                check(('pose',e[2],e[3]) in by_key and 0<=e[4]<8, 'spurious draw')
            if name=='pixels':
                check(('gl',e[2],e[3]) in by_key, 'pixel with no draw')
    check(not log['pixels'] or mode=='pixels', 'readback in timing run')
    check(all(e[0]>=available for name in ['preview','work','admit','emit','width'] for e in log[name]), 'fake lead')
    check(bool(log['work'])==(arm!='gui') and bool(log['proposal'])==(arm=='confirmed'), 'worker/gate not observed')
    check(all(0<e[2]<=8 for e in log['work']), 'worker overflow')
    by_id = {}
    absent, no_pixel, no_sync, missed = [], [], [], []
    for o, admission in zip(ordered,log['admit']):
        i = o[0]
        def events(name):
            return [e for e in log[name] if e[2]==i]
        stages = {k:events(k) for k in ['snapshot','sync','pose']}
        keys = {int(e[7]) for group in stages.values() for e in group}
        check(len(keys)<=1, 'unexpected sprite change')
        sprite = next(iter(keys),0)
        vis = {k:[e for e in group if eligible(e,o,viewport)] for k,group in stages.items()}
        actual = [e for e in vis['pose'] if ('gl',i,e[3]) in by_key]
        receipts = [e for e in log['receive'] if e[2]==sprite]
        if receipts:
            check(data['sprites'].get(str(sprite))==o[-1] and all(e[6:]==o[2:4] for e in receipts), f'pixels/size {i}')
        if not receipts or not actual or any(not v for v in vis.values()):
            absent.append(i)
            continue
        check(all(e[6]==o[2] for e in stages['sync']), 'logical advance')
        check(receipts[0][3]<=poses[actual[0][3]][3], 'submission before receipt')
        if not any(e[4]>0 for e in events('pixels')) and mode=='pixels':
            no_pixel.append(i)
        first = vis['pose'][0]
        if first!=actual[0]:
            missed.append(i)
        if receipts[0][3]>vis['sync'][0][3]:
            no_sync.append(i)
        a = admission[0]
        first_gl = by_key['gl',i,actual[0][3]][0]
        by_id[i] = dict(sprite=sprite, at=o[1], target_media=admission[3], gui_media=admission[4],
            admit_ms=ms(a-start), available_lead_ms=ms(a-available), admit_to_node_ms=ms(receipts[0][0]-a),
            snapshot_ink_ms=ms(vis['snapshot'][0][0]-a), sync_ink_ms=ms(vis['sync'][0][0]-a),
            draw_ink_ms=ms(first[0]-a), draw_media=poses[first[3]][4],
            gl_ms=ms(first_gl-a), missed_poses=len(vis['pose'])-len(actual),
            late_after_pose_ms=ms(actual[0][0]-first[0]), first_pose=first[3], first_gl=actual[0][3])
    if 1 in by_id and 2 in by_id:
        check(by_id[1]['sprite']==by_id[2]['sprite'],'equal-key sharing')
    updates = log['swap']
    groups = {}
    for name, group in GROUPS.items():
        measured = [by_id[i] for i in group if i in by_id]
        groups[name] = [sum(x['first_pose']==x['first_gl'] for x in measured),len(measured),len(group)]
    return dict(device=device, viewport=viewport, video_callback_ms=ms(log['video'][0][0]-start),
                first_swap_ms=ms(updates[0][0]-start), availability_ms=ms(available-start),
                availability_media=log['available'][0][3], total_ms=ms(log['end'][0][0]-start),
                swap_intervals=summary([b[0]-a[0] for a,b in zip(updates,updates[1:])]),
                gui_width=summary([e[4] for e in log['width'] if not e[2]]),
                worker_width=summary([e[4] for e in log['width'] if e[2]]),
                append=summary([e[4] for e in log['appendEnd']]),
                first_append_ms=ms(log['appendEnd'][0][4]), landing=log['landed'][0][2],
                proposals=[e[2:4] for e in log['proposal']], preview=len(log['preview']),
                hits=sum(e[2] for e in log['hits']), preempt=len(log['preempt']),
                first_miss=missed, sync_miss=no_sync, unobserved=absent, unproven_pixels=no_pixel,
                later_holes=[i for i,v in by_id.items() if v['missed_poses'] and i not in missed],
                groups=groups, ids=by_id)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folder', type=Path)
    ap.add_argument('--hosted', action='store_true')
    args=ap.parse_args()
    results, invalid, rejected = {}, {}, []
    equal = None
    for mode in ['timing','pixels']:
        for scenario in ['fresh','late']:
            for arm in ['gui','early','confirmed']:
                label=f'{scenario}-{arm}-{mode}'
                try:
                    data=json.loads((args.folder/(label+'.json')).read_bytes())
                    result=inspect(data,scenario,arm,mode,args.hosted)
                    results[label]=result
                    basis=result['device'],result['viewport'],data['oracle']
                    if equal is None:
                        equal=basis
                    check(basis==equal, 'paired backend/viewport/oracle differ')
                    if any(result[k] for k in ['first_miss','sync_miss','later_holes','unobserved','unproven_pixels']):
                        rejected.append(label)
                    print(label,json.dumps({k:v for k,v in result.items() if k!='ids'}))
                except (IndexError,KeyError,ValueError,TypeError,OSError) as exc:
                    invalid[label]=str(exc)
    out=dict(arms=results, invalid=invalid, rejected=rejected,
             status='invalid' if invalid else 'miss' if rejected else 'complete-natural-only')
    (args.folder/'summary.json').write_text(json.dumps(out,indent=2)+'\n',encoding='utf8')
    print('invalid',invalid,'rejected',rejected)
    return 2 if invalid else 3 if rejected else 0


if __name__=='__main__':
    sys.exit(main())

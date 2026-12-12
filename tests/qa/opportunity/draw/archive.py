"""Re-run the audited natural observer unchanged. Never convert its red to green."""
import json, sys
from pathlib import Path
from qualify import probes,natural
from audit import check

def read(root):
    old,dev,tests=probes(root,True)
    report=natural(root,True,dev)
    check(not report['invalid'] and report['rejected']==['one/late-lead-pixels'] and
        report['unexercised']==['one/late-lead-pixels/confirmed','one/live-opening-change'],
        'natural result drift')
    out={}
    for k,s in report['samples'].items():
        data=json.loads((root/(k+'.json')).read_bytes())
        log=sorted(data['events'],key=lambda x:x[0])
        check(len(s['ids'])==25 and all(i['receipt_sync']<=i['first_ink_sync']==i['first_draw_sync']
            and i['first_pose']==i['first_gl'] and not i['missed_poses'] for i in s['ids'].values()),
            'first sync, GL or later coverage changed')
        # Pixel samples deliberately require an unobstructed 42 px strip.
        # A later successful read cannot certify the exact first pixel.
        delta=[]
        if data['pixels']:
            for i,a in s['ids'].items():
                d=next(e[3] for e in log if e[1]=='pixels' and e[2]==i and e[4]>0)
                delta.append(d-a['first_pose'])
            check(delta.count(0)==6 and min(delta)==0,'readback coverage moved')
        info=report['observations'][k]
        check(info['claims']==info['received']==24 and info['actual']==info['atSample']==info['chosen']==4,
              'changed admission or sample')
        out[k]=dict(first=25,unopposed=s['unopposed'],first_frame_pixels=delta.count(0),
             later_frame_pixels=len(delta)-delta.count(0),pixel_frame_deltas=delta,proposals=s['proposals'],
             changed_gui_pose=s['gui_pose_changed_before_first_sync'],opening=info,gui_width=s['gui_width'])
    return dict(source='2c3dc61058b2c799c20212ef76cfb72843a75eed',artifact=16613549413,strict=3,
        rejected=report['rejected'],unexercised=report['unexercised'],samples=out,causal=len(old),tests=tests)

if __name__=='__main__':
    Path(sys.argv[2]).write_text(json.dumps(read(Path(sys.argv[1])),indent=2),encoding='utf8')

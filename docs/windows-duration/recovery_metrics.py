"""Check packaged player switch attempts, failures and actual in-place recoveries."""
from confirm import csv_rows
from pathlib import Path
from collections import Counter
import json,re,sys
from datetime import datetime

def checked(directory):
    data=csv_rows(directory/'recovery.csv')
    transcript=(directory/'recovery.txt').read_text(encoding='utf-8-sig').splitlines()
    src=json.loads((directory.parent/'source.json').read_text())
    assert 'Source '+src['sha']+', EXE '+src['exe'].upper() in transcript
    using=lambda k:[x for x in transcript if x.startswith(k)]
    sequence=[0]+[1,2,0,2,1,0]*16
    assert len(data)==len(sequence)==97
    assert [int(x['step']) for x in data]==list(range(len(sequence)))
    assert [int(x['movie']) for x in data]==sequence
    balanced='route' in data[0]
    if balanced:
        assert [x['paused']=='True' for x in data]==[(i+i//6)%2==0 for i in range(len(data))]
        assert [x['priorPaused'] for x in data[1:]]==[x['paused'] for x in data[:-1]]
        combinations=Counter((sequence[i-1],sequence[i],r['route'],r['priorPaused']) for i,r in enumerate(data) if i)
        assert len(combinations)==24 and set(combinations.values())=={4}
        assert {r['route'] for r in data[1:]}=={'OLE','picker'}
    else:
        assert [x['paused']=='True' for x in data]==[i%2==0 for i in range(len(data))]
    assert all(a['utc']<b['utc'] for a,b in zip(data,data[1:]))
    assert all(x['pid']==data[0]['pid'] and x['hwnd']==data[0]['hwnd'] for x in data)
    pid,hwnd=data[0]['pid'],data[0]['hwnd']
    drops=48 if balanced else 80
    assert len(using('OLE drop accepted:'))==drops
    assert len(using('session 1 stage '))==len(data)
    assert len(using('After 96 switches'))==1
    assert len(using('PID '+pid+' exit 0; no process, former HWND or exclusive-open conflict'))==1
    notes=using('TIMEOUT ')
    retained=using('RECOVERY ')
    replayed=using('RETRIED ')
    assert len(replayed)==len(notes)==int(data[-1]['timeouts'])
    assert using('All changes completed. Player timeouts ')==['All changes completed. Player timeouts '+str(len(notes))]
    timeouts=[]
    s=lambda x,k:re.search(r'\b'+k+r'=([^ ]+)',x)[1]
    for alert,again in zip(notes,replayed):
        step=int(s(alert,'attempt'))
        target=sequence[step]
        for observation in (alert,again):
            assert s(observation,'PID')==pid and s(observation,'HWND')==hwnd
            assert int(s(observation,'target'))==target and int(s(observation,'attempt'))==step
        name=['甲 A.mp4','乙 B.mp4','丙 C.mp4'][target]
        assert 'title='+name in again and '再生中' in again
        route=data[step]['route'] if balanced else ('initial picker' if step==0 else 'picker' if step%6==0 else 'OLE')
        item=dict(step=step,route=route,target=target,
                seconds=float(s(alert,'seconds')),retry_same_window=True)
        if step:
            recovery=retained.pop(0)
            previous=['甲 A.mp4','乙 B.mp4','丙 C.mp4'][sequence[step-1]]
            assert 'before='+previous in alert and 'now='+previous in alert and 'old='+previous in recovery
            assert s(recovery,'PID')==pid and s(recovery,'HWND')==hwnd
            before,after,first,last=(float(s(recovery,k)) for k in ('prior','retained','from','to'))
            assert last-first>=.59
            paused=data[step-1]['paused']=='True'
            if paused:
                assert alert.count('一時停止')==2 and abs(before-after)<=.05
            item.update(paused_before=paused,previous_seconds=[before,after],original_resumed=[first,last])
        timeouts.append(item)
    assert not retained
    assert [int(x['timeouts']) for x in data]==[sum(t['step']<=s for t in timeouts) for s in range(len(data))]
    pictures=using('Demo seek ')
    assert len(pictures)==len(data)
    for step,(movie,line) in enumerate(zip(sequence,pictures)):
        # Each capture occurs before the stage log. Pair it by ordinal, not by its preceding mode name.
        color=('yellow','cyan','hidden')[movie]
        assert '再生中' in line and 's '+color+':' in line and int(s(line,'white').rstrip(','))>=30
        for key in ('yellow','cyan'):
            n=int(s(line,key).rstrip(','))
            assert (n>=5 if key==color else n==0)
    fields={k:[int(r[k]) for r in data] for k in ('privateBytes','handles','threads')}
    return dict(pid=pid,hwnd=hwnd,changes=len(data)-1,first_try_success=96-sum(t['step']!=0 for t in timeouts),
                from_paused=48,from_playing=48,drop=drops,picker_changes=96-drops,first_picture_checked=len(pictures),timeouts=timeouts,
                combinations=24 if balanced else None,
                diagnostics=using('DIAGNOSTICS '),recovered_picture=using('RECOVERED-PICTURE '),normal_exit=True,
                first_min_max_last={k:[v[0],min(v),max(v),v[-1]] for k,v in fields.items()})
if __name__=='__main__':
    for f in sorted(Path(sys.argv[1] if len(sys.argv)>1 else '.').glob('*/recovery.csv')):
        if f.parent.name not in ('recovery-x64','recovery-arm','balanced-x64','balanced-arm'): continue
        print(f.parent.name,json.dumps(checked(f.parent),indent=2,ensure_ascii=False))

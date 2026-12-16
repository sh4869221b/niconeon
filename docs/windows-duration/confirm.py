"""Independent checks of saved synthetic measurements. No playback or retiming."""
import csv
import hashlib
import json
import math
import re
import statistics
import sys
from collections import Counter
from datetime import datetime
from pathlib import Path

def check_ops(path):
    lines=path.read_text(encoding="utf-8-sig").splitlines()
    source = next(x for x in lines if x.startswith("Source "))
    sourcefile=path.parent.parent/'source.json'
    metadata=json.loads(sourcefile.read_text()) if sourcefile.exists() else dict(sha="e514aef215dde64bc23bef10ff5678ecd03f2049",exe="ad1839fc89aacd18416faf3ad43e9ad3b7d2d4a2bd58f20f013df97665f62764")
    assert source == f"Source {metadata['sha']}, EXE {metadata['exe'].upper()}"
    expected_order = [0,1,2,0,2,1,0,1,2,1,0,2,0]
    order = [int(re.search(r"movie (\d+):",line)[1]) for line in lines if line.startswith("session 1 stage ")]
    assert order == expected_order
    transitions = Counter()
    snapshot_rows=[]
    live=[]
    offsets=[]
    paused_count=0
    for line in lines:
        if line.startswith("session 1 stage "):
            if "一時停止" in line: transitions['from_paused']+=1
            elif line.count('再生中')==2: transitions['from_playing']+=1
        elif line.startswith("Final clock "):
            m=re.search(r"target=(\d+) actual=([0-9.]+) offsetMs=([0-9.-]+) inside20ms=(True|False)",line)
            assert m, line
            target,clock,offset,inside=m.groups()
            assert abs(float(offset)-(float(clock)-int(target))*1000)<1e-3
            assert (inside=='True')==(abs(float(offset))<=20)
            offsets.append(float(offset))
        elif line.startswith("Demo seek "):
            m=re.search(r", (一時停止|再生中)\) ([0-9.]+)s (\w+): counter=(-?\d+), white=(\d+), yellow=(\d+), cyan=(\d+)",line)
            assert m, line
            state,ms,color,counter,white,yellow,cyan=m.groups()
            if state=="一時停止":
                error=1000*(float(ms)-int(counter))
                if offsets:
                    assert -20<=error<1000 and abs(offsets[paused_count]-error)<0.51,line
                else:
                    assert abs(error)<=20,line
                paused_count+=1
            assert int(white)>=30
            assert int(yellow)==0 if color!='yellow' else int(yellow)>=5
            assert int(cyan)==0 if color!='cyan' else int(cyan)>=5
            snapshot_rows.append((state,float(ms),color))
        elif line.startswith("Live seek "):
            before,high,after=map(float,line[len('Live seek '):].split(' -> '))
            assert high-before>=4.79 and high-after>=4.09
            live.append((before,high,after))
    assert transitions=={'from_paused':6,'from_playing':6}
    assert len(live)==13
    paused=[(round(ms),color) for state,ms,color in snapshot_rows if state=='一時停止']
    playing=[color for state,ms,color in snapshot_rows if state=='再生中']
    assert len(playing)==14 and playing[-1]=='hidden'
    colors=[['yellow','cyan','yellow','cyan'],['cyan','yellow','cyan','yellow'],['hidden']*4]
    reference=[]
    for index,movie in enumerate(order):
        assert playing[index]==colors[movie][0]
        for target in [0,5,10,15,10,5,0,5]+([5] if index<3 else []):
            reference.append((target,colors[movie][target//5]))
    assert paused==reference
    restores=[re.search(r'media ([0-9.]+) -> ([0-9.]+),',line) for line in lines if line.startswith('Minimize/restore (not sleep): media ')]
    assert len(restores)==3 and all(m and 5<=float(m[1])<6 and m[1]==m[2] for m in restores)
    assert not offsets or len(offsets)==paused_count
    assert sum(line.startswith('PID ') and 'exit 0; no process' in line for line in lines)==2
    assert sum(line.startswith('OLE drop accepted:') for line in lines)==8
    assert any(line.startswith('No comments after clean relaunch') for line in lines)
    assert any(line.startswith("All rounds completed") for line in lines)
    return dict(switches=sum(transitions.values()),**transitions,drop=8,picker_switch=4,paused_steps=7*13,live_steps=len(live)*2,
                checked_frames=len(snapshot_rows),paused_frames=paused_count,restored=3,normal_exits=2,post_relaunch_clean=True,
                paused_outside_20ms=sum(abs(x)>20 for x in offsets),raw_offsets_ms=dict(Counter(offsets)) or 'bounds only')

def csv_rows(path):
    with path.open(encoding='utf-8-sig',newline='') as f:
        return list(csv.DictReader(f))

def samples(directory,loop=False):
    rows=csv_rows(directory/'clock.csv')
    overlays=csv_rows(directory/'screen.csv')
    values=lambda name:[float(row[name]) for row in rows]
    seconds=values('elapsed')
    media=values('media')
    pid={row['pid'] for row in rows}
    assert len(pid)==1
    gaps=[b-a for a,b in zip(seconds,seconds[1:])]
    assert min(gaps)>=0
    times=[datetime.fromisoformat(row['utc'].replace('Z','+00:00')) for row in rows]
    reports=dict(pid=next(iter(pid)),count=len(rows),first=rows[0]['utc'],last=rows[-1]['utc'],elapsed=seconds[-1],clock_gap_max=round(max(gaps),3),
                 utc_seconds=round((times[-1]-times[0]).total_seconds(),3),pictures=len(overlays))
    assert all(t<=u for t,u in zip(times,times[1:]))
    for key in ('privateBytes','workingSet','handles','threads'):
        v=values(key)
        reports[key]=[int(v[0]),int(min(v)),int(max(v)),int(v[-1])]
    if loop:
        cycles=[int(x) for x in values('cycle')]
        ends=[i for i,x in enumerate(rows) if x['ended']=='True']
        assert all(c==j for j,c in enumerate(cycles[i] for i in ends))
        reports.update(natural_ends=len(ends),full_media_seconds=16*len(ends),visible=sum(row['visible']=='True' for row in overlays),
                       unexpected=sum(row['wrongColor']=='True' for row in overlays),cycles_in_pictures=len(set(row['cycle'] for row in overlays)))
        assert all(cycles[i+1]-cycles[i]==(rows[i]['ended']=='True') for i in range(len(rows)-1))
        for row in overlays:
            yellow,cyan,white=map(int,(row['yellow'],row['cyan'],row['white']))
            sec=float(row['media'])
            want_yellow=(int(sec//4)%2==0)
            wrong=(cyan>2 if want_yellow else yellow>2)
            visible=(white>=20 and not wrong and (yellow if want_yellow else cyan)>=5)
            assert (row['visible']=='True')==visible and (row['wrongColor']=='True')==wrong
        for i in ends:
            assert media[i]>=15.9 or media[i-1]>=14
            if i<len(rows)-1: assert media[i+1]<5
        reports['min_samples_per_complete_cycle']=min(Counter(int(r['cycle']) for r in overlays)[cycle] for cycle in range(len(ends))) if ends else 0
        reports['smallest_nonreplay_step']=round(min(media[i+1]-media[i] for i in range(len(rows)-1) if rows[i]['ended']=='False' and rows[i+1]['ended']=='False'),3)
    else:
        delta=[b-a for a,b in zip(media,media[1:])]
        visible=sum(int(row['white'])>=20 and int(row['yellow'])>=5 for row in overlays)
        diffs=[abs((float(row['media'])-float(row['marker'])+8)%16-8) for row in overlays if float(row['marker'])>=0]
        reports.update(media_advance=round(media[-1]-media[0],3),step_min=round(min(delta),3),step_max=round(max(delta),3),
                       visible=visible,resolved_markers=len(diffs),marker_offset_median=round(statistics.median(diffs),3) if diffs else None,
                       marker_offset_max=round(max(diffs),3) if diffs else None)
        assert min(delta)>=-0.05
        assert seconds[-1]>=7200 and media[-1]-media[0]>=7200
    summary=directory/'result.txt'
    if summary.exists(): reports['recorded_exit']=summary.read_text(encoding='utf-8-sig').strip()
    return reports

if __name__=="__main__":
    results={}
    for name in ('x64','arm'):
        path=Path(name)/'operations.txt'
        if path.exists(): results[name+'_operations']=check_ops(path)
    for name in ('normal-x64','normal-arm','normal-arm-visible','loop-x64'):
        folder=Path(name)
        if (folder/'clock.csv').exists(): results[name]=samples(folder,name=='loop-x64')
    print(json.dumps(results,ensure_ascii=False,indent=2))

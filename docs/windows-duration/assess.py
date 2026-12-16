"""Compare actual movie markers, the paused overlay and native media positions."""
from pathlib import Path
from collections import Counter
from confirm import csv_rows
import json,sys

def check_clock(directory):
    rows=csv_rows(directory/'marker.csv')
    summary={}
    for name in dict.fromkeys(r['clip'] for r in rows):
        stream=[r for r in rows if r['clip']==name]
        final=[r for r in stream if int(r['due'])==6250]
        assert [r['event'] for r in final]==['rewind','right','left','home','right','left','home']
        assert all(float(r['time'])>=float(r['due']) for r in final)
        assert all(float(r['pictureTime'])==(5 if r['event']=='right' else 0) for r in final)
        assert all(float(r['before'])==float(r['steady']) for r in final)
        home=[r for r in final if r['event']=='home']
        assert all(r['sliderFocus']=='True' for r in home)
        assert all(int(r['counter'])==0 and float(r['pictureTime'])==0 for r in home)
        summary[name]=dict(home_count=len(home),nonzero_home=sum(float(r['steady'])!=0 for r in home),
            one_ms_marker_after_home=sum(int(r['cyan'])>0 for r in home),steady_home_s=[float(r['steady']) for r in home],
            cyan_samples_after_home=[int(r['cyan']) for r in home],film_after_home_s=[float(r['pictureTime']) for r in home],
            right_step_s=[float(r['steady']) for r in final if r['event']=='right'],
            right_step_cyan=[int(r['cyan']) for r in final if r['event']=='right'])
    return summary

def check_passive(path):
    rows=csv_rows(path)
    assert [int(r['target']) for r in rows if r['phase']=='after']==[5,0,5,10,0,5,0]
    assert len(rows)==49
    failures=Counter()
    for row in rows:
        target=float(row['target'])
        if float(row['picture'])!=target: failures[row['due']]+=1
        expect='yellow' if target==5 else 'cyan'
        assert int(row[expect])>5
        assert int(row['cyan' if expect=='yellow' else 'yellow'])==0
        if row['phase']=='after':
            assert float(row['media'])==float(row['picture'])==target
        else:
            assert row['media']==''
    return dict(keypresses=7,frames=len(rows),passive=sum(x['phase']=='passive' for x in rows),
                old_picture_by_sample_ms=dict(failures),wrong_cues=0,post_query_picture_misses=0)

def check_native(path):
    rows=csv_rows(path)
    result={}
    for movie in ('silent.mp4','no-reorder.mp4'):
        stream=[r for r in rows if r['file']==movie]
        assert len(stream)==30
        assert all(r['confirmed']==r['drawn'] for r in stream)
        grouped={}
        for op in ('normal','step','direct'):
            subset=[r for r in stream if r['op']==op and r['target']=='0s']
            assert subset
            assert all(r['requested']=='0s' for r in subset)
            grouped[op]=dict(count=len(subset),confirmed=dict(Counter(r['confirmed'] for r in subset)),cyan=dict(Counter(r['cyan'] for r in subset)))
        result[movie]=grouped
    return result

def report(directory):
    results={}
    for name in ('x64','arm'):
        clock=directory/('clock-'+name)
        if (clock/'marker.csv').exists(): results['clock-'+name]=check_clock(clock)
        native=directory/('native-'+name+'.csv')
        if native.exists(): results['native-'+name]=check_native(native)
    passive=directory/'passive-x64/passive.csv'
    if passive.exists(): results['passive-x64']=check_passive(passive)
    return results
if __name__=='__main__':
    print(json.dumps(report(Path(sys.argv[1]) if len(sys.argv)>1 else Path.cwd()),ensure_ascii=False,indent=2))

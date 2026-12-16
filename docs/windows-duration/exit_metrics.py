"""Time-bounded process, window and file-sharing probes after normal close."""
from confirm import csv_rows
from pathlib import Path
from collections import Counter
import sys,json

def checked(directory):
    data=csv_rows(directory/'exits.csv')
    order=[0,20,50,100,200,350,500,750,1000,1500,2000,3000,5000,10000]
    observed={int(r['session']) for r in data}
    expected=2 if directory.name.startswith('exit-attempt-') else 5
    assert observed==set(range(1,expected+1))
    assert all(r['exitCode']=='0' and r['window']=='False' and r['player']=='False' for r in data)
    result=[]
    for i in range(1,expected+1):
        rows=[r for r in data if int(r['session'])==i]
        assert [int(r['requestedMs']) for r in rows]==order
        assert len({r['pid'] for r in rows})==len({r['hwnd'] for r in rows})==1
        assert all(int(r['observedMs'])>=int(r['readAtMs']) for r in rows)
        assert all(int(b['readAtMs'])>=int(a['observedMs']) for a,b in zip(rows,rows[1:]))
        errors={}
        for name in ('exe','A','B','C'):
            busy=[(int(r['readAtMs']),int(r['observedMs']),int(r[name])) for r in rows if r[name]!='0']
            if not busy: continue
            releases=[int(r['observedMs']) for j,r in enumerate(rows) if all(t[name]=='0' for t in rows[j:])]
            errors[name]=dict(failures=busy,first_of_consecutive_clear_ms=releases[0] if releases else None)
        result.append(dict(index=i,pid=rows[0]['pid'],hwnd=rows[0]['hwnd'],observations=len(rows),
                           ordinary_exit=True,window_or_player_after_exit=False,sharing_conflicts=errors,
                           last_all_clear=all(rows[-1][n]=='0' for n in ('exe','A','B','C'))))
    return result

if __name__=='__main__':
    for p in sorted(Path(sys.argv[1] if len(sys.argv)>1 else '.').glob('exit*/exits.csv')):
        print(p.parent.name,json.dumps(checked(p.parent),indent=2))

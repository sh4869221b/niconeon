from collections import Counter
from pathlib import Path
import csv,sys
p=Path(sys.argv[1] if len(sys.argv)>1 else 'transitions')/'transitions.csv'
rows=list(csv.DictReader(p.open(encoding='utf-8-sig')))
states=Counter((r['source'],r['overlay']) for r in rows)
print('Captured pairs',states)
assert not set(states)-{('A','A'),('B','B'),('A','-'),('B','-'),('C','-'),('?','-')}
assert {int(r['step']) for r in rows}==set(range(43))
expected='A'+'BCACBA'*7
delays=[]
actual=[]
for stage,scene in enumerate(expected):
    group=[r for r in rows if int(r['step'])==stage]
    visible=[r for r in group if r['source']==scene and r['overlay']==('-' if scene=='C' else scene)]
    assert visible,stage
    if stage:
        full_picture=[r for r in group if r['source']!='?']
        assert full_picture[-1]['source']==scene
        first_target=next(i for i,r in enumerate(full_picture) if r['source']==scene)
        assert all(r['source']==scene for r in full_picture[first_target:]),stage
        took=int(visible[0]['elapsedMs'])-int(group[0]['elapsedMs'])
        delays.append(took)
        if took>=20000:actual.append((stage,took,len(group)))
gaps=[int(b['elapsedMs'])-int(a['elapsedMs']) for a,b in zip(rows,rows[1:])]
print(len(rows),'samples across 42 changes, largest sampling gap in ms',max(gaps),'longest transition until matching overlay',max(delays))
if actual:print('Transitions lasting at least 20 s (step, ms, samples)',actual)
print('No reversion after new visual or stale overlay detected in captured pairs')

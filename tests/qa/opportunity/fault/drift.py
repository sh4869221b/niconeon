"""Frozen Windows counterexample. A counted decline is still a failure."""
from pathlib import Path
import json, sys
from audit import check,inspect
from dense import account
from reservations import report

def audit(folder):
    d=json.loads((folder/'one/late-lead-pixels.json').read_bytes())
    r=inspect(d,'late','lead','pixels',True)
    taken=report(d,r['ids'])['opening']
    log=sorted(d['events'],key=lambda e:e[0])
    def stamp(name):
        return next(e for e in log if e[1]==name)
    t=stamp('admit')[0]
    check(stamp('material')[2:4]==[3,900] and stamp('opened')[3]==1233 and
          stamp('admit')[3:6]==[1232,1233,5],'sample or actual cohort')
    check(taken['declined'] and not taken['claimed'] and
          [j['started'] for j in taken['attempts']]==[3,4] and
          [j['published'] for j in taken['attempts']]==[3,4],'real duplicate work')
    check(not r['first_miss'] and not r['unobserved'] and not r['unproven_pixels'],'prior visual drift')
    try:
        account(d,json.loads(json.dumps(r)),'entry')
    except ValueError as error:
        check(str(error)=='claimed vs transferred','unexpected failure')
    else:
        raise ValueError('historical failed gate bypassed')
    return dict(source='b6627dde84402015383e8e5ed78a35dbd6e30b80',artifact=16612634279,
                material=900,landing=1233,first=25,strict='claimed vs transferred',
                reserved=taken,claims=sum(e[2] for e in log if e[1]=='claim'),
                receipts=sum(e[1]=='receive' for e in log),
                jobs=[e[2:5] for e in log if e[1]=='built' and e[0]<stamp('transfer')[0]],
                trace_ms={k:round((stamp(k)[0]-t)/1e6,4) for k in ('material','opened','reserved','claim','decline','proposal')})

if __name__=='__main__':
    frozen=audit(Path(sys.argv[1]))
    check((frozen['claims'],frozen['receipts'])==(27,24),'counter drift')
    Path(sys.argv[2]).write_text(json.dumps(frozen,indent=2),encoding='utf8')
    print(frozen)

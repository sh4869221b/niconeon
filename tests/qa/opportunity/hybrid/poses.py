"""Check the dense counterexample against the original synchronous owner."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

from audit import check, eligible, ms
from hybrid import events, ledger
from width import records

SCENES={'fresh55':'fresh-lead-pixels','late49':'late-lead-pixels','zero':'fresh-lead-timing'}
HERE=Path(__file__).resolve().parent
IDS=list(range(12,26))


def stage(base):
    lock=json.loads((base/'hybrid.json').read_bytes())
    check(lock['reference']=='97c5d98f610f782fcedce207b99117c6033c56838b1ec5fd4b3eb08890922be0','reference tree')
    check(lock['worker'] in ['713f1c673136bf159b2c3bdfec066e14b6c5903db36cbd9e2ade7893c51f53dc',
                             '17f29d46735f4307b5eeb78969c5eeea31ae9dd7ea9b3f0c87c55ed0c9026a1d'],'worker tree')
    for side in ('gui','worker'):
        file=base/side/'tests/unit/width_test.cpp'
        check(hashlib.sha256(file.read_bytes()).hexdigest()==lock[side+'-driver'],'old driver mismatch')
        cpp=file.read_text(encoding='utf8')
        first=cpp.index('        const bool cancel=scene==')
        begin=cpp.index('        const QSize viewport(1012,610);',first)
        end=cpp.index('        // Only the rows known',begin)
        setup=cpp.index('    QSurfaceFormat format;', end)
        blank=cpp.index('        const auto setup=Counters::read();',setup)
        footer=cpp.index('int main(int argc',blank)
        data=cpp[:first]+cpp[begin:end]+cpp[setup:blank]+(HERE/'poses.inc').read_text(encoding='utf8')+cpp[footer:]
        data=data.replace('        const auto start=Counters::read();\n        const auto mem0=memory();\n','')
        data=data.replace('        niconeon::FilterEngine filters;\n        int prior=0,offered=0,ready=0,claimKeys=0,hit=0;\n','')
        data=data[:data.index('        QSemaphore release;')]+"""        DanmakuController c(nullptr,[&] {
            if (QThread::currentThread()==qApp->thread()) guiPaint=true;
        });
"""+data[data.index('        QVERIFY(c.m_syncOwner);'):]
        file.write_bytes(data.encode())
        lock[side+'-replay']=hashlib.sha256(file.read_bytes()).hexdigest()
    (base/'poses.json').write_bytes(json.dumps(lock,indent=2).encode())
    run=(base/'run.ps1').read_text(encoding='utf8')
    start=run.index("    Run-Arm 'early_strict_test'")
    end=run.index('} finally {',start)
    run=run[:start]+"""    $order=@('gui','reuse')
    foreach ($scene in 'fresh55','late49','zero') {
        foreach ($probe in $order) { Run-Arm "ink-$probe-$scene" $scene 'unit' }
        [array]::Reverse($order)
    }
"""+run[end:]
    run=run.replace('Write-Host "Hybrid observations $results. Run hybrid.py separately for qualification."',
                    'Write-Host "Dense replay observations $results"')
    (base/'pose-run.ps1').write_bytes(run.encode())


def compare(raw,results,device,*,previous=False):
    evidence={}
    for scene,trace in SCENES.items():
        source=json.loads((raw/'play-0'/(trace+'.json')).read_bytes())
        captured=events(source)
        sync=next(e[3] for e in captured['sync'] if e[2]==14)
        target=[e[2:] for e in captured['sync'] if e[3]==sync]
        check([p[0] for p in target]==IDS and [e[3] for e in captured['admit'] if e[2]>=14]==[26599]*12,
              'recorded pose')
        pose={e[2]:e for e in captured['sync'] if e[3]==sync}
        visible=[i for i in IDS[2:] if eligible(pose[i],source['oracle'][i-1],(1012,610,1))]
        check(len(visible)=={'fresh55':10,'late49':9,'zero':0}[scene],'eligibility drift')
        before=next(e[3] for e in captured['pose'] if e[2]==14)
        observed=[e[2] for e in captured['gl'] if e[3]==before]
        check(observed==IDS[:10],'recorded first dispatch')
        missing=[i for i in visible if i not in observed]
        check(missing==([] if scene=='zero' else [22,23,24,25]),'original miss changed')
        reference=None
        for arm in ('gui','reuse'):
            for j,row in enumerate(records(results,f'ink-{arm}-{scene}',device)):
                case=f'{scene}/{arm}/{j}'
                lab=events(row)
                own=ledger(lab,arm=='gui')
                check(row['repeat']==j and row['scene']==scene,'repeat')
                check(row['hashes']==[source['oracle'][i-1][-1] for i in IDS],'exact source pixels')
                check(own['received']==list(range(11,25)) and own['largest_batch']==8,'missing/extra receipt')
                if arm=='reuse':
                    check([e[2] for e in lab['reserveSlot']]==[8],case+' reservation')
                    if previous and (scene,j)!=('zero',1):
                        check(not own['reused'] and own['stale']==1 and own['forfeited']==1,
                              'original unexercised control changed')
                    else:
                        check(own['reused']==list(range(13,21)),case+' prepared entry not exercised')
                    own['lead_ms']=ms(-lab['reserveSlot'][0][0])
                    own['published_ms']=ms(lab['publish'][0][0])
                if not previous:
                    reserve=next(e[0] for e in captured['reserveSlot'] if e[2]==8)
                    history=[e[4] for e in captured['sync'] if e[2]==12 and e[0]<reserve]
                    replay=[e[4] for e in lab['sync'] if e[2]==12 and e[0]<0]
                    check(len(replay)==len(history)+(3 if scene=='zero' else 2) and
                          all(abs(a-b)<1e-9 for a,b in zip(history,replay)),case+' historical opportunities')
                frames=row['frames']
                check(len(frames)==2 and frames[1]['sync']>frames[0]['sync'] and frames[1]['draw']>frames[0]['draw'],
                      'missing second frame')
                for k,frame in enumerate(frames):
                    poses=[e[2:] for e in lab['sync'] if e[3]==frame['sync']]
                    drawn=[e[2:] for e in lab['pose'] if e[3]==frame['draw']]
                    check(len(poses)==len(target) and [a[0] for a in drawn]==IDS,case+' wrong rows')
                    # Positions accumulate by floating addition. Compare below
                    # a billionth of a logical pixel and also require raw pixels.
                    for a,b,c in zip(poses,target,drawn):
                        check(a[0]==b[0] and a[3:]==b[3:] and abs(a[2]-b[2])<1e-9 and a[2:]==c[2:],case+' pose')
                    submitted=[e[2] for e in lab['gl'] if e[3]==frame['draw']]
                    check(submitted==(IDS if k else observed),case+' submission order')
                    check([l[0] for l in frame['lanes']]==IDS, 'missing band')
                px=[[x[0] for x in f['lanes'] if x[1] and x[0]>=14] for f in frames]
                check(all(i in visible for i in px[1]) and all(i in observed for i in px[0]),case+' foreign ink')
                check([i for i in px[1] if i not in px[0]]==missing,case+' pixels at unchanged pose')
                pair=[(f['hash'],f['lanes']) for f in frames]
                if reference is None: reference=pair
                check(reference==pair,case+' frame pixels differ')
                evidence[case]=dict(eligible=visible,initial_gl=observed,missing=missing,
                    ink=px,images=own,hashes=[h for h,_ in pair],gui_append_ms=ms(row['append'][0]))
                print(case,'visible',len(visible),'not submitted',missing,'same-pose ink',px)
    return evidence


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--stage',type=Path)
    parser.add_argument('--raw',type=Path)
    parser.add_argument('--results',type=Path)
    parser.add_argument('--previous',action='store_true')
    args=parser.parse_args()
    if args.stage:
        stage(args.stage)
    else:
        d=json.loads((args.raw/'hybrid-report.json').read_bytes())
        data=compare(args.raw,args.results,d['device'],previous=args.previous)
        if args.previous:
            print('Historical result still failed: preparation not exercised on 5/6 attempts.')
            data={'unexercised':5,'status':'not-qualified','controls':data}
        (args.results/'pose-report.json').write_bytes(json.dumps(data,indent=2).encode())

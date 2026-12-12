"""Independent GUI-vs-hybrid audit. Collection success is not qualification."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import re
import sys
import zlib

from audit import check, inspect, ms, summary
from qualify import probes
from width import records, FONTS

SCENES = {'known':4, 'mixed':3, 'unknown':0, 'seek':2, 'cancel':4, 'revoked':4,
          'drift':3, 'suffix':3, 'dpr':4, 'style':4, 'busy':4}
ARMS = ('gui','discard','reuse')
DIGEST = r'[0-9a-f]{64}'


def events(row):
    d=defaultdict(list)
    for e in sorted(row['events'], key=lambda x:x[0]):
        check(len(e)==8 and all(math.isfinite(n) for n in [e[0],*e[2:]]),'clock/shape')
        d[e[1]].append(e)
    return d


def ledger(d,gui):
    # All test keys fit individually. This does not exercise main's single
    # oversize allowance. Independent slot and upload limits are audited here.
    transfer=defaultdict(list)
    for e in d['receive']:
        transfer[e[3]].append(e[5])
    check(all(len(s)<=8 and 0<sum(s)<=524288 for s in transfer.values()),'transfer limit')
    check(all(0<e[2]<=8 and e[3]==1 and e[4]==524288 for e in d['reserveSlot']),'preview cap')
    check(all(0<=e[2]<=8 and 0<=e[4]<=524288 for e in d['built']),'build cap')
    check(all(e[3]==1 and e[6]==1 for e in d['specBake']),'off-thread painting not observed')
    check(sum(e[5] for e in d['specBake'])==sum(e[4] for e in d['built']) and
          len(d['specBake'])==sum(e[2] for e in d['built']),'worker byte accounting')
    # takePendingSpriteUploads emits a transfer marker for every nonempty
    # handoff in the instrumented build, including a synchronous GUI bake.
    # It is absent in the original GUI tree. Pair the actual batch receipts
    # to those markers in chronological order, independently of paint owner.
    delivered=[(len(v),sum(v)) for v in transfer.values()]
    check([(e[2],e[4]) for e in d['transfer']]==([] if gui else delivered),
          'batch marker and renderer receipt disagree')
    check(not d['join'] and not d['rasterUpdate'] and not d['heldPulse'] and
          not d['orderedTake'] and not d['orderedReal'] and not d['fontStart'],'unexpected asynchronous path')
    active=0
    for e in sorted(d['reserveSlot']+d['claim'],key=lambda e:e[0]):
        active += 1 if e[1]=='reserveSlot' else -1
        check(0<=active<=1,'overlapping reservation or double claim')
    check(all(e[6]==1 and e[3] in (0,1) and e[5]>0 for e in d['bakeChoice']), 'synchronous owner')
    check(len(d['built'])==len(d['work'])<=len(d['reserveSlot']) and
          len(d['claim'])<=len(d['publish'])<=len(d['work']),'preview lifetime')
    check(Counter((e[2],e[5]) for e in d['bakeChoice'])==Counter((e[2],e[5]) for e in d['receive']),
          'image not delivered or wrong size')
    received=[e[2] for e in d['receive']]
    check(len(set(received))==len(received),'duplicate image receipt')
    hits=[e[2] for e in d['bakeChoice'] if e[3]]
    reuse=[e[2] for e in d['reuseWidth']]
    check(sorted(hits)==sorted(reuse),'image/advance owners disagree')
    if gui:
        check(not hits and not d['decision'] and not d['reserveSlot'] and not d['work'],'baseline modified')
    else:
        check(all(e[3]==1 for e in d['work']) and all(e[3]==-4 for e in d['proposal']),'unexpected JIT')
    return dict(received=received,bytes=sum(map(sum,transfer.values())),
                largest_batch=max((len(v) for v in transfer.values()),default=0),
                largest_batch_B=max(map(sum,transfer.values()),default=0),
                reused=sorted(hits),sync=[e[2] for e in d['bakeChoice'] if not e[3]],
                gui_bake_ms=ms(sum(e[4] for e in d['bakeChoice'] if not e[3])),
                requests=len(d['reserveSlot']),forfeited=len(d['forfeit']),stale=len(d['discardStale']),
                speculative_bakes=len(d['specBake']),speculative_B=sum(e[5] for e in d['specBake']),
                spec_peak_B=max([0]+[e[4] for e in d['built']]),
                spec_paint_ms=ms(sum(e[4] for e in d['specBake'])),
                worker_width_ms=ms(sum(e[4] for e in d['width'] if e[2])),
                worker_cpu_ms=ms(sum(e[6] for e in d['built'])),worker_cycles=sum(e[7] for e in d['built']),
                unfinished_at_stop=active,cancelled=sum(e[3] for e in d['built']))


def fixed(row,ref,arm,scene,iteration,base):
    ids=[12,13] if scene in ('seek','cancel') else [1,2,3,4,5]
    pos=25033 if ids[0]==12 else 1266
    n=2 if pos==25033 else 4
    check(row['position']==pos and row['repeat']==iteration and row['scene']==scene,'wrong row')
    check(len(row['cases'])==4 and row['blank']==ref['blank'] and re.fullmatch(DIGEST,row['blank']),'blank')
    d=events(row)
    out=ledger(d,arm=='gui')
    check(sorted(out['received'])==list(range(1,n+1)) and out['received']==[e[2] for e in events(ref)['receive']],
          'missing or reordered upload')
    check(row['hashes']==ref['hashes'] and len(row['hashes'])==n and all(re.fullmatch(DIGEST,x) for x in row['hashes']),
          'source image bytes')
    issued=SCENES[scene] if arm!='gui' else 0
    check(row['offer']==issued and [e[2] for e in d['reserveSlot']]==([issued] if issued else []) and
          all(e[0]<0 for e in d['reserveSlot']),'preview not restricted to supplied keys')
    check(row['keys']==(0 if arm=='gui' else -4),'admission issued worker job')
    check(len(d['decision'])==int(arm!='gui'),'no fixed admission decision')
    claim=d['decision'][0][2] if d['decision'] else 0
    eligible=scene in ('known','mixed','seek','suffix')
    if arm!='gui':
        t=d['decision'][0]
        check(t[0]>=0 and t[3]==int(arm=='reuse') and 0<=claim<=issued,'decision')
        if claim:
            check(t[4]==t[5] and any(e[0]<=t[0] for e in d['claim']),'stale or late')
            check(eligible or scene=='style','revoked data entered decision')
        if scene=='drift': check(d['decline'] and not d['carry'],'replacement not declined')
    expected=list(range(2,claim+2)) if scene=='suffix' else list(range(1,claim+1))
    if arm!='reuse' or not eligible: expected=[]
    check(row['hits']==len(expected) and out['reused']==expected,'false reuse or prepared miss')
    gui=[e for e in d['width'] if not e[2]]
    check(len(gui)+len(expected)==n and all(e[0]>=0 for e in gui+d['reuseWidth']+d['bakeChoice']),'width count')
    check(len(d['view'])>=4 and all(e[4:7]==[1012,610,1] for e in d['view'] if e[0]>=0),'viewport')
    for i,(a,b) in enumerate(zip(row['cases'],ref['cases'])):
        check(a['media']==pos+[0,17,34,60][i] and a['poses']==b['poses'] and a['observed']==ids and
              [q[0] for q in a['poses']]==ids,'media, geometry or participant drift')
        if pos==1266: check(a['poses'][0][3]==max(80,base+16),'independent advance')
        check(a['s0']<=a['s1']<=a['r0']<=a['r1']<=a['read'] and
              sum(e[2:4]==[a['draw'],a['sync']] for e in d['draw'])==1 and
              sum(e[2]==a['sync'] for e in d['view'])==1,'sync/render pair')
        if i:
            last=row['cases'][i-1]
            check(a['draw']>last['draw'] and a['sync']>last['sync'] and a['s0']>=last['read'] and
                  all(x[1]>y[1] for x,y in zip(last['poses'],a['poses'])),'repeated frame')
        check(b['gl']==ids and a['gl']==ids and a['hash']==b['hash']!=row['blank'] and
              a['lanes']==b['lanes'] and len(a['lanes'])==len(ids) and
              all(sum(bool(h) for h in pair)==1 for pair in a['lanes']),'first/later GL, lane or frame pixels')
    f=row['cases'][0]
    exercise=[]
    if arm!='gui':
        if eligible and claim!=issued: exercise.append('not-fully-ready')
        if scene in ('dpr','style','revoked','drift') and row['prior']!=issued: exercise.append('no-complete-invalidation')
        if scene=='busy':
            if out['unfinished_at_stop'] or out['stale']!=1: exercise.append('no-stale-receipt')
            check(len(d['unhold'])==1 and not out['reused'],'busy release')
            if not (len(d['hold'])==1 and d['hold'][0][0]<0<=f['read']<=d['unhold'][0][0] and d['forfeit']):
                exercise.append('not-held-through-first')
    out.update(first=f['gl'],unexercised=exercise,predecision=claim,prior=row['prior'],
               worker_start_ms=[ms(e[0]) for e in d['work']],publish_ms=[ms(e[0]) for e in d['publish']],
               gui_width_ms=ms(sum(e[4] for e in gui)),gui_first_width_ms=ms(gui[0][4]) if gui else None,
               gui_ms=ms(row['append'][0]),gui_cycles=row['append'][3],setup_ms=ms(row['setup'][0]),
               dispatch_ms=ms(row['dispatch'][0]),lead_ms=ms(row['leadNs']),first_gl_ms=ms(d['gl'][0][0]),
               admission_render_ms=ms(f['r1']),begin_render_ms=ms(f['r1']+row['untilAdmission'][0]),
               process_render_ms=None if iteration else ms(f['r1']+row['processToAdmission']),
               process_cpu_ms=ms(row['settled'][2]),gui_cpu_ms=ms(row['settled'][1]),
               teardown_ms=ms(row['teardown'][0]),private_B=[a[0] for a in row['mem']],peak_ws_B=row['mem'][-1][2])
    return out


def playback(data,scene,arm,sample,hosted,device):
    r=inspect(data,scene,arm,sample,hosted)
    check(r['device'] and data['renderer']==device['renderer'],'different adapter')
    d=events(data)
    use=ledger(d,arm=='gui')
    if arm=='lead':
        check([e[2] for e in d['widthMode']]==[1] and [e[2] for e in d['order']]==[0] and
              [e[2] for e in d['rescue']]==[0] and [e[2] for e in d['alignOpening']]==[1] and
              len(d['decision'])==len(d['appendEnd'])==len(d['proposal']),'wrong controls')
        for e in d['decision']:
            check(e[3] and (not e[2] or e[4]==e[5]),'app generation')
    check([e[2] for e in d['cost']]==([0,1,2,3,4] if scene=='late' else [0,2,3,4]),'resource checkpoints')
    check(all(e[5]>0 and e[6]>0 for e in d['cost']),'missing process sample')
    check(all(e[0]>=d['available'][0][0] for e in d['reserveSlot']+d['reuseWidth']),'premature work')
    stages={e[0]:e for e in data['oracle']}
    truth={v['sprite']:stages[i][2] for i,v in r['ids'].items()}
    check(all(truth.get(e[2])==e[3] for e in d['reuseWidth']),'app advance mismatch')
    first=[]; later=[]
    for i,v in r['ids'].items():
        stamps=[e[3] for e in d['pixels'] if e[2]==i and e[4]>0]
        if v['first_pose'] in stamps: first.append(i)
        elif stamps: later.append(i)
    # Document any non-execution of the earlier admission-only intervention.
    # It is intentionally disabled in this separate synchronous-owner test.
    order={}
    for e in d['gl']:
        order.setdefault(e[3],[]).append(e[2])
    for seq,ids in order.items():
        check(ids==[p[2] for p in d['pose'] if p[3]==seq and p[2] in ids],'draw order')
    failures=[k for k in ('first_miss','sync_miss','later_holes','unobserved','unproven_pixels',
                            'first_visible_sync_replaced') if r[k]]
    if arm=='lead' and not use['reused']: failures.append('hybrid_not_exercised')
    if sample=='pixels' and len(first)!=25: failures.append('first_pixel_not_attested')
    if use['unfinished_at_stop']: failures.append('unclaimed_at_stop')
    r.update(ownership=use,first_pixels=first,later_pixels=later,failures=failures,
             private_B=[e[5] for e in d['cost']],peak_ws_B=d['cost'][-1][7],
             process_cpu_ms=ms(d['cost'][-1][4]-d['cost'][0][4]),
             opening_hits=sum(e[0]<d['appendEnd'][0][0] for e in d['reuseWidth']),
             opening_available_ms=ms(d['admit'][0][0]-d['available'][0][0]),
             seek_hits=[v['sprite'] for i,v in r['ids'].items() if i in (12,13) and v['sprite'] in use['reused']])
    return r


def run():
    p=argparse.ArgumentParser()
    p.add_argument('results',type=Path)
    p.add_argument('--hosted',action='store_true')
    args=p.parse_args()
    root=args.results
    prior,dev,tests=probes(root,args.hosted)
    fonts={f:records(root,'font-'+f,dev)[0] for f in FONTS}
    base=fonts['direct']['passes'][0]['width']
    for name,v in fonts.items():
        check(v['matchGuiRuns'] and v['sameMerged'] and v['sameLine'] and v['parts']>0 and
              len(v['passes'])==3 and all(x['width']==base and x.get('measured',base)==base and
              min(x['public'])>=0 for x in v['passes']),name+' local glyph run mismatch')
        if name.endswith('split'):
            check(all(x['items'] and 0<=x['fallback']<=x['mapped'] and x['multi']<=len(x['items'])
                      for x in v['passes']),name+' cmap')
    archived=json.loads(Path(__file__).with_name('archived.json').read_bytes())
    check(archived['strict']==3 and archived['artifact']==16613549413,'missing archived gate')
    recorded=dict(device=dev,tests=tests,controls=len(prior),fixed={},play={},invalid={},unexercised={},
                  rejected={},fonts=fonts,independent_red=['forced-async-cold','offscreen-QPA'],
                  previous=archived['unexercised'])
    oracle=None
    for pair in (0,1):
        folder=root/f'fixed-{pair}'
        for scene in SCENES:
            ref=records(folder,'ink-gui-'+scene,dev)[0]
            for arm in ARMS:
                for i,row in enumerate(records(folder,'ink-'+arm+'-'+scene,dev)):
                    key=f'{pair}/{scene}/{arm}/{i}'
                    try:
                        m=fixed(row,ref,arm,scene,i,base)
                        recorded['fixed'][key]=m
                        if m['unexercised']: recorded['unexercised'][key]=m['unexercised']
                    except (KeyError,IndexError,ValueError,TypeError) as err:
                        recorded['invalid'][key]=str(err)
        for scenario in ('fresh','late'):
            for arm in ('gui','lead'):
                for sample in ('timing','pixels'):
                    key=f'{pair}/{scenario}/{arm}/{sample}'
                    try:
                        data=json.loads((root/f'play-{pair}'/f'{scenario}-{arm}-{sample}.json').read_bytes())
                        m=playback(data,scenario,arm,sample,args.hosted,dev)
                        basis=(m['device'],m['viewport'],data['oracle'])
                        if oracle is None: oracle=basis
                        check(oracle==basis,'device, viewport or oracle')
                        recorded['play'][key]=m
                        print(key,'GL',m['groups'],'first pixel',len(m['first_pixels']),'hits',len(m['ownership']['reused']))
                        if m['failures']: recorded['rejected'][key]=m['failures']
                    except (KeyError,IndexError,ValueError,TypeError,OSError,StopIteration) as err:
                        recorded['invalid'][key]=str(err)
    print('fixed',len(recorded['fixed']),'app',len(recorded['play']))
    print('unexercised',recorded['unexercised'],'rejected',recorded['rejected'],'invalid',recorded['invalid'])
    (root/'hybrid-report.json').write_text(json.dumps(recorded,indent=2),encoding='utf8')
    if recorded['invalid']: return 2
    if recorded['unexercised'] or recorded['rejected']: return 3
    print('Scoped hybrid only. NO product qualification. Preserved independent reds:',recorded['independent_red'])
    return 0


if __name__=='__main__':
    try: sys.exit(run())
    except (KeyError,IndexError,ValueError,TypeError,OSError,StopIteration,zlib.error) as exc:
        print('INVALID',str(exc))
        sys.exit(2)

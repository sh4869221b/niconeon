"""Independent, byte-exact GUI comparison for the confirmed-width experiment."""
import argparse, base64, json, re, sys, zlib
from pathlib import Path
from audit import check, ms
from qualify import probes

ARMS=('gui','jit','images','width')
SCENES=('known','mixed','unknown','seek','cancel','revoked','drift')
FONTS=('direct','split','thread-direct','thread-split','after-direct','after-split')

def records(root,name,device):
    lines=(root/(name+'.log')).read_text(encoding='utf-8-sig').splitlines()
    n=3 if name.startswith('font-') else 4
    check(sum(l.startswith('PASS ') for l in lines)==n and
          sum(l.startswith(f'Totals: {n} passed, 0 failed, 0 skipped,') for l in lines)==1,'incomplete '+name)
    devices=[json.loads(x.split(' NATIVE_GL ',1)[1]) for x in lines if ' NATIVE_GL ' in x]
    check(devices==[device]*(2 if n==4 else int(name.startswith('font-after-'))),'device mismatch '+name)
    raw=''; rows=[]
    for x in lines:
        if ' WIDTH_JSON ' not in x: continue
        p=json.loads(x.split(' WIDTH_JSON ',1)[1])
        check(p['offset']==len(raw) and len(raw)<p['length']<=65536,'invalid log framing')
        raw+=p['value']
        if len(raw)==p['length']:
            packed=base64.b64decode(raw,validate=True)
            expected=int.from_bytes(packed[:4],'big')
            check(0<expected<=65536,'bad payload length')
            message=zlib.decompress(packed[4:])
            check(len(message)==expected,'truncated observation')
            row=json.loads(message)
            check(row['arm']==name,'wrong arm')
            rows.append(row)
            raw=''
    check(not raw and len(rows)==n-2,'missing cases '+name)
    return rows

def verify(rows,fonts):
    base=fonts['direct']['passes'][0]['width']
    for key,r in fonts.items():
        check(r['matchGuiRuns'] and r['sameMerged'] and r['sameLine'] and r['parts']>0 and len(r['passes'])==3,key+' glyph-run disagreement')
        for p in r['passes']:
            check(p['width']==base and p.get('measured',base)==base and min(p['public'])>=0,key+' advance')
            if key.endswith('split'):
                check(p['items'] and 0<=p['fallback']<=p['mapped'] and p['multi']<=len(p['items']),key+' cmap')
    metrics={}; deficits={}; unobserved={}; dormant=[]
    for scene in SCENES:
        pos=25033 if scene in ('seek','cancel') else 1266
        ids=[12,13] if pos==25033 else [1,2,3,4,5]
        n=2 if pos==25033 else 4
        for arm in ARMS:
            for iteration,r in enumerate(rows[scene,arm]):
                label=f'{scene}/{arm}/{iteration}'
                ref=rows[scene,'gui'][0]
                check(r['scene']==scene and r['repeat']==iteration and r['position']==pos,label+' mismatch')
                check(len(r['cases'])==4 and r['blank']==ref['blank'] and re.fullmatch('[0-9a-f]{64}',r['blank']),
                      label+' blank')
                evs=sorted(r['events'],key=lambda e:e[0])
                def kind(k): return [e for e in evs if e[1]==k]
                gui=[e for e in kind('width') if not e[2]]
                worker=[e for e in kind('width') if e[2]]
                reuse=kind('reuseWidth')
                target=(0 if arm in ('gui','jit') or scene=='unknown' else
                        {'known':4,'mixed':3,'seek':2,'cancel':4,'revoked':4,'drift':3}[scene])
                check(r['offer']==target and 0<=r['ready']<=target and
                      (not r['ready'] or scene in ('known','mixed','seek')),label+' wrong forecast')
                if target:
                    if scene in ('known','seek') and r['ready']:
                        check([e[2] for e in kind('carry')]==[n],label+' missing exact carry')
                    if scene=='drift':
                        check(kind('decline') and not kind('carry'),label+' changed reservation accepted')
                    if scene in ('revoked','drift') and not r['prior']:
                        dormant.append(label+'/completed-invalidation')
                    if scene in ('known','mixed','seek') and not r['ready']:
                        dormant.append(label+'/preloaded')
                check(len(gui)+len(reuse)==n and len(reuse)==(r['ready'] if arm=='width' else 0)
                    and [e[2] for e in reuse]==list(range(1,len(reuse)+1)),label+' wrong width owner')
                check(all(e[0]>=0 for e in gui+reuse),label+' pre-admission GUI')
                check(len(kind('view'))>=4 and len(kind('draw'))>=4 and
                      all(e[4:7]==[1012,610,1] for e in kind('view') if e[0]>=0),label+' viewport')
                check(not kind('fontStart') and not kind('fontEnd'),label+' unrelated priming')
                receipts=kind('receive')
                sprites=[e[2] for e in receipts]
                check(len(sprites)==len(set(sprites))<=n and len(r['hashes'])==n,label+' duplicate receipts')
                check(all(0<e[2]<=n and e[0]>=0 and e[4]==1 and e[7]==42 for e in receipts),label+' receipt')
                size=sum(e[5] for e in receipts)
                check(0<=size<=524288 and all(0<e[2]<=8 and 0<e[4]<=524288 for e in kind('reserveSlot')+kind('transfer'))
                    and all(0<=e[2]<=8 and 0<=e[4]<=524288 for e in kind('built')),label+' cap')
                if arm=='gui':
                    check(len(receipts)==n and not kind('reserveSlot') and not worker,label+' baseline')
                else:
                    check(kind('reserveSlot') and sum(e[2] for e in kind('transfer'))==len(receipts)
                          and sum(e[4] for e in kind('transfer'))==size,label+' transfers')
                    check([e[2] for e in kind('reserveSlot') if e[0]<0]==([target] if target else []),
                          label+' speculative work')
                for i,h in enumerate(r['hashes'],1):
                    check((i in sprites and h==ref['hashes'][i-1] and re.fullmatch('[0-9a-f]{64}',h)) or
                          (i not in sprites and not h),label+' sprite bytes')
                prev=set()
                for j,d in enumerate(r['cases']):
                    g=ref['cases'][j]
                    check(d['poses']==g['poses'] and d['observed']==ids and [q[0] for q in d['poses']]==ids and
                          d['media']==pos+[0,17,34,60][j],label+' motion or width')
                    if pos==1266: check(d['poses'][0][3]==max(80,base+16),label+' wrong primary width')
                    check(d['s0']<=d['s1']<=d['r0']<=d['r1']<=d['read'] and
                          sum(e[2:4]==[d['draw'],d['sync']] for e in kind('draw'))==1 and
                          sum(e[2]==d['sync'] for e in kind('view'))==1,label+' render missing')
                    if j:
                        b=r['cases'][j-1]
                        check(b['draw']<d['draw'] and b['sync']<d['sync'] and b['read']<=d['s0'] and
                              all(x[1]>y[1] for x,y in zip(b['poses'],d['poses'])),label+' skipped motion')
                    check(g['gl']==ids and g['hash']!=r['blank'] and len(g['lanes'])==len(ids) and
                          all(sum(bool(h) for h in pair)==1 for pair in g['lanes']),label+' missing GUI oracle')
                    drawn=set(d['gl'])
                    check(d['gl']==[i for i in ids if i in drawn] and prev<=drawn,label+' duplicate/order/hole')
                    check(d['lanes']==[pair if key in drawn else ['',''] for pair,key in zip(g['lanes'],ids)],
                          label+' lane bytes')
                    check((drawn or d['hash']==r['blank']) and (d['gl']!=ids or d['hash']==g['hash']),
                          label+' full framebuffer')
                    prev=drawn
                first=r['cases'][0]
                missing=[i for i in ids if i not in first['gl']]
                if missing: deficits[label]=missing
                if prev!=set(ids): unobserved[label]=sorted(set(ids)-prev)
                firstGl=kind('gl')
                metrics[label]=dict(first=first['gl'],coverage=[d['gl'] for d in r['cases']],
                    bytes=size,offered=target,ready=r['ready'],before_reset=r['prior'],width_reuse=len(reuse),image_hits=r['hits'],
                    claims=r['keys'],n_cpu_images=len(receipts),gui_ms=ms(r['append'][0]),
                    gui_cpu_ms=ms(r['append'][1]),gui_cycles=r['append'][3],gui_width_ms=ms(sum(e[4] for e in gui)),
                    per_gui_width_ms=[ms(e[4]) for e in gui],worker_width_ms=ms(sum(e[4] for e in worker)),
                    worker_cpu_ms=ms(sum(e[6] for e in kind('built'))),
                    worker_cycles=sum(e[7] for e in kind('built')),jobs=len(kind('reserveSlot')),
                    work_ms=[ms(e[0]) for e in kind('work')],cancelled=sum(e[3] for e in kind('built')),
                    dispatch_ms=ms(r['dispatch'][0]),setup_ms=ms(r['setup'][0]),lead_ms=ms(r['leadNs']),
                    publication_ms=[ms(e[0]) for e in kind('publish')],sync_ms=ms(first['s1']),
                    first_gl_ms=ms(firstGl[0][0]) if firstGl else None,first_render_ms=ms(first['r1']),
                    start_render_ms=ms(r['untilAdmission'][0]+first['r1']),
                    process_first_render_ms=None if iteration else ms(r['processToAdmission']+first['r1']),
                    gui_total_cpu_ms=ms(r['total'][1]),process_cpu_ms=ms(r['total'][2]),
                    teardown_ms=ms(r['teardown'][0]),private_B=[i[0] for i in r['mem']],peak_WS_B=r['mem'][-1][2])
                print(label,'GL',len(first['gl']),'/',len(ids),'GUI ms',metrics[label]['gui_ms'],'ready',r['ready'])
    return dict(samples=metrics,missed_first=deficits,missing_last=unobserved,unexercised=dormant,font=fonts)


def playback(root,device,hosted):
    from audit import inspect
    from opportunity import evidence
    from reservations import report
    from dense import account
    outcomes={}; red=[]; invalid={}; dormant=[]; basis=None
    for opt in ('images','width'):
        for mode in ('timing','pixels'):
            tag=opt+'/'+mode
            try:
                data=json.loads((root/opt/('late-lead-'+mode+'.json')).read_bytes())
                r=inspect(data,'late','lead',mode,hosted)
                key=r['device'],r['viewport'],data['oracle']
                if basis is None: basis=key
                check(basis==key and device['renderer']==data['renderer'],tag+' different display or oracle')
                log=sorted(data['events'],key=lambda e:e[0])
                def get(key): return [e for e in log if e[1]==key]
                check([e[2] for e in get('widthMode')]==[int(opt=='width')] and
                      [e[2] for e in get('rescue')]==[1] and [e[2] for e in get('alignOpening')]==[1],
                      tag+' wrong app')
                ev=evidence(data,r)
                reservations=report(data,r['ids'])
                totals=account(data,json.loads(json.dumps(r)),'entry')
                hits=get('reuseWidth')
                available=get('available')[0][0]
                check((not hits or opt=='width') and len({e[2] for e in hits})==len(hits)
                    and all(e[0]>=available for e in hits),tag+' premature/duplicate use')
                oracle={r['ids'][o[0]]['sprite']:o[2] for o in data['oracle'] if o[0] in r['ids']}
                check(all(oracle.get(e[2])==e[3] for e in hits),tag+' adoption not consistent with GUI')
                if opt=='width' and not hits: dormant.append(tag+'/width')
                if not get('heldPulse'): dormant.append(tag+'/held')
                if r['activation_unobserved']: dormant.append(tag+'/confirmed')
                for name,item in reservations.items():
                    if not item['claimed']: dormant.append(tag+'/'+name)
                    if item['reserved'] and (not item['claimed'] or item['replacement']): red.append(tag+'/'+name)
                if any(r[k] for k in ('first_miss','sync_miss','later_holes','unobserved','unproven_pixels',
                                      'first_visible_sync_replaced','activation_unobserved')):
                    red.append(tag)
                first_pixel=[]; later_pixel=[]
                for i,item in r['ids'].items():
                    if mode=='pixels':
                        stamps=[e[3] for e in get('pixels') if e[2]==i and e[4]>0]
                        if item['first_pose'] in stamps: first_pixel.append(i)
                        elif stamps: later_pixel.append(i)
                start=get('admit')[0][0]
                before=[e for e in get('claim') if e[0]<start]
                r.update(startup_slack_ms=ms(start-before[-1][0]) if before else None,
                    adopted_widths=[e[2] for e in hits],opening_available_ms=ms(start-available),
                    opening_reuse=sum(e[0]<get('appendEnd')[0][0] for e in hits),
                    first_pixels=first_pixel,later_pixels=later_pixel,worker_cycles=sum(e[7] for e in get('built')),
                    worker_ms=ms(sum(e[6] for e in get('built'))),windows=ev,dense=totals,reservations=reservations)
                print('QML',tag,r['groups'],'first pixels',len(first_pixel),'width hits',len(hits))
                outcomes[tag]=r
            except (IndexError,KeyError,ValueError,TypeError,OSError,StopIteration) as exc:
                invalid[tag]=str(exc)
    return dict(tests=outcomes,rejected=red,unexercised=dormant,invalid=invalid)

def run():
    p=argparse.ArgumentParser()
    p.add_argument('results',type=Path)
    p.add_argument('--hosted',action='store_true')
    a=p.parse_args()
    orig,dev,tests=probes(a.results,a.hosted)
    rows={(s,k):records(a.results,'ink-'+k+'-'+s,dev) for s in SCENES for k in ARMS}
    fonts={f:records(a.results,'font-'+f,dev)[0] for f in FONTS}
    report=verify(rows,fonts)
    report['app']=app=playback(a.results,dev,a.hosted)
    archived=json.loads(Path(__file__).with_name('archived.json').read_bytes())
    check(archived['strict']==3 and archived['artifact']==16613549413,'missing historical red')
    report.update(device=dev,tests=tests,static_controls=len(orig),historical=archived['unexercised'],
                  independent_red=['forced-cold','offscreen-QPA'])
    (a.results/'width-report.json').write_text(json.dumps(report,indent=2),encoding='utf8')
    print('COMPLETE FIRST-INK AUDIT. Misses:',report['missed_first'],'still missing:',report['missing_last'])
    print('App',app['rejected'],app['unexercised'],app['invalid'])
    if app['invalid']: return 2
    return 3 if app['rejected'] or app['unexercised'] or report['missed_first'] or report['unexercised'] or report['historical'] or report['independent_red'] else 0

if __name__=='__main__':
    try: sys.exit(run())
    except (KeyError,IndexError,ValueError,TypeError,StopIteration,OSError,zlib.error) as ex:
        print('INVALID',str(ex))
        sys.exit(2)

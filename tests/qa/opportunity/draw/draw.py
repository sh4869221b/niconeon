"""Pinned moving-pose comparison. An explained first miss is still a strict miss."""
import argparse, base64, json, re, sys, zlib
from pathlib import Path
from audit import check, ms
from qualify import probes

ARMS=['gui','async','ticket']
ORDER=['free','before','between','claimed','after','two','three','again']
TARGET={1266:[1,2,3,4,5],25033:[12,13]}

def records(root,arm,device):
    order=['free','again'] if arm=='gui' else ORDER+(['reset'] if arm=='ticket' else [])
    keys=[(pos,case) for pos in TARGET for case in order]
    lines=(root/('draw-'+arm+'.log')).read_text(encoding='utf-8-sig').splitlines()
    n=len(keys)+2+int(arm!='gui')
    check(sum(l.startswith('PASS ') for l in lines)==n and
        sum(l.startswith(f'Totals: {n} passed, 0 failed, 0 skipped,') for l in lines)==1,'missing QtTest rows '+arm)
    devices=[json.loads(x.split(' NATIVE_GL ',1)[1]) for x in lines if ' NATIVE_GL ' in x]
    check(devices==[device]*len(keys),'wrong Windows backend '+arm)
    raw=''; rows=[]
    for x in lines:
        if ' DRAW_JSON ' not in x: continue
        p=json.loads(x.split(' DRAW_JSON ',1)[1])
        check(p['offset']==len(raw) and len(raw)<p['length']<=65536,'invalid log framing')
        raw+=p['value']
        if len(raw)==p['length']:
            packed=base64.b64decode(raw,validate=True)
            expected=int.from_bytes(packed[:4],'big')
            check(0<expected<=65536,'bad payload length')
            message=zlib.decompress(packed[4:])
            check(len(message)==expected,'truncated observation')
            row=json.loads(message)
            check(row['arm']=='draw-'+arm,'wrong arm')
            rows.append(row)
            raw=''
    check(not raw and [(r['position'],r['stage']) for r in rows]==keys,'missing/reordered cases '+arm)
    return dict(zip(keys,rows))

def verify(arms):
    result={}; deficit=[]
    for arm,rows in arms.items():
        for (p,name),r in rows.items():
            label=f'{arm}/{p}/{name}'
            ref=arms['gui'][p,'free']
            ids=TARGET[p]
            n=4 if p==1266 else 2
            check(len(r['cases'])==4 and r['blank']==ref['blank'] and re.fullmatch('[0-9a-f]{64}',r['blank']),
                  label+' blank')
            ordered=sorted(r['events'],key=lambda e:e[0])
            def ev(kind): return [e for e in ordered if e[1]==kind]
            def cost(kind): return sum(e[4] for e in ev(kind))
            check(len(ev('draw'))==len(ev('view'))==4 and all(e[4:]==[1012,610,1] for e in ev('view')),
                  label+' sync extent')
            check(len(ev('receive'))==n and sorted(e[2] for e in ev('receive'))==list(range(1,n+1)),label+' receipts')
            size=sum(e[5] for e in ev('receive'))
            check(0<size==sum(e[5] for e in ref['events'] if e[1]=='receive')<=524288,label+' receipt bytes')
            for j,d in enumerate(r['cases']):
                g=ref['cases'][j]
                check(d['poses']==g['poses'] and d['observed']==ids and [q[0] for q in d['poses']]==ids and
                      d['media']==p+[0,17,34,60][j],label+' motion')
                check(d['s0']<=d['s1']<=d['r0']<=d['r1']<=d['read'] and
                      d['sync']==ev('view')[j][2] and ev('draw')[j][2:4]==[d['draw'],d['sync']],
                      label+' missing render')
                if j:
                    b=r['cases'][j-1]
                    check(b['draw']<d['draw'] and b['sync']<d['sync'] and b['read']<=d['s0'] and
                          all(x[1]>y[1] for x,y in zip(b['poses'],d['poses'])),label+' frozen or skipped motion')
                check(g['gl']==ids and g['hash']!=r['blank'] and
                      (min(g['ink'])>0 and max(g['mirror'])==0 or min(g['mirror'])>0 and max(g['ink'])==0),
                      label+' missing GUI oracle')
                if d['gl']:
                    check(d['gl']==ids and d['hash']==g['hash'] and d['ink']==g['ink'] and d['mirror']==g['mirror'],
                          label+' wrong pixels or order')
                else:
                    check(d['hash']==r['blank'] and not any(d['ink']+d['mirror']),label+' unexplained pixels')
            bits=''.join('1' if d['gl'] else '0' for d in r['cases'])
            check('10' not in bits and bits.endswith('1'),label+' later hole')
            hit=any(e[2] for e in ev('cutTake'))
            check(len(ev('cutTake'))<=1 and len(ev('cutAtlas'))==int(hit) and
                  sum(e[2] for e in ev('cutAck')+ev('cutReset'))==int(hit)*n,
                  label+' transfer ownership')
            if arm!='gui':
                check(sum(e[2] for e in ev('transfer'))+n*int(hit)==n and
                      sum(e[4] for e in ev('transfer'))+size*int(hit)==size,label+' transfer budget')
            if not bits.startswith('1'): deficit.append(label)
            first=r['cases'][0]
            receipt=ev('receive')[0][0]
            if arm=='gui':
                check(bits=='1111' and not ev('work') and not hit,label+' GUI')
            else:
                check(len(ev('publish'))==len(ev('built'))==len(ev('work'))==len(ev('reserveSlot'))==
                      len(ev('claim'))==1 and ev('built')[0][2:5]==[n,0,size] and
                      ev('reserveSlot')[0][2:5]==[n,1,524288] and not ev('dispatch'),label+' extra work')
                pub=ev('publish')[0][0]
                if hit:
                    check(arm=='ticket' and len(ev('cutPublish'))==1 and ev('cutPublish')[0][2]==1 and
                          ev('cutMap')[0][2]==n and first['s1']<=ev('cutTake')[0][0]<=receipt<=first['r1']
                          and ev('cutTake')[0][3]==n and bits=='1111',label+' late consumption point')
                if name in ('between','claimed','reset'):
                    check(first['s1']<pub<first['r0'] and hit==(arm=='ticket' and name!='claimed') and
                          bits==('1111' if hit else '0111'),label+' publish after sync')
                    if name=='claimed': check(ev('claim')[0][0]<first['r0'],label+' GUI did not win')
                    if name=='reset': check(len(ev('cutReset'))==1,label+' no reset')
                if name=='before':
                    check(pub<=first['s0'] and not hit and bits=='1111',label+' presync did not collect')
                if name in ('after','two','three'):
                    k=['after','two','three'].index(name)+1
                    check(r['cases'][k-1]['read']<=pub<=r['cases'][k]['s0'] and
                          not hit and bits=='0'*k+'1'*(4-k),label+' wrong recovery')
            summary=dict(first=len(ids)*int(bits[0]),ids=len(ids),draws=bits,cut=hit,bytes=size,
                gui_append_ms=ms(r['appendNs']),gui_width_ms=ms(sum(e[4] for e in ev('width') if not e[2])),
                ticket_setup_ns=r['setupNs'],ticket_storage=r['storage'],driver_fence_ms=ms(r['gateNs']),
                gui_map_close_ack_ns=cost('cutMap')+cost('cutClose')+cost('cutAck'),
                render_take_ns=cost('cutTake'),render_atlas_ms=ms(cost('cutAtlas')),
                worker_share_ns=cost('cutPublish'),sync_ms=ms(first['s1']-first['s0']),
                render_ms=ms(first['r1']-first['r0']),first_readback_ms=ms(first['read']-first['r1']),
                publish_ms=ms(ev('publish')[0][0]) if ev('publish') else None,
                first_sync_end_ms=ms(first['s1']),first_render_start_ms=ms(first['r0']),
                first_receive_ms=ms(receipt),first_gl_ms=ms(ev('gl')[0][0]))
            print(label,bits,'ticket',int(hit),'GUI append',summary['gui_append_ms'],'ms')
            result[label]=summary
    return dict(trials=result,first_misses=deficit)

def run():
    p=argparse.ArgumentParser()
    p.add_argument('results',type=Path)
    p.add_argument('--hosted',action='store_true')
    a=p.parse_args()
    # First verify the untouched three-pulse static tests and original CPU suites.
    orig,dev,tests=probes(a.results,a.hosted)
    arms={arm:records(a.results,arm,dev) for arm in ARMS}
    report=verify(arms)
    archived=json.loads(Path(__file__).with_name('archived.json').read_bytes())
    check(archived['strict']==3 and archived['artifact']==16613549413,'missing historical red')
    report.update(device=dev,tests=tests,static_controls=len(orig),historical=archived['unexercised'],
                  independent_red=['forced-cold','offscreen-QPA'])
    (a.results/'draw-report.json').write_text(json.dumps(report,indent=2),encoding='utf8')
    print('CONTROLLED COMPARISON COMPLETE. Missing first draws:',report['first_misses'])
    return 3 if report['first_misses'] or report['historical'] or report['independent_red'] else 0

if __name__=='__main__':
    try:
        sys.exit(run())
    except (KeyError,IndexError,ValueError,TypeError,StopIteration,OSError,zlib.error) as ex:
        print('INVALID',str(ex))
        sys.exit(2)

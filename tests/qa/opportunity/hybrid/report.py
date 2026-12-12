"""Descriptive paired counters only. Do not infer a win from two orders."""
import json
import math
from pathlib import Path
from statistics import median
import sys


def stats(rows):
    x=sorted(rows)
    if not x:
        return None
    return dict(n=len(x),median=round(median(x),4),p95=round(x[math.ceil(len(x)*.95)-1],4),
                p99=round(x[math.ceil(len(x)*.99)-1],4),maximum=round(x[-1],4))


def report(root):
    r=json.loads((root/'hybrid-report.json').read_bytes())
    if r['invalid'] or len(r['fixed'])!=132 or len(r['play'])!=16:
        raise ValueError('Incomplete traces. Do not impute missing measurements.')
    tables={}
    for repeat,label in enumerate(('process_first','same_process_new_controller')):
        for arm in ('gui','discard','reuse'):
            items=[(k.split('/')[1],v) for k,v in r['fixed'].items() if k.endswith(f'/{arm}/{repeat}')]
            for name,scenes in [('all',None),('known',['known']),('mixed',['mixed','suffix']),
                                ('not_known',['unknown']),('restore',['seek']),
                                ('invalidated',['drift','revoked','cancel','style','dpr']),('held',['busy'])]:
                v=[it for scene,it in items if not scenes or scene in scenes]
                t={k:stats(i[k] for i in v if i[k] is not None)
                   for k in ('gui_ms','gui_width_ms','gui_bake_ms','gui_cycles','worker_width_ms','worker_cpu_ms',
                             'worker_cycles','spec_paint_ms','setup_ms','lead_ms','dispatch_ms','process_render_ms',
                             'begin_render_ms','first_gl_ms','process_cpu_ms','teardown_ms','spec_peak_B','bytes')}
                t.update(first=sum(len(i['first']) for i in v),reused=sum(len(i['reused']) for i in v),
                         synchronous=sum(len(i['sync']) for i in v),created=sum(i['speculative_bakes'] for i in v),
                         peak_sampled_private_MiB=stats(max(i['private_B'])/1048576 for i in v))
                tables[f'{label}/{name}/{arm}']=t
    playback={}
    for scene in ('fresh','late'):
        for arm in ('gui','lead'):
            entries=[(k,v) for k,v in r['play'].items() if '/'+scene+'/'+arm+'/' in k]
            for mode in ('timing','pixels'):
                selected=[(k,v) for k,v in entries if k.endswith('/'+mode)]
                calls=[]
                for key,_ in selected:
                    raw=json.loads((root/('play-'+key[0])/f'{scene}-{arm}-{mode}.json').read_bytes())
                    calls.extend(e[4]/1e6 for e in raw['events'] if e[1]=='appendEnd')
                vals=[v for _,v in selected]
                t={k:[i[k] for i in vals] for k in ('first_append_ms','first_swap_ms','first_progress_ms',
                    'three_seconds_ms','video_after_progress_ms','process_cpu_ms','opening_available_ms',
                    'opening_hits','seek_hits','swap_intervals','first_miss','sync_miss','append')}
                t.update(gui_append_ms=stats(calls),peak_sampled_private_MiB=[round(max(i['private_B'])/1048576,3) for i in vals],
                         first_gl=[sum(g[0] for g in i['groups'].values()) for i in vals],
                         first_pixel=[len(i['first_pixels']) for i in vals] if mode=='pixels' else None,
                         later_pixel=[len(i['later_pixels']) for i in vals] if mode=='pixels' else None,
                         worker_cost_ms=[i['ownership']['worker_cpu_ms'] for i in vals],
                         reuse=[len(i['ownership']['reused']) for i in vals],
                         prepared=[i['ownership']['speculative_bakes'] for i in vals])
                playback[f'{scene}/{arm}/{mode}']=t
    return dict(fixed=tables,application=playback,coverage_unverified=r['unexercised'],red=r['rejected'],
                historical_red=r['independent_red'])


if __name__=='__main__':
    folder=Path(sys.argv[1])
    result=report(folder)
    (folder/'paired.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    print('Descriptive paired summaries only. Unproven encounters and reds preserved.')

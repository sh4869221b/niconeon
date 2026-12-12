"""Compare timeline samples. Report the untouched firstInk verdict separately."""
import json
import math
from pathlib import Path
import re
import sys

from check import require


def cases():
    for mode in ('known', 'off', 'late', 'beyond'):
        for rate in range(1 if mode != 'beyond' else 2, 4):
            for n in range(4):
                yield f'{mode}-{rate}-{n}'


def read(text):
    require('46 passed, 0 failed, 0 skipped' in text and
            all(x not in text for x in ['FAIL!', 'SKIP', 'fallback=frame_image']), 'invalid QtTest run')
    data = {}
    for line in text.splitlines():
        if 'WINDOW_GL ' not in line:
            continue
        tag, t, count, mask, sha, hits, lead, ready, app, cut, sync, manual, position, x, y = line.split('WINDOW_GL ')[1].split()
        rows = data.setdefault(tag, [])
        t, count, mask, hits, lead, ready, app, cut, sync, manual, position = map(
            int, (t, count, mask, hits, lead, ready, app, cut, sync, manual, position))
        require(re.fullmatch('[0-9a-f]{64}', sha) and t == len(rows)*17, 'frame identity')
        require(0 <= app <= cut <= sync and manual in (0, 1) and lead > 0, 'time')
        require((not rows or count >= rows[-1]['count']) and 0 <= count <= 2 and mask in range(4)
                and mask.bit_count() <= count and hits <= 2, 'receipt or pixels')
        require(position == 1000 + 50*int(tag.split('-')[1]) - int(tag.startswith('late-')), 'media clock')
        rows.append(dict(t=t, count=count, mask=mask, sha=sha, hits=hits, lead=lead, ready=ready,
                         app=app, cut=cut, manual=manual, position=position, x=x, y=y))
    require(set(data) == set(cases()) and all(len(seq) == 11 for seq in data.values()), 'incomplete data')
    return data


def stats(ns):
    if not ns:
        return None
    return [round(sorted(ns)[math.ceil(q*len(ns))-1]/1e6, 4) for q in (.5, .95, 1)]


def compare(gui, worker):
    result, timing = {}, {}
    for tag in cases():
        name = tag.rsplit('-', 1)[0]
        entry = result.setdefault(name, dict(ids=0, hits=0, first_receipt=0, first_visible=0, by_17=0,
                                             matching_images=0, frames=0, first_eligible_ms=[], missed_ids=[]))
        detail = timing.setdefault(name, {'tick_interval': [], 'worker_ready_minus_admission': [], 'gui_append': [],
                                          'worker_append': [], 'worker_first_cut': []})
        a, b = gui[tag], worker[tag]
        require(a[0]['count'] == 2 and a[-1]['mask'] == b[-1]['mask'] == 3, 'incomplete exposure')
        require(b[-1]['ready'] and not a[-1]['ready'], 'worker signal missing or crossed arms')
        require(tag.startswith('known-') or not b[0]['hits'], 'unexpected hint')
        for left, right in zip(a, b, strict=True):
            require(all(left[k] == right[k] for k in ('position', 'manual', 'x', 'y', 't')), 'non-equivalent scene')
            require(left['mask'] | right['mask'] == left['mask'], 'extra pixels')
            if right['count'] == 2:
                require(left['sha'] == right['sha'] and left['mask'] == right['mask'], 'different raster')
            if left['sha'] == right['sha']:
                entry['matching_images'] += 1
            entry['frames'] += 1
        for lane in (1, 2):
            index = next(i for i, row in enumerate(a) if row['mask'] & lane)
            entry['first_eligible_ms'].append(a[index]['t'])
            if b[index]['mask'] & lane:
                entry['first_visible'] += 1
            else:
                entry['missed_ids'].append([tag, lane])
        entry['ids'] += 2
        entry['hits'] += b[0]['hits']
        entry['first_receipt'] += b[0]['count']
        entry['by_17'] += b[1]['count']
        for key, ns in zip(detail, (b[0]['lead'], b[-1]['ready'], a[0]['app'], b[0]['app'], b[0]['cut']), strict=True):
            detail[key].append(ns)
    for name, group in result.items():
        group['ms_median_p95_max'] = {k: stats(values) for k, values in timing[name].items()}
    return result


if __name__ == '__main__':
    arms = [read(Path(path).read_text(encoding='utf-8', errors='replace')) for path in sys.argv[1:]]
    report = compare(*arms)
    known = [v for k, v in report.items() if k.startswith('known-')]
    print(json.dumps(report, indent=2))
    require(sum(g['hits'] for g in known) > 0, 'no observed preparation hit')
    # A window without usable prior data is a real limitation, never a qualified pass.
    sys.exit(3 if any(g['missed_ids'] or g['matching_images'] != g['frames']
                      for g in report.values()) else 0)

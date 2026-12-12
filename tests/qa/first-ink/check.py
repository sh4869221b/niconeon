"""Compare paired fixed-media GL readbacks. A missing free-arm frame is never a quality pass."""
from collections import defaultdict
from pathlib import Path
import json
import re
import sys


def require(condition, message):
    if not condition:
        raise ValueError(message)


def cases():
    for mode in ('ready', 'held', 'free'):
        for first, retry in [(0, 0), (0, 1), (8, 0), (16, 0)]:
            for index in range(8 if mode == 'free' else 1):
                yield f'{mode}-{first}-{retry}-{index}', ([0, 17, 60] if retry else [first, 60])


def read(text):
    rows = defaultdict(dict)
    require('fallback=frame_image' not in text and 'FAIL!' not in text and 'SKIP' not in text and
            '42 passed, 0 failed, 0 skipped' in text, 'QtTest did not pass the entire fixture')
    for line in text.splitlines():
        if 'INK_GL ' not in line:
            continue
        tag, ms, got, mask, sha, append, before, sync, end, manual = line.split('INK_GL ')[1].split()
        ms, got, mask, append, before, sync, end, manual = map(int, (ms, got, mask, append, before, sync, end, manual))
        require(ms not in rows[tag] and re.fullmatch('[0-9a-f]{64}', sha), 'repeated sample or invalid digest')
        require(0 <= append <= before <= sync <= end and manual in (0, 1), 'invalid clock or signal')
        require(got in (0, 2) and mask == (3 if got and ms < 60 else 0), 'lane/receipt mismatch')
        rows[tag][ms] = dict(got=got, mask=mask, sha=sha, before=before, end=end, manual=manual)
    require({tag: list(frames) for tag, frames in rows.items()} == dict(cases()), 'incomplete/extra/reordered frames')
    return rows


def compare(gui, worker):
    result = {}
    empty = set()
    matched = True
    for tag, frames in cases():
        mode, first, retry, _ = tag.split('-')
        for ms in frames:
            a, b = gui[tag][ms], worker[tag][ms]
            require(a['got'] == 2 and b['manual'] == a['manual'], 'GUI failed or unequal sync source')
            if ms == 60:
                require(b['got'] == 2, 'missing final receipt')
                empty.update([a['sha'], b['sha']])
                continue
            if mode != 'free':
                require(b['got'] == (2 if mode == 'ready' else 0), 'positive/negative control ineffective')
            if b['got']:
                require(a['sha'] == b['sha'], 'non-identical visible pixels')
            else:
                empty.add(b['sha'])
        if mode != 'free':
            continue
        key = f'first_{first}_retry_{retry}'
        group = result.setdefault(key, dict(eligible=0, gui_first=0, worker_first=0, worker_ever=0,
                                            late_only=0, recovery=0, over_17ms_at_retry=0))
        counts = [worker[tag][t]['mask'].bit_count() for t in frames[:-1]]
        require(counts == sorted(counts), 'previously present text disappeared early')
        group['eligible'] += 2
        group['gui_first'] += 2
        group['worker_first'] += counts[0]
        group['worker_ever'] += counts[-1]
        group['late_only'] += 2-counts[-1]
        group['recovery'] += counts[-1]-counts[0]
        if retry == '1' and worker[tag][17]['before'] > 17_000_000:
            group['over_17ms_at_retry'] += 1
        matched &= counts[0] == 2
    require(len(empty) == 1, 'unexpected visible residue')
    require(not any(gui[tag][ms]['sha'] in empty for tag, frames in cases() for ms in frames[:-1]),
            'blank GUI oracle')
    return {'first_frame_equivalent_in_sample': matched, 'simulated_media_only': result}


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('check.py gui.log worker.log')
    outcome = compare(*(read(Path(path).read_text(encoding='utf8')) for path in sys.argv[1:]))
    print(json.dumps(outcome, indent=2))
    sys.exit(0 if outcome['first_frame_equivalent_in_sample'] else 3)

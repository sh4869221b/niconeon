"""Accept only strict, matching first grabs. Explain each stage, including failures."""
import argparse
import contextlib
import io
import json
import sys
from pathlib import Path
from xml.etree import ElementTree
import early
import native
from check import require

CASES = ['lead','thread','ascii','other','warm','process','probe','expose','service','landed',
         'known','cold','warmCold','repeatLead','repeatService']
PRIMES = {'ascii','other','warm','process','warmCold'}


def analyze(scene, gui, points, mode):
    require([p[0] for p in points] == list(range(len(points))) and 0 < len(points) < 384, 'clock sequence')
    require(all(len(p) == 6 and p[2] >= 0 and 0 <= p[3] <= 4 for p in points), 'invalid event')
    points = sorted(points, key=lambda p: (p[2], p[0]))
    known = mode not in ('cold','warmCold')
    require(scene['scenario'] == mode and scene['known'] == known and scene['firstSyncs'] == 1, 'identity')
    require(all(scene[k] == gui[k] for k in ('stable','empty','geometry')), 'GUI pixels, binding or positions')
    require(gui['firstMask'] == 15 and gui['first'] == gui['stable'] != gui['empty'], 'bad GUI reference')
    require([entry[0] for entry in scene['geometry']] == list('ABCD'), 'ids')
    require(scene['initialOffer'] == (3 if known and mode != 'known' else 0), 'initial offer')
    require(0 <= scene['hits'] <= scene['grabHits'] <= scene['finalHits'] <= 3, 'hit counts')
    require(known or scene['finalHits'] == 0, 'invented cold hit')
    require(not scene['mismatch'] and not scene['preempt'], 'wrong image or unexpected preempt')

    def rows(name, lane=None, after=0):
        return [p for p in points if p[1] == name and (lane is None or p[3] == lane) and p[2] >= after]

    def only(name, lane=None, after=0):
        values = rows(name,lane,after)
        require(len(values) == 1, f'{name}: expected one, got {len(values)}')
        return values[0][2]

    base = only('primeEnd') if mode in PRIMES or mode == 'thread' else 0
    request = only('previewRequest' if known else 'coldRequest', 1, base)
    if mode in PRIMES:
        require(len(rows('previewRequest')) == 1 + int(known) and
                sum(row[4] for row in rows('cached') if row[2] < base) == 1, 'prime not discarded')
    require(len(rows('threadBegin')) == 1 + int(mode == 'process'), 'worker lifetime')
    require(not rows('coldRequest') if known else not rows('previewRequest', after=base), 'request type')
    anchors = ['admit','atAdmission','appendEnd','grabBegin','grabEnd','stable','done']
    ts = {k:only(k,1) for k in anchors}
    require(list(ts.values()) == sorted(ts.values()), 'GUI stage order')
    require(ts['admit'] == scene['admissionNs'] and ts['grabBegin'] == scene['beforeGrabNs'] and
            all(ts[k]-ts['admit'] == scene[val] for k,val in [('appendEnd','appendNs'),
                ('grabEnd','firstGrabNs'),('stable','stableCheckNs')]), 'mixed origins')
    sync, = [p for p in rows('syncBegin') if ts['grabBegin'] <= p[2] <= ts['grabEnd']]
    syncend, = [p for p in rows('syncEnd') if p[4] == sync[4]]
    require(sync[2] <= syncend[2] <= ts['grabEnd'], 'sync outside grab')
    for name in ['submitLock','submitAcquired','enqueue','dequeueLocked','outsideLock',
                 'publishLock','publishAcquired','releaseBefore','releaseAfter','unlocked','acquired','receipt']:
        ts[name] = only(name,after=base)
    ts.update(request=request,sync=sync[2],syncEnd=syncend[2])
    for name in ['dequeueLocked','outsideLock','publishLock','publishAcquired','releaseBefore',
                 'releaseAfter','unlocked','threadBegin','recipe','paintBegin','paintEnd']:
        require(all(row[3] == 2 for row in rows(name)),name+' worker lane')
    for name in ['previewRequest','coldRequest','submitLock','submitAcquired','enqueue','acquired','claimLock',
                 'claimAttempt','handoff','pollBegin','pollEnd','tryFailed','afterAnimating']:
        require(all(row[3] == 1 for row in rows(name)),name+' GUI lane')
    require(len(rows('claimLock',after=base)) >= 1 and len(rows('claimAttempt',after=base)) >= 1, 'missing claim')
    path = [r for r in points if r[2] >= base and r[1] in ('claimLock','tryFailed','claimAttempt','acquired')]
    ok = next(i for i,row in enumerate(path) if row[1]=='acquired')
    require(ok >= 2 and [row[1] for row in path[ok-2:ok]] == ['claimLock','claimAttempt'] and
            path[ok-2][4] == path[ok-1][4] and path[ok-1][4] in (0,1),'claim path')
    polls = rows('pollBegin')
    require(len(polls)==len(rows('pollEnd')), 'split readiness observation')
    for before,after in zip(polls,rows('pollEnd')):
        require(ts['admit'] <= before[2] <= after[2] <= ts['grabEnd'] and after[4] in (0,1),'GUI poll')
    sequence = [ts[k] for k in ['request','submitLock','submitAcquired','enqueue','dequeueLocked','outsideLock',
                                 'publishLock','publishAcquired','releaseBefore','releaseAfter','unlocked']]
    require(sequence == sorted(sequence), 'worker ordering')
    # The acquire can occur between the release brackets, even before the trailing mark.
    require(ts['releaseBefore'] <= ts['acquired'] <= ts['receipt'] <= ts['stable'], 'ownership')
    require(rows('receipt')[0][4] == 3 and len(rows('handoff')) == 3 and
            all(ts['acquired'] <= r[2] <= ts['receipt'] for r in rows('handoff')), 'lost/repeated handoff')
    require(rows('releaseBefore',after=base)[0][4] == 3, 'incomplete publication')
    require(ts['request'] < ts['admit'] if known else ts['request'] >= ts['admit'], 'lead')
    if mode == 'expose':
        require(request < only('show') < only('blank') < only('schedule'), 'no independent overlap')
    if mode == 'service':
        for name,lane in [('timerTick',1),('serviceTick',4),('delivered',1)]:
            require([p[4] for p in rows(name,lane)] == [950,1000,1050], name)
    data = {'stage_ns':ts, 'worker':[], 'gui':[]}
    for lane, label in [(1,'gui'),(2,'worker')]:
        stages = ['metricsBegin','advanceBegin','advanceEnd']
        if lane == 2:
            stages = (['recipe'] + stages if known else ['recipe']) + ['sized','paintBegin','paintEnd']
        orders = {name:rows(name,lane,base) for name in stages}
        require(all([r[4] for r in values] == [1,2,3] for values in orders.values()), label+' recipe accounting')
        for i in range(3):
            ev = {name:events[i] for name,events in orders.items()}
            times = [r[2] for r in ev.values()]
            require(times == sorted(times),label+' out of order')
            if lane == 2:
                require(ts['outsideLock'] <= times[0] <= times[-1] <= ts['publishLock'], 'lock scope')
            else:
                require(ts['admit'] <= times[0] <= times[-1] <= ts['appendEnd'], 'GUI owner')
            item = {name:r[2] for name,r in ev.items()}
            for start,end in [('advanceBegin','advanceEnd'),('paintBegin','paintEnd')]:
                if start in ev:
                    require(0 <= ev[start][5] <= ev[end][5], 'thread CPU sample')
                    item[start[:-5]+'CpuNs'] = ev[end][5] - ev[start][5]
            data[label].append(item)
    first = data['worker'][0]
    first_paint = first['paintEnd']
    data['first_paint_by_sync'] = first_paint < ts['sync']
    data['all_painted_by_sync'] = data['worker'][-1]['paintEnd'] < ts['sync']
    data['published_by_sync'] = ('yes' if ts['releaseAfter'] < ts['sync'] else
                                 'no' if ts['releaseBefore'] > ts['sync'] else 'overlap')
    data['by_sync_receipt'] = ts['receipt'] <= ts['syncEnd']
    data['receipt_phase'] = ('before' if ts['receipt'] < ts['sync'] else
                             'inside' if data['by_sync_receipt'] else 'after')
    data['successful_claim'] = dict(lock_ns=path[ok-2][2], attempt_ns=path[ok-1][2],
                                     from_queued_wake=bool(path[ok-1][4]))
    data['gui_polls'] = [[a[2],b[2],bool(b[4])] for a,b in zip(polls,rows('pollEnd'))]
    data['after_animating_ns'] = [p[2] for p in rows('afterAnimating')]
    data['try_failed_ns'] = [p[2] for p in rows('tryFailed',after=base)]
    if mode == 'probe':
        start,end = only('lookupBegin',3),only('lookupEnd',3)
        data['lookup'] = dict(start_ns=start,elapsed_ns=end-start,
                 post_ns=only('postLookupEnd')-only('postLookupBegin'),
                 overlaps_first_advance=first['advanceBegin'] < start < first['advanceEnd'])
    if mode == 'service':
        data['timer_ns'] = [p[2] for p in rows('timerTick')]
        data['service_ns'] = [p[2] for p in rows('serviceTick')]
        data['delivered_ns'] = [p[2] for p in rows('delivered')]
    data['firstEqual'] = (scene['firstMask'] == 15 and scene['first'] == gui['first']
                          and data['by_sync_receipt'] and (not known or scene['grabHits'] == 3))
    data['scene'] = scene
    data['prime_ns'] = base - only('primeBegin') if base else 0
    return data


def run(folder,hosted):
    early.regressions(folder)
    with contextlib.redirect_stdout(io.StringIO()):
        status = native.run(folder,hosted)
    raw = json.loads((folder/'native.json').read_bytes())
    failures = list(raw['failures'])
    report = {'device':raw['device'], 'nativeFailures':raw['failures'], 'strictFailures':failures,
              'cases':{},'invalid':{}}
    for label in CASES:
        try:
            mode = {'repeatLead':'lead','repeatService':'service'}.get(label,label)
            log_name = 'live-service-worker' if label=='service' else label+'-worker'
            text,device = native.load(folder,log_name,1,hosted)
            require(device == raw['device'], 'different rendering device')
            scene, = native.rows(text,'NATIVE_SCENE')
            ref = raw['known' if mode not in ('cold','warmCold') else 'cold']['gui']
            data = analyze(scene, ref, native.rows(text,'USE_TRACE'), mode)
            report['cases'][label] = data
            if not data['firstEqual']:
                failures.append(label)
            t = data['stage_ns']
            print(label, 'firstMask',scene['firstMask'], 'leadUs',(t['admit']-t['request'])//1000,
                  'firstAdvanceUs', (data['worker'][0]['advanceEnd']-data['worker'][0]['advanceBegin'])//1000
                  if scene['known'] else None, 'paint1_to_sync_us',(t['sync']-data['worker'][0]['paintEnd'])//1000,
                  'release_to_sync_us',(t['sync']-t['releaseAfter'])//1000)
        except (KeyError, ValueError, IndexError, OSError, TypeError, ElementTree.ParseError) as exc:
            report['invalid'][label] = str(exc)
    (folder/'first-use-results.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
    print('FIRST_USE_INVALID',report['invalid'],'FIRST_USE_STRICT', failures)
    if report['invalid']:
        return 2
    return 3 if failures or status else 0


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('folder',type=Path)
    p.add_argument('--hosted',action='store_true')
    args = p.parse_args()
    sys.exit(run(args.folder,args.hosted))

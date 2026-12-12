"""Join GUI and worker events to the synchronization cut and actual atlas draw.
Indices are one-based GUI event ordinals; zero means no preceding event.
"""
from bisect import bisect_right
from collections import Counter, defaultdict
from math import ceil
from struct import pack, unpack


def require(ok, message):
    if not ok:
        raise ValueError(message)


def stats(us):
    ms = sorted(t / 1000 for t in us)
    return {"n":len(ms), "ms_p50_p95_p99_max":[ms[ceil(p*len(ms))-1] for p in (.5,.95,.99,1)] if ms else []}


def gaps(times):
    return stats([b-a for a,b in zip(times,times[1:])])


def f32(x):
    return unpack("f",pack("f",x))[0]


def positions(row, cut):
    coords = {}
    for key,x,y,vx,vy,visible in cut[9]:
        require(key not in coords, "Repeated GL ID within a swap")
        require((f32(x),f32(y)) == (vx,vy), "Snapshot and submitted buffer disagree")
        coords[key] = (x,y,vx,vy,visible)
    require(len(coords)==row[6] and sum(p[4] for p in coords.values())==row[7], "Draw accounting")
    anchor = min((k for k,v in coords.items() if v[4]), default="")
    require(anchor == row[8] and (not anchor or coords[anchor][0]==row[9]), "Anchor mismatch")
    return coords


def movement(previous, current):
    common = [key for key in previous.keys() & current.keys() if previous[key][4] and current[key][4]]
    if not common:
        return "no_common_bounds"
    if any(previous[k][2:4]!=current[k][2:4] for k in common):
        return "moved"
    if any(previous[k][:2]!=current[k][:2] for k in common):
        return "float_quantized"
    return "unchanged"


def pending_stage(sync, ack):
    if not ack:
        return "unobserved_reply"
    enter,done = ack[4:6]
    if sync in (enter,done):
        return "worker_timestamp_tie"
    if sync < enter:
        return "worker_not_started"
    if sync < done:
        return "worker_running"
    return "worker_done_before_gui_ack"


def analyze(data, start):
    rows, cuts = data["frames"],data["cuts"]
    require(not data["event_overflow"] and not data["overflow"] and not data["orphan"], "Observer loss")
    require(len(rows)==len(cuts), "Missing cut")
    gui = [None]+data["gui"]
    by = defaultdict(list)
    require(len(set(data["admitted"]))==len(data["admitted"])==36 and
            set(data["admitted"])==set(data["submitted"]), "Admission/GL mismatch")
    submits,acks,notices,published = {},{},{},{}
    arm = data.get("arm", "control")
    require(arm in {"control","phase","direct","ready"}, "Unknown arm")
    receipts={}
    failed=set()
    committed={}
    adopted=Counter()
    end = start + 10_000_000
    def inside(ts):
        return start <= ts < end
    def latest(kind, cut):
        events = by[kind]
        n = bisect_right(events,cut)
        return events[n-1] if n else 0

    active = False
    worker_times = defaultdict(list)
    counts = Counter()
    intervals = Counter()
    last = 0
    for i,(t,kind,a,b,c,d) in enumerate(gui[1:],1):
        require(i==1 or t>=gui[i-1][0], "GUI order")
        by[kind].append(i)
        if inside(t):
            counts[kind]+=1
            if kind=="tick":
                intervals[b]+=1
            if kind=="commit":
                counts["rejected_changed_rows"]+=c-b
            if kind=="phase_cost":
                worker_times["gui_before_sync_work"].append(a)
            if kind=="submit":
                counts["submitted_elapsed_ms"]+=b
        if kind=="receipt":
            require(arm=="ready" and active==a and a not in receipts and b in (0,1)
                    and gui[submits[a]][0]<=c<=t, "Invalid motion receipt")
            receipts[a]=i
            if inside(t):
                counts["taken_before_sync" if b else "taken_by_wake"]+=1
                worker_times["before_release_to_take"].append(t-c)
        if kind=="submit":
            require(a not in submits and not active, "Overlapping motion request")
            submits[a]=i
            active=a
        elif kind=="failed":
            require(active==a, "Unknown enqueue failure")
            failed.add(a)
            active=False
        elif kind=="ack":
            require(active==a and gui[submits[a]][0]<=c<=d<=t, "Worker chronology")
            if arm=="ready":
                require(a in receipts and receipts[a]==i-1 and d<=gui[receipts[a]][4], "Missing unique motion receipt")
            acks[a]=i
            active=False
            if inside(t):
                worker_times["request_to_start"].append(c-gui[submits[a]][0])
                worker_times["compute"].append(d-c)
                worker_times["finish_to_ack"].append(t-d)
        elif kind=="commit" or kind=="stale":
            require(a in acks and (gui[acks[a]][3]==a)==(kind=="commit"), "Unexpected acknowledgement")
            if kind=="commit":
                require(0<=d<2**36 and bin(d).count("1")==b<=c, "Bad accepted ID mask")
                committed[a]=d
                if inside(t):
                    adopted.update(key for bit,key in enumerate(data["admitted"]) if d & (1 << bit))
        elif kind=="publish":
            require(not a or a in committed, "Unknown publication source")
            published[i]=a
            if a and inside(t):
                counts["worker_publish"]+=1
                worker_times["ack_to_publish"].append(t-gui[acks[a]][0])
        elif kind=="notify":
            require(b in published and b == latest("publish",i) and a not in notices, "Notification source")
            notices[a]=i
        elif kind=="bind":
            require(len(by["bind"])==1, "G1 supports one continuous binding")
            last=a
        elif kind=="update":
            require(a==last+1 and a in notices and b==latest("publish",i), "Non-FIFO or missing notification")
            if arm in ("direct","ready"):
                require(notices[a]+1 == i, "Unexpected deferred item notification")
            last=a
            if inside(t):
                counts["notifications_overtaken_before_update"]+=gui[notices[a]][3]!=b
                counts["image_notifications"]+=gui[notices[a]][4]
                worker_times["notify_to_update"].append(t-gui[notices[a]][0])
    require(len(by["bind"])==1 and counts["submit"] and counts["ack"], "Missing worker stream")
    for i in by["submit"]:
        if inside(gui[i][0]):
            require(gui[i][2] in acks or gui[i][2] in failed, "Truncated motion trace")

    def classify(sync, cut, prev_cut, pub):
        if sync < 0:
            return "no_qt_sync"
        newest = latest("publish",cut)
        if newest > pub:
            if latest("update",cut)>newest:
                return "requested_but_no_paint"
            if latest("notify",cut)>newest:
                return "published_waiting_update"
            return "published_no_notification"
        req = latest("submit",cut)
        if req and req > max(latest("ack",cut),latest("failed",cut)):
            # A job started on this animation pulse is for the next frame:
            # it was never available to this pulse's GUI handoff.
            pulse = latest("animate",cut)
            if arm!="control" and req>pulse>prev_cut:
                return "next_frame_request"
            if arm=="ready" and latest("pull_empty",cut)>max(req,prev_cut):
                return "not_ready_at_pull"
            ack = acks.get(gui[req][2])
            return pending_stage(sync,gui[ack] if ack else None)
        if latest("failed",cut)>prev_cut:
            return "enqueue_failure"
        if latest("stale",cut)>prev_cut:
            return "stale_ack"
        if latest("commit",cut)>prev_cut:
            return "commit_no_publication"
        if latest("busy",cut)>prev_cut:
            return "busy_tick"
        if latest("tick",cut)>prev_cut:
            return "tick_without_request"
        return "no_tick_between_syncs"

    previous = {}
    prev_cut = prev_pub = 0
    prev_key = prev_anchor = None
    repeats,all_motion,new_motion,coincidence = Counter(),Counter(),Counter(),Counter()
    tick_hist, pub_hist, repeat_ticks = Counter(),Counter(),Counter()
    move_times, sync_times, change_times = [],[],[]
    first_drawn, actual_ids = set(), set()
    bits = {key: 1<<i for i,key in enumerate(data["admitted"])}
    visible_repeats = Counter()
    visible_with_new_video = Counter()
    fresh_coverage = defaultdict(Counter)
    worker_publications = [p for p,source in published.items() if source]
    examples = defaultdict(list)
    for index,(r,z) in enumerate(zip(rows,cuts)):
        sync,after,cut,post,nsync,paint,npaint,consumer,pub,_ = z
        swap = r[11]
        measure = inside(swap)
        current = positions(r,z)
        require(all(k in bits for k in current), "Unexpected actual draw ID")
        actual_ids.update(current)
        key = (consumer,r[5])
        if nsync:
            require(nsync==1 and r[0]<=sync<=after<=swap and prev_cut<=cut==post<len(gui), "Invalid sync boundary")
            require((not cut or gui[cut][0]<=sync) and (cut==len(gui)-1 or gui[cut+1][0]>=after), "GUI advanced during sync")
            if measure:
                sync_times.append(sync)
                tick_hist[bisect_right(by["tick"],cut)-bisect_right(by["tick"],prev_cut)]+=1
                pub_hist[bisect_right(by["publish"],cut)-bisect_right(by["publish"],prev_cut)]+=1
        if npaint:
            require(nsync and npaint==1 and sync<=paint<=after,"Unmatched paint")
        if npaint and pub:
            require(pub==latest("publish",cut), "Paint did not adopt latest publication")
        if not current:
            if measure:
                counts["no_atlas_draw"]+=1
            previous,prev_anchor,prev_key = {},None,None
            if nsync:
                prev_cut=cut
            continue
        require(pub in published and consumer and r[4]<=swap, "Unmatched GL submission")

        same = key==prev_key
        if same:
            require(not npaint and pub==prev_pub and current==previous, "Same node sequence with different data")
        elif prev_key is not None:
            require(npaint, "Node advanced outside observed sync")
        if measure:
            counts["atlas_draw"]+=1
            if npaint:
                counts["node_paint"]+=1
            outcome = movement(previous,current)
            all_motion[outcome]+=1
            if outcome=="moved":
                move_times.append(swap)
            if not same:
                new_motion[outcome]+=1
                change_times.append(swap)
            old_motion = bool(prev_anchor and prev_anchor[0]==r[8] and prev_anchor[1]!=r[9])
            if outcome=="moved" and not old_motion:
                counts["motion_hidden_by_anchor"]+=1
            if not same and pub==prev_pub:
                counts["repaint_same_publication"]+=1
            if pub not in first_drawn:
                worker_times["publish_to_first_swap"].append(swap-gui[pub][0])
                if published[pub]:
                    worker_times["request_to_first_swap"].append(swap-gui[submits[published[pub]]][0])
            if r[1]>=0 and r[2]>=0 and r[3]==0 and r[2]&7==1:
                counts["new_video_"+outcome]+=1
            if same:
                stage=classify(sync,cut,prev_cut,pub)
                repeats[stage]+=1
                new_video = r[1]>=0 and r[2]>=0 and r[3]==0 and r[2]&7==1
                if new_video:
                    coincidence[stage]+=1
                # Re-submitting a node without any in-bounds instances cannot
                # explain repeated visible positions. Keep that denominator separate.
                if outcome=="unchanged":
                    visible_repeats[stage]+=1
                    if new_video:
                        visible_with_new_video[stage]+=1
                    visible_mask = sum(bits[k] for k,v in current.items() if v[4])
                    lo,hi = bisect_right(worker_publications,pub),bisect_right(worker_publications,cut)
                    adopted_mask = 0
                    for p in worker_publications[lo:hi]:
                        adopted_mask |= committed[published[p]]
                    if not nsync:
                        state = "no_cut"
                    elif hi<=lo:
                        state = "no_later_motion_publication"
                    elif not adopted_mask & visible_mask:
                        state = "none_of_these_ids_committed"
                    elif visible_mask & adopted_mask == visible_mask:
                        state = "all_these_ids_committed"
                    else:
                        state = "some_of_these_ids_committed"
                    fresh_coverage[stage][state]+=1
                if nsync:
                    tick_count=bisect_right(by["tick"],cut)-bisect_right(by["tick"],prev_cut)
                    repeat_ticks[tick_count]+=1
                if len(examples[stage])<2:
                    examples[stage].append([index,swap,sync,cut,pub,latest("publish",cut),latest("submit",cut),
                                            latest("ack",cut),latest("update",cut)])
        first_drawn.add(pub)
        if nsync:
            prev_cut=cut
        prev_pub,prev_key,previous,prev_anchor=pub,key,current,(r[8],r[9])

    if arm!="control":
        require(counts["phase_cost"] and counts["maintenance"], "Inactive GUI phase arm")
    if arm=="ready":
        require(len(receipts)==len(acks), "Receipt/ack mismatch")
    require(actual_ids==set(data["submitted"]), "Missing actual GL position rows")
    require(sum(repeats.values())+sum(new_motion.values())==counts["atlas_draw"], "Draw partition")
    for pub,source in published.items():
        if source and inside(gui[pub][0]) and pub not in first_drawn:
            counts["worker_publication_not_drawn_directly"]+=1
    return dict(gui_and_draw_counts=counts,accepted_motion_commits_per_id=adopted, configured_timer_ms=intervals,
                interval_stats={k:gaps([gui[i][0] for i in by[k] if inside(gui[i][0])]) for k in
                                ("tick","submit","ack","publish","notify","update","animate","poll","append","fallback","maintenance")}
                | {"qt_sync":gaps(sync_times),"new_node_swap":gaps(change_times),"common_motion_swap":gaps(move_times)},
                pipeline={k:stats(v) for k,v in worker_times.items()},
                ticks_between_syncs=tick_hist,publications_between_syncs=pub_hist,retained_ticks=repeat_ticks,
                all_draw_ids=len(actual_ids),retained_common_unchanged=visible_repeats,
                retained_common_new_video=visible_with_new_video, later_motion_commits=fresh_coverage,
                retained_stage=repeats,retained_with_new_video=coincidence,common_bounds=all_motion,
                common_on_new_sequence=new_motion,examples=examples)

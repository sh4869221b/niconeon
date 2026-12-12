"""Decompose startup at the original 1 s target and the actual feed trigger."""


def first(events, names, after=0):
    for item in events:
        if item[0] in names and item[1] >= after:
            return item
    raise ValueError(f"missing startup event {names}")


def origin(polls, target):
    left = [e for e in polls if e[2] < target]
    right = [e for e in polls if e[2] >= target]
    if not left or not right:
        raise ValueError("no bracketing time-pos samples")
    _, t0, pos0, _ = left[-1]
    _, t1, pos1, _ = right[0]
    if t0 >= t1 or pos0 >= pos1:
        raise ValueError("invalid feed bracket")
    estimate = t0 + (t1 - t0) * (target - pos0) / (pos1 - pos0)
    return t0, t1, round(estimate)


def entry(row):
    if row["entry_overflow"] or row["feed_start_ms"] != 1000:
        raise ValueError("invalid entry trace")
    gui = row["entry_gui"]
    polls = [e for e in gui if e[0] == "poll"]
    _, trigger, trigger_position, _ = first(gui, {"trigger"})
    begin = first(gui, {"append_begin"}, trigger)[1]
    end = first(gui, {"append_end"}, begin)[1]
    tick = first(gui, {"tick", "busy_tick"}, end)
    moved = first(gui, {"moved"}, tick[1])[1]
    crossed = first(gui, {"crossed"}, moved)[1]
    render = row["entry_render"]
    _, draw, cached, frame = first(render, {"draw"}, crossed)
    swap = first(render, {"swap"}, draw)
    if frame != swap[3] or cached != row["first_draw_media_ms"]:
        raise ValueError("inconsistent draw/swap association")
    sample = next((p for p in polls if p[2] == cached), None)
    if sample is None:
        raise ValueError("missing sampled draw position")
    t0, t1, estimate = origin(polls, row["feed_start_ms"])
    timing = {
        "cached_media_ms": cached, "trigger_media_ms": trigger_position,
        "poll_gap_at_target_us": t1 - t0, "cache_age_at_draw_us": draw - sample[1],
        "target_to_trigger_est_us": trigger - estimate,
        "target_to_draw_est_us": draw - estimate,
        "trigger_to_draw_us": draw - trigger, "trigger_to_swap_us": swap[1] - trigger,
        "list_build_us": begin - trigger, "append_us": end - begin,
        "end_to_tick_us": tick[1] - end, "first_tick_busy": tick[0] == "busy_tick",
        "first_tick_step_ms": tick[2], "tick_to_first_move_us": moved - tick[1],
        "move_to_crossing_us": crossed - moved, "crossing_to_draw_us": draw - crossed,
        "draw_to_swap_us": swap[1] - draw, "first_gl_id": first(render, {"first_id"})[2],
        "ticks_before_crossing": sum(e[0] in ("tick", "busy_tick") and trigger <= e[1] <= crossed for e in gui),
    }
    local = any(e[0] == "local" and trigger <= e[1] <= moved for e in gui)
    timing["first_move_path"] = "local" if local else "worker"
    if not local:
        send = first(gui, {"send"}, trigger)
        worker = [e for e in row["entry_worker"] if e[3] == send[3]]
        work = first(worker, {"worker"}, send[1])
        reply = first(worker, {"reply"}, work[1])
        receipt = first([e for e in gui if e[3] == send[3]], {"receipt"}, reply[1])
        if receipt[1] > moved:
            raise ValueError("worker receipt arrived after movement")
        timing.update({"tick_to_send_us": send[1] - tick[1],
                       "send_to_work_us": work[1] - send[1],
                       "worker_duration_us": reply[1] - work[1],
                       "reply_to_gui_us": receipt[1] - reply[1],
                       "gui_apply_us": moved - receipt[1]})
    return timing

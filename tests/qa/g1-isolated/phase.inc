void DanmakuController::qaConsume(bool atSync) {
    auto result = m_qaInbox.take();
    if (!result.frame) {
        cadence::note(atSync ? "pull_empty" : "wake_empty");
        return;
    }
    if (!m_workerBusy)
        qFatal("Unexpected motion receipt");
    cadence::note("receipt", result.frame->seq, atSync, result.beforeReleaseUs);
    handleWorkerFrame(std::move(result.frame));
}

void DanmakuController::qaResetClock() {
    if (!cadence::phaseClock)
        return;
    m_qaClock.reset(cadence::now());
    m_workerAccumulatedElapsedMs = 0;
}

void DanmakuController::qaBeforeSync() {
    if (!cadence::phaseClock || !m_workerEnabled || !m_updateWorker)
        return;
    if (QThread::currentThread() != thread())
        qFatal("Invalid phase owner");
    const qint64 start = cadence::now();
    if (cadence::collectReady && m_workerBusy)
        qaConsume(true);
    qaMotion(start, false);
    cadence::note("phase_cost", cadence::now() - start);
}

void DanmakuController::qaMotion(qint64 stamp, bool timer) {
    // Paused fades and culling keep the ordinary maintenance path. No
    // second sampling of elapsed time when Qt redraws a paused scene.
    if (m_playbackPaused || activeItemCount() == 0)
        return;
    // When busy leave the last submitted timestamp and phase untouched.
    // The first free pulse consumes that time once, with the existing cap.
    auto proposed = m_qaClock;
    const int elapsed = proposed.sample(stamp, m_targetFps, timer);
    if (elapsed == 0) {
        if (!timer)
            cadence::note("phase_early");
        return;
    }
    if (m_workerBusy) {
        cadence::note("busy", m_workerSeq, timer);
        return;
    }
    m_qaClock = proposed;
    cadence::note("tick", elapsed, m_frameTimer.interval(), 0, activeItemCount());
    if (timer)
        cadence::note("fallback");
    scheduleWorkerFrame(std::min(elapsed, int(kWorkerElapsedCapMs)), QDateTime::currentMSecsSinceEpoch());
}

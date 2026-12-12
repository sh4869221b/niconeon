#pragma once

#include "Cadence.hpp"
#include "danmaku/DanmakuSoAState.hpp"
#include <QObject>
#include <QThread>
#include <algorithm>
#include <atomic>
#include <functional>
#include <limits>
#include <utility>

namespace cadence {
// Set once before creating the application controller. Only GUI code reads these.
inline bool phaseClock = false;
inline bool immediateItem = false;
inline bool collectReady = false;

inline void selectArm(const QByteArray &arm) {
    if (arm != "control" && arm != "phase" && arm != "direct" && arm != "ready")
        qFatal("Unknown G1 phase arm");
    phaseClock = arm != "control";
    immediateItem = arm == "direct" || arm == "ready";
    collectReady = arm == "ready";
}

// One animation pulse is one opportunity, never a loop of catch-up requests.
// Deadlines are in microseconds * fps. Carry the fractional cadence through
// jitter, allow up to half a period of phase error, and discard old deadlines.
// Integration always uses actual elapsed time with a sub-ms remainder.
struct PhaseClock {
    qint64 last = 0, deadline = 0, remainder = 0;
    void reset(qint64 t) {
        last = t;
        deadline = 0;
        remainder = 0;
    }
    int sample(qint64 t, int fps, bool timer) {
        constexpr qint64 period = 1'000'000;
        if (!last) {
            reset(t);
            return 0;
        }
        const auto dt = t - last;
        if (dt < 1000 || dt * fps < (timer ? 2 * period : period / 2))
            return 0;
        if (deadline && t * fps < deadline - period / 2)
            return 0;
        deadline = !deadline || t * fps > deadline + period / 2 ? t * fps + period : deadline + period;
        last = t;
        const qint64 us = dt + remainder;
        remainder = us % 1000;
        return int(std::min<qint64>(us / 1000, std::numeric_limits<int>::max()));
    }
};

// Single producer (the actual simulation thread), single consumer (GUI).
// The prior queued frame connection is replaced, not duplicated. m_workerBusy
// stays true until the GUI consumes this exact payload. Only one notification
// can be queued; it carries no frame pointer and never clears busy by itself.
class ReadyInbox final : public QObject {
  public:
    struct Result {
        DanmakuWorkerFramePtr frame;
        qint64 beforeReleaseUs = 0;
    };
    std::function<void()> onWake;
    void publish(DanmakuWorkerFramePtr frame) {
        if (!frame || full.load())
            qFatal("Motion single-flight violation");
        slot = {std::move(frame), now()};
        full.store(true);
        if (!posted.exchange(true)) {
            if (!QMetaObject::invokeMethod(
                    this,
                    [this] {
                        posted.store(false);
                        onWake();
                    },
                    Qt::QueuedConnection))
                qFatal("Motion wake failed");
        }
    }
    Result take() {
        if (thread() != QThread::currentThread())
            qFatal("Non-GUI motion receiver");
        if (!full.load())
            return {};
        Result result = std::move(slot);
        full.store(false);
        return result;
    }
    bool pendingWake() const {
        return posted.load();
    }

  private:
    // Sequential consistency also orders the two-flag wake/consume handshake.
    static_assert(std::atomic<bool>::is_always_lock_free);
    std::atomic<bool> full{false}, posted{false};
    Result slot;
};
} // namespace cadence

#pragma once

#include "danmaku/timing.hpp"
#include <QtCore/qglobal.h>
#include <array>
#include <atomic>
#include <semaphore>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

// One fresh process per experiment. All times are integer ns from the
// same steady_clock origin, including both sides of the result handoff.
namespace InkUse {
struct Point {
    const char *name = nullptr;
    qint64 ns = -1, cpu = -1;
    int lane = 0, index = 0;
    std::atomic_bool ready{false};
};
inline std::array<Point, 384> points;
inline std::atomic_uint tail{0};
inline std::atomic<qint64> epoch{0};
inline thread_local int lane = 0; // 1 GUI, 2 paint, 3 observer, 4 service
inline thread_local int key = 0;
inline std::binary_semaphore entered{0};
inline std::atomic_bool probe{false};
inline std::atomic_int runs{0};
inline int nextTick = 0; // GUI test clock, armed only after a real service open
inline qint64 cpu() {
#ifdef Q_OS_WIN
    FILETIME create, exit, kernel, user;
    if (GetThreadTimes(GetCurrentThread(), &create, &exit, &kernel, &user)) {
        const auto ticks = [](FILETIME x) { return (qint64(x.dwHighDateTime) << 32) + x.dwLowDateTime; };
        return (ticks(kernel) + ticks(user)) * 100;
    }
#endif
    return -1;
}
inline qint64 mark(const char *name, int index = -1, bool sampleCpu = false) {
    const auto origin = epoch.load(std::memory_order_acquire);
    if (!origin)
        return 0;
    const auto n = EarlyClock::ns();
    const unsigned i = tail.fetch_add(1, std::memory_order_relaxed);
    if (i < points.size()) {
        auto &p = points[i];
        p.name = name;
        p.ns = n - origin;
        p.cpu = sampleCpu ? cpu() : -1;
        p.lane = lane;
        p.index = index < 0 ? key : index;
        p.ready.store(true, std::memory_order_release);
    }
    return n;
}
} // namespace InkUse
namespace InkUse {
// GUI-only. Latches taken in the append method, including the service arm.
inline qint64 admit = 0, appendEnd = 0;
inline int ready = 0;
inline bool busy = false, published = false;
}
namespace InkUse {
// GUI reads and writes only, limited to the first admission-through-grab.
inline bool observing = false;
}

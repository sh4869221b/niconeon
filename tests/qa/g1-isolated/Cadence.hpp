#pragma once
#include <QMutex>
#include <QVector>
#include <QSet>
#include <QString>
#include <chrono>
#include <atomic>
#include <array>
namespace cadence {
inline qint64 now() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
// Single GUI writer. Record a release/acquire cut at each Qt scene-graph sync.
// Expensive conversions to JSON occur on the GUI thread only after the window.
struct Event {
    qint64 stamp;
    const char *kind;
    qint64 a, b, c, d;
};
inline std::array<Event, 32768> events{};
inline std::atomic<int> fence{0};
inline int eventOverflow = 0;
inline qint64 lastPub = 0, motionSource = 0, notices = 0, handled = 0;
inline int note(const char *kind, qint64 a=0, qint64 b=0, qint64 c=0, qint64 d=0) {
    int n = fence.load(std::memory_order_relaxed);
    if (n >= int(events.size())) { ++eventOverflow; return 0; }
    events[n] = {now(),kind,a,b,c,d};
    fence.store(n+1, std::memory_order_release);
    return n+1;
}
struct Position {
    QString id;
    double x, y;
    float vx, vy;
    bool inBounds;
};
struct Row {
    qint64 syncBegin = 0, syncEnd = 0, paint = 0, pub = 0, consumer = 0;
    int cut = 0, afterCut = 0, syncs = 0, paints = 0;
    QVector<Position> positions;
    qint64 begin = 0, video = 0, overlay = 0, rendered = 0, swap = 0;
    int flags = -1, status = -1, quads = 0, visibleBounds = 0;
    quint64 sequence = 0;
    double anchor = 0;
    QString id;
};
extern thread_local Row row;
extern thread_local QSet<QString> cohort;
extern thread_local QString gpu;
inline QVector<Row> unswapped;
inline QVector<QString> admitted;
inline QMutex lock;
inline QVector<Row> rows;
inline QSet<QString> submitted;
inline QString renderer;
inline int orphan = 0, overflow = 0;
inline void begin() {
    if (row.begin && !row.swap) {
        QMutexLocker guard(&lock);
        ++orphan;
        if (unswapped.size()<32) unswapped.append(row);
    }
    cohort.clear();
    row = {};
    row.begin = now();
}
inline void swap() {
    row.swap = now();
    QMutexLocker guard(&lock);
    if (!row.begin || !row.rendered) ++orphan;
    if (rows.size() >= 8192) ++overflow;
    else rows.append(row);
    submitted.unite(cohort);
    cohort.clear();
    renderer = gpu;
    row = {};
}
} // namespace cadence

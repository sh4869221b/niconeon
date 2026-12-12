#pragma once
#include <QMutex>
#include <QVector>
#include <QSet>
#include <QString>
#include <chrono>
namespace cadence {
inline qint64 now() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
struct Row {
    qint64 begin = 0, video = 0, overlay = 0, rendered = 0, swap = 0;
    int flags = -1, status = -1, quads = 0, visibleBounds = 0;
    quint64 sequence = 0;
    double anchor = 0;
    QString id;
};
inline thread_local Row row;
inline thread_local QSet<QString> cohort;
inline thread_local QString gpu;
inline thread_local int missed = 0;
inline QMutex lock;
inline QVector<Row> rows;
inline QSet<QString> submitted;
inline QString renderer;
inline int orphan = 0, overflow = 0;
inline void begin() {
    if (row.begin && !row.swap) ++missed;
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
    orphan += missed;
    missed = 0;
    row = {};
}
} // namespace cadence

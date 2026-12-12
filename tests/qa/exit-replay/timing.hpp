#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QThread>
#include <chrono>

namespace stats {
inline qint64 now() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
inline QThread *gui = nullptr;
inline qint64 submitted = 0, published = 0;
struct Samples {
    QVector<qint64> ns;
    void add(qint64 start) {
        if (ns.size() >= 65536)
            qFatal("measurement overflow");
        ns.append(now() - start);
    }
    QJsonArray json() const {
        QJsonArray a;
        for (auto v : ns)
            a.append(v);
        return a;
    }
};
inline Samples schedule, guiPaint, workerPaint, queue, adopt, claim, barrier;
struct Span {
    Samples &target;
    qint64 start = now();
    ~Span() {
        target.add(start);
    }
};
inline QJsonObject report() {
    return {{"schedule", schedule.json()},  {"guiPaint", guiPaint.json()},    {"workerPaint", workerPaint.json()},
            {"queue", queue.json()},        {"publishToClaim", adopt.json()}, {"guiClaim", claim.json()},
            {"testBarrier", barrier.json()}};
}
} // namespace stats

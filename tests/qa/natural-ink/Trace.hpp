#pragma once
#include "danmaku/DanmakuRenderFrame.hpp"
#include <QCryptographicHash>
#include <array>
#include <atomic>
#include <chrono>

namespace Natural {
using Clock = std::chrono::steady_clock;
inline const auto epoch = Clock::now();
inline qint64 now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - epoch).count();
}
inline bool late = false, confirmed = false, pixels = false; // Set before Qt or any worker starts
inline std::atomic_bool measuring{false}, invalid{false};
struct Event {
    const char *name;
    qint64 time;
    int id, arg;
    double x, y, w, h;
};
inline std::array<Event, 131072> events;
inline std::atomic_uint length{0};
inline void note(const char *name, int id=0, int arg=0, double x=0, double y=0,
                 double w=0, double h=0, qint64 at=0) {
    if (!measuring.load(std::memory_order_relaxed))
        return;
    const auto stamp = at ? at : now();
    const auto slot = length.fetch_add(1,std::memory_order_relaxed);
    if (slot < events.size())
        events[slot] = {name, stamp, id, arg, x, y, w, h};
    else
        invalid.store(true);
}
// Separate allocation per consumer is unnecessary. One Qt Quick render thread,
// one window, records read only after engine and controller destruction.
inline std::array<QByteArray, 64> hashes;
inline QByteArray hashImage(const QImage &img) {
    return QCryptographicHash::hash(
        QByteArrayView(reinterpret_cast<const char *>(img.constBits()), img.sizeInBytes()),
        QCryptographicHash::Sha256).toHex();
}
inline QByteArray vendor, renderer, version;
inline thread_local int painting = 0;
inline int snapshots=0;
inline int draws = 0, syncs = 0; // render owner only
inline std::atomic<int> media{0};
inline void received(const DanmakuSpriteUpload &upload) {
    if (!upload.spriteId || upload.spriteId >= hashes.size()) {
        invalid.store(true);
        return;
    }
    note("receive",int(upload.spriteId),syncs,upload.image.devicePixelRatio(),upload.image.sizeInBytes(),
         upload.logicalSize.width(),upload.logicalSize.height());
    auto &dest = hashes[upload.spriteId];
    auto hash = hashImage(upload.image);
    if (!dest.isEmpty() && dest != hash)
        invalid.store(true);
    dest = hash;
}
inline void snapshot(const char *name, const DanmakuRenderFrameConstPtr &frame, int seq) {
    if (!frame)
        return;
    const auto stamp = now();
    for (const auto &i : frame->instances) {
        if (i.alpha != 1. || i.ngDropHovered)
            invalid.store(true);
        note(name,i.commentId.toInt(),seq,i.x,i.y,i.widthEstimate,int(i.spriteId),stamp);
    }
}
} // namespace Natural

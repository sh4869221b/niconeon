#include "startup_qa_trace.hpp"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QMutex>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <atomic>
#include <chrono>
#include <cmath>
#include <utility>

namespace {
struct Frame {
    qint64 begin = 0;
    qint64 swap = 0;
    qint64 videoBegin = 0;
    qint64 videoEnd = 0;
    bool fallback = false;
    QStringList quads;
};

struct Transfer {
    DanmakuSpriteId sprite;
    qint64 when;
    QImage image;
};

struct Paint {
    DanmakuSpriteId sprite;
    qsizetype bytes;
    qint64 begin;
    qint64 end;
};

constexpr qsizetype limit = 768;
thread_local Frame frame;
QVector<Frame> frames;
QVector<Transfer> transfers;
QVector<Paint> paints;
QJsonArray audioSamples;
QMutex mutex;
std::atomic<qint64> firstSwap{0};
std::atomic<bool> badOptions{false};
bool prepOwnsResult = false;
std::atomic<int> droppedTrace{0};
QString driver;
QString vendor;
QString version;

QJsonArray frameJson() {
    QJsonArray records;
    for (const auto &row : std::as_const(frames)) {
        records.append(QJsonObject{{"begin_us", row.begin},
                                   {"swap_us", row.swap},
                                   {"video_render_begin_us", row.videoBegin},
                                   {"video_render_end_us", row.videoEnd},
                                   {"atlas_quad_ids", QJsonArray::fromStringList(row.quads)},
                                   {"frame_image_fallback", row.fallback}});
    }
    return records;
}
} // namespace

qint64 startupqa::nowUs() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

void startupqa::frameBegin() {
    frame = {};
    frame.begin = nowUs();
}

void startupqa::frameSwap() {
    if (!frame.begin)
        return;
    frame.swap = nowUs();
    if (frame.videoEnd) {
        qint64 expected = 0;
        firstSwap.compare_exchange_strong(expected, frame.swap);
    }
    QMutexLocker lock(&mutex);
    if (frames.size() < limit)
        frames.append(std::move(frame));
    else
        ++droppedTrace;
    frame = {};
}

void startupqa::video(qint64 begin, qint64 done, quint64 flags, int result, QOpenGLContext *context) {
    constexpr quint64 present = 1;
    constexpr quint64 redrawOrRepeat = 2 | 4;
    if (result < 0 || !(flags & present) || (flags & redrawOrRepeat))
        return;
    frame.videoBegin = begin;
    frame.videoEnd = done;
    if (driver.isEmpty() && context) {
        QMutexLocker lock(&mutex);
        const auto gl = context->functions();
        driver = QString::fromLatin1(reinterpret_cast<const char *>(gl->glGetString(GL_RENDERER)));
        vendor = QString::fromLatin1(reinterpret_cast<const char *>(gl->glGetString(GL_VENDOR)));
        version = QString::fromLatin1(reinterpret_cast<const char *>(gl->glGetString(GL_VERSION)));
    }
}

void startupqa::quads(const QStringList &ids, qsizetype submitted) {
    if (ids.size() != submitted || frame.quads.size() + submitted > 384) {
        ++droppedTrace;
        return;
    }
    for (const auto &id : ids) {
        if (!id.isEmpty())
            frame.quads.append(id);
    }
}

void startupqa::setPreparationOwnsResult(bool owns) { prepOwnsResult = owns; }
bool startupqa::preparationOwnsResult() { return prepOwnsResult; }

void startupqa::fallback() {
    frame.fallback = true;
}

void startupqa::cpuHandoff(const QVector<DanmakuSpriteUpload> &uploads) {
    if (uploads.isEmpty())
        return;
    const auto when = nowUs();
    QMutexLocker lock(&mutex);
    for (const auto &upload : uploads) {
        if (transfers.size() == limit) {
            ++droppedTrace;
            return;
        }
        transfers.append({upload.spriteId, when, upload.image});
    }
}

void startupqa::paint(DanmakuSpriteId sprite, qsizetype bytes, qint64 begin) {
    const auto end = nowUs();
    QMutexLocker lock(&mutex);
    if (paints.size() < limit)
        paints.append({sprite, bytes, begin, end});
    else
        ++droppedTrace;
}

void startupqa::av(double position, bool audio, bool syncValid, double sync) {
    QMutexLocker lock(&mutex);
    if (audioSamples.size() < limit) {
        audioSamples.append(QJsonObject{{"wall_us", nowUs()},
                                        {"media_ms", position * 1000.0},
                                        {"mpv_audio_configured", audio},
                                        {"mpv_avsync_ms", syncValid ? QJsonValue(sync * 1000.0) : QJsonValue()}});
    }
}

qint64 startupqa::firstVideoSwap() {
    return firstSwap.load();
}
bool startupqa::hasMpvOptionsError() {
    return badOptions.load();
}
void startupqa::mpvOptionsError() {
    badOptions.store(true);
}

QJsonObject startupqa::report() {
    QMutexLocker lock(&mutex);
    QJsonArray imageRows;
    for (const auto &row : std::as_const(transfers)) {
        const auto *data = reinterpret_cast<const char *>(row.image.constBits());
        const auto bytes = row.image.sizeInBytes();
        const auto hash = QCryptographicHash::hash(QByteArrayView(data, bytes), QCryptographicHash::Sha256).toHex();
        imageRows.append(QJsonObject{{"sprite", static_cast<qint64>(row.sprite)},
                                     {"wall_us", row.when},
                                     {"bytes", bytes},
                                     {"sha256", QString::fromLatin1(hash)}});
    }
    QJsonArray paintRows;
    for (const auto &row : std::as_const(paints)) {
        paintRows.append(QJsonObject{{"sprite_in_paint_recipe", static_cast<qint64>(row.sprite)},
                                     {"bytes", row.bytes},
                                     {"begin_us", row.begin},
                                     {"end_us", row.end}});
    }
    return {{"frames", frameJson()},
            {"cpu_handoffs", imageRows},
            {"paint_calls", paintRows},
            {"av_samples", audioSamples},
            {"gl_renderer", driver},
            {"gl_vendor", vendor},
            {"gl_version", version},
            {"first_video_swap_us", firstVideoSwap()},
            {"trace_overflow", droppedTrace.load()},
            {"profile_guard_ok", !hasMpvOptionsError()}};
}

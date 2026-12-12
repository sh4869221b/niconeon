#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStringList>
#include <QVector>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>
namespace qa {
using Clock = std::chrono::steady_clock;
inline qint64 now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}
inline qint64 start = now();
inline QString settingsPath;
inline QString mode = "pages8";
inline bool named() {
    return mode.startsWith("named") || mode.startsWith("logical");
}
inline bool logical() {
    return mode.startsWith("logical") || mode.startsWith("runs");
}
inline int cap() {
    return mode.endsWith("12") ? 12 : 8;
}
inline int rate = 400;
inline bool replay = false, rejectProgram = false, vertices = false;
inline int unitLimit = 0;
inline std::function<void(bool)> probe;
constexpr int maxIds = 12000;
struct Id {
    qint64 first = 0, lastSnapshot = 0, placedAt = 0;
    int lastDraw = -1;
    quint32 snapshotSprite = 0;
    bool snapshot = false, image = false, placed = false;
};
struct Row {
    qint64 at = 0, render = 0, sync = 0, upload = 0, setup = 0;
    int pages = 0, uploads = 0, draws = 0, submitted = 0, resident = 0, instances = 0, units = 0;
    int fallback = 0, error = 0;
    bool single = false;
};
struct Render {
    std::array<Id, maxIds> ids{};
    std::vector<Row> rows;
    QHash<quint32, qint64> received;
    QVector<int> order;
    QVector<qint64> swaps;
    bool overflow = false;
    int duplicate = 0, bad = 0;
    QString renderer, version;
    QSize size;
    qreal dpr = 0;
};
inline Render render;
inline QStringList admitted, emitted;
inline int dropped = 0, coalesced = 0, queueDrop = 0, offered = -1;
inline bool guiOverflow = false;
inline std::array<quint32, maxIds> sprites{};
inline std::array<qint64, maxIds> acceptedAt{};
inline QHash<quint32, qint64> baked;
inline void bakedNow(quint32 sprite) {
    if (baked.size() >= maxIds && !baked.contains(sprite))
        guiOverflow = true;
    else if (!baked.contains(sprite))
        baked.insert(sprite, now());
}
inline int index(const QString &id) {
    if (replay)
        return id.toInt();
    // sm90001-dummy-<second>-<ordinal>. No string allocation in the frame loop.
    const QStringView v(id);
    const auto cut = v.lastIndexOf('-');
    int sec = 0, sub = 0;
    if (!v.startsWith(u"sm90001-dummy-") || cut <= 14 || cut + 1 >= v.size() || v.size() > 20)
        return -1;
    for (int i = 14; i < v.size(); ++i) {
        if (i == cut)
            continue;
        const int n = v.at(i).unicode() - '0';
        if (n < 0 || n > 9)
            return -1;
        auto &value = i < cut ? sec : sub;
        value = 10 * value + n;
    }
    return sec < 30 && sub < rate ? sec * rate + sub : -1;
}
inline void admission(const QString &name, quint32 sprite) {
    const int i = index(name);
    if (i < 0 || i >= maxIds) {
        guiOverflow = true;
        return;
    }
    sprites[i] = sprite;
    acceptedAt[i] = now();
}
inline void add(QStringList &list, const QString &s) {
    if (list.size() < maxIds)
        list.append(s);
    else
        guiOverflow = true;
}
inline bool save(const QString &path) {
    const auto &r = render;
    QJsonArray rows, ids, swaps;
    for (const Row &f : r.rows)
        rows.append(QJsonArray{f.at - start, f.render, f.sync, f.upload, f.setup, f.pages, f.uploads, f.draws,
                               f.submitted, f.resident, f.instances, f.units, f.fallback, f.error, f.single});
    for (int i = 0; i < rate * 30; ++i) {
        const auto &id = r.ids[i];
        const auto relative = [](qint64 t) -> qint64 { return t ? t - start : -1; };
        ids.append(QJsonArray{id.snapshot, id.image, id.placed, relative(id.first), qint64(sprites[i]),
                              relative(acceptedAt[i]), relative(baked.value(sprites[i])),
                              relative(r.received.value(sprites[i])), relative(id.placedAt), relative(id.lastSnapshot),
                              qint64(id.snapshotSprite)});
    }
    for (auto t : r.swaps)
        swaps.append(t - start);
    const QJsonObject data{{"mode", mode},
                           {"rate", rate},
                           {"offered", offered},
                           {"qos_drop", dropped},
                           {"coalesced", coalesced},
                           {"queue_drop", queueDrop},
                           {"emitted", QJsonArray::fromStringList(emitted)},
                           {"admitted", QJsonArray::fromStringList(admitted)},
                           {"gl_renderer", r.renderer},
                           {"gl_version", r.version},
                           {"overlay", QJsonArray{r.size.width(), r.size.height(), r.dpr}},
                           {"overflow", r.overflow || guiOverflow},
                           {"bad", r.bad},
                           {"duplicates", r.duplicate},
                           {"ids", ids},
                           {"frames", rows},
                           {"swaps", swaps}};
    QSaveFile output(path);
    const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit();
}
} // namespace qa

#include "danmaku/DanmakuBacklogRenderProbe.hpp"
#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QQuickWindow>
#include <QSGNode>
#include <QTest>
#include <memory>

namespace {
constexpr int kBursts = 12;
constexpr int kUniquePerBurst = 12;
constexpr int kSharedPerBurst = 3;
constexpr int kSharedTexts = 6;
constexpr int kCommentCount = kBursts * (kUniquePerBurst + kSharedPerBurst);
constexpr int kSpriteCount = kBursts * kUniquePerBurst + kSharedTexts;

QVariantMap comment(const QString &id, const QString &text, int atMs = 0) {
    return {{"comment_id", id}, {"user_id", id}, {"text", text}, {"at_ms", atMs}};
}

QString sharedText(int key) {
    return QStringLiteral("Shared raster %1 overlaps its neighboring comments").arg(key);
}

QString uniqueText(int burst, int key) {
    return QStringLiteral("Unique raster %1:%2 overlaps its neighboring comments").arg(burst).arg(key);
}

template <typename Values> qint64 rasterBytes(const Values &values) {
    qint64 bytes = 0;
    for (const auto value : values)
        bytes += value;
    return bytes;
}

class ProbeItem : public DanmakuRenderNodeItem {
  public:
    using DanmakuRenderNodeItem::DanmakuRenderNodeItem;

    DanmakuBacklogRenderProbe sync() {
        QSGNode *result = updatePaintNode(node.get(), nullptr);
        if (result != node.get())
            node.reset(result);
        return observeRasterBacklog(*node);
    }

    std::unique_ptr<QSGNode> node;
};

struct Scene {
    DanmakuController controller;
    QQuickWindow window;
    ProbeItem overlay{window.contentItem()};

    explicit Scene(qreal dpr = 1.0) {
        window.resize(640, 48);
        overlay.setSize({640, 48});
        overlay.setController(&controller);
        controller.setViewportSize(640, 48);
        controller.setRenderDevicePixelRatio(dpr);
    }

    ~Scene() {
        // Unbind the manual test item while it can still receive window-change signals.
        overlay.setController(nullptr);
        overlay.setParentItem(nullptr);
    }
};

bool fitsOneBatch(qsizetype count, qint64 bytes) {
    return count <= 8 && (bytes <= 512 * 1024 || count == 1);
}

void record(const QJsonObject &result) {
    qInfo().noquote() << "BACKLOG_JSON" << QJsonDocument(result).toJson(QJsonDocument::Compact);
}
} // namespace

class DanmakuRasterBacklogDiagnostic : public QObject {
    Q_OBJECT

  private slots:
    void stalledAndDrained_data();
    void stalledAndDrained();
    void seekReusesReadyAndDeferredKeys();
    void rapidVisibilityAndSeekReuseLatestSnapshot();
    void staleBakedKeyOnlyRestartsOnRestoration();
    void sourceAndDprRetirePendingBatches();
    void invalidationClearsAnUnobservedReceipt_data();
    void invalidationClearsAnUnobservedReceipt();
    void resumesOnPausedFrameTimer();
    void lateCommentBehindExpiredRasters_data();
    void lateCommentBehindExpiredRasters();
    void liveBatchRecovery_data();
    void liveBatchRecovery();
    void recreatedNodeHasNoPreviouslyReceivedImage();
    void oversizeStillMakesProgress();
    void differentFontDoesNotShareRaster_data();
    void differentFontDoesNotShareRaster();

  private:
    static void tick(DanmakuController &controller) {
        controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
        controller.onFrame();
    }

    static QSet<DanmakuSpriteId> deferred(const DanmakuController &controller) {
        QSet<DanmakuSpriteId> ids;
        for (const auto &[order, id] : controller.m_textSpriteCache.m_pendingRasters)
            ids.insert(id);
        return ids;
    }

    static QHash<DanmakuSpriteId, qint64> ready(const DanmakuController &controller) {
        QHash<DanmakuSpriteId, qint64> ids;
        for (const auto &upload : controller.m_pendingSpriteUploads)
            ids.insert(upload.spriteId, upload.image.sizeInBytes());
        return ids;
    }

    static QHash<QString, DanmakuSpriteId> active(const DanmakuController &controller) {
        QHash<QString, DanmakuSpriteId> ids;
        for (const auto &item : controller.renderSnapshot()->instances)
            ids.insert(item.commentId, item.spriteId);
        return ids;
    }
};

void DanmakuRasterBacklogDiagnostic::stalledAndDrained_data() {
    QTest::addColumn<double>("dpr");
    QTest::newRow("DPR1") << 1.0;
    QTest::newRow("DPR1.25") << 1.25;
}

void DanmakuRasterBacklogDiagnostic::stalledAndDrained() {
    QFETCH(double, dpr);
    Scene scene(dpr);
    scene.controller.m_frameTimer.stop();
    // Don't synchronize the render node at all until all bursts have arrived.
    QElapsedTimer clock;
    qint64 maxAppendNs = 0;
    QJsonArray milestones;
    bool boundedDuringStall = true;
    QHash<QString, QString> offered;
    for (int burst = 0; burst < kBursts; ++burst) {
        QVariantList batch;
        for (int i = 0; i < kUniquePerBurst + kSharedPerBurst; ++i) {
            const QString id = QStringLiteral("burst-%1-id-%2").arg(burst).arg(i);
            const QString value = i < kUniquePerBurst
                                      ? uniqueText(burst, i)
                                      : sharedText((burst * kSharedPerBurst + i - kUniquePerBurst) % kSharedTexts);
            offered.insert(id, value);
            batch.append(comment(id, value));
        }
        clock.start();
        scene.controller.appendComments(batch, 1000);
        maxAppendNs = qMax(maxAppendNs, clock.nsecsElapsed());
        const auto pending = ready(scene.controller);
        boundedDuringStall &= fitsOneBatch(pending.size(), rasterBytes(pending));
        milestones.append(QJsonObject{{"burst", burst + 1},
                                      {"ready", pending.size()},
                                      {"ready_bytes", rasterBytes(pending)},
                                      {"deferred", deferred(scene.controller).size()}});
    }
    const QString expiredId = QStringLiteral("already-offscreen");
    scene.controller.appendComments({comment(expiredId, sharedText(0))}, 15000);

    const auto admitted = active(scene.controller);
    QCOMPARE(scene.controller.renderSnapshot()->instances.size(), kCommentCount);
    QCOMPARE(admitted.size(), kCommentCount);
    QVERIFY(!admitted.contains(expiredId));
    const auto stalledReady = ready(scene.controller);
    const auto stalledDeferred = deferred(scene.controller);
    QCOMPARE(stalledDeferred.size(), scene.controller.m_textSpriteCache.pendingRasterCountForTesting());
    QCOMPARE(stalledReady.size() + stalledDeferred.size(), kSpriteCount);

    QHash<QString, DanmakuSpriteId> byText;
    for (auto it = offered.cbegin(); it != offered.cend(); ++it) {
        const auto id = admitted.value(it.key());
        QVERIFY(id != 0);
        QCOMPARE(stalledReady.contains(id) + stalledDeferred.contains(id), 1);
        if (byText.contains(it.value()))
            QCOMPARE(byText.value(it.value()), id);
        else
            byText.insert(it.value(), id);
    }
    QCOMPARE(QSet<DanmakuSpriteId>(byText.cbegin(), byText.cend()).size(), kSpriteCount);
    const auto snapshot = scene.controller.renderSnapshot();
    for (const auto &instance : snapshot->instances) {
        // All fixture sprites share a logical point, so duplicated raster keys are live together.
        QVERIFY(instance.x <= 550 && instance.x + instance.widthEstimate >= 550 &&
                instance.y == snapshot->instances.front().y);
    }

    DanmakuBacklogRenderProbe rendered;
    QSet<DanmakuSpriteId> received;
    qint64 transferBytes = 0;
    int sharedAtTransfer = 0;
    DanmakuSpriteId lastReceived = 0;
    qint64 maxSyncNs = 0;
    int rounds = 0;
    int maxTransferCount = 0;
    qint64 maxTransferBytes = 0;
    bool boundedDuringDrain = true;
    for (; rounds < kSpriteCount && received.size() < kSpriteCount; ++rounds) {
        clock.start();
        rendered = scene.overlay.sync();
        maxSyncNs = qMax(maxSyncNs, clock.nsecsElapsed());
        QVERIFY(!rendered.lastTransfer.isEmpty());
        maxTransferCount = qMax(maxTransferCount, int(rendered.lastTransfer.size()));
        maxTransferBytes = qMax(maxTransferBytes, rendered.transferredBytes);
        boundedDuringDrain &= fitsOneBatch(rendered.lastTransfer.size(), rendered.transferredBytes);
        transferBytes += rendered.transferredBytes;
        sharedAtTransfer += rendered.sharedAtTransfer;
        for (const auto id : rendered.lastTransfer) {
            QVERIFY(id > lastReceived);
            lastReceived = id;
            QVERIFY(!received.contains(id));
            QVERIFY(stalledReady.contains(id) || stalledDeferred.contains(id));
            received.insert(id);
        }
        QVERIFY(ready(scene.controller).isEmpty());
        tick(scene.controller);
    }
    QCOMPARE(received.size(), kSpriteCount);
    QCOMPARE(ready(scene.controller).size(), 0);
    QCOMPARE(deferred(scene.controller).size(), 0);
    QCOMPARE(rendered.rasterImageBytes.size(), kSpriteCount);
    QCOMPARE(transferBytes, rasterBytes(rendered.rasterImageBytes));
    QCOMPARE(QSet<QString>(rendered.frameComments.cbegin(), rendered.frameComments.cend()),
             QSet<QString>(offered.keyBegin(), offered.keyEnd()));
    QCOMPARE(rendered.frameComments.size(), kCommentCount);
    QVERIFY(scene.overlay.sync().lastTransfer.isEmpty());

    QJsonArray comments;
    auto ids = offered.keys();
    ids.sort();
    for (const auto &id : ids)
        comments.append(QJsonObject{{"comment_id", id},
                                    {"sprite_id", static_cast<qint64>(admitted.value(id))},
                                    {"stalled", stalledReady.contains(admitted.value(id)) ? "ready" : "deferred"},
                                    {"after_drain", "received"}});
    comments.append(QJsonObject{{"comment_id", expiredId},
                                {"stalled", "skipped_already_offscreen"},
                                {"after_drain", "skipped_already_offscreen"}});
    record({{"case", "stalled_and_drained"},
            {"dpr", dpr},
            {"admitted", admitted.size()},
            {"sprite_count", kSpriteCount},
            {"milestones", milestones},
            {"comments", comments},
            {"ready_at_stall", stalledReady.size()},
            {"ready_bytes_at_stall", rasterBytes(stalledReady)},
            {"deferred_at_stall", stalledDeferred.size()},
            {"transferred_bytes", transferBytes},
            {"shared_at_transfer", sharedAtTransfer},
            {"cpu_images_exclusive_after_sync", rendered.exclusivelyHeld},
            {"cpu_atlas_after_sync_bytes", rendered.atlasImageBytes},
            {"drain_rounds", rounds},
            {"max_transfer_count", maxTransferCount},
            {"max_transfer_bytes", maxTransferBytes},
            {"max_append_ns", maxAppendNs},
            {"max_sync_ns", maxSyncNs}});
    QVERIFY2(boundedDuringStall && boundedDuringDrain,
             "a stalled renderer should leave at most one already-generated upload batch in the handoff");
}

void DanmakuRasterBacklogDiagnostic::seekReusesReadyAndDeferredKeys() {
    Scene scene;
    scene.controller.m_frameTimer.stop();
    QVariantList batch;
    for (int i = 0; i < 20; ++i)
        batch.append(comment(QString::number(i), uniqueText(0, i)));
    scene.controller.appendComments(batch, 1000);
    const auto before = active(scene.controller);
    const auto firstId = before.value("0");
    const auto lastId = before.value("19");
    QVERIFY(ready(scene.controller).contains(firstId));
    QVERIFY(deferred(scene.controller).contains(lastId));

    // Both seek restoration and hiding the overlay clear rows without retiring raster keys.
    scene.controller.resetForSeek();
    const auto hidden = scene.overlay.sync();
    QVERIFY(hidden.frameComments.isEmpty());
    QVERIFY(hidden.lastTransfer.contains(firstId));
    QVERIFY(!deferred(scene.controller).contains(lastId));
    QCOMPARE(scene.controller.m_textSpriteCache.m_rasters.constFind(lastId)->state,
             DanmakuTextSpriteCache::RasterState::Registered);
    scene.controller.appendComments(
        {comment("restored-ready", uniqueText(0, 0)), comment("restored-deferred", uniqueText(0, 19))}, 1000);
    const auto restored = active(scene.controller);
    QCOMPARE(restored.size(), 2);
    QCOMPARE(restored.value("restored-ready"), firstId);
    QCOMPARE(restored.value("restored-deferred"), lastId);
    DanmakuBacklogRenderProbe shown;
    for (int i = 0; i < batch.size() && !shown.rasterImageBytes.contains(lastId); ++i) {
        tick(scene.controller);
        shown = scene.overlay.sync();
        QVERIFY(!shown.lastTransfer.contains(firstId));
    }
    QVERIFY(shown.rasterImageBytes.contains(firstId));
    QVERIFY(shown.rasterImageBytes.contains(lastId));
    QCOMPARE(shown.frameComments, QVector<QString>({"restored-ready", "restored-deferred"}));
}

void DanmakuRasterBacklogDiagnostic::rapidVisibilityAndSeekReuseLatestSnapshot() {
    Scene scene(1.25);
    scene.controller.m_frameTimer.stop();
    QVariantList batch;
    for (int i = 0; i < 20; ++i)
        batch.append(comment(QString::number(i), uniqueText(0, i)));
    scene.controller.appendComments(batch, 1000);
    const auto initial = active(scene.controller);
    const auto firstId = initial.value("0");
    const auto lastId = initial.value("19");
    QVERIFY(ready(scene.controller).contains(firstId));
    QVERIFY(deferred(scene.controller).contains(lastId));

    QString keptId;
    QString retriedId;
    for (int revision = 0; revision < 10; ++revision) {
        scene.controller.resetForSeek();
        QVERIFY(active(scene.controller).isEmpty());
        QCOMPARE(ready(scene.controller).contains(firstId), true);
        QCOMPARE(deferred(scene.controller).size(), 0);
        keptId = QStringLiteral("ready-%1").arg(revision);
        retriedId = QStringLiteral("retry-%1").arg(revision);
        scene.controller.appendComments({comment(keptId, uniqueText(0, 0)), comment(retriedId, uniqueText(0, 19))},
                                        1000);
        QCOMPARE(active(scene.controller).value(keptId), firstId);
        QCOMPARE(active(scene.controller).value(retriedId), lastId);
        QCOMPARE(deferred(scene.controller), QSet<DanmakuSpriteId>({lastId}));
    }
    const auto first = scene.overlay.sync();
    QVERIFY(first.lastTransfer.contains(firstId));
    QVERIFY(!first.lastTransfer.contains(lastId));
    tick(scene.controller);
    const auto second = scene.overlay.sync();
    QCOMPARE(second.lastTransfer, QVector<DanmakuSpriteId>({lastId}));
    QCOMPARE(second.frameComments, QVector<QString>({keptId, retriedId}));
    tick(scene.controller);
    QVERIFY(scene.overlay.sync().lastTransfer.isEmpty());
    record({{"case", "rapid_visibility_and_seek"},
            {"iterations", 10},
            {"ready_comment_id", keptId},
            {"retried_comment_id", retriedId},
            {"ready_sprite_id", static_cast<qint64>(firstId)},
            {"retried_sprite_id", static_cast<qint64>(lastId)}});
}

void DanmakuRasterBacklogDiagnostic::staleBakedKeyOnlyRestartsOnRestoration() {
    Scene scene;
    scene.controller.m_frameTimer.stop();
    scene.controller.appendComments({comment("old", sharedText(0))}, 1000);
    const auto original = active(scene.controller).value("old");
    QVERIFY(ready(scene.controller).contains(original));
    scene.controller.resetForSeek();
    scene.controller.appendComments({comment("new", sharedText(1))}, 1000);
    const auto current = active(scene.controller).value("new");
    QCOMPARE(scene.overlay.sync().lastTransfer, QVector<DanmakuSpriteId>({current}));
    QVERIFY(deferred(scene.controller).isEmpty());
    QCOMPARE(scene.controller.m_textSpriteCache.m_rasters.constFind(original)->state,
             DanmakuTextSpriteCache::RasterState::Registered);

    scene.controller.resetForSeek();
    scene.controller.appendComments({comment("restored", sharedText(0))}, 1000);
    QCOMPARE(active(scene.controller).value("restored"), original);
    const auto restored = scene.overlay.sync();
    QCOMPARE(restored.lastTransfer, QVector<DanmakuSpriteId>({original}));
    QCOMPARE(restored.frameComments, QVector<QString>({"restored"}));
}

void DanmakuRasterBacklogDiagnostic::sourceAndDprRetirePendingBatches() {
    Scene scene;
    scene.controller.m_frameTimer.stop();
    scene.controller.appendComments({comment("already-delivered", sharedText(0))}, 1000);
    const auto original = scene.overlay.sync();
    QCOMPARE(original.lastTransfer.size(), 1);
    QVariantList batch;
    for (int i = 0; i < 20; ++i)
        batch.append(comment(QString::number(i), uniqueText(0, i)));
    scene.controller.appendComments(batch, 1000);
    QVERIFY(!ready(scene.controller).isEmpty());
    QVERIFY(!deferred(scene.controller).isEmpty());
    const auto sourceA = active(scene.controller);

    scene.controller.resetForSeek();
    scene.controller.resetGlyphSession();
    QCOMPARE(ready(scene.controller).size(), 0);
    QCOMPARE(deferred(scene.controller).size(), 0);
    tick(scene.controller);
    const auto afterReset = scene.overlay.sync();
    QVERIFY(afterReset.lastTransfer.isEmpty());
    QVERIFY(afterReset.frameComments.isEmpty());
    QCOMPARE(afterReset.rasterImageBytes, original.rasterImageBytes);
    QVariantList nextSource;
    for (int i = 0; i < batch.size(); ++i)
        nextSource.append(comment(QStringLiteral("next-%1").arg(i), uniqueText(0, i)));
    scene.controller.appendComments(nextSource, 1000);
    const auto sourceB = active(scene.controller);
    for (const auto &id : sourceB.keys())
        QVERIFY(!sourceA.contains(id));
    const QSet<DanmakuSpriteId> retired(sourceA.cbegin(), sourceA.cend());
    for (const auto id : sourceB)
        QVERIFY(!retired.contains(id));
    QVERIFY(!ready(scene.controller).isEmpty());
    QVERIFY(!deferred(scene.controller).isEmpty());
    const auto initialStyle = ready(scene.controller);

    scene.controller.setRenderDevicePixelRatio(1.25);
    const auto resized = active(scene.controller);
    QCOMPARE(resized.size(), sourceB.size());
    for (auto it = sourceB.cbegin(); it != sourceB.cend(); ++it) {
        QVERIFY(resized.contains(it.key()));
        QVERIFY(resized.value(it.key()) > it.value());
    }
    const QSet<DanmakuSpriteId> fresh(resized.cbegin(), resized.cend());
    DanmakuBacklogRenderProbe final;
    for (int i = 0; i <= batch.size(); ++i) {
        tick(scene.controller);
        final = scene.overlay.sync();
        for (const auto id : final.lastTransfer)
            QVERIFY(fresh.contains(id));
    }
    QCOMPARE(ready(scene.controller).size(), 0);
    QCOMPARE(deferred(scene.controller).size(), 0);
    QCOMPARE(final.frameComments.size(), nextSource.size());
    QCOMPARE(QSet<QString>(final.frameComments.cbegin(), final.frameComments.cend()),
             QSet<QString>(sourceB.keyBegin(), sourceB.keyEnd()));
    QCOMPARE(final.rasterImageBytes.size(), nextSource.size() + original.rasterImageBytes.size());
    for (auto it = resized.cbegin(); it != resized.cend(); ++it)
        if (initialStyle.contains(sourceB.value(it.key())))
            QVERIFY(final.rasterImageBytes.value(it.value()) > initialStyle.value(sourceB.value(it.key())));
    record({{"case", "source_and_dpr_reset"},
            {"retired_snapshot_ids", sourceA.size()},
            {"fresh_snapshot_ids", final.frameComments.size()},
            {"old_already_delivered_cpu_bytes", rasterBytes(original.rasterImageBytes)},
            {"cpu_bytes_after_source_reset", rasterBytes(afterReset.rasterImageBytes)}});
    scene.overlay.node.reset();
    QVERIFY(scene.overlay.sync().rasterImageBytes.isEmpty());
}

void DanmakuRasterBacklogDiagnostic::invalidationClearsAnUnobservedReceipt_data() {
    QTest::addColumn<bool>("sourceReset");
    QTest::newRow("new-source") << true;
    QTest::newRow("fractional-dpr") << false;
}

void DanmakuRasterBacklogDiagnostic::invalidationClearsAnUnobservedReceipt() {
    QFETCH(bool, sourceReset);
    Scene scene;
    scene.controller.m_frameTimer.stop();
    scene.controller.appendComments({comment("before", sharedText(0))}, 1000);
    const auto before = active(scene.controller).value("before");
    const auto first = scene.overlay.sync();
    QCOMPARE(first.lastTransfer, QVector<DanmakuSpriteId>({before}));
    QCOMPARE(scene.controller.m_receivedSpriteUploads, QVector<DanmakuSpriteId>({before}));
    QCOMPARE(scene.controller.m_textSpriteCache.m_rasters.constFind(before)->state,
             DanmakuTextSpriteCache::RasterState::Baked);

    QString expectedId = "before";
    if (sourceReset) {
        scene.controller.resetForSeek();
        scene.controller.resetGlyphSession();
        expectedId = "after";
        scene.controller.appendComments({comment(expectedId, sharedText(0))}, 1000);
    } else {
        scene.controller.setRenderDevicePixelRatio(1.25);
    }
    QVERIFY(scene.controller.m_receivedSpriteUploads.isEmpty());
    const auto fresh = active(scene.controller).value(expectedId);
    QVERIFY(fresh > before);
    QCOMPARE(scene.overlay.sync().lastTransfer, QVector<DanmakuSpriteId>({fresh}));
    tick(scene.controller);
    const auto final = scene.overlay.sync();
    QVERIFY(final.lastTransfer.isEmpty());
    QCOMPARE(final.frameComments, QVector<QString>({expectedId}));
    QCOMPARE(scene.controller.m_textSpriteCache.m_rasters.constFind(fresh)->state,
             DanmakuTextSpriteCache::RasterState::Delivered);
}

void DanmakuRasterBacklogDiagnostic::resumesOnPausedFrameTimer() {
    Scene scene;
    scene.controller.m_frameTimer.stop();
    QVariantList batch;
    for (int i = 0; i < 12; ++i)
        batch.append(comment(QString::number(i), QStringLiteral("timer-%1").arg(i)));
    scene.controller.appendComments(batch, 1000);
    QCOMPARE(scene.overlay.sync().lastTransfer.size(), 8);
    QCOMPARE(deferred(scene.controller).size(), 4);
    QVERIFY(scene.controller.playbackPaused());
    scene.controller.m_frameTimer.start();
    QTRY_COMPARE_WITH_TIMEOUT(ready(scene.controller).size(), 4, 1500);
    QCOMPARE(scene.overlay.sync().lastTransfer.size(), 4);
    QCOMPARE(deferred(scene.controller).size(), 0);
}

void DanmakuRasterBacklogDiagnostic::lateCommentBehindExpiredRasters_data() {
    QTest::addColumn<bool>("wide");
    QTest::newRow("default-width") << false;
    QTest::newRow("wide-span") << true;
}

void DanmakuRasterBacklogDiagnostic::lateCommentBehindExpiredRasters() {
    QFETCH(bool, wide);
    Scene scene;
    scene.controller.m_frameTimer.stop();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString extraWidth = wide ? QString(192, QChar('W')) : QString{};
    for (int i = 0; i < 20; ++i) {
        scene.controller.appendComments({comment(QString::number(i), uniqueText(0, i) + extraWidth)}, 1000);
    }
    QCOMPARE(active(scene.controller).size(), 20);
    struct Geometry {
        qreal x;
        int width;
        qreal speed;
    };
    QMap<QString, Geometry> initial;
    for (const auto &item : std::as_const(scene.controller.m_items)) {
        if (item.active) {
            initial.insert(item.commentId, {item.x, item.widthEstimate, item.speedPxPerSec});
        }
    }
    QCOMPARE(initial.size(), 20);
    scene.controller.setPlaybackPaused(false);
    constexpr int oldElapsedMs = 14000;
    scene.controller.runFrameSingleThread(oldElapsedMs, now + oldElapsedMs);
    QMap<QString, qreal> remainingPositions;
    for (const auto &item : std::as_const(scene.controller.m_items)) {
        if (item.active) {
            remainingPositions.insert(item.commentId, item.x);
        }
    }
    int additionalMs = 0;
    QJsonArray spans;
    for (auto it = initial.cbegin(); it != initial.cend(); ++it) {
        const qreal speed = it->speed * scene.controller.playbackRate();
        const qreal predictedX = it->x - speed * (oldElapsedMs / 1000.0);
        const bool remained = remainingPositions.contains(it.key());
        const qreal actualX = remained ? remainingPositions.value(it.key()) : predictedX;
        spans.append(QJsonObject{{"id", it.key()},
                                 {"initial_x", it->x},
                                 {"width", it->width},
                                 {"speed_px_per_s", speed},
                                 {"predicted_x_after_old_elapsed", predictedX},
                                 {"predicted_trailing_edge", predictedX + it->width},
                                 {"actual_x_after_old_elapsed", remained ? QJsonValue(actualX) : QJsonValue{}},
                                 {"still_active", remained}});
        if (remained) {
            QCOMPARE(actualX, predictedX);
            additionalMs = std::max(additionalMs, int(std::ceil((actualX + it->width + 32) * 1000.0 / speed)));
        }
    }
    record({{"case", "old_expiry_fixture_geometry"},
            {"fixture", QString::fromLatin1(QTest::currentDataTag())},
            {"old_elapsed_ms", oldElapsedMs},
            {"still_active_at_old_elapsed", remainingPositions.size()},
            {"additional_elapsed_ms", additionalMs},
            {"spans", spans}});
    if (wide) {
        QVERIFY2(!remainingPositions.isEmpty(), "the long spans must reproduce the old fixed-14s assumption");
    }
    if (additionalMs > 0) {
        scene.controller.runFrameSingleThread(additionalMs, now + oldElapsedMs + additionalMs);
    }
    QVERIFY(active(scene.controller).isEmpty());
    const qint64 expiredAt = now + oldElapsedMs + additionalMs;
    const auto oldReady = ready(scene.controller);
    const auto oldDeferred = deferred(scene.controller);
    QCOMPARE(oldReady.size() + oldDeferred.size(), 20);

    // Restore one comment with just its trailing edge still visible. Render remains stalled.
    const QString lateId = QStringLiteral("late-visible");
    const QString lateText = QStringLiteral("Late raster");
    const int width =
        scene.controller.m_textSpriteCache.ensureWidthEstimate(lateText, DanmakuRenderStyle::kTextPixelSize);
    const int speed = 120 + qHash(lateId) % 70;
    const int lagMs = (640 + 12 + width - 10) * 1000 / speed;
    scene.controller.appendComments({comment(lateId, lateText)}, lagMs);
    const auto lateSprite = active(scene.controller).value(lateId);
    QVERIFY(lateSprite != 0);
    const auto latest = scene.controller.renderSnapshot()->instances.front();
    QVERIFY(latest.x + latest.widthEstimate >= 10);
    QVERIFY(latest.x + latest.widthEstimate < 11);

    int firstTransfer = 0;
    bool activeAtTransfer = false;
    qreal visibleWidthAtTransfer = 0;
    QJsonArray receipts;
    QSet<DanmakuSpriteId> received;
    auto expectedReceipts = oldDeferred;
    expectedReceipts.insert(lateSprite);
    // A controlled 60ms between render syncs. The phase does not sleep or rely on wall time.
    for (int round = 1; round <= 21; ++round) {
        const auto rendered = scene.overlay.sync();
        for (const auto id : rendered.lastTransfer) {
            QVERIFY(!received.contains(id));
            received.insert(id);
            receipts.append(QJsonObject{{"sprite_id", static_cast<qint64>(id)}, {"sync_round", round}});
        }
        if (rendered.lastTransfer.contains(lateSprite)) {
            firstTransfer = round;
            activeAtTransfer = rendered.frameComments.contains(lateId);
            for (const auto &instance : scene.controller.renderSnapshot()->instances) {
                if (instance.commentId == lateId) {
                    visibleWidthAtTransfer =
                        std::max(0.0, std::min(640.0, instance.x + instance.widthEstimate) - std::max(0.0, instance.x));
                }
            }
        }
        for (const auto &id : rendered.frameComments)
            QCOMPARE(id, lateId);
        if (received.size() == expectedReceipts.size())
            break;
        scene.controller.runFrameSingleThread(60, expiredAt + round * 60);
        scene.controller.rasterizePendingSpritesWithinBudget();
    }
    QCOMPARE(received, expectedReceipts);
    QJsonArray cancelled;
    for (const auto id : oldReady.keys()) {
        QCOMPARE(scene.controller.m_textSpriteCache.m_rasters.constFind(id)->state,
                 DanmakuTextSpriteCache::RasterState::Registered);
        cancelled.append(static_cast<qint64>(id));
    }
    QCOMPARE(firstTransfer, 1);
    QCOMPARE(ready(scene.controller).size(), 0);
    QCOMPARE(deferred(scene.controller).size(), 0);
    record({{"case", "late_comment_after_expiration"},
            {"fixture", QString::fromLatin1(QTest::currentDataTag())},
            {"retired_comments", 20},
            {"retired_ready", oldReady.size()},
            {"retired_deferred", oldDeferred.size()},
            {"cancelled_inactive_raster_ids", cancelled},
            {"late_comment_id", lateId},
            {"first_transfer_round", firstTransfer},
            {"present_in_snapshot_when_image_transferred", activeAtTransfer},
            {"visible_width_at_transfer", visibleWidthAtTransfer},
            {"receipts", receipts}});
    QVERIFY2(activeAtTransfer && visibleWidthAtTransfer > 0,
             "an admitted comment had already left the viewport before its raster arrived");
}

void DanmakuRasterBacklogDiagnostic::liveBatchRecovery_data() {
    QTest::addColumn<bool>("stall");
    QTest::addColumn<bool>("overload");
    QTest::addColumn<int>("earlyUnique");
    QTest::newRow("no-stall") << false << false << 8;
    QTest::newRow("live-batch") << true << false << 8;
    QTest::newRow("all-near-exit") << true << true << 8;
    QTest::newRow("spare-capacity") << true << false << 1;
}

void DanmakuRasterBacklogDiagnostic::liveBatchRecovery() {
    QFETCH(bool, stall);
    QFETCH(bool, overload);
    QFETCH(int, earlyUnique);
    Scene scene;
    scene.controller.m_frameTimer.stop();
    scene.controller.setPlaybackPaused(false);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    constexpr int playbackPosition = 12000;
    constexpr int stallEndMs = 120;
    constexpr int frameMs = 60;
    struct Opportunity {
        DanmakuSpriteId spriteId = 0;
        qreal visibleFromMs = 0;
        qreal visibleUntilMs = 0;
        int firstCpuEligibleMs = -1;
    };
    QMap<QString, Opportunity> opportunities;
    QHash<DanmakuSpriteId, int> firstReceipt;
    QVector<DanmakuSpriteId> order;
    QJsonArray samples;
    bool bounded = true;

    auto nearExit = [&](const QString &id, const QString &text, int remainingMs) {
        const auto width = scene.controller.m_textSpriteCache.ensureWidthEstimate(text, 24);
        const int speed = 120 + qHash(id) % 70;
        const int lag = int((652 + width) * 1000.0 / speed - remainingMs);
        return comment(id, text, playbackPosition - lag);
    };
    auto registerOpportunities = [&](int timeMs) {
        const auto snapshot = scene.controller.renderSnapshot();
        for (const auto &instance : snapshot->instances) {
            if (opportunities.contains(instance.commentId)) {
                continue;
            }
            const int speed = 120 + qHash(instance.commentId) % 70;
            const qreal visibleUntil = timeMs + (instance.x + instance.widthEstimate) * 1000 / speed;
            opportunities.insert(instance.commentId, {instance.spriteId, qreal(timeMs), visibleUntil});
        }
    };
    auto sync = [&](int timeMs) {
        const auto producerBatch = ready(scene.controller);
        const auto result = scene.overlay.sync();
        QVERIFY(ready(scene.controller).isEmpty());
        QCOMPARE(producerBatch.size(), result.lastTransfer.size());
        bounded &= fitsOneBatch(result.lastTransfer.size(), result.transferredBytes);
        QJsonArray ids;
        for (const auto id : result.lastTransfer) {
            QVERIFY(!firstReceipt.contains(id));
            QVERIFY(producerBatch.contains(id));
            firstReceipt.insert(id, timeMs);
            order.append(id);
            ids.append(static_cast<qint64>(id));
        }
        samples.append(QJsonObject{
            {"t_ms", timeMs}, {"receipt_sprite_ids", ids}, {"cpu_bytes_received", result.transferredBytes}});
        const auto frame = scene.controller.renderSnapshot();
        for (const auto &instance : frame->instances) {
            auto &opportunity = opportunities[instance.commentId];
            if (opportunity.firstCpuEligibleMs < 0 && result.rasterImageBytes.contains(instance.spriteId) &&
                instance.x < 640 && instance.x + instance.widthEstimate > 0 && instance.y < 48) {
                opportunity.firstCpuEligibleMs = timeMs;
            }
        }
    };
    QVariantList early;
    for (int i = 0; i <= earlyUnique; ++i) {
        const QString id = QStringLiteral("initial-%1").arg(i);
        const QString text = QStringLiteral("short %1").arg(i % earlyUnique);
        early.append(overload ? nearExit(id, text, 175) : comment(id, text, playbackPosition - 1000));
    }
    scene.controller.appendComments(early, playbackPosition);
    registerOpportunities(0);
    QCOMPARE(opportunities.size(), earlyUnique + 1);
    QCOMPARE(ready(scene.controller).size(), earlyUnique);
    if (!stall) {
        sync(0);
    }
    scene.controller.runFrameSingleThread(stallEndMs, now + stallEndMs);
    const QString late = QStringLiteral("late-visible-witness");
    const QString duplicate = QStringLiteral("late-visible-duplicate");
    const QString witnessText = QStringLiteral("late new");
    const auto held = ready(scene.controller);
    scene.controller.appendComments({nearExit(late, witnessText, 25), nearExit(duplicate, witnessText, 25)},
                                    playbackPosition);
    registerOpportunities(stallEndMs);
    QCOMPARE(opportunities.size(), earlyUnique + 3);
    QCOMPARE(opportunities.value(late).spriteId, opportunities.value(duplicate).spriteId);
    QCOMPARE(opportunities.value("initial-0").spriteId,
             opportunities.value(QStringLiteral("initial-%1").arg(earlyUnique)).spriteId);
    QVERIFY(opportunities.value(late).visibleUntilMs < stallEndMs + frameMs);
    const auto afterArrival = ready(scene.controller);
    sync(stallEndMs);
    for (int step = 1; step <= 4; ++step) {
        const int timeMs = stallEndMs + step * frameMs;
        scene.controller.runFrameSingleThread(frameMs, now + timeMs);
        scene.controller.rasterizePendingSpritesWithinBudget();
        sync(timeMs);
    }
    QCOMPARE(firstReceipt.size(), earlyUnique + 1);
    QVERIFY(ready(scene.controller).isEmpty());
    QJsonArray ids;
    QJsonArray missed;
    QJsonArray requeued;
    for (const auto sprite : held.keys()) {
        if (!afterArrival.contains(sprite)) {
            requeued.append(static_cast<qint64>(sprite));
        }
    }
    for (auto it = opportunities.cbegin(); it != opportunities.cend(); ++it) {
        if (it->firstCpuEligibleMs < 0) {
            missed.append(it.key());
        }
        ids.append(QJsonObject{{"comment_id", it.key()},
                               {"sprite_id", static_cast<qint64>(it->spriteId)},
                               {"visible_from_ms", it->visibleFromMs},
                               {"visible_until_ms", it->visibleUntilMs},
                               {"first_node_receipt_ms", firstReceipt.value(it->spriteId, -1)},
                               {"first_cpu_ready_while_visible_ms", it->firstCpuEligibleMs}});
    }
    record({{"case", "live_batch_recovery"},
            {"fixture", QString::fromLatin1(QTest::currentDataTag())},
            {"stall_start_ms", stall ? 0 : -1},
            {"stall_end_ms", stall ? stallEndMs : -1},
            {"normal_frame_spacing_ms", frameMs},
            {"accepted_ids", ids},
            {"node_receipts", samples},
            {"missed_cpu_opportunity_ids", missed},
            {"requeued_active_sprite_ids", requeued},
            {"owned_before_witness", held.size()},
            {"owned_at_resume", afterArrival.size()},
            {"bounded", bounded},
            {"gl_first_submission_observed", false},
            {"pixels_observed", false}});
    if (!stall) {
        QCOMPARE(order, QVector<DanmakuSpriteId>({1, 2, 3, 4, 5, 6, 7, 8, 9}));
    }
    if (stall && !overload && earlyUnique == 8) {
        QCOMPARE(requeued.size(), 1);
        QCOMPARE(firstReceipt.value(opportunities.value(late).spriteId), stallEndMs);
        QCOMPARE(firstReceipt.value(static_cast<DanmakuSpriteId>(requeued.first().toInteger())), stallEndMs + frameMs);
    }
    if (overload) {
        QVERIFY(requeued.isEmpty());
        QCOMPARE(missed, QJsonArray({duplicate, late}));
    }
    if (earlyUnique == 1) {
        QCOMPARE(order, QVector<DanmakuSpriteId>({1, 2}));
        QCOMPARE(firstReceipt.value(1), stallEndMs);
        QCOMPARE(firstReceipt.value(2), stallEndMs);
        QVERIFY(requeued.isEmpty());
    }
    if (!overload) {
        QVERIFY2(missed.isEmpty(), "an accepted ID missed a CPU eligibility window after synchronization resumed");
    }
    QVERIFY2(bounded, "a render sync took more than one existing count/byte budget");
}

void DanmakuRasterBacklogDiagnostic::recreatedNodeHasNoPreviouslyReceivedImage() {
    Scene scene;
    scene.controller.m_frameTimer.stop();
    scene.controller.appendComments({comment("retained", sharedText(0))}, 1000);
    const auto first = scene.overlay.sync();
    QCOMPARE(first.rasterImageBytes.size(), 1);
    QCOMPARE(first.frameComments, QVector<QString>({"retained"}));
    tick(scene.controller);
    scene.overlay.node.reset();
    const auto recreated = scene.overlay.sync();
    QCOMPARE(recreated.frameComments, first.frameComments);
    QVERIFY(recreated.lastTransfer.isEmpty());
    QVERIFY(recreated.rasterImageBytes.isEmpty());
    record({{"case", "node_recreation_control_64"},
            {"live_comment_ids", 1},
            {"before_node_cpu_images", first.rasterImageBytes.size()},
            {"recreated_node_cpu_images", recreated.rasterImageBytes.size()}});
}

void DanmakuRasterBacklogDiagnostic::oversizeStillMakesProgress() {
    Scene scene(1.25);
    scene.controller.m_frameTimer.stop();
    scene.controller.appendComments({comment("large", QString(750, QChar('W'))), comment("ordinary", sharedText(0))},
                                    1000);
    QCOMPARE(ready(scene.controller).size(), 1);
    QVERIFY(rasterBytes(ready(scene.controller)) > 512 * 1024);
    const auto first = scene.overlay.sync();
    QCOMPARE(first.lastTransfer.size(), 1);
    QVERIFY(first.transferredBytes > 512 * 1024);
    tick(scene.controller);
    QCOMPARE(scene.overlay.sync().lastTransfer.size(), 1);
    QCOMPARE(deferred(scene.controller).size(), 0);
}

void DanmakuRasterBacklogDiagnostic::differentFontDoesNotShareRaster_data() {
    QTest::addColumn<bool>("wide");
    QTest::newRow("default-width") << false;
    QTest::newRow("forced-split") << true;
}

void DanmakuRasterBacklogDiagnostic::differentFontDoesNotShareRaster() {
    QFETCH(bool, wide);
    constexpr qreal dpr = 1.25;
    constexpr qint64 budget = 512 * 1024;
    const auto expectedBytes = [](int logicalWidth) {
        return qint64(std::ceil(logicalWidth * dpr)) * qint64(std::ceil(DanmakuRenderStyle::kItemHeightPx * dpr)) * 4;
    };
    DanmakuTextSpriteCache cache;
    QString text = sharedText(0);
    if (wide) {
        for (int suffix = 0; suffix < 16; ++suffix) {
            const auto bytes =
                expectedBytes(cache.ensureWidthEstimate(text, 24)) + expectedBytes(cache.ensureWidthEstimate(text, 28));
            if (bytes > budget) {
                break;
            }
            text.append(QString(32, QChar('W')));
        }
    }
    const auto base = cache.ensureSprite(text, 24, dpr);
    const auto duplicate = cache.ensureSprite(text, 24, dpr);
    const auto styled = cache.ensureSprite(text, 28, dpr);
    QCOMPARE(base.spriteId, duplicate.spriteId);
    QVERIFY(!duplicate.queuedRaster);
    QVERIFY(styled.queuedRaster);
    QVERIFY(base.spriteId != styled.spriteId);

    const qint64 baseBytes = expectedBytes(base.widthEstimate);
    const qint64 styledBytes = expectedBytes(styled.widthEstimate);
    const bool sameBatch = baseBytes + styledBytes <= budget;
    if (wide) {
        QVERIFY(!sameBatch);
    }
    const auto first = cache.rasterizePendingSprites(8, budget);
    const auto second = cache.rasterizePendingSprites(8, budget);
    QJsonArray actual;
    QVector<DanmakuSpriteId> ids;
    for (const auto &batch : {first, second}) {
        qint64 bytes = 0;
        for (const auto &upload : batch) {
            const auto measured = upload.image.sizeInBytes();
            const qint64 predicted = upload.spriteId == base.spriteId ? baseBytes : styledBytes;
            actual.append(QJsonObject{{"sprite_id", static_cast<qint64>(upload.spriteId)},
                                      {"physical_width", upload.image.width()},
                                      {"physical_height", upload.image.height()},
                                      {"predicted_rgba_bytes", predicted},
                                      {"actual_image_bytes", measured}});
            QCOMPARE(measured, predicted);
            bytes += measured;
            ids.append(upload.spriteId);
        }
        QVERIFY(fitsOneBatch(batch.size(), bytes));
    }
    record({{"case", "distinct_font_raster_budget"},
            {"fixture", QString::fromLatin1(QTest::currentDataTag())},
            {"base_width", base.widthEstimate},
            {"styled_width", styled.widthEstimate},
            {"dpr", dpr},
            {"budget_bytes", budget},
            {"old_two_images_same_batch_assumption", sameBatch},
            {"images_in_first_batch", first.size()},
            {"images_in_second_batch", second.size()},
            {"images", actual}});
    QCOMPARE(first.size(), sameBatch ? 2 : 1);
    QCOMPARE(second.size(), sameBatch ? 0 : 1);
    QCOMPARE(ids, QVector<DanmakuSpriteId>({base.spriteId, styled.spriteId}));
    QVERIFY(cache.rasterizePendingSprites(8, budget).isEmpty());
}

QTEST_MAIN(DanmakuRasterBacklogDiagnostic)
#include "danmaku_raster_backlog_diagnostic.moc"

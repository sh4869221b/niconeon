#include "comments/CommentTimeline.hpp"

class DanmakuRasterSliceTest : public QObject {
    Q_OBJECT
    using Cache = DanmakuTextSpriteCache;
    static bool published(DanmakuController &c) {
        QDeadlineTimer deadline(3000);
        while (!c.m_rasterWorker.hasReadyResult() && !deadline.hasExpired())
            QThread::yieldCurrentThread(); // Test barrier. Do not deliver the GUI wake.
        return c.m_rasterWorker.hasReadyResult();
    }

  private slots:
    void initTestCase() {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        qputenv("NICONEON_DANMAKU_WORKER", "off");
        qputenv("NICONEON_QA_RASTER", "worker");
    }

    void matchingReservation() {
        PaintGate gate(1);
        DanmakuController c(nullptr, [&] { gate.beforePaint(); });
        const auto release = qScopeGuard([&] { gate.release.release(); });
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.prepareUpcoming({"B", "A"});
        QTRY_VERIFY(gate.entered.load());
        QVERIFY(gate.offGui.load());
        c.appendComments({comment("a", "A"), comment("b", "B"), comment("c", "A")}, 0);
        c.prepareUpcoming({}); // Actual empty hint following the GUI drain.
        QCOMPARE(c.activeItemCount(), 3);
        const auto scene = c.renderSnapshot();
        QCOMPARE(scene->instances[0].spriteId, scene->instances[2].spriteId);
        QVERIFY(c.m_pendingSpriteUploads.isEmpty());
        gate.release.release();
        QVERIFY(published(c));
        QVERIFY(c.collectReadySpriteRaster());
        QCOMPARE(c.m_previewHits, 2);
        const auto uploads = c.takePendingSpriteUploads(1);
        QCOMPARE(uploads.size(), 2);
        Cache oracle;
        oracle.ensureSprite("A", DanmakuRenderStyle::kTextPixelSize, 1);
        oracle.ensureSprite("B", DanmakuRenderStyle::kTextPixelSize, 1);
        const auto expected = oracle.rasterizePendingSprites(8, kBatchBytes);
        QCOMPARE(expected.size(), 2);
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(uploads[i].spriteId, scene->instances[i].spriteId);
            QCOMPARE(uploads[i].image, expected[i].image);
        }
        QCoreApplication::processEvents();
        c.rasterizePendingSpritesWithinBudget();
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
        QCOMPARE(gate.attempts.load(), 2);
    }

    void readyOverlap() {
        PaintGate gate(2);
        DanmakuController c(nullptr, [&] { gate.beforePaint(); });
        const auto release = qScopeGuard([&] { gate.release.release(); });
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.prepareUpcoming({"A"});
        QTRY_COMPARE(c.m_previewImages.size(), 1);
        c.prepareUpcoming({"A"});
        c.appendComments({comment("a", "A")}, 0);
        QCOMPARE(c.takePendingSpriteUploads(1).size(), 1);
        QCOMPARE(gate.attempts.load(), 1);
        QCOMPARE(c.m_previewHits, 1);
    }

    void inFlightOverlap() {
        PaintGate gate(1);
        DanmakuController c(nullptr, [&] { gate.beforePaint(); });
        const auto release = qScopeGuard([&] { gate.release.release(); });
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.prepareUpcoming({"A"});
        QTRY_VERIFY(gate.entered.load());
        c.prepareUpcoming({"A", "later"});
        gate.release.release();
        QVERIFY(published(c));
        c.appendComments({comment("a", "A")}, 0);
        QCOMPARE(c.takePendingSpriteUploads(1).size(), 1);
        QCOMPARE(c.m_previewHits, 1);
        QCOMPARE(gate.attempts.load(), 1);
    }

    void lanePressure() {
        PaintGate gate(1);
        DanmakuController c(nullptr, [&] { gate.beforePaint(); });
        const auto release = qScopeGuard([&] { gate.release.release(); });
        c.m_frameTimer.stop();
        c.setViewportSize(800, 84);
        c.setLaneMetrics(42, 2);
        c.setPlaybackPaused(false);
        QVariantList rows;
        QStringList keys;
        for (int i = 0; i < 11; ++i) {
            const auto text = QString("key%1").arg(i);
            keys << text;
            rows << comment(QString::number(i), text);
        }
        rows << comment("duplicate", "key0");
        c.prepareUpcoming(keys);
        QTRY_VERIFY(gate.entered.load());
        c.appendComments(rows, 0);
        const auto scene = c.renderSnapshot();
        QCOMPARE(scene->instances.size(), 12);
        QCOMPARE(scene->instances.first().spriteId, scene->instances.last().spriteId);
        gate.release.release();
        int received = 0;
        for (int expected : {8, 3}) {
            QTRY_COMPARE(c.m_pendingSpriteUploads.size(), expected);
            const auto uploads = c.takePendingSpriteUploads(1);
            QVERIFY(batchBytes(uploads) <= kBatchBytes);
            for (const auto &upload : uploads) {
                QCOMPARE(upload.spriteId, scene->instances[received].spriteId);
                QCOMPARE(scene->instances[received].commentId, QString::number(received));
                ++received;
            }
            c.rasterizePendingSpritesWithinBudget();
        }
        QCOMPARE(received, 11);
        QCOMPARE(c.m_previewHits, 0);
        QCOMPARE(c.activeItemCount(), 12);
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
    }

    void cancelJoined() {
        PaintGate gate(1);
        DanmakuController c(nullptr, [&] { gate.beforePaint(); });
        const auto release = qScopeGuard([&] { gate.release.release(); });
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.prepareUpcoming({"A"});
        QTRY_VERIFY(gate.entered.load());
        c.appendComments({comment("old", "A")}, 0);
        c.resetForSeek();
        c.setRenderDevicePixelRatio(1.25);
        c.appendComments({comment("new", "A")}, 0);
        gate.release.release();
        QVERIFY(published(c));
        QVERIFY(!c.collectReadySpriteRaster());
        QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 1);
        const auto actual = c.takePendingSpriteUploads(1);
        QCOMPARE(c.renderSnapshot()->instances.first().commentId, QString("new"));
        QCOMPARE(actual[0].spriteId, c.renderSnapshot()->instances.first().spriteId);
        QCOMPARE(actual[0].image.devicePixelRatio(), 1.25);
        QCOMPARE(c.m_previewHits, 0);
        QCOMPARE(gate.attempts.load(), 2);
    }

#ifdef EARLY_CANDIDATE
    void retryInvalidResult() {
        PaintGate gate(1);
        DanmakuController c(nullptr, [&] { gate.beforePaint(); });
        const auto release = qScopeGuard([&] { gate.release.release(); });
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.prepareUpcoming({"A", "B"});
        QTRY_VERIFY(gate.entered.load());
        c.appendComments({comment("a", "A"), comment("b", "B")}, 0);
        gate.release.release();
        QVERIFY(published(c));
        QCOMPARE(c.m_rasterWorker.m_result->uploads.size(), 2);
        c.m_rasterWorker.m_result->uploads[1].logicalSize.setWidth(-1);
        QVERIFY(!c.collectReadySpriteRaster());
        QVERIFY(c.m_pendingSpriteUploads.isEmpty());
        QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 2);
        const auto uploads = c.takePendingSpriteUploads(1);
        for (int i = 0; i < 2; ++i)
            QCOMPARE(uploads[i].spriteId, c.renderSnapshot()->instances[i].spriteId);
        QCOMPARE(c.m_previewHits, 0);
        QCOMPARE(gate.attempts.load(), 4);
    }

    void boundaryAndFilters() {
        using namespace niconeon;
        const CommentList events{{"a", 0, "ok", "A"}, {"b", 1, "ng", "hidden"}, {"c", 50, "ok", "A"},
                                 {"d", 51, "ok", "B"}, {"e", 100, "ok", "C"}, {"f", 101, "ok", "D"}};
        FilterEngine filters;
        filters.addNgUser("ng");
        CommentTimeline t("test", events);
        const PlaybackTick start{0, false, true};
        QVERIFY(t.previewFor(start, filters).isEmpty());
        const auto restore = t.process({start}, filters, {});
        QVERIFY(restore && restore->replacesOverlay && restore->emitComments.isEmpty());
        QCOMPARE(t.previewFor(start, filters), QStringList({"A"}));
        QVERIFY(t.previewFor({0, true, false}, filters).isEmpty());
        QVERIFY(t.previewFor({100, false, false}, filters).isEmpty());
        CommentTimeline later("later", {{"a", 51, "ok", "B"}, {"b", 100, "ok", "C"}, {"c", 101, "ok", "D"}});
        QVERIFY(later.process({start}, filters, {}));
        QCOMPARE(later.previewFor(start, filters), QStringList({"B", "C"}));
        QVERIFY(filters.addRegexFilter({1, "C", {}}));
        QVERIFY(t.previewFor(start, filters).isEmpty());
        const auto real = t.process({{100, false, false}}, filters, {});
        QVERIFY(real);
        QCOMPARE(real->emitComments.size(), 3);
        QCOMPARE(real->emitComments[0].commentId, QString("a"));
        QCOMPARE(real->emitComments[1].commentId, QString("c"));
        QCOMPARE(real->emitComments[2].commentId, QString("d"));
    }
#endif
};
QTEST_MAIN(DanmakuRasterSliceTest)
#include "early_contract_test.moc"

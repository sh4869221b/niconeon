#include "../support/MockHttpServer.hpp"
#include "app/ApplicationController.hpp"
#include "comments/CommentTimeline.hpp"
#include "playback/MpvItem.hpp"
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <limits>
using namespace niconeon;
namespace {
class SeekTestPlayer : public MpvItem {
  public:
    qint64 positionMs() const override {
        return clock;
    }
    qint64 durationMs() const override {
        return 24000;
    }
    quint64 seek(qint64 target) override {
        requestedPosition = target;
        return ++latestRequest;
    }

    qint64 clock = 0;
    qint64 requestedPosition = 0;
    quint64 latestRequest = 0;
};
} // namespace

class ControllerTest : public QObject {
    Q_OBJECT
    QTemporaryDir m_settings;
  private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName("NiconeonTest");
        QCoreApplication::setApplicationName("ControllerTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        qputenv("NICONEON_DANMAKU_WORKER", "off");
    }
    void ratesAndFileUrls() {
        QCOMPARE(
            ApplicationController::normalizedPresets({3.5, 1.5, 1.5, 0.1, std::numeric_limits<double>::quiet_NaN()}),
            QVector<double>({0.5, 1.5, 3.0}));
        QCOMPARE(ApplicationController::normalizedPresets({}), QVector<double>({1.0, 1.5, 2.0}));
        QCOMPARE(ApplicationController::localPath("file:///tmp/hello%20%E6%97%A5.mp4"),
                 QStringLiteral("/tmp/hello 日.mp4"));
        QCOMPARE(ApplicationController::localPath(" /tmp/hello.mp4 "), QStringLiteral("/tmp/hello.mp4"));
    }
    void failedSeekRecoversAndStaleFailureCannotCancelNewSeek() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        MpvItem player;
        controller.attachPlayer(&player);
        controller.seek(0);
        QVERIFY(controller.seekPending());
        controller.seek(0);
        QVERIFY(controller.seekPending());
        emit player.seekFailed(1); // First request must not cancel the second.
        QVERIFY(controller.seekPending());
        emit player.seekFailed(2);
        QVERIFY(!controller.seekPending());
        controller.seek(0); // With no media loaded libmpv actually rejects this.
        QVERIFY(controller.seekPending());
        QTRY_VERIFY(!controller.seekPending());
        controller.shutdown();
    }

    void seekEventsRequireTheLatestReplyAndANewSeekBeforeRestart() {
        MpvSeekTracker tracker;
        tracker.start(1);
        QVERIFY(!tracker.reply(1, true));
        tracker.seeking();
        tracker.start(2);
        QVERIFY(!tracker.reply(1, false));
        tracker.restarted();
        QCOMPARE(tracker.takeLandedRequest(), 0);

        QVERIFY(!tracker.reply(2, true));
        tracker.restarted(); // An old restart may arrive even after the new command reply.
        QCOMPARE(tracker.takeLandedRequest(), 0);
        tracker.seeking();
        QCOMPARE(tracker.takeLandedRequest(), 0);
        tracker.restarted();
        QCOMPARE(tracker.takeLandedRequest(), 2);
        tracker.restarted();
        QCOMPARE(tracker.takeLandedRequest(), 0);

        tracker.start(3);
        QVERIFY(tracker.reply(3, false));
        tracker.seeking();
        tracker.restarted();
        QCOMPARE(tracker.takeLandedRequest(), 0);

        tracker.start(4);
        tracker.fileBoundary(); // The queued START_FILE from the preceding load may arrive first.
        QVERIFY(!tracker.reply(4, true));
        tracker.seeking();
        tracker.restarted();
        QCOMPARE(tracker.takeLandedRequest(), 4);

        tracker.start(5);
        QVERIFY(!tracker.reply(5, true));
        tracker.fileBoundary();
        tracker.seeking();
        tracker.restarted();
        QCOMPARE(tracker.takeLandedRequest(), 0);

        tracker.start(6);
        QVERIFY(!tracker.reply(6, true));
        tracker.seeking();
        tracker.restarted();
        tracker.cancel(); // Media replacement or overflow before time-pos is read.
        QCOMPARE(tracker.takeLandedRequest(), 0);
    }

    void pausedSeekRestoresOnlyFromTheLandingClock_data() {
        QTest::addColumn<qint64>("start");
        QTest::addColumn<qint64>("target");
        QTest::addColumn<qint64>("landing");
        QTest::addColumn<int>("expectedCount");
        QTest::addColumn<bool>("timeout");
        QTest::addColumn<bool>("failure");
        QTest::newRow("150ms forward") << 7250LL << 7400LL << 7399LL << 3 << false << false;
        QTest::newRow("150ms backward") << 7399LL << 7250LL << 7250LL << 2 << false << false;
        QTest::newRow("same position") << 7399LL << 7399LL << 7399LL << 3 << false << false;
        QTest::newRow("zero is an empty restoration") << 7250LL << 0LL << 0LL << 0 << false << false;
        QTest::newRow("timeout then a different landing") << 7250LL << 7400LL << 7399LL << 3 << true << false;
        QTest::newRow("timeout then the same landing") << 7250LL << 7250LL << 7250LL << 2 << true << false;
        QTest::newRow("failed seek restores the observed position") << 7250LL << 7400LL << 7250LL << 2 << false << true;
    }

    void pausedSeekRestoresOnlyFromTheLandingClock() {
        QFETCH(qint64, start);
        QFETCH(qint64, target);
        QFETCH(qint64, landing);
        QFETCH(int, expectedCount);
        QFETCH(bool, timeout);
        QFETCH(bool, failure);
        MockHttpServer server;
        QVERIFY(server.start());
        server.handler = [&server](const QByteArray &request) {
            const auto threads = R"({"meta":{"status":200},"data":{"threads":[{"comments":[
                {"id":"first","vposMs":7200,"body":"same text","userId":"u"},
                {"id":"second","vposMs":7220,"body":"same text","userId":"u"},
                {"id":"between","vposMs":7333,"body":"between positions","userId":"u"}]}]}})";
            return MockHttpServer::Reply{request.startsWith("GET") ? server.watch() : QByteArray(threads)};
        };
        ServiceOptions options;
        options.memoryStore = true;
        options.fetch.watchBaseUrl = server.baseUrl().resolved(QUrl(QStringLiteral("watch/")));
        options.fetch.allowLoopbackHttp = true;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile media(directory.filePath(QStringLiteral("sm90001.mp4")));
        QVERIFY(media.open(QIODevice::WriteOnly));
        media.close();
        SeekTestPlayer player;
        player.clock = start;
        player.setPaused(true);
        ApplicationController controller(options);
        controller.attachPlayer(&player);
        controller.setCommentsVisible(true);
        controller.danmaku()->setViewportSize(1280, 720);
        auto *service = controller.findChild<CommentService *>();
        QVERIFY(service);
        QVector<PlaybackBatchResult> restores;
        connect(service, &CommentService::commentsReady, &controller, [&restores](const PlaybackBatchResult &batch) {
            if (batch.replacesOverlay)
                restores.append(batch);
        });
        controller.openVideo(media.fileName());
        player.setPaused(true);
        QTRY_COMPARE(restores.size(), 1);
        // Seek batches report the exclusive cursor, one millisecond before the seek clock.
        QCOMPARE(restores.first().lastPositionMs, start - 1);
        restores.clear();

        controller.seek(18000);
        const auto oldRequest = player.latestRequest;
        controller.seek(target);
        const auto currentRequest = player.latestRequest;
        QCOMPARE(player.requestedPosition, target);
        QVERIFY(currentRequest != oldRequest);
        emit player.seekLanded(oldRequest, 18000);
        emit player.seekFailed(oldRequest);
        controller.setCommentsVisible(false);
        controller.setCommentsVisible(true);
        QTest::qWait(120); // Polls can still see the old clock, even inside the old tolerance.
        QVERIFY(controller.seekPending());
        QVERIFY(restores.isEmpty());
        QVERIFY(controller.danmaku()->renderSnapshot()->instances.isEmpty());

        if (timeout) {
            auto *timer = controller.findChild<QTimer *>(QStringLiteral("seekReconciliationTimer"));
            QVERIFY(timer);
            QCOMPARE(timer->interval(), 5000);
            QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
            QVERIFY(!controller.seekPending());
            QTRY_COMPARE(restores.size(), 1);
            QCOMPARE(restores.first().lastPositionMs, start - 1);
        }
        player.clock = landing;
        if (failure)
            emit player.seekFailed(currentRequest);
        else
            emit player.seekLanded(currentRequest, landing);
        emit player.seekLanded(currentRequest, landing);
        QVERIFY(!controller.seekPending());
        QTRY_COMPARE(restores.size(), timeout && landing != start ? 2 : 1);
        const auto &restored = restores.last();
        QCOMPARE(restored.lastPositionMs, landing - 1);
        QCOMPARE(restored.emitComments.size(), expectedCount);
        QTRY_COMPARE(controller.danmaku()->renderSnapshot()->instances.size(), expectedCount);
        QSet<QString> visibleIds;
        for (const auto &instance : controller.danmaku()->renderSnapshot()->instances)
            visibleIds.insert(instance.commentId);
        QCOMPARE(visibleIds.size(), expectedCount);
        if (expectedCount > 0) {
            QVERIFY(visibleIds.contains(QStringLiteral("first")));
            QVERIFY(visibleIds.contains(QStringLiteral("second")));
        }
        QCOMPARE(visibleIds.contains(QStringLiteral("between")), expectedCount == 3);
        controller.shutdown();
    }

    void seekReconciliationTimerIsSingleAndClearsPendingState() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        MpvItem player;
        controller.attachPlayer(&player);
        auto *timer = controller.findChild<QTimer *>(QStringLiteral("seekReconciliationTimer"));
        QVERIFY(timer);
        for (int index = 0; index < 20; ++index)
            controller.seek(0);
        QVERIFY(controller.seekPending());
        QVERIFY(timer->isActive());
        QCOMPARE(timer->interval(), 5000);
        QVERIFY(timer->isSingleShot());
        QCOMPARE(controller.findChildren<QTimer *>(QStringLiteral("seekReconciliationTimer")).size(), 1);
        // Deterministically simulate expiry before the media event loop runs.
        QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
        QVERIFY(!controller.seekPending());
        QVERIFY(!timer->isActive());
        controller.seek(0);
        QVERIFY(timer->isActive());
        controller.shutdown();
        controller.seek(0);
        QVERIFY(!controller.seekPending());
        QVERIFY(!timer->isActive());
    }

    void restorationBatchUsesItsOwnClockWhilePaused() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        MpvItem player;
        controller.attachPlayer(&player);
        controller.setCommentsVisible(true);
        controller.danmaku()->setViewportSize(1280, 720);
        player.setPaused(true);
        controller.danmaku()->setPlaybackPaused(true);
        auto *service = controller.findChild<CommentService *>();
        QVERIFY(service);
        QCOMPARE(player.positionMs(), 0);
        PlaybackBatchResult batch;
        batch.lastPositionMs = 15000;
        batch.processedTicks = 1;
        batch.emitComments = {
            {QStringLiteral("restored"), 10000, QStringLiteral("u"), QStringLiteral("visible while paused")}};
        emit service->commentsReady(batch);
        QTRY_VERIFY(controller.danmaku()->renderSnapshot() &&
                    !controller.danmaku()->renderSnapshot()->instances.isEmpty());
        const auto snapshot = controller.danmaku()->renderSnapshot();
        QCOMPARE(snapshot->instances.size(), 1);
        const auto &item = snapshot->instances.first();
        QVERIFY(item.x < 1280);
        QVERIFY(item.x > 0);
        QCOMPARE(player.positionMs(), 0);
        QVERIFY(player.paused());
        QVERIFY(controller.danmaku()->playbackPaused());
        controller.shutdown();
    }

    void aSlightlyEarlierLandingReplacesAlreadyRestoredComments() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        MpvItem player;
        controller.attachPlayer(&player);
        controller.setCommentsVisible(true);
        controller.danmaku()->setViewportSize(1280, 720);
        controller.danmaku()->setPlaybackPaused(true);
        auto *service = controller.findChild<CommentService *>();
        QVERIFY(service);

        CommentTimeline timeline(QStringLiteral("seek-rebase"),
                                 {{QStringLiteral("first"), 3500, QStringLiteral("u"), QStringLiteral("same text")},
                                  {QStringLiteral("second"), 4000, QStringLiteral("u"), QStringLiteral("same text")}});
        const FilterEngine filters;
        const auto profile = makeRuntimeProfile(RuntimeProfile::High);
        const auto requested = timeline.process({{7000, true, true}}, filters, profile);
        QVERIFY(requested);
        QCOMPARE(requested->emitComments.size(), 2);
        emit service->commentsReady(*requested);
        QTRY_VERIFY(controller.danmaku()->renderSnapshot() &&
                    controller.danmaku()->renderSnapshot()->instances.size() == 2);

        // A 50 ms earlier clock observation is inside the landing tolerance but
        // still creates a replacement batch in the timeline.
        const auto earlier = timeline.process({{6950, true, false}}, filters, profile);
        QVERIFY(earlier);
        QVERIFY(earlier->replacesOverlay);
        QCOMPARE(earlier->emitComments.size(), 2);
        emit service->commentsReady(*earlier);
        QTRY_VERIFY(controller.danmaku()->renderSnapshot() &&
                    controller.danmaku()->renderSnapshot()->instances.size() == 2);
        const auto frame = controller.danmaku()->renderSnapshot();
        QVERIFY(frame->instances[0].commentId != frame->instances[1].commentId);

        const auto zero = timeline.process({{0, true, true}}, filters, profile);
        QVERIFY(zero);
        QVERIFY(zero->replacesOverlay);
        QVERIFY(zero->emitComments.isEmpty());
        emit service->commentsReady(*zero);
        QTRY_VERIFY(controller.danmaku()->renderSnapshot() &&
                    controller.danmaku()->renderSnapshot()->instances.isEmpty());
        controller.shutdown();
    }

    void doesNotDisplayAQueuedBatchBeforeSeekReconciliation() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        MpvItem player;
        controller.attachPlayer(&player);
        controller.setCommentsVisible(true);
        controller.danmaku()->setViewportSize(1280, 720);
        controller.danmaku()->setPlaybackPaused(true);
        auto *service = controller.findChild<CommentService *>();
        QVERIFY(service);
        PlaybackBatchResult old;
        old.lastPositionMs = 7000;
        old.processedTicks = 1;
        old.emitComments = {{QStringLiteral("stale"), 3500, QStringLiteral("u"), QStringLiteral("old frame")}};
        emit service->commentsReady(old);
        QTRY_VERIFY(controller.danmaku()->renderSnapshot() &&
                    controller.danmaku()->renderSnapshot()->instances.size() == 1);

        controller.seek(0);
        QVERIFY(controller.seekPending());
        controller.setCommentsVisible(false);
        controller.setCommentsVisible(true);
        emit service->commentsReady(old);
        // Do not turn the Qt event loop here; the real libmpv no-media reply
        // may reconcile the artificial seek before this stale delivery check.
        QVERIFY(controller.danmaku()->renderSnapshot()->instances.isEmpty());
        controller.shutdown();
    }

    void successfulNgRemovesUnadmittedSourceBatchRows() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        controller.setCommentsVisible(true);
        controller.danmaku()->setPlaybackPaused(true);
        auto *service = controller.findChild<CommentService *>();
        QVERIFY(service);
        PlaybackBatchResult batch;
        batch.lastPositionMs = 0;
        for (int i = 0; i < 400; ++i)
            batch.emitComments.push_back({QString::number(i), 0, "blocked", QStringLiteral("pending %1").arg(i)});
        emit service->commentsReady(batch);
        QTest::qWait(120); // No render consumer: the source cursor is backpressured.
        QVERIFY(controller.danmaku()->pendingCommentCountForTesting() > 0);
        QSet<QString> alreadyVisible;
        for (const auto &item : controller.danmaku()->renderSnapshot()->instances)
            alreadyVisible.insert(item.commentId);
        emit service->ngAdded(AddNgUserResult{true, "token", "blocked"});
        QCOMPARE(controller.danmaku()->pendingCommentCountForTesting(), 0);
        PlaybackBatchResult next;
        next.emitComments = {{"allowed", 0, "other-user", "still visible"}};
        emit service->commentsReady(next);
        QElapsedTimer timer;
        timer.start();
        bool sawAllowed = false;
        while (timer.elapsed() < 700) {
            controller.danmaku()->takePendingSpriteUploads();
            QTest::qWait(10);
            for (const auto &item : controller.danmaku()->renderSnapshot()->instances) {
                if (item.commentId == "allowed")
                    sawAllowed = true;
                else
                    QVERIFY(alreadyVisible.contains(item.commentId));
            }
        }
        QVERIFY(sawAllowed);
        QCOMPARE(controller.danmaku()->renderSnapshot()->instances.size(), 1);
        controller.shutdown();
    }
    void emptySeekReplacementDiscardsBackpressuredRasterAndSourceRows() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        SeekTestPlayer player;
        controller.attachPlayer(&player);
        controller.setCommentsVisible(true);
        auto *danmaku = controller.danmaku();
        danmaku->setViewportSize(1280, 720);
        danmaku->setPlaybackPaused(true);
        auto *service = controller.findChild<CommentService *>();
        QVERIFY(service);

        controller.seek(7000);
        player.clock = 7000;
        emit player.seekLanded(1, player.clock);
        PlaybackBatchResult previous;
        previous.replacesOverlay = true;
        previous.lastPositionMs = player.clock;
        for (int i = 0; i < 400; ++i)
            previous.emitComments.push_back({QString::number(i), 6000, "old", QStringLiteral("旧コメント %1").arg(i)});
        emit service->commentsReady(previous);
        QTRY_VERIFY(danmaku->rasterMetrics().backpressured > 0);
        QVERIFY(danmaku->pendingCommentCountForTesting() > 0);
        QVERIFY(controller.performanceTotals().admitted > 0);
        QVERIFY(controller.performanceTotals().admitted < 400);

        controller.seek(0);
        emit player.seekLanded(1, 7000);
        QVERIFY(controller.seekPending());
        player.clock = 0;
        emit player.seekLanded(2, player.clock);
        PlaybackBatchResult empty;
        empty.replacesOverlay = true;
        emit service->commentsReady(empty);
        QVERIFY(!controller.seekPending());
        QCOMPARE(danmaku->pendingCommentCountForTesting(), 0);
        bool staleVisible = false;
        QObject observation;
        connect(danmaku, &DanmakuController::renderSnapshotChanged, &observation, [danmaku, &staleVisible] {
            for (const auto &instance : danmaku->renderSnapshot()->instances)
                staleVisible |= instance.commentId != QStringLiteral("current");
        });
        QCOMPARE(danmaku->renderSnapshot()->instances.size(), 0);

        // Release the backpressure and require a fresh sprite so the old work
        // and the new session both have a chance to reach the real completion path.
        danmaku->takePendingSpriteUploads();
        PlaybackBatchResult current;
        current.emitComments = {{QStringLiteral("current"), 0, "new", QStringLiteral("新しいコメント")}};
        emit service->commentsReady(current);
        QTRY_COMPARE(danmaku->renderSnapshot()->instances.size(), 1);
        QCOMPARE(danmaku->renderSnapshot()->instances.first().commentId, QStringLiteral("current"));
        QVERIFY(!staleVisible);
        controller.shutdown();
    }
    void shutdownWaitsForBothOwnersAndNotifiesOnlyOnce() {
        for (int cycle = 0; cycle < 5; ++cycle) {
            ServiceOptions options;
            options.memoryStore = true;
            ApplicationController controller(options);
            QSignalSpy stopped(&controller, &ApplicationController::readyToQuit);
            QVariantList input;
            for (int i = 0; i < 128; ++i)
                input.push_back(
                    QVariantMap{{"comment_id", QString::number(i)}, {"text", QStringLiteral("終了 %1").arg(i)}});
            controller.danmaku()->appendComments(input, 0);
            controller.shutdown();
            QTRY_COMPARE(stopped.size(), 1);
            QVERIFY(controller.danmaku()->rasterStopped());
            QVERIFY(controller.findChild<CommentService *>()->isStopped());
            controller.shutdown();
            QTest::qWait(60); // Include any queued thread-finished notification.
            QCOMPARE(stopped.size(), 1);
        }
    }
    void settingsAndCommands() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController controller(options);
        QSignalSpy stopped(&controller, &ApplicationController::readyToQuit);
        controller.addSpeedPreset("1.75");
        QVERIFY(controller.speedPresets().contains(1.75));
        controller.removeSpeedPreset(1.75);
        QVERIFY(!controller.speedPresets().contains(1.75));
        controller.setCommentsVisible(false);
        QVERIFY(!controller.commentsVisible());
        controller.setCommentsVisible(true);
        QVERIFY(controller.commentsVisible());
        controller.setFontSizeLevel(20);
        QCOMPARE(controller.fontSizeLevel(), 2);
        QCOMPARE(controller.appFontPixelSize(), 16);
        controller.setFontSizeLevel(-20);
        QCOMPARE(controller.fontSizeLevel(), 0);
        controller.setPerfLogEnabled(true);
        QVERIFY(controller.perfLogEnabled());
        const auto oldProfile = controller.perfProfile();
        controller.cycleRuntimeProfile();
        QVERIFY(controller.perfProfile() != oldProfile);
        controller.shutdown();
        QTRY_COMPARE(stopped.size(), 1);
    }
};
QTEST_MAIN(ControllerTest)
#include "application_controller_test.moc"

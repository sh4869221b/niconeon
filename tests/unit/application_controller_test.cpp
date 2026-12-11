#include "app/ApplicationController.hpp"
#include "comments/CommentTimeline.hpp"
#include "playback/MpvItem.hpp"
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <limits>
using namespace niconeon;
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
    void explicitSettingsDoNotReadOrChangeTheDefaultProfile() {
        QTemporaryDir isolated;
        QVERIFY(isolated.isValid());
        const auto path = isolated.filePath(QStringLiteral("settings.ini"));
        QSettings regular;
        regular.setValue("ui/commentsVisible", true);
        regular.setValue("ui/fontSizeLevel", 1);
        regular.sync();
        {
            QSettings qa(path, QSettings::IniFormat);
            qa.setValue("ui/commentsVisible", false);
            qa.setValue("ui/fontSizeLevel", 0);
        }
        ServiceOptions options;
        options.memoryStore = true;
        {
            ApplicationController controller(options, nullptr, path);
            QVERIFY(!controller.commentsVisible());
            controller.setFontSizeLevel(2);
            controller.setCommentsVisible(false);
            controller.shutdown();
        }
        const QSettings qa(path, QSettings::IniFormat);
        QCOMPARE(qa.value("ui/fontSizeLevel").toInt(), 2);
        QCOMPARE(qa.value("ui/commentsVisible").toBool(), false);
        regular.sync();
        QCOMPARE(regular.value("ui/commentsVisible").toBool(), true);
        QCOMPARE(regular.value("ui/fontSizeLevel").toInt(), 1);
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

#include "app/CommentService.hpp"
#include <QSignalSpy>
#include <QTest>

using namespace niconeon;

class Callbacks final : public QObject {
    Q_OBJECT

    static ServiceOptions synthetic() {
        ServiceOptions options;
        options.memoryStore = true;
        return options;
    }

  private slots:
    void queuedFetchWarningBelongsToItsVideo() {
        ServiceOptions options;
        options.memoryStore = true;
        // The fetcher rejects this URL before any I/O. This uses the same
        // completed(error) path as a failed comment download.
        options.fetch.watchBaseUrl = QUrl("http://127.0.0.1/watch/");
        CommentService service(options);
        QSignalSpy filters(&service, &CommentService::filtersChanged);
        QSignalSpy warnings(&service, &CommentService::warning);
        QSignalSpy opened(&service, &CommentService::opened);
        QTRY_COMPARE(filters.size(), 1);
        service.openVideo("sm1.mp4", "sm1");
        QTRY_COMPARE(opened.size(), 1);
        QTRY_COMPARE(service.queueDepth(), 0);
        QCOMPARE(warnings.size(), 1);
        QVERIFY(warnings.first().first().toString().contains("untrusted watch endpoint"));

        // A second failed fetch posts its warning before the command ACK.
        // Navigate just before that queued callback is delivered on the GUI.
        struct SwitchVideo final : QObject {
            quint64 generation = 0;
            bool eventFilter(QObject *watched, QEvent *event) override {
                if (!generation && event->type() == QEvent::MetaCall)
                    generation = static_cast<CommentService *>(watched)->openVideo("local.mp4", {});
                return false;
            }
        } navigate;
        service.installEventFilter(&navigate);
        const auto old = service.openVideo("sm2.mp4", "sm2");
        QTRY_COMPARE(service.queueDepth(), 0);
        QVERIFY(navigate.generation > old);
        QCOMPARE(opened.size(), 2);
        QCOMPARE(opened.last().first().toULongLong(), navigate.generation);
        service.shutdown();
        QTRY_VERIFY(service.isStopped());
        qInfo().nospace() << "VIDEO_WARNING live=1 old=" << old << " current=" << navigate.generation
                          << " stale_warnings=" << warnings.size() - 1;
#ifdef EXPECT_SCOPED_WARNINGS
        QCOMPARE(warnings.size(), 1);
#else
        QCOMPARE(warnings.size(), 2);
        QCOMPARE(warnings.last().first(), warnings.first().first());
#endif
    }

    void acknowledgementsAndRefill() {
        CommentService service(synthetic());
        QSignalSpy snapshots(&service, &CommentService::filtersChanged);
        QSignalSpy errors(&service, &CommentService::operationFailed);
        QSignalSpy stopped(&service, &CommentService::stopped);
        QTRY_COMPARE(snapshots.size(), 1);
        QList<int> depths;
        const auto track = [&] { depths.append(service.queueDepth()); };
        connect(&service, &CommentService::operationFailed, &service, track);
        connect(&service, &CommentService::filtersChanged, &service, track);
        for (int cycle = 0; cycle < 2; ++cycle) {
            // No GUI dispatch until the 33rd enqueue has been attempted.
            for (int i = 0; i < 32; ++i)
                QVERIFY(cycle ? service.listFilters() : service.addRegexFilter("("));
            QVERIFY(!service.addNgUser("overflow"));
            QCOMPARE(service.queueDepth(), 32);
            QCOMPARE(service.highWaterMark(), 32);
            QTRY_COMPARE(service.queueDepth(), 0);
            QCOMPARE(depths.size(), 32);
            for (int i = 0; i < 32; ++i)
                QCOMPARE(depths[i], 32 - i);
            depths.clear();
        }
        QCOMPARE(errors.size(), 32);
        QCOMPARE(snapshots.size(), 33);
        service.shutdown();
        QTRY_COMPARE(stopped.size(), 1);
        QCOMPARE(service.queueDepth(), 0);
        qInfo() << "RECEIPT errors=32 refill=32 rejected=2 depth_at_callback=32..1";
    }

    void emptyReplacementAndReentrantClose() {
        CommentService service(synthetic());
        QSignalSpy opened(&service, &CommentService::opened);
        QSignalSpy replies(&service, &CommentService::commentsReady);
        QSignalSpy lost(&service, &CommentService::warning);
        QSignalSpy errors(&service, &CommentService::operationFailed);
        QSignalSpy stopped(&service, &CommentService::stopped);
        service.openVideo("one.mp4", {});
        QTRY_COMPARE(opened.size(), 1);
        QTRY_COMPARE(service.queueDepth(), 0);
        service.requestTick(50, false, false);
        service.requestTick(75, true, true);
        service.openVideo("two.mp4", {});
        const auto newest = service.openVideo("three.mp4", {});
        QTRY_COMPARE(opened.size(), 2);
        QTRY_COMPARE(service.queueDepth(), 0);
        QCOMPARE(opened.last().first().toULongLong(), newest);
        QCOMPARE(replies.size(), 0);
        QVERIFY(service.staleResults() >= 1);
        const auto stale = service.staleResults();
        const auto coalesced = service.coalescedTicks();
        int depthAtStop = -1;
        int callbacks = 0;
        connect(&service, &CommentService::stopped, &service, [&] { depthAtStop = service.queueDepth(); });
        connect(&service, &CommentService::commentsReady, &service, [&](const PlaybackBatchResult &result) {
            ++callbacks;
            QVERIFY(result.emitComments.isEmpty());
            QCOMPARE(result.processedTicks, 1);
            QCOMPARE(service.queueDepth(), 1);
            if (callbacks == 1) {
                QVERIFY(result.replacesOverlay);
                QCOMPARE(result.lastPositionMs, 249);
                service.requestTick(250, false, false);
                QCOMPARE(service.queueDepth(), 2);
                return;
            }
            QCOMPARE(callbacks, 2);
            QVERIFY(!result.replacesOverlay);
            QCOMPARE(result.lastPositionMs, 250);
            // The validated result still owns one command slot in its callback.
            for (int i = 0; i < 31; ++i)
                QVERIFY(service.addRegexFilter("("));
            QVERIFY(!service.listFilters());
            QVERIFY(service.setRuntimeProfile({}));
            service.requestTick(300, true, true);
            QCOMPARE(service.queueDepth(), 32);
            service.shutdown();
            service.shutdown();
            QVERIFY(!service.setRuntimeProfile({}));
            QVERIFY(!service.listFilters());
            service.requestTick(375, false, false);
            QCOMPARE(service.queueDepth(), 32);
        });
        service.requestTick(100, false, false);
        service.requestTick(200, true, true);
        service.requestTick(225, false, false);
        service.requestTick(250, false, false);
        QTRY_COMPARE(stopped.size(), 1);
        QCOMPARE(depthAtStop, 0);
        QCOMPARE(service.queueDepth(), 0);
        QCOMPARE(service.highWaterMark(), 32);
        QVERIFY(service.isStopped());
        QVERIFY(!service.addNgUser("post-stop"));
        QCOMPARE(service.coalescedTicks() - coalesced, quint64(2));
        QCOMPARE(service.staleResults() - stale, quint64(1));
        QCOMPARE(callbacks, 2);
        QCOMPARE(replies.size(), 2);
        QCOMPARE(lost.size(), 0);
#ifdef EXPECT_CLOSED_GATE
        QCOMPARE(errors.size(), 0);
#endif
        qInfo().nospace() << "RECEIPT replacement=249 resume=250 coalesced=2 stale_revision=1"
                          << " closed_depth=32 stopped_depth=" << depthAtStop << " late_errors=" << errors.size();
    }
};

QTEST_GUILESS_MAIN(Callbacks)
#include "callbacks.moc"

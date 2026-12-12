#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"
#include <QDateTime>
#include <QGuiApplication>
#include <QTest>
#include <chrono>
#include <future>
#include <memory>

namespace {
// The barrier orders the QA harness only. It never turns the GUI event loop.
bool completed(QObject *worker) {
    auto done = std::make_shared<std::promise<void>>();
    auto result = done->get_future();
    return QMetaObject::invokeMethod(
               worker, [done] { done->set_value(); }, Qt::QueuedConnection) &&
           result.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
}
constexpr int width = 1264;
constexpr int arm = ENTRY_ARM;
} // namespace

// Existing test access in both unmodified product trees.
class DanmakuRasterHandoffTest : public QObject {
    Q_OBJECT
    static int tick(DanmakuController &c, int ms) {
        const auto start = QDateTime::currentMSecsSinceEpoch() - ms;
        c.m_lastTickMs = start;
        c.onFrame();
        return int(c.m_lastTickMs - start);
    }
  private slots:
    void initTestCase() {
        qputenv("NICONEON_DANMAKU_WORKER", "on");
        QCOMPARE(QGuiApplication::platformName(), QString("windows"));
    }

    void firstCrossing_data() {
        QTest::addColumn<int>("n");
        QTest::addColumn<bool>("pending");
        for (int rows : {4608, 4609}) {
            QTest::newRow(qPrintable(QString("ordinary-%1").arg(rows))) << rows << false;
            QTest::newRow(qPrintable(QString("delayed-idle-ack-%1").arg(rows))) << rows << true;
        }
    }

    void firstCrossing() {
        QFETCH(int, n);
        QFETCH(bool, pending);
        DanmakuController c;
        c.m_frameTimer.stop();
        c.setViewportSize(width, 661);
        c.setPlaybackPaused(false);
        c.setGlyphWarmupEnabled(false);
        c.resetForSeek();
        QVERIFY(c.m_updateWorker);
        tick(c, 16);
        QVERIFY(completed(c.m_updateWorker));
        if (!pending)
            QCoreApplication::sendPostedEvents(&c, QEvent::MetaCall);
        bool idleBusy = c.m_workerBusy;
        QVariantList rows;
        for (int i = 0; i < n; ++i) {
            rows.append(QVariantMap{{"comment_id", QString::number(i)},
                                    {"user_id", i == n - 1 ? "motion-cap-witness" : "motion-cap"},
                                    {"at_ms", 1000},
                                    {"text", QStringLiteral("Motion QA %1").arg(i % 16)}});
        }
        c.appendComments(rows, 1000);
        QCOMPARE(c.renderSnapshot()->instances.size(), n);
        qreal topSpeed = 0;
        for (auto &row : std::as_const(c.m_items)) {
            QCOMPARE(row.x, qreal(width + 12));
            topSpeed = std::max(topSpeed, qreal(row.speedPxPerSec));
        }
        int crossed = 0, elapsed = 0, firstExpected = 0, advances = 0;
        for (int i = 1; i <= 6; ++i) {
            elapsed += tick(c, pending && i == 1 ? 80 : 16);
            QVERIFY(completed(c.m_updateWorker));
            QCoreApplication::sendPostedEvents(&c, QEvent::MetaCall);
            const auto snapshot = c.renderSnapshot();
            QCOMPARE(snapshot->instances.size(), n);
            qreal left = width + 12;
            for (int j = 0; j < n; ++j) {
                const auto &r = snapshot->instances[j];
                QCOMPARE(r.commentId, QString::number(j));
                left = std::min(left, r.x);
            }
            if (!firstExpected && topSpeed * elapsed > 12000)
                firstExpected = i;
            if (!crossed && left < width)
                crossed = i;
            if (left < width + 12)
                ++advances;
        }
        qInfo().nospace() << "ENTRY arm=" << arm << " rows=" << n << " delayed=" << int(pending)
                          << " idle_busy=" << int(idleBusy) << " expected_tick=" << firstExpected
                          << " crossed_tick=" << crossed << " moved=" << advances;
        QVERIFY(firstExpected > 0);
        const bool blocked = arm == 1 && pending && n == 4608;
        QCOMPARE(crossed, firstExpected + int(blocked));
        QCOMPARE(advances, 6 - int(blocked));
#if ENTRY_ARM
        c.stopMotionWorker();
        QTRY_VERIFY(c.isMotionWorkerStopped());
#endif
    }
};
QTEST_MAIN(DanmakuRasterHandoffTest)
#include "entry.moc"

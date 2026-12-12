#include "danmaku/DanmakuController.hpp"

#include <QDateTime>
#include <QGuiApplication>
#include <QTest>

class DanmakuRasterHandoffTest final : public QObject {
    Q_OBJECT

    static QVariantMap row(int id, qint64 time) {
        return {{"comment_id", QString::number(id)}, {"user_id", "fixture"}, {"at_ms", time}, {"text", "X"}};
    }

  private slots:
    void elapsed_data() {
        QTest::addColumn<int>("count");
        QTest::addColumn<int>("gap");
        QTest::addColumn<bool>("worker");
        for (int n : {4608, 4609}) {
            QTest::addRow("regular-%d", n) << n << 16 << true;
            QTest::addRow("late-%d", n) << n << 450 << true;
            QTest::addRow("manual-off-%d", n) << n << 450 << false;
        }
    }

    void elapsed() {
        QFETCH(int, count);
        QFETCH(int, gap);
        QFETCH(bool, worker);
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        qputenv("NICONEON_DANMAKU_WORKER", worker ? "on" : "off");
        DanmakuController d;
        d.m_frameTimer.stop();
        d.setGlyphWarmupEnabled(false);
        d.setViewportSize(640, 360);
        d.setPlaybackPaused(false);
        QCOMPARE(d.m_workerEnabled, worker);
        // Compute a supported input timestamp from the measured width and speed.
        // No row positions, lifetimes or worker results are overwritten.
        d.appendComments({row(0, 0)}, 0);
        QCOMPARE(d.activeItemCount(), 1);
        const auto seed = d.m_items[0];
        const auto lag = qRound(1000. * (seed.x + seed.widthEstimate) / seed.speedPxPerSec) - 240;
        QVERIFY(lag > 0 && lag < 15000);
        d.resetForSeek();
        QVariantList input;
        for (int i = 0; i < count; ++i)
            input.append(row(i, i ? lag : 0));
        d.appendComments(input, lag);
        QCOMPARE(d.activeItemCount(), count);
        QCOMPARE(d.m_items[0].commentId, QStringLiteral("0"));
        const qreal toEdge = (d.m_items[0].x + seed.widthEstimate) / seed.speedPxPerSec;
        QVERIFY(toEdge > 0.239 && toEdge < 0.241);
        const auto refX = d.m_items[1].x;
        const auto refSpeed = d.m_items[1].speedPxPerSec;
        d.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - gap;
        d.onFrame();
        QTRY_VERIFY_WITH_TIMEOUT(!d.m_workerBusy, 3000);
        const auto actualMs = qRound(1000. * (refX - d.m_items[1].x) / refSpeed);
        const auto state = d.renderSnapshot();
        QSet<QString> ids;
        qreal right = -999;
        for (const auto &item : state->instances) {
            ids.insert(item.commentId);
            if (item.commentId == "0")
                right = item.x + item.widthEstimate;
        }
        QCOMPARE(ids.size(), state->instances.size());
        QCOMPARE(ids.size(), d.activeItemCount());
        for (int i = 1; i < count; ++i)
            QVERIFY(ids.contains(QString::number(i)));
        const bool retained = ids.contains(QStringLiteral("0"));
        qInfo().nospace() << "GAP n=" << count << " worker=" << int(worker) << " gap_ms=" << gap
                          << " moved_ms=" << actualMs << " retained=" << int(retained) << " remaining=" << ids.size()
                          << " right=" << right;
#if !defined(UNCHANGED_MAIN)
        d.stopMotionWorker();
        QTRY_VERIFY_WITH_TIMEOUT(d.isMotionWorkerStopped(), 3000);
#endif
        // Same assertion on every tree. The wrapper requires the candidate's
        // isolated late-4609 failure and rejects any other failure.
        if (gap == 450 && worker) {
            QVERIFY2(retained, "enabled worker path retired the near-edge witness early");
            QCOMPARE(actualMs, 200);
            QVERIFY(right > 0.);
        } else if (gap == 450) {
            QVERIFY(!retained);
            QVERIFY(actualMs >= 450);
        } else {
            QVERIFY(retained);
            QVERIFY(actualMs > 0 && actualMs <= 200);
        }
    }
};

QTEST_MAIN(DanmakuRasterHandoffTest)
#include "gap.moc"

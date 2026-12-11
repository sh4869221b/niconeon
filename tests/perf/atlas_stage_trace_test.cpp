#include "danmaku/DanmakuAtlasStageTrace.hpp"
#include <QObject>
#include <QtTest>

class AtlasStageTraceTest : public QObject {
    Q_OBJECT
  private slots:
    void delayedPlacementVersusDeparture() {
        using Stage = DanmakuAtlasStageTrace::Stage;
        DanmakuAtlasStageTrace trace;
        quint64 node = 0;
        const QString recover = QStringLiteral("recover");
        const QString miss = QStringLiteral("miss");
        const auto first = trace.beginSync(node, 100);
        trace.observe(first, node, recover, 1, Stage::WaitingForPlacement, 65, 72, 80);
        trace.observe(first, node, miss, 2, Stage::WaitingForPlacement, 66, 72, 82);
        const auto second = trace.beginSync(node, 200);
        trace.observe(second, node, recover, 1, Stage::Placed, 65, 72, 80);
        trace.observe(second, node, miss, 2, Stage::WaitingForPlacement, 66, 72, 82);
        trace.submit(recover, 1, 240);
        trace.submit(recover, 1, 250); // A repeated render must keep the first submission.
        const auto third = trace.beginSync(node, 300);
        trace.observe(third, node, recover, 1, Stage::Placed, 65, 72, 80);
        const auto result = trace.finish();
        QCOMPARE(result.invalid, quint64(0));
        QCOMPARE(result.dropped, quint64(0));
        QCOMPARE(result.nodes, quint64(1));
        QCOMPARE(result.rows.size(), 2);
        const auto displayed = result.rows.value(recover);
        QCOMPARE(displayed.activeAt, qint64(100));
        QCOMPARE(displayed.queuedAt, qint64(65));
        QCOMPARE(displayed.handedAt, qint64(72));
        QCOMPARE(displayed.receivedAt, qint64(80));
        QCOMPARE(displayed.residentAt, qint64(200));
        QCOMPARE(displayed.submittedAt, qint64(240));
        const auto neverSubmitted = result.rows.value(miss);
        QCOMPARE(neverSubmitted.firstUnplacedAt, qint64(100));
        QCOMPARE(neverSubmitted.lastUnplacedAt, qint64(200));
        QCOMPARE(neverSubmitted.residentAt, qint64(0));
        QCOMPARE(neverSubmitted.submittedAt, qint64(0));
        QCOMPARE(neverSubmitted.lastStage, Stage::WaitingForPlacement);
        QCOMPARE(result.syncTimes[neverSubmitted.lastSync], qint64(300));
        QCOMPARE(trace.beginSync(node, 400), qsizetype(0));
    }

    void rejectsBadIdentityAndClock() {
        using Stage = DanmakuAtlasStageTrace::Stage;
        DanmakuAtlasStageTrace trace(1);
        quint64 node = 0;
        const QString id = QStringLiteral("known");
        const auto first = trace.beginSync(node, 100);
        trace.observe(first, node, id, 1, Stage::ImageAbsent, 0, 0, 0);
        trace.observe(first, node, id, 1, Stage::ImageAbsent, 0, 0, 0); // Duplicate.
        trace.observe(first, node, QStringLiteral("overflow"), 2, Stage::ImageAbsent, 0, 0, 0);
        const auto second = trace.beginSync(node, 200);
        trace.observe(second, node, id, 1, Stage::Placed, 180, 170, 190); // Inversion.
        trace.submit(id, 1, 220); // An unplaced sprite cannot be counted as an actual submission.
        const auto third = trace.beginSync(node, 300);
        trace.observe(third, node, id, 1, Stage::ImageAbsent, 0, 0, 0); // Re-entry after a gap.
        quint64 replacement = 0;
        trace.beginSync(replacement, 400);
        const auto result = trace.finish();
        QCOMPARE(result.invalid, quint64(4));
        QCOMPARE(result.dropped, quint64(1));
        QCOMPARE(result.nodes, quint64(2));
        QCOMPARE(result.rows.value(id).submittedAt, qint64(0));
    }
};

QTEST_APPLESS_MAIN(AtlasStageTraceTest)
#include "atlas_stage_trace_test.moc"

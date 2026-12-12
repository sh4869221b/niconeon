#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <algorithm>

class DanmakuRasterHandoffTest : public QObject {
    Q_OBJECT
    static QVariantMap row(const QString &id, const QString &text, qint64 t) {
        return {{"comment_id", id}, {"user_id", "fixed"}, {"text", text}, {"at_ms", t}};
    }
    static int rightInk(const QImage &image) {
        for (int x = image.width() - 1; x >= 0; --x)
            for (int y = 0; y < image.height(); ++y)
                if (qAlpha(image.pixel(x, y)) > 0)
                    return x + 1;
        return 0;
    }

  private slots:
    void exitInk_data() {
        QTest::addColumn<int>("phase");
        QTest::addColumn<bool>("held");
        QTest::addColumn<bool>("unforced");
        for (int phase : {0, 8, 16}) {
            QTest::addRow("ready-%d", phase) << phase << false << false;
            QTest::addRow("paint-held-%d", phase) << phase << true << false;
            for (int repeat = 0; repeat < 8; ++repeat)
                QTest::addRow("unforced-%d-%d", phase, repeat) << phase << false << true;
        }
    }
    void exitInk() {
        QFETCH(int, phase);
        QFETCH(bool, held);
        QFETCH(bool, unforced);
        QSemaphore entered, unlock;
#ifdef RASTER_CANDIDATE
        DanmakuController c(nullptr, [&] {
            if (held) {
                entered.release();
                unlock.tryAcquire(1, 3000);
            }
        });
#else
        DanmakuController c;
#endif
        c.m_frameTimer.stop();
        c.setViewportSize(640, 1000);
        c.setPlaybackPaused(false);
        QVariantList input;
        QMap<QString, QImage> images;
        DanmakuTextSpriteCache reference;
        for (const QString &id : {QStringLiteral("WWWWWWWW"), QStringLiteral("MMMMMMMM")}) {
            reference.ensureSprite(id, DanmakuRenderStyle::kTextPixelSize, 1);
            const auto image = reference.takePendingUpload(id, DanmakuRenderStyle::kTextPixelSize, 1).image;
            int edge = rightInk(image);
            QVERIFY(edge > 0);
            images.insert(id, image);
            const int speed = 120 + qHash(id) % 70;
            const qint64 lag = qint64((652 + edge) * 1000.0 / speed) - 35;
            input.append(row(id, id, 12000 - lag));
        }
        QElapsedTimer elapsed;
        elapsed.start();
        c.appendComments(input, 12000);
        const auto appendNs = elapsed.nsecsElapsed();
        // Model a known media step. Report actual wall delay separately, including oversleep.
        if (unforced && phase)
            QThread::msleep(phase);
        if (phase)
            c.runFrameSingleThread(phase, 12000 + phase);
        auto checkNs = elapsed.nsecsElapsed();
#ifdef RASTER_CANDIDATE
        const bool claimed = unforced && c.collectReadySpriteRaster();
#endif
        const auto snapshot = c.renderSnapshot();
        QCOMPARE(snapshot->instances.size(), 2);
        for (const auto &i : snapshot->instances) {
            QVERIFY(i.y >= 0 && i.y + 42 <= 1000);
            QVERIFY(i.x + rightInk(images.value(i.commentId)) > 1);
        }
        int expected = 2;
#ifdef RASTER_CANDIDATE
        if (unforced) {
            expected = claimed ? 2 : 0;
        } else if (held) {
            QVERIFY(entered.tryAcquire(1, 1000));
            QVERIFY(!c.collectReadySpriteRaster());
            expected = 0;
        } else {
            QDeadlineTimer deadline(2000);
            while (!c.m_rasterWorker.hasReadyResult() && !deadline.hasExpired())
                QThread::yieldCurrentThread();
            QVERIFY(c.collectReadySpriteRaster());
        }
#endif
        const auto timely = c.takePendingSpriteUploads(1);
        QCOMPARE(timely.size(), expected);
        c.runFrameSingleThread(60 - phase, 12060);
        for (const auto &i : c.renderSnapshot()->instances)
            QVERIFY(i.x + rightInk(images.value(i.commentId)) <= 0);
#ifdef RASTER_CANDIDATE
        if (expected == 0) {
            if (held)
                unlock.release(2);
            if (unforced) {
                QDeadlineTimer deadline(2000);
                while (!c.m_rasterWorker.hasReadyResult() && !deadline.hasExpired())
                    QThread::yieldCurrentThread();
                QVERIFY(c.collectReadySpriteRaster());
            }
            QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 2);
        }
#endif
        const auto late = c.takePendingSpriteUploads(1);
        QCOMPARE(late.size(), 2 - expected);
        auto all = timely + late;
        for (const auto &i : snapshot->instances) {
            const auto pos =
                std::find_if(all.cbegin(), all.cend(), [&](const auto &u) { return u.spriteId == i.spriteId; });
            QVERIFY(pos != all.cend());
            QCOMPARE(pos->image, images.value(i.commentId));
        }
        qInfo() << "INK_WINDOW" << "phase_ms" << phase << "hold_requested" << held << "timely" << timely.size()
                << "late" << late.size() << "unforced" << unforced << "append_ns" << appendNs << "precheck_ns"
                << checkNs;
    }
    void leadingOversize() {
        DanmakuController c;
        c.m_frameTimer.stop();
        c.setViewportSize(640, 1000);
        c.setPlaybackPaused(true);
        c.appendComments({row("big", QString(320, 'M'), 0), row("small", "small", 0)}, 0);
        QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 1);
        auto first = c.takePendingSpriteUploads(1);
        QCOMPARE(first.size(), 1);
        QCOMPARE(first[0].spriteId, c.renderSnapshot()->instances.front().spriteId);
        QVERIFY(first[0].image.sizeInBytes() > 524288);
        QVERIFY(c.rasterizePendingSpritesWithinBudget());
        QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 1);
        auto second = c.takePendingSpriteUploads(1);
        QCOMPARE(second[0].spriteId, c.renderSnapshot()->instances.back().spriteId);
        QVERIFY(second[0].image.sizeInBytes() <= 524288);
        QVERIFY(!c.rasterizePendingSpritesWithinBudget());
        qInfo() << "LEADING_SINGLE" << first[0].image.sizeInBytes() << second[0].image.sizeInBytes();
    }
};

int main(int argc, char **argv) {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
#ifdef RASTER_CANDIDATE
    qputenv("NICONEON_QA_RASTER", "worker");
#endif
    QGuiApplication app(argc, argv);
    DanmakuRasterHandoffTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "deadline.moc"

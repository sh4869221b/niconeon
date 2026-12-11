#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "draw_receipts.hpp"
#include "playback/GraphicsEnvironment.hpp"
#include "playback/MpvItem.hpp"
#include "../../support/MockHttpServer.hpp"

#include <QGuiApplication>
#include <QFileInfo>
#include <QMutex>
#include <QQuickWindow>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <utility>

using namespace niconeon;

namespace {
QMutex drawMutex;
QSet<QString> drawnIds;

QSet<QString> drawn() {
    QMutexLocker lock(&drawMutex);
    return drawnIds;
}

void clearDraws() {
    QMutexLocker lock(&drawMutex);
    drawnIds.clear();
}

class ControlledClockPlayer : public MpvItem {
  public:
    using MpvItem::MpvItem;

    qint64 positionMs() const override {
        ++reads;
        return clock;
    }
    quint64 seek(qint64 target) override {
        if (!controllerOnly)
            return MpvItem::seek(target);
        const auto request = ++seekRequest;
        QTimer::singleShot(0, this, [this, request, target] { emit seekLanded(request, target); });
        return request;
    }

    bool controllerOnly = false;
    qint64 clock = 0;
    mutable int reads = 0;
    quint64 seekRequest = 0;
};

QStringList sorted(const QSet<QString> &ids) {
    auto result = ids.values();
    result.sort();
    return result;
}

QStringList activeIds(const DanmakuController &overlay) {
    QStringList ids;
    for (const auto &instance : overlay.renderSnapshot()->instances)
        ids.append(instance.commentId);
    ids.sort();
    return ids;
}
} // namespace

void zeroFirstPlaybackDraw(const QStringList &ids) {
    QMutexLocker lock(&drawMutex);
    for (const auto &id : ids) {
        if (!id.isEmpty())
            drawnIds.insert(id);
    }
}

class ZeroFirstPlayback : public QObject {
    Q_OBJECT
    QTemporaryDir m_settings;

  private slots:
    void initTestCase() {
        QVERIFY(m_settings.isValid());
        QVERIFY(QFileInfo::exists(qEnvironmentVariable("NICONEON_ZERO_QA_CLIP")));
        QCoreApplication::setOrganizationName(QStringLiteral("NiconeonZeroFirstPlaybackQA"));
        QCoreApplication::setApplicationName(QStringLiteral("ZeroFirstPlayback"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settings.path());
    }

    void firstAdvance_data() {
        QTest::addColumn<int>("zeroCount");
        QTest::addColumn<bool>("late");
        QTest::newRow("preloaded-single") << 1 << false;
        QTest::newRow("preloaded-dense") << 24 << false;
        QTest::newRow("late-single") << 1 << true;
        QTest::newRow("late-dense") << 24 << true;
    }

    void firstAdvance() {
        QFETCH(int, zeroCount);
        QFETCH(bool, late);

        QSet<QString> expected;
        QJsonArray entries;
        for (int i = 0; i < zeroCount; ++i) {
            const auto id = QStringLiteral("zero-%1").arg(i);
            expected.insert(id);
            entries.append(QJsonObject{{"id", id}, {"vposMs", 0}, {"body", id}, {"userId", "fixture"}});
        }
        const auto adjacent = QStringLiteral("adjacent");
        expected.insert(adjacent);
        entries.append(QJsonObject{{"id", adjacent}, {"vposMs", 1}, {"body", adjacent}, {"userId", "fixture"}});
        const auto payload =
            QJsonDocument(QJsonObject{
                              {"meta", QJsonObject{{"status", 200}}},
                              {"data", QJsonObject{{"threads", QJsonArray{QJsonObject{{"comments", entries}}}}}}})
                .toJson(QJsonDocument::Compact);

        MockHttpServer server;
        QVERIFY(server.start());
        server.handler = [&server, &payload, late](const QByteArray &request) {
            if (request.startsWith("GET"))
                return MockHttpServer::Reply{server.watch()};
            return MockHttpServer::Reply{payload, 200, 0, late};
        };
        ServiceOptions options;
        options.memoryStore = true;
        options.fetch.watchBaseUrl = server.baseUrl().resolved(QUrl(QStringLiteral("watch/")));
        options.fetch.allowLoopbackHttp = true;

        clearDraws();
        const bool controllerOnly = qEnvironmentVariableIntValue("NICONEON_ZERO_QA_CONTROLLER_ONLY") == 1;
        int swaps = 0;
        QQuickWindow window;
        connect(&window, &QQuickWindow::frameSwapped, &window, [&swaps] { ++swaps; }, Qt::QueuedConnection);
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.resize(640, 480);
        ControlledClockPlayer player(window.contentItem());
        player.controllerOnly = controllerOnly;
        player.setSize(window.size());
        player.setPaused(true);
        QVector<PlaybackBatchResult> receipts;
        ApplicationController controller(options);
        DanmakuRenderNodeItem renderer(window.contentItem());
        renderer.setSize(window.size());
        renderer.setZ(1);
        renderer.setController(controller.danmaku());
        controller.attachPlayer(&player);
        controller.danmaku()->setViewportSize(window.width(), window.height());

        const auto *service = controller.findChild<CommentService *>();
        QVERIFY(service);
        QSignalSpy opened(service, &CommentService::opened);
        QSignalSpy playerErrors(&player, &MpvItem::errorOccurred);
        QSignalSpy landed(&player, &MpvItem::seekLanded);
        connect(service, &CommentService::commentsReady, &controller,
                [&receipts](const PlaybackBatchResult &result) { receipts.append(result); });
        if (!late) {
            connect(&player, &MpvItem::pausedChanged, &player, [&player] {
                if (!player.paused())
                    player.clock = 1;
            });
        }
        controller.openVideo(qEnvironmentVariable("NICONEON_ZERO_QA_CLIP"));
        const auto beginPlayback = [&] {
            if (controllerOnly)
                player.setPaused(false);
            else
                window.show();
        };

        if (late) {
            beginPlayback();
            QTRY_VERIFY_WITH_TIMEOUT(!player.paused(), 5000);
            QTRY_VERIFY_WITH_TIMEOUT(server.hasHeldReplies(), 5000);
            const int readsBeforeRelease = player.reads;
            QTRY_VERIFY_WITH_TIMEOUT(player.reads > readsBeforeRelease, 1000);
            QCOMPARE(player.clock, 0);
            QVERIFY(opened.isEmpty());
            QVERIFY(receipts.isEmpty());
            player.clock = 1;
            server.releaseHeldReplies();
        } else {
            QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 5000);
            QVERIFY(player.paused());
            QTRY_VERIFY_WITH_TIMEOUT(receipts.size() >= 2 && receipts.last().lastPositionMs == 0, 5000);
            QVERIFY(receipts.first().replacesOverlay);
            QVERIFY(!receipts.last().replacesOverlay);
            QCOMPARE(receipts.first().lastPositionMs, -1);
            for (const auto &receipt : std::as_const(receipts))
                QVERIFY(receipt.emitComments.isEmpty());
            QVERIFY(activeIds(*controller.danmaku()).isEmpty());
            beginPlayback();
        }

        QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 5000);
        QCOMPARE(opened.first().at(1).value<CommentSource>(), CommentSource::Network);
        QCOMPARE(opened.first().at(2).toLongLong(), zeroCount + 1);
        if (!controllerOnly) {
            QTRY_VERIFY_WITH_TIMEOUT(player.MpvItem::positionMs() > 0 && swaps > 0, 5000);
            QCOMPARE(window.rendererInterface()->graphicsApi(), QSGRendererInterface::OpenGL);
        }
        QVERIFY2(playerErrors.isEmpty(), qPrintable(playerErrors.isEmpty() ? QString{} : playerErrors.first().at(0).toString()));
        const auto emittedIds = [&receipts] {
            QStringList ids;
            for (const auto &receipt : std::as_const(receipts)) {
                for (const auto &comment : receipt.emitComments)
                    ids.append(comment.commentId);
            }
            ids.sort();
            return ids;
        };
        QTRY_VERIFY_WITH_TIMEOUT(emittedIds().contains(adjacent), 5000);
        const auto firstRestore = receipts.first();
        QVERIFY(firstRestore.replacesOverlay);
        QCOMPARE(firstRestore.lastPositionMs, late ? 0 : -1);
        QCOMPARE(firstRestore.emitComments.size(), late ? zeroCount : 0);
        QTRY_COMPARE_WITH_TIMEOUT(activeIds(*controller.danmaku()), emittedIds(), 4000);
        if (!controllerOnly)
            QTRY_COMPARE_WITH_TIMEOUT(sorted(drawn()), emittedIds(), 4000);
        for (const auto &receipt : std::as_const(receipts)) {
            QCOMPARE(receipt.droppedComments, 0);
            QCOMPARE(receipt.coalescedComments, 0);
        }
        const auto emittedAtStartup = emittedIds();
        qInfo() << "startup stage" << (late ? "held-after-0-poll" : "preloaded-paused-0")
                << "source" << emittedIds() << "active" << activeIds(*controller.danmaku())
                << (controllerOnly ? "controller-only" : "atlas-GL") << sorted(drawn())
                << "actual-video-ms" << player.MpvItem::positionMs();

        // A real paused zero seek must still clear the overlay, even when the
        // natural opening case lost its zero IDs.
        player.setPaused(true);
        player.clock = 0;
        receipts.clear();
        controller.seek(0);
        QTRY_COMPARE_WITH_TIMEOUT(landed.size(), 1, 5000);
        QCOMPARE(landed.first().at(1).toLongLong(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.seekPending() && receipts.size() >= 2 &&
                                     receipts.last().lastPositionMs == 0,
                                 5000);
        QVERIFY(receipts.first().replacesOverlay);
        for (const auto &receipt : std::as_const(receipts))
            QVERIFY(receipt.emitComments.isEmpty());
        QVERIFY(activeIds(*controller.danmaku()).isEmpty());
        if (controllerOnly) {
            qInfo() << "synthetic zero seek landing: empty source and snapshot";
        } else {
            const int swapsBeforeSettling = swaps;
            window.requestUpdate();
            QTRY_VERIFY_WITH_TIMEOUT(swaps > swapsBeforeSettling, 3000);
            clearDraws();
            const int swapsBeforePausedCheck = swaps;
            window.requestUpdate();
            QTRY_VERIFY_WITH_TIMEOUT(swaps > swapsBeforePausedCheck, 3000);
            QVERIFY(drawn().isEmpty());
            qInfo() << "paused zero seek: empty source, snapshot and atlas GL";
        }

        // Record startup separately before the explicit seek cleared its state.
        QVERIFY2(emittedAtStartup == sorted(expected),
                 controllerOnly ? "opening IDs did not reach delivery and activation"
                                : "opening IDs did not reach delivery, activation and GL submission");
    }
};

int main(int argc, char **argv) {
    for (const auto *name : {"NICONEON_SYNTHETIC_COMMENTS", "NICONEON_AUTO_VIDEO_PATH", "NICONEON_AUTO_PERF_LOG",
                             "NICONEON_AUTO_EXIT_MS", "QT_QPA_PLATFORM", "QT_QUICK_BACKEND",
                             "QSG_RHI_SHADER_DISK_CACHE_LOAD", "QSG_RHI_SHADER_DISK_CACHE_SAVE"})
        qunsetenv(name);
    qputenv("NICONEON_DANMAKU_RENDERER", "atlas");
    qputenv("NICONEON_MPV_AO", "null");
    qputenv("QT_DISABLE_SHADER_DISK_CACHE", "1");
    qputenv("QML_DISK_CACHE", "aot");
    configureGraphicsEnvironment();
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    ZeroFirstPlayback test;
    return QTest::qExec(&test, argc, argv);
}

#include "main.moc"

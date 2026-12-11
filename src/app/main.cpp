#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "playback/GraphicsEnvironment.hpp"
#include "playback/MpvItem.hpp"
#include "ui/LicenseProvider.hpp"
#include <QDebug>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QRegularExpression>
#include <QQuickWindow>
#include <QScreen>
#include <QStringList>
#include <QSGRendererInterface>
#include <QTemporaryDir>
#include <QTimer>
#include <clocale>
#include <optional>

int main(int argc, char *argv[]) {
    const bool qaRequested = qEnvironmentVariableIsSet("NICONEON_QA_PROFILE");
    const QString qaMode = qEnvironmentVariable("NICONEON_QA_PROFILE");
    const bool temporaryQa = qaMode == QStringLiteral("temporary");
    bool nativeQa = false;
#ifdef Q_OS_WIN
    static const QRegularExpression nativeQaPattern(
        QRegularExpression::anchoredPattern(QStringLiteral("native-[0-9a-f]{32}")));
    nativeQa = nativeQaPattern.match(qaMode).hasMatch();
#endif
    if (qaRequested && !temporaryQa && !nativeQa) {
        qCritical("NICONEON_QA_PROFILE must be temporary or a supported native QA session");
        return 2;
    }
    const bool switchProbeRequested = qEnvironmentVariableIsSet("NICONEON_QA_SWITCH_VIDEO");
    const QStringList switchPaths{qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH"),
                                  qEnvironmentVariable("NICONEON_QA_SWITCH_VIDEO")};
    const QStringList switchIds{QStringLiteral("sm90001"), QStringLiteral("sm90002")};
    if (switchProbeRequested) {
        if (!temporaryQa || qEnvironmentVariable("NICONEON_SYNTHETIC_COMMENTS")
                                .compare(QStringLiteral("ramp"), Qt::CaseInsensitive) != 0) {
            qCritical("QA switch probe requires a temporary profile and synthetic comments");
            return 2;
        }
        for (qsizetype i = 0; i < switchPaths.size(); ++i) {
            const QFileInfo fixture(switchPaths.at(i));
            if (!fixture.isAbsolute() || !fixture.isFile() || fixture.completeBaseName() != switchIds.at(i) ||
                fixture.suffix().compare(QStringLiteral("mp4"), Qt::CaseInsensitive) != 0) {
                qCritical("QA switch probe requires the two local video fixtures");
                return 2;
            }
        }
    }
    if (qaRequested) {
        // The default Qt scene graph and QML caches do not use ServiceOptions.
        // Suppress their disk writes and any explicit pipeline cache overrides
        // before Qt or the QML engine can initialize.
        qputenv("QT_DISABLE_SHADER_DISK_CACHE", "1");
        qputenv("QSG_RHI_DISABLE_SHADER_DISK_CACHE", "1");
        qputenv("QML_DISABLE_DISK_CACHE", "1");
        qunsetenv("QML_FORCE_DISK_CACHE");
        qunsetenv("QSG_RHI_PIPELINE_CACHE_LOAD");
        qunsetenv("QSG_RHI_PIPELINE_CACHE_SAVE");
    }
    niconeon::configureGraphicsEnvironment();
    setlocale(LC_NUMERIC, "C");
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE"))
        qputenv("QT_QUICK_CONTROLS_STYLE", "Fusion");
    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("sh4869221b"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("github.com"));
    QCoreApplication::setApplicationName(QStringLiteral("Niconeon"));
    // Both the retained video integration and sprite renderer require OpenGL.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    qmlRegisterType<MpvItem>("Niconeon", 1, 0, "MpvItem");
    qmlRegisterType<DanmakuController>("Niconeon", 1, 0, "DanmakuController");
    qmlRegisterType<DanmakuRenderNodeItem>("Niconeon", 1, 0, "DanmakuRenderNodeItem");
    qmlRegisterType<LicenseProvider>("Niconeon", 1, 0, "LicenseProvider");
    niconeon::ServiceOptions options;
    // Keep a diagnostic run out of the ordinary registry and data/cache
    // directories. The temporary directory outlives the controller and SQLite.
    std::optional<QTemporaryDir> qaProfile;
    QString settingsFile;
    if (qaRequested) {
        // Native QA uses the same default QSettings backend as production, in
        // a separate namespace chosen by a fresh test-only session ID.
        QCoreApplication::setOrganizationName(QStringLiteral("Niconeon-QA-") + qaMode);
        QCoreApplication::setOrganizationDomain(QStringLiteral("niconeon-qa.invalid"));
        qaProfile.emplace();
        if (!qaProfile->isValid()) {
            qCritical("Could not create the temporary Niconeon QA profile");
            return 2;
        }
        if (temporaryQa)
            settingsFile = qaProfile->filePath(QStringLiteral("settings.ini"));
        options.storePaths = niconeon::StorePaths{qaProfile->filePath(QStringLiteral("data.db")),
                                                 qaProfile->filePath(QStringLiteral("comment-cache.db"))};
        qInfo("Niconeon QA profile: %s", nativeQa ? "native" : "temporary");
    } else {
        options.fetch.cookie = qgetenv("NICONICO_COOKIE");
        if (options.fetch.cookie.isEmpty())
            options.fetch.cookie = qgetenv("NICONEON_NICONICO_COOKIE");
    }
    niconeon::ApplicationController controller(options, nullptr, settingsFile);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("application"), &controller);
    // Main.qml vetoes the initial close while the worker drains. quit() would
    // send another close request, which that handler vetoes again.
    QObject::connect(&controller, &niconeon::ApplicationController::readyToQuit, &app,
                     [] { QCoreApplication::exit(0); });
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app, [&controller] { controller.shutdown(); },
        Qt::QueuedConnection);
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/Niconeon/Main.qml")));
    if (qaRequested && !engine.rootObjects().isEmpty()) {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first())) {
            const auto logScale = [window](QScreen *) {
                qInfo("Niconeon QA display: dpr=%.2f", static_cast<double>(window->devicePixelRatio()));
            };
            logScale(window->screen());
            QObject::connect(window, &QWindow::screenChanged, window, logScale);
        }
    }
    // Test only: observe immutable overlay inputs during actual libmpv file
    // switches with the existing worker and renderer. No timers are installed
    // in a normal launch, and the synthetic fixture identities are distinct.
    QTimer switchTimer;
    QElapsedTimer switchDeadline;
    QMetaObject::Connection snapshotProbe;
    qsizetype expectedVideo = 0;
    int completedSwitches = 0;
    int positiveSamples = 0;
    int totalSnapshots = 0;
    bool switchFailed = false;
    bool switchPassed = false;
    const auto failSwitch = [&](const char *reason) {
        if (switchFailed)
            return;
        switchFailed = true;
        switchTimer.stop();
        qCritical("Niconeon QA switch FAIL: %s", reason);
        QTimer::singleShot(0, &controller, &niconeon::ApplicationController::shutdown);
    };
    if (switchProbeRequested) {
        const auto observeSnapshot = [&] {
            const auto frame = controller.danmaku()->renderSnapshot();
            if (!frame || !switchProbeRequested || switchFailed)
                return;
            const auto prefix = switchIds.at(expectedVideo) + QStringLiteral("-dummy-");
            ++totalSnapshots;
            for (const auto &instance : frame->instances) {
                if (!instance.commentId.startsWith(prefix)) {
                    failSwitch("render snapshot contains a comment from another video");
                    return;
                }
            }
        };
        snapshotProbe = QObject::connect(controller.danmaku(), &DanmakuController::renderSnapshotChanged, &app,
                                         observeSnapshot);
        switchDeadline.start();
        switchTimer.setInterval(80);
        QObject::connect(&switchTimer, &QTimer::timeout, &app, [&, observeSnapshot] {
            if (switchDeadline.elapsed() > 25000) {
                failSwitch("timed out awaiting a positive overlay for every switched video");
                return;
            }
            observeSnapshot();
            if (switchFailed)
                return;
            const auto frame = controller.danmaku()->renderSnapshot();
            if (QFileInfo(controller.selectedVideoPath()).absoluteFilePath() !=
                    QFileInfo(switchPaths.at(expectedVideo)).absoluteFilePath() ||
                !frame || frame->instances.size() < 3) {
                positiveSamples = 0;
                return;
            }
            // The snapshot signal verifies all the transitions, while two
            // nonempty timer samples prevent a vacuous always-empty pass.
            if (++positiveSamples < 2)
                return;
            qInfo("Niconeon QA switch phase=%d expected=%s active=%lld", completedSwitches,
                  qPrintable(switchIds.at(expectedVideo)), static_cast<long long>(frame->instances.size()));
            if (completedSwitches == 8) {
                switchPassed = true;
                switchTimer.stop();
                QObject::disconnect(snapshotProbe);
                qInfo("Niconeon QA switch PASS switches=%d snapshots=%d", completedSwitches, totalSnapshots);
                controller.shutdown();
                return;
            }
            positiveSamples = 0;
            expectedVideo = 1 - expectedVideo;
            ++completedSwitches;
            controller.openVideo(switchPaths.at(expectedVideo));
            observeSnapshot();
        });
        switchTimer.start();
    }
    bool exitOk = false;
    const int exitMs = qEnvironmentVariableIntValue("NICONEON_AUTO_EXIT_MS", &exitOk);
    if (exitOk && exitMs > 0)
        QTimer::singleShot(exitMs, &controller, &niconeon::ApplicationController::shutdown);
    const bool loadFailed = engine.rootObjects().isEmpty();
    const int exitCode = app.exec();
    QObject::disconnect(snapshotProbe);
    if (switchProbeRequested && (!switchPassed || switchFailed))
        return 3;
    return loadFailed ? 1 : exitCode;
}

#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "playback/GraphicsEnvironment.hpp"
#include "playback/MpvItem.hpp"
#include "ui/LicenseProvider.hpp"
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>
#include <clocale>
#ifdef NICONEON_APP_PROFILE
#include "app_profile.hpp"
#include <QFileInfo>
#include <QTemporaryDir>
#include <optional>
#endif

int main(int argc, char *argv[]) {
#ifdef NICONEON_APP_PROFILE
    const bool temporaryProfile = qEnvironmentVariableIsSet("NICONEON_PERF_TEMP_PROFILE");
    const bool atlasResidencyTrace = qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_RESIDENCY_TRACE");
    const bool atlasPlacementPolicy = qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_PLACEMENT_POLICY");
#ifdef NICONEON_ATLAS_REASON_QA
    if (qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_REJECTION_REASONS") &&
        (!atlasPlacementPolicy ||
         qEnvironmentVariable("NICONEON_APP_ATLAS_REJECTION_REASONS") != QStringLiteral("1"))) {
        qCritical("Placement reasons require the isolated atlas placement policy");
        return 2;
    }
    if (qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_FREE_RECTS") &&
        (qEnvironmentVariable("NICONEON_APP_ATLAS_FREE_RECTS") != QStringLiteral("1") ||
         qEnvironmentVariable("NICONEON_APP_ATLAS_REJECTION_REASONS") != QStringLiteral("1"))) {
        qCritical("The free-rectangle trial requires the isolated placement policy and reason observer");
        return 2;
    }
    if (qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_BACKING_DELTA") &&
        (qEnvironmentVariable("NICONEON_APP_ATLAS_BACKING_DELTA") != QStringLiteral("1") ||
         qEnvironmentVariable("NICONEON_APP_ATLAS_REJECTION_REASONS") != QStringLiteral("1") ||
         qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_FREE_RECTS"))) {
        qCritical("The backing delta trial requires the isolated shelf policy and reason observer");
        return 2;
    }
    if (qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_BACKING_FOOTPRINT") &&
        (qEnvironmentVariable("NICONEON_APP_ATLAS_BACKING_FOOTPRINT") != QStringLiteral("1") ||
         qEnvironmentVariable("NICONEON_APP_ATLAS_BACKING_DELTA") != QStringLiteral("1"))) {
        qCritical("The written footprint trial requires the isolated shelf backing delta mode");
        return 2;
    }
#endif
    const bool atlasMixedFixture = qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_MIXED_FIXTURE");
    const bool hasTestPageLimit = qEnvironmentVariableIsSet("NICONEON_APP_ATLAS_POLICY_TEST_PAGES");
    bool pageLimitOk = false;
    const int testPageLimit = qEnvironmentVariableIntValue("NICONEON_APP_ATLAS_POLICY_TEST_PAGES", &pageLimitOk);
    if (hasTestPageLimit &&
        (!atlasPlacementPolicy || !atlasMixedFixture || !pageLimitOk || testPageLimit < 1 || testPageLimit >= 8)) {
        qCritical("Reduced atlas test budget requires the isolated mixed fixture and a page count from 1 to 7");
        return 2;
    }
    if (atlasMixedFixture &&
        (!atlasPlacementPolicy || qEnvironmentVariable("NICONEON_APP_ATLAS_MIXED_FIXTURE") != "1")) {
        qCritical("Mixed atlas fixture requires the isolated atlas placement policy");
        return 2;
    }
    if ((atlasResidencyTrace || atlasPlacementPolicy) &&
        (!temporaryProfile ||
         (atlasResidencyTrace && qEnvironmentVariable("NICONEON_APP_ATLAS_RESIDENCY_TRACE") != QStringLiteral("1")) ||
         (atlasPlacementPolicy && qEnvironmentVariable("NICONEON_APP_ATLAS_PLACEMENT_POLICY") != QStringLiteral("1")) ||
         qEnvironmentVariableIntValue("NICONEON_RENDER_DIAGNOSTICS") != 1 ||
         qEnvironmentVariable("NICONEON_DANMAKU_RENDERER")
                 .trimmed()
                 .compare(QStringLiteral("frame_image"), Qt::CaseInsensitive) == 0)) {
        qCritical("Application atlas diagnostics require an isolated profile, atlas renderer, and render observer");
        return 2;
    }
    if (temporaryProfile) {
        const QFileInfo video(qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH"));
        if (qEnvironmentVariable("NICONEON_PERF_TEMP_PROFILE") != QStringLiteral("1") ||
            qEnvironmentVariableIsEmpty("NICONEON_APP_PROFILE_OUTPUT") ||
            qEnvironmentVariable("NICONEON_SYNTHETIC_COMMENTS") != QStringLiteral("ramp") || !video.isAbsolute() ||
            !video.isFile() || !niconeon::extractVideoId(video.fileName())) {
            qCritical("Temporary perf profile requires an output path and a local synthetic video fixture");
            return 2;
        }
        qputenv("QT_DISABLE_SHADER_DISK_CACHE", "1");
        qputenv("QSG_RHI_DISABLE_SHADER_DISK_CACHE", "1");
        qputenv("QML_DISABLE_DISK_CACHE", "1");
        qunsetenv("QML_FORCE_DISK_CACHE");
        qunsetenv("QSG_RHI_PIPELINE_CACHE_LOAD");
        qunsetenv("QSG_RHI_PIPELINE_CACHE_SAVE");
    }
#endif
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
    QString settingsFile;
#ifdef NICONEON_APP_PROFILE
    std::optional<QTemporaryDir> perfProfile;
    if (temporaryProfile) {
        QCoreApplication::setOrganizationName(QStringLiteral("Niconeon-Perf"));
        QCoreApplication::setOrganizationDomain(QStringLiteral("niconeon-perf.invalid"));
        perfProfile.emplace();
        if (!perfProfile->isValid()) {
            qCritical("Could not create a temporary performance profile");
            return 2;
        }
        settingsFile = perfProfile->filePath(QStringLiteral("settings.ini"));
        QSettings profileSettings(settingsFile, QSettings::IniFormat);
        profileSettings.setValue("ui/perfProfile", "high");
        profileSettings.setValue("ui/perfLogEnabled", true);
        profileSettings.sync();
        if (profileSettings.status() != QSettings::NoError) {
            qCritical("Could not seed the temporary performance profile");
            return 2;
        }
        options.storePaths = niconeon::StorePaths{perfProfile->filePath(QStringLiteral("data.db")),
                                                  perfProfile->filePath(QStringLiteral("comment-cache.db"))};
        qInfo("Niconeon perf profile: temporary");
    } else
#endif
    {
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
    bool exitOk = false;
    const int exitMs = qEnvironmentVariableIntValue("NICONEON_AUTO_EXIT_MS", &exitOk);
    if (exitOk && exitMs > 0)
        QTimer::singleShot(exitMs, &controller, &niconeon::ApplicationController::shutdown);
    const bool loadFailed = engine.rootObjects().isEmpty();
#ifdef NICONEON_APP_PROFILE
    niconeon::perf::AppProfile profile(engine.rootObjects(), atlasResidencyTrace,
                                       atlasPlacementPolicy ? controller.danmaku() : nullptr,
                                       hasTestPageLimit ? testPageLimit : 8);
#endif
    const int exitCode = app.exec();
#ifdef NICONEON_APP_PROFILE
    if (!profile.finish(controller))
        return 3;
#endif
    return loadFailed ? 1 : exitCode;
}

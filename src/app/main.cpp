#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "playback/GraphicsEnvironment.hpp"
#include "playback/MpvItem.hpp"
#include "ui/LicenseProvider.hpp"
#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTemporaryDir>
#include <QTimer>
#include <clocale>
#include <optional>

int main(int argc, char *argv[]) {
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
    if (qEnvironmentVariableIsSet("NICONEON_QA_PROFILE")) {
        if (qEnvironmentVariable("NICONEON_QA_PROFILE") != QStringLiteral("temporary")) {
            qCritical("NICONEON_QA_PROFILE must be unset or set to temporary");
            return 2;
        }
        qaProfile.emplace();
        if (!qaProfile->isValid()) {
            qCritical("Could not create the temporary Niconeon QA profile");
            return 2;
        }
        settingsFile = qaProfile->filePath(QStringLiteral("settings.ini"));
        options.storePaths = niconeon::StorePaths{qaProfile->filePath(QStringLiteral("data.db")),
                                                 qaProfile->filePath(QStringLiteral("comment-cache.db"))};
        qInfo("Niconeon QA profile: temporary");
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
    bool exitOk = false;
    const int exitMs = qEnvironmentVariableIntValue("NICONEON_AUTO_EXIT_MS", &exitOk);
    if (exitOk && exitMs > 0)
        QTimer::singleShot(exitMs, &controller, &niconeon::ApplicationController::shutdown);
    const bool loadFailed = engine.rootObjects().isEmpty();
    const int exitCode = app.exec();
    return loadFailed ? 1 : exitCode;
}

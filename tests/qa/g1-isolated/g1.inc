namespace {
bool qaResourceMatches(const QObject *dialog, const char *property, const QString &resource) {
    QFile file(resource);
    return file.open(QIODevice::ReadOnly | QIODevice::Text) && file.size() > 100 &&
           dialog->property(property).toString() == QString::fromUtf8(file.readAll());
}

void qaSmoke(QQuickWindow *window, niconeon::ApplicationController &controller, const QString &clip) {
    auto *player = window->findChild<MpvItem *>(QStringLiteral("player"));
    auto *about = window->findChild<QObject *>(QStringLiteral("aboutDialog"));
    auto *settings = window->findChild<QObject *>(QStringLiteral("settingsDialog"));
    if (!player || !about || !settings)
        qFatal("QA window objects unavailable");

    auto *timer = new QTimer(window);
    QObject::connect(timer, &QTimer::timeout, window,
                     [=, &controller, step = 0, pausedAt = qint64{0}, ticks = 0]() mutable {
        if (++ticks > 160)
            qFatal("QA timed out at stage %d", step);
        switch (step) {
        case 0:
            if (player->durationMs() < 51000 || player->positionMs() < 2000 ||
                controller.totalComments() != 156 || controller.danmaku()->renderSnapshot()->instances.isEmpty())
                return;
            if (controller.selectedVideoPath() != clip || player->paused() || !controller.commentsVisible())
                qFatal("QA autoload or default window state mismatch");
            controller.togglePause();
            ++step;
            break;
        case 1:
            if (!player->paused())
                return;
            pausedAt = player->positionMs();
            ++step;
            break;
        case 2:
            if (qAbs(player->positionMs() - pausedAt) > 150)
                qFatal("QA paused clock advanced");
            controller.setCommentsVisible(false);
            if (controller.commentsVisible() || !controller.danmaku()->renderSnapshot()->instances.isEmpty())
                qFatal("QA overlay did not clear");
            controller.setCommentsVisible(true);
            if (!controller.commentsVisible())
                qFatal("QA overlay was not enabled");
            controller.togglePause();
            ++step;
            break;
        case 3:
            if (player->paused() || player->positionMs() < pausedAt + 400 ||
                controller.danmaku()->renderSnapshot()->instances.isEmpty())
                return;
            if (!QMetaObject::invokeMethod(settings, "openAboutRequested"))
                qFatal("QA About signal unavailable");
            ++step;
            break;
        case 4:
            if (!about->property("opened").toBool())
                return;
            if (!qaResourceMatches(about, "appLicenseText", QStringLiteral(":/licenses/LICENSE")) ||
                !qaResourceMatches(about, "distributionLicenseText", QStringLiteral(":/licenses/COPYING")) ||
                !qaResourceMatches(about, "thirdPartyNoticesText", QStringLiteral(":/licenses/THIRD_PARTY_NOTICES.txt")))
                qFatal("QA About license text mismatch");
            if (!QMetaObject::invokeMethod(about, "close"))
                qFatal("QA About close unavailable");
            timer->stop();
            QFile receipt(qEnvironmentVariable("NICONEON_G1_PROOF"));
            if (!receipt.open(QIODevice::WriteOnly | QIODevice::NewOnly) || receipt.write("passed", 6) != 6 ||
                !receipt.flush())
                qFatal("QA hosted receipt could not be written");
            receipt.close();
            qInfo("G1_QA_SMOKE_PASSED");
            window->close();
            break;
        }
    });
    timer->start(200);
}
} // namespace

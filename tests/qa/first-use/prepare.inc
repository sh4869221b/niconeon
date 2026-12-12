    const bool serviceCase = mode == "service";
    const bool overlap = mode == "expose";
    const bool priming = mode == "thread" || mode == "ascii" || mode == "warm" ||
                         mode == "process" || mode == "other" || mode == "warmCold";
    const bool earlier = known && mode != "known";
    const qint64 origin = EarlyClock::ns();
    InkUse::epoch.store(origin);
    InkUse::lane = 1;
    InkUse::mark("setup");
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    qunsetenv("NICONEON_DANMAKU_RENDERER");
    QTemporaryDir settings;
    QVERIFY(settings.isValid());
    QCoreApplication::setOrganizationName("NiconeonTest");
    QCoreApplication::setApplicationName("FirstUseSynthetic");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    std::unique_ptr<niconeon::ApplicationController> app;
    std::unique_ptr<DanmakuController> direct;
    if (serviceCase) {
        qputenv("NICONEON_QA_PREVIEW", "1");
        qputenv("NICONEON_SYNTHETIC_COMMENTS", "ramp");
        niconeon::ServiceOptions options;
        options.memoryStore = true;
        app = std::make_unique<niconeon::ApplicationController>(options);
    } else {
        direct = std::make_unique<DanmakuController>();
    }
    auto &c = app ? *app->danmaku() : *direct;

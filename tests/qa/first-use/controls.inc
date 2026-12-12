    // Causal controls only. Finish and delete the prime BEFORE starting
    // the identical 950/1000/1050 schedule. No primed image reaches the scene.
    if (priming) {
        InkUse::mark("primeBegin");
        if (mode == "thread") {
            c.m_rasterWorker.start();
            QTRY_COMPARE_WITH_TIMEOUT(InkUse::runs.load(), 1, 3000);
        } else {
            std::unique_ptr<DanmakuController> previous;
            if (mode == "process") {
                previous = std::make_unique<DanmakuController>();
                previous->m_frameTimer.stop();
                previous->setViewportSize(viewport.width(), viewport.height());
                previous->setLaneMetrics(42, 6);
                previous->setPlaybackPaused(false);
            }
            auto &target = previous ? *previous : c;
            const auto seed = mode == "ascii" ? QStringLiteral("abc 123") :
                              mode == "other" ? QStringLiteral("東京 e\u0301 سلام 👩‍💻 1") : mixed;
            target.prepareUpcoming({seed});
            QTRY_VERIFY_WITH_TIMEOUT(!target.m_previewBusy, 3000);
            QCOMPARE(target.m_previewImages.size(), 1);
            target.expirePreview();
            QVERIFY(target.m_previewImages.isEmpty() && target.m_previewTexts.isEmpty());
            QVERIFY(target.m_pendingSpriteUploads.isEmpty());
            QCOMPARE(target.activeItemCount(), 0);
            QCOMPARE(target.widthMeasurementCountForTesting(), 0);
            previous.reset();
        }
        InkUse::mark("primeEnd");
    }
    // Separate perturbing arm. A read-only application fallback list lookup
    // uses Qt's recursive font database mutex. Never query installed names.
    // A slow lookup is a contention witness, not proof of the lock owner.
    std::jthread observer;
    if (mode == "probe") {
        InkUse::probe.store(true);
        observer = std::jthread([] {
            InkUse::lane = 3;
            if (!InkUse::entered.try_acquire_for(std::chrono::seconds(5)))
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            InkUse::mark("lookupBegin", 0, true);
            (void)QFontDatabase::applicationFallbackFontFamilies(QChar::Script_Common);
            InkUse::mark("lookupEnd", 0, true);
        });
    }
    InkUse::mark("schedule");

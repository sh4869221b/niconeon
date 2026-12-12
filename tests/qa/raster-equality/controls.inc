void DanmakuRasterSliceTest::pixelDiagnosticsControls() {
    using namespace PixelAudit;
    Upload ref{1, QSize(3, 2), QImage(3, 2, layout)};
    ref.image.fill(Qt::transparent);
    auto *p = ref.image.scanLine(1) + 4;
    p[0] = 13;
    p[1] = 24;
    p[2] = 32;
    p[3] = 96;
    auto trial = [&](QString name, auto edit) {
        Upload copy = ref;
        copy.image = ref.image.copy();
        edit(copy);
        return PixelAudit::compare(name, -1, copy, ref);
    };
    const auto alpha = trial("negative-alpha", [](Upload &u) { u.image.scanLine(1)[7] = 95; });
    QCOMPARE(alpha["changed"].toInt(), 1);
    QCOMPARE(alpha["alpha"].toInt(), 1);
    QCOMPARE(alpha["black"].toInt(), 0);
    QCOMPARE(alpha["white"].toInt(), 1);
    QVERIFY(!alpha["equal"].toBool());
    const auto rgb = trial("negative-color", [](Upload &u) { u.image.scanLine(1)[4] = 14; });
    QCOMPARE(rgb["changed"].toInt(), 1);
    QCOMPARE(rgb["alpha"].toInt(), 0);
    QCOMPARE(rgb["black"].toInt(), 1);
    QCOMPARE(rgb["white"].toInt(), 1);
    QCOMPARE(rgb["box"].toArray(), QJsonArray({1, 1, 1, 1}));
    QVERIFY(!rgb["equal"].toBool());
    const auto clear = trial("negative-zero-alpha-invalid", [](Upload &u) { u.image.scanLine(0)[1] = 1; });
    QCOMPARE(clear["bothTransparent"].toInt(), 1);
    QCOMPARE(clear["actual"].toObject()["invalidPremul"].toInt(), 1);
    QVERIFY(!clear["equal"].toBool());
    const auto space = trial("negative-space", [](Upload &u) { u.image.setColorSpace(QColorSpace::SRgb); });
    QCOMPARE(space["changed"].toInt(), 0);
    QVERIFY(!space["spaceEqual"].toBool() && !space["imageEqual"].toBool());
    const auto dpr = trial("negative-dpr", [](Upload &u) { u.image.setDevicePixelRatio(1.25); });
    QVERIFY(dpr["imageEqual"].toBool() && !dpr["equal"].toBool());
    QVERIFY(!trial("negative-format",
                   [](Upload &u) { u.image = u.image.convertToFormat(QImage::Format_RGBA8888); })["formatEqual"]
                 .toBool());
    QVERIFY(!trial("negative-size", [](Upload &u) { u.image = u.image.copy(0, 0, 2, 2); })["geometryEqual"].toBool());
    QVERIFY(!trial("negative-logical", [](Upload &u) { u.logicalSize.setWidth(5); })["equal"].toBool());
    const auto dpi = trial("neutral-dpm", [](Upload &u) { u.image.setDotsPerMeterX(3333); });
    QVERIFY(dpi["equal"].toBool() && !dpi["dotsEqual"].toBool());
    alignas(4) std::array<uchar, 32> buf;
    buf.fill(0xa5);
    for (int y = 0; y < 2; ++y)
        std::copy_n(ref.image.constScanLine(y), 12, buf.data() + y * 16);
    Upload stride{1, ref.logicalSize, QImage(buf.data(), 3, 2, 16, layout)};
    const auto padded = PixelAudit::compare("neutral-padding", -1, stride, ref);
    QVERIFY(!padded["strideEqual"].toBool() && padded["equal"].toBool());
    QCOMPARE(padded["changed"].toInt(), 0);
}

void DanmakuRasterSliceTest::pixelSourceOrder_data() {
    QTest::addColumn<bool>("workerFirst");
    QTest::newRow("gui-first") << false;
    QTest::newRow("worker-first") << true;
}

void DanmakuRasterSliceTest::pixelSourceOrder() {
    QFETCH(bool, workerFirst);
    using namespace PixelAudit;
    std::atomic<int> paints{0};
    std::atomic<bool> onGui{false};
    DanmakuRasterWorker worker([&] {
        ++paints;
        if (QThread::currentThread() == QCoreApplication::instance()->thread())
            onGui.store(true);
    });
    worker.start();
    const auto stop = qScopeGuard([&] {
        worker.stop();
        worker.wait(2000);
    });
    int mismatches = 0;
    // Labels only. No machine font names or glyph dumps.
    const QStringList probes{QStringLiteral("ABC 123"),
                             QStringLiteral("日本語"),
                             QStringLiteral("e\u0301"),
                             QStringLiteral("العربية"),
                             QStringLiteral("👩‍💻"),
                             QStringLiteral("日本語 e\u0301 العربية 0"),
                             QStringLiteral("日本語 e\u0301 العربية 👩‍💻 0")};
    for (int i = 0; i < 32 + 2 * probes.size(); ++i) {
        const auto key = i < 32 ? QStringLiteral("日本語 e\u0301 العربية 👩‍💻 %1").arg(i)
                                : probes.at((i - 32) % probes.size());
        const qreal dpr = i < 32 + probes.size() ? 1.25 : 1.0;
        DanmakuTextSpriteCache cache;
        const auto sprite = cache.registerSprite(key, DanmakuRenderStyle::kTextPixelSize, dpr);
        QVERIFY(cache.requestRaster(sprite.spriteId));
        auto list = cache.takePaintRecipes(1, kBatchBytes, {});
        QCOMPARE(list.size(), 1);
        const auto recipe = list.first();
        QVERIFY(recipe.dpr == dpr && recipe.text == key);
        auto gui = [&] { return DanmakuTextSpriteCache::paint(recipe); };
        auto background = [&](Upload &output) {
            worker.submit(0, {recipe});
            QTRY_VERIFY_WITH_TIMEOUT(worker.hasReadyResult(), 2000);
            auto result = worker.takeResult(true);
            QVERIFY(result && result->generation == 0 && result->uploads.size() == 1);
            output = std::move(result->uploads.first());
        };
        Upload a, b, c, d;
        if (workerFirst) {
            background(b);
            a = gui();
            background(d);
            c = gui();
        } else {
            a = gui();
            background(b);
            c = gui();
            background(d);
        }
        QVERIFY(!QTest::currentTestFailed());
        DanmakuTextSpriteCache reference;
        reference.ensureSprite(key, DanmakuRenderStyle::kTextPixelSize, dpr);
        const auto separate = reference.takePendingUpload(key, DanmakuRenderStyle::kTextPixelSize, dpr);
        const auto check = [&](const QString &label, const Upload &actual, const Upload &expected) {
            const auto row = PixelAudit::compare(label, i, actual, expected);
            mismatches += !row["equal"].toBool();
        };
        check("first-cross", b, a);
        check("second-cross", d, c);
        check("gui-repeat", c, a);
        check("worker-repeat", d, b);
        check("ref-vs-gui", separate, a);
    }
    worker.stop();
    QVERIFY(worker.wait(2000));
    QVERIFY(!onGui.load());
    QCOMPARE(paints.load(), 2 * (32 + 2 * probes.size()));
    QCOMPARE(mismatches, 0);
}

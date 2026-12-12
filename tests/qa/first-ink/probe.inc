#include <QOpenGLFunctions>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QSemaphore>
#include <QThread>

void RenderNodeAlignmentE2E::firstInk_data() {
    QTest::addColumn<int>("firstMs");
    QTest::addColumn<bool>("retry");
    QTest::addColumn<QString>("mode");
    for (const auto &mode : {QStringLiteral("ready"), QStringLiteral("held"), QStringLiteral("free")}) {
        for (int first : {0, 8, 16}) {
            for (bool retry : {false, true}) {
                if (retry && first != 0)
                    continue; // One additional recovery opportunity at +17, versus a jump to +60.
                for (int n = 0; n < (mode == "free" ? 8 : 1); ++n)
                    QTest::addRow("%s-%d-%d-%d", qPrintable(mode), first, int(retry), n) << first << retry << mode;
            }
        }
    }
}

void RenderNodeAlignmentE2E::firstInk() {
    QFETCH(int, firstMs);
    QFETCH(bool, retry);
    QFETCH(QString, mode);
    qputenv("NICONEON_DANMAKU_WORKER", "off"); // Only raster ownership varies.
    qunsetenv("NICONEON_DANMAKU_RENDERER");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    // INSERT_WINDOW
    qInfo() << "INK_RENDERER" << reinterpret_cast<const char *>(context.functions()->glGetString(GL_RENDERER));
    QSemaphore entered, resume;
    std::atomic<bool> watchdog{false};
#ifdef INK_WORKER
    qputenv("NICONEON_QA_RASTER", "worker");
    DanmakuRasterWorker::BeforePaint gate;
    if (mode == "held")
        gate = [&] {
            entered.release();
            if (!resume.tryAcquire(1, 3000))
                watchdog.store(true);
        };
    DanmakuController c(nullptr, std::move(gate));
    const auto release = qScopeGuard([&] { resume.release(2); });
    QVERIFY(c.m_asyncRaster);
#else
    DanmakuController c;
#endif
    c.m_frameTimer.stop();
    overlay->setController(&c);
    c.setViewportSize(viewport.width(), viewport.height());
    c.setPlaybackPaused(false);
    const auto unbind = qScopeGuard([&] { overlay->setController(nullptr); });

    int pulses = 0;
    const auto pulseConnection = connect(&window, &QQuickWindow::afterAnimating, this, [&] { ++pulses; },
                                         Qt::DirectConnection);
    const auto forgetPulses = qScopeGuard([&] { disconnect(pulseConnection); });
    QElapsedTimer clock;
    clock.start();
    qint64 guiCutNs = 0, syncEndNs = 0;
    int manual = 0;
    const auto draw = [&]() -> QImage {
        if (!context.makeCurrent(&surface))
            return {};
        overlay->update();
        pulses = 0;
        renderControl.polishItems();
        // QQuickRenderControl is manually driven. Exercise one pre-sync signal, no
        // direct worker result access from the renderer and no event-loop drain.
        manual = pulses == 0;
        if (manual)
            window.afterAnimating();
        guiCutNs = clock.nsecsElapsed();
        renderControl.beginFrame();
        renderControl.sync();
        syncEndNs = clock.nsecsElapsed();
        renderControl.render();
        renderControl.endFrame();
        return target.toImage();
    };
    const auto empty = draw();
    QVERIFY(!empty.isNull());
    QCOMPARE(pulses, 1);

    const QStringList ids{QStringLiteral("WWWWWWWW"), QStringLiteral("MMMMMMMM")};
    QVariantList input;
    QMap<QString, int> edges;
    DanmakuTextSpriteCache ref;
    for (const auto &id : ids) {
        ref.ensureSprite(id, DanmakuRenderStyle::kTextPixelSize, 1);
        const auto image = ref.takePendingUpload(id, DanmakuRenderStyle::kTextPixelSize, 1).image;
        int right = 0;
        for (int x = image.width() - 1; x >= 0 && !right; --x)
            for (int y = 0; y < image.height(); ++y)
                if (qAlpha(image.pixel(x, y)) > 0) {
                    right = x + 1;
                    break;
                }
        QVERIFY(right > 0);
        edges.insert(id, right);
        const int speed = 120 + qHash(id) % 70;
        const qint64 lag = qint64((viewport.width() + 12 + right) * 1000.0 / speed) - 35;
        input.append(atlasComment(id, id, 12000 - lag));
    }
    clock.restart();
    c.appendComments(input, 12000);
    const auto appendNs = clock.nsecsElapsed();
#ifdef INK_WORKER
    const auto available = [&] {
        QDeadlineTimer timeout(2000);
        while (!c.m_rasterWorker.hasReadyResult() && !timeout.hasExpired())
            QThread::yieldCurrentThread();
        return c.m_rasterWorker.hasReadyResult();
    };
    if (mode == "ready")
        QVERIFY(available());
    if (mode == "held")
        QVERIFY(entered.tryAcquire(1, 1000));
#endif
    QVector<int> frames{firstMs};
    if (retry)
        frames << 17;
    frames << 60;
    int previous = 0;
    QSet<DanmakuSpriteId> received;
    QVector<DanmakuSpriteId> sprites;
    for (const int ms : std::as_const(frames)) {
        const bool expired = ms == 60;
        if (expired) {
#ifdef INK_WORKER
            // Release only after the last eligible capture. Force late receipt to
            // prove the difference between delivery and pixels in a visible lane.
            if (mode == "held")
                resume.release(2);
            if (received.isEmpty())
                QVERIFY(available());
#endif
        } else if (mode == "free") {
            const auto remainUs = (ms * 1000000LL - clock.nsecsElapsed()) / 1000;
            if (remainUs > 0)
                QThread::usleep(static_cast<unsigned long>(remainUs));
        }
        if (ms > previous) {
            c.rasterizePendingSpritesWithinBudget();
            c.runFrameSingleThread(ms - previous, 12000 + ms);
        }
        previous = ms;
        const auto image = draw();
        const auto endNs = clock.nsecsElapsed();
        QVERIFY(!image.isNull());
        QCOMPARE(pulses, 1);
        const auto snapshot = c.renderSnapshot();
        QVERIFY(snapshot);
        QCOMPARE(snapshot->instances.size(), 2);
        if (sprites.isEmpty()) {
            for (const auto &item : snapshot->instances)
                sprites.append(item.spriteId);
            QVERIFY(sprites[0] != sprites[1]);
        }
        for (const auto sprite : std::as_const(c.m_receivedSpriteUploads)) {
            QVERIFY(sprites.contains(sprite));
            QVERIFY(!received.contains(sprite));
            received.insert(sprite);
        }
        QVERIFY(received.isEmpty() || received.size() == 2);
#ifdef INK_WORKER
        if (mode == "held" && !expired)
            QVERIFY(received.isEmpty());
        if (mode == "ready" || expired)
#endif
            QCOMPARE(received.size(), 2);
        QVERIFY(!watchdog.load());
        QRect prevLane;
        int visible = 0;
        for (int index = 0; index < 2; ++index) {
            const auto &item = snapshot->instances[index];
            QCOMPARE(item.commentId, ids[index]);
            QCOMPARE(item.spriteId, sprites[index]);
            const QRect lane(0, int(item.y), viewport.width(), DanmakuRenderStyle::kItemHeightPx);
            QVERIFY(image.rect().contains(lane) && !prevLane.intersects(lane));
            prevLane = lane;
            const auto right = item.x + edges.value(item.commentId);
            QVERIFY(expired ? right <= 0 : right > 1);
            const auto pixels = detectForeground(image, lane, background).pixelCount;
            QCOMPARE(pixels > 0, !expired && received.contains(item.spriteId));
            if (pixels > 0)
                visible |= 1 << index;
        }
        if (!visible)
            QCOMPARE(image, empty);
        const QByteArrayView bytes(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes());
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        qInfo().noquote() << "INK_GL" << QTest::currentDataTag() << ms << received.size() << visible << digest
                          << appendNs << guiCutNs << syncEndNs << endNs << manual;
    }
}

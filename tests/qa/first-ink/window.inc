#include "comments/CommentTimeline.hpp"
#include <chrono>

void RenderNodeAlignmentE2E::windowInk_data() {
    QTest::addColumn<int>("rate");
    QTest::addColumn<QString>("mode");
    for (const auto &mode :
         {QStringLiteral("known"), QStringLiteral("off"), QStringLiteral("late"), QStringLiteral("beyond")})
        for (int rate : {1, 2, 3})
            if (mode != "beyond" || rate > 1)
                for (int n = 0; n < 4; ++n)
                    QTest::addRow("%s-%d-%d", qPrintable(mode), rate, n) << rate << mode;
}

void RenderNodeAlignmentE2E::windowInk() {
    QFETCH(int, rate);
    QFETCH(QString, mode);
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    qunsetenv("NICONEON_DANMAKU_RENDERER");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    // INSERT_WINDOW
    qInfo() << "WINDOW_RENDERER" << reinterpret_cast<const char *>(context.functions()->glGetString(GL_RENDERER));
    using Steady = std::chrono::steady_clock;
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(Steady::now().time_since_epoch()).count();
    };
    std::atomic<qint64> firstReady{0};
    DanmakuController c;
#ifdef INK_WORKER
    QVERIFY(c.m_asyncRaster);
    connect(
        &c.m_rasterWorker, &DanmakuRasterWorker::resultReady, &c,
        [&] {
            qint64 expected = 0;
            firstReady.compare_exchange_strong(expected, now());
        },
        Qt::DirectConnection);
#endif
    c.m_frameTimer.stop();
    overlay->setController(&c);
    c.setViewportSize(viewport.width(), viewport.height());
    c.setPlaybackPaused(false);
    c.setPlaybackRate(rate);
    const auto unbind = qScopeGuard([&] { overlay->setController(nullptr); });
    // INSERT_DRAW
    c.rasterizePendingSpritesWithinBudget(); // Observe the empty-scene consumer before the first tick.

    const QStringList ids{QStringLiteral("WWWWWWWW"), QStringLiteral("MMMMMMMM")};
    const int start = mode == "beyond" ? 1051 : 1001;
    niconeon::CommentList dataset{{ids[0], start, "left", ids[0]}, {ids[1], start + 1, "right", ids[1]}};
    niconeon::FilterEngine filters;
    niconeon::RuntimeProfileConfig profile;
    std::optional<niconeon::CommentTimeline> timeline;
    QStringList hints;
    if (mode != "late") {
        timeline.emplace("fixed", dataset);
        const auto first = timeline->process({{1000, false, false}}, filters, profile);
        QVERIFY(first && first->emitComments.isEmpty() && !first->replacesOverlay);
#ifdef INK_WORKER
        if (mode != "off")
            hints = timeline->upcoming(filters);
        QCOMPARE(hints.size(), mode == "known" ? 2 : 0);
#endif
    }
    const auto issue = now();
#ifdef INK_WORKER
    c.prepareUpcoming(hints);
#endif
    // Model the existing service interval in the driver, not an application wait.
    // Never wait for a worker predicate. Let queued worker completions run.
    QTest::qWait(50);
    QVERIFY(c.m_pendingSpriteUploads.isEmpty());
    QCOMPARE(c.activeItemCount(), 0);
    if (!timeline)
        timeline.emplace("fixed", dataset);
    const int position = 1000 + rate * 50;
    const auto tick = timeline->process({{position, false, mode == "late"}}, filters, profile);
    QVERIFY(tick);
    QCOMPARE(tick->replacesOverlay, mode == "late");
    if (tick->replacesOverlay)
        c.resetForSeek();
    QCOMPARE(tick->emitComments.size(), 2);
    QCOMPARE(tick->droppedComments, 0);
    QCOMPARE(tick->coalescedComments, 0);
    QVariantList input;
    for (const auto &event : tick->emitComments)
        input.append(atlasComment(event.commentId, event.text, event.atMs));
    const auto admission = now();
    clock.restart();
    c.appendComments(input, tick->lastPositionMs);
    const auto appendNs = clock.nsecsElapsed();
    int hits = 0;
#ifdef INK_WORKER
    hits = int(c.m_previewHits);
    QVERIFY(mode == "known" || hits == 0);
#endif
    int previous = 0;
    QSet<DanmakuSpriteId> received;
    const auto initial = c.renderSnapshot();
    QVERIFY(initial && initial->instances.size() == 2);
    QVERIFY(initial->instances[0].spriteId != initial->instances[1].spriteId);
    for (int ms = 0; ms <= 170; ms += 17) {
        if (ms > 0) {
            const auto remainUs = (ms * 1000000LL - clock.nsecsElapsed()) / 1000;
            if (remainUs > 0)
                QThread::usleep(static_cast<unsigned long>(remainUs));
            c.rasterizePendingSpritesWithinBudget();
            c.runFrameSingleThread(ms - previous, position + rate * ms);
        }
        previous = ms;
        const auto image = draw();
        QVERIFY(!image.isNull());
        QCOMPARE(pulses, 1);
        const auto snapshot = c.renderSnapshot();
        QVERIFY(snapshot && snapshot->instances.size() == 2);
        for (const auto sprite : std::as_const(c.m_receivedSpriteUploads)) {
            QVERIFY(!received.contains(sprite));
            QVERIFY(sprite == initial->instances[0].spriteId || sprite == initial->instances[1].spriteId);
            received.insert(sprite);
        }
        int mask = 0;
        QRect previousLane;
        for (int i = 0; i < 2; ++i) {
            const auto &item = snapshot->instances[i];
            QCOMPARE(item.commentId, ids[i]);
            QCOMPARE(item.spriteId, initial->instances[i].spriteId);
            const QRect lane(0, int(item.y), viewport.width(), DanmakuRenderStyle::kItemHeightPx);
            QVERIFY(image.rect().contains(lane) && !previousLane.intersects(lane));
            previousLane = lane;
            if (detectForeground(image, lane, background).pixelCount) {
                QVERIFY(received.contains(item.spriteId));
                mask |= 1 << i;
            }
        }
        if (received.isEmpty())
            QCOMPARE(image, empty);
        const QByteArrayView bytes(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes());
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        const auto ready = firstReady.load();
        qInfo().noquote() << "WINDOW_GL" << QTest::currentDataTag() << ms << received.size() << mask << digest << hits
                          << admission - issue << (ready ? ready - admission : 0) << appendNs << guiCutNs << syncEndNs
                          << manual << tick->lastPositionMs << initial->instances[0].x << initial->instances[1].x;
        if (ms == 170) {
            QCOMPARE(received.size(), 2);
            QCOMPARE(mask, 3);
        }
    }
}

// The root of this check is the extracted application's Qt runtime, not a Qt SDK.
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
bool localQt() {
#ifdef Q_OS_WIN
    const QDir dir(QCoreApplication::applicationDirPath());
    for (const auto &part :
         {QStringLiteral("Qt6Core.dll"), QStringLiteral("Qt6Gui.dll"), QStringLiteral("Qt6Quick.dll"),
          QStringLiteral("Qt6OpenGL.dll"), QStringLiteral("platforms/qwindows.dll")}) {
        const auto module = GetModuleHandleW(QFileInfo(part).fileName().toStdWString().c_str());
        wchar_t path[32768]{};
        if (!module || !GetModuleFileNameW(module, path, 32768) ||
            QFileInfo(QString::fromWCharArray(path)) != QFileInfo(dir.filePath(part)))
            return false;
    }
    return true;
#else
    return false;
#endif
}

// Require an identified adapter. Only the hosted smoke is allowed to use Mesa software.
bool attestGl(QOpenGLContext *context) {
    if (!context || QOpenGLContext::currentContext() != context || context->isOpenGLES())
        return false;
    const auto field = [&](GLenum key) {
        return QString::fromLatin1(reinterpret_cast<const char *>(context->functions()->glGetString(key))).trimmed();
    };
    const QString vendor = field(GL_VENDOR), renderer = field(GL_RENDERER), version = field(GL_VERSION);
    const auto expected = qEnvironmentVariable("NICONEON_QA_DEVICE");
    if (vendor.isEmpty() || renderer.isEmpty() || version.isEmpty())
        return false;
    const bool software = renderer.contains("llvmpipe", Qt::CaseInsensitive);
    const bool intel = vendor.contains("Intel", Qt::CaseInsensitive) && renderer.contains("Intel", Qt::CaseInsensitive);
    const bool good = (expected == "hosted" && software) || (expected == "intel" && intel && !software);
    const QJsonObject meta{{"vendor", vendor},
                           {"renderer", renderer},
                           {"version", version},
                           {"device", expected},
                           {"qpa", QGuiApplication::platformName()},
                           {"qt", QString::fromLatin1(qVersion())},
                           {"quick", "OpenGL"},
                           {"ok", good}};
    qInfo().noquote() << "NATIVE_GL" << QJsonDocument(meta).toJson(QJsonDocument::Compact);
    return good;
}
QByteArray frameSha(const QImage &image) {
    return QCryptographicHash::hash(
               QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()),
               QCryptographicHash::Sha256)
        .toHex();
}
} // namespace

void RenderNodeAlignmentE2E::desktopInk_data() {
    QTest::addColumn<bool>("known");
    QTest::newRow("known") << true;
    QTest::newRow("cold") << false;
}

void RenderNodeAlignmentE2E::desktopInk() {
    QFETCH(bool, known);
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    qunsetenv("NICONEON_DANMAKU_RENDERER");
    DanmakuController c;
#ifdef INK_WORKER
    QVERIFY(c.m_asyncRaster);
#endif
    c.m_frameTimer.stop();
    const QColor background("#335577");
    const QSize viewport(800, 288);
    std::atomic_int gpu{0};
    QQuickWindow window;
    window.resize(viewport);
    window.setColor(background);
    auto *backdrop = new BackgroundItem(window.contentItem(), background);
    backdrop->setSize(viewport);
    class CountedOverlay final : public DanmakuRenderNodeItem {
      public:
        using DanmakuRenderNodeItem::DanmakuRenderNodeItem;
        std::atomic<int> completedSyncs{0};

      protected:
        QSGNode *updatePaintNode(QSGNode *node, UpdatePaintNodeData *data) override {
            auto *result = DanmakuRenderNodeItem::updatePaintNode(node, data);
            ++completedSyncs;
            return result;
        }
    };
    auto *overlay = new CountedOverlay(window.contentItem());
    overlay->setSize(viewport);
    overlay->setZ(1);
    overlay->setController(&c);
    const auto unbind = qScopeGuard([&] { overlay->setController(nullptr); });
    c.setViewportSize(viewport.width(), viewport.height());
    c.setLaneMetrics(42, 6);
    c.setPlaybackPaused(false);
    connect(
        &window, &QQuickWindow::beforeRendering, &window,
        [&] {
            if (!gpu.load())
                gpu.store(attestGl(QOpenGLContext::currentContext()) ? 1 : -1);
        },
        Qt::DirectConnection);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCOMPARE(window.rendererInterface()->graphicsApi(), QSGRendererInterface::OpenGL);
    QCOMPARE(window.effectiveDevicePixelRatio(), 1.0);
    const auto sample = [&] { return window.grabWindow().convertToFormat(QImage::Format_RGBA8888); };
    auto blank = sample();
    QCOMPARE(blank.size(), viewport);
    QCOMPARE(gpu.load(), 1);
    QCOMPARE(detectForeground(blank, blank.rect(), background).pixelCount, 0);
    c.rasterizePendingSpritesWithinBudget();
    const auto mixed = QStringLiteral("日本語 e\u0301 العربية 👩‍💻 0");
    const niconeon::CommentList input{{"A", 1001, "a", mixed},
                                      {"B", 1002, "b", QStringLiteral("日本語")},
                                      {"C", 1003, "c", mixed},
                                      {"D", 1004, "d", QStringLiteral("العربية")}};
    niconeon::FilterEngine filters;
    niconeon::RuntimeProfileConfig profile;
    std::optional<niconeon::CommentTimeline> timeline;
    if (known) {
        timeline.emplace("synthetic", input);
        const auto prior = timeline->process({{1000, false, false}}, filters, profile);
        QVERIFY(prior && prior->emitComments.isEmpty());
#ifdef INK_WORKER
        const auto hints = timeline->upcoming(filters);
        QCOMPARE(hints.size(), 3);
        c.prepareUpcoming(hints);
#endif
    }
    // Model a single existing playback tick. Never wait for a predicate before the first observation.
    QTest::qWait(50);
    QCOMPARE(c.activeItemCount(), 0);
    if (!known)
        timeline.emplace("synthetic", input);
    const auto tick = timeline->process({{1050, false, !known}}, filters, profile);
    QVERIFY(tick && tick->replacesOverlay == !known);
    QCOMPARE(tick->emitComments.size(), 4);
    QCOMPARE(tick->coalescedComments, 0);
    QCOMPARE(tick->droppedComments, 0);
    if (tick->replacesOverlay)
        c.resetForSeek();
    QVariantList batch;
    for (const auto &event : tick->emitComments)
        batch.append(atlasComment(event.commentId, event.text, event.atMs));
    QElapsedTimer timer;
    timer.start();
    c.appendComments(batch, tick->lastPositionMs);
    const auto appendNs = timer.nsecsElapsed();
    int hits = 0;
#ifdef INK_WORKER
    hits = int(c.m_previewHits);
    QVERIFY(known || hits == 0);
#endif
    // Freeze a fully entered pose to compare exact text, distinct IDs and shared sprites.
    // This pose jump is synthetic. The timing oracles are firstInk and windowInk.
    c.runFrameSingleThread(2700, 3750);
    const auto scene = c.renderSnapshot();
    QVERIFY(scene);
    QCOMPARE(scene->instances.size(), 4);
    QJsonArray geometry;
    QList<QRect> lanes;
    QSet<DanmakuSpriteId> sprites;
    for (int i = 0; i < 4; ++i) {
        const auto &entry = scene->instances.at(i);
        QCOMPARE(entry.commentId, input.at(i).commentId);
        QVERIFY(entry.x > 0 && entry.x + entry.widthEstimate < viewport.width());
        const QRect row(0, int(entry.y), viewport.width(), DanmakuRenderStyle::kItemHeightPx);
        QVERIFY(blank.rect().contains(row));
        for (const auto &prior : std::as_const(lanes))
            QVERIFY(!row.intersects(prior));
        lanes.append(row);
        sprites.insert(entry.spriteId);
        geometry.append(QJsonArray{entry.commentId, int(entry.spriteId), entry.x, entry.y, entry.widthEstimate});
    }
    QCOMPARE(sprites.size(), 3);
    QCOMPARE(scene->instances[0].spriteId, scene->instances[2].spriteId);
    const auto mask = [&](const QImage &image) {
        int bits = 0;
        for (int i = 0; i < 4; ++i)
            if (detectForeground(image, lanes.at(i), background).pixelCount > kForegroundPixelMin)
                bits |= 1 << i;
        return bits;
    };
    // Snapshot notifications are queued. Demand the same one sync as firstInk
    // before reading the target, without draining events or awaiting a result.
    const int before = overlay->completedSyncs.load();
    overlay->update();
    const auto first = sample();
    const auto firstNs = timer.nsecsElapsed();
    const auto firstSyncs = overlay->completedSyncs.load() - before;
    QCOMPARE(firstSyncs, 1);
    QCOMPARE(first.size(), viewport);
    const int firstMask = mask(first);
    QImage steady;
    QTRY_VERIFY_WITH_TIMEOUT(mask(steady = sample()) == 15, 3000);
    QCOMPARE(steady.size(), viewport);
    QCOMPARE(sample(), steady);
    const auto settledNs = timer.nsecsElapsed();
    QCOMPARE(c.renderSnapshot().get(), scene.get());
    c.resetForSeek();
    QTRY_COMPARE_WITH_TIMEOUT(sample(), blank, 2000);
    const QJsonObject result{{"known", known},
                             {"hits", hits},
                             {"geometry", geometry},
                             {"firstMask", firstMask},
                             {"firstSyncs", firstSyncs},
                             {"first", QString::fromLatin1(frameSha(first))},
                             {"stable", QString::fromLatin1(frameSha(steady))},
                             {"empty", QString::fromLatin1(frameSha(blank))},
                             {"appendNs", appendNs},
                             {"firstGrabNs", firstNs},
                             {"stableCheckNs", settledNs}};
    qInfo().noquote() << "NATIVE_SCENE" << QJsonDocument(result).toJson(QJsonDocument::Compact);
}

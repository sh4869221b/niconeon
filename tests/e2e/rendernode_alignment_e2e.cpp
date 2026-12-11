#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "playback/GraphicsEnvironment.hpp"

#include <QColor>
#include <QCryptographicHash>
#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>
#include <QVariantList>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>

namespace {
constexpr int kForegroundPixelMin = 120;
constexpr int kColorDistanceThreshold = 40;

struct ForegroundBounds {
    int pixelCount = 0;
    int minX = std::numeric_limits<int>::max();
    int minY = std::numeric_limits<int>::max();
    int maxX = std::numeric_limits<int>::min();
    int maxY = std::numeric_limits<int>::min();
};

int colorDistance(const QColor &a, const QColor &b) {
    return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue());
}

ForegroundBounds detectForeground(const QImage &image, const QRect &rect, const QColor &background) {
    ForegroundBounds bounds;
    const QRect safeRect = rect.intersected(QRect(0, 0, image.width(), image.height()));
    if (safeRect.isEmpty()) {
        return bounds;
    }

    for (int y = safeRect.top(); y <= safeRect.bottom(); ++y) {
        for (int x = safeRect.left(); x <= safeRect.right(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (colorDistance(pixel, background) < kColorDistanceThreshold) {
                continue;
            }

            ++bounds.pixelCount;
            bounds.minX = std::min(bounds.minX, x);
            bounds.minY = std::min(bounds.minY, y);
            bounds.maxX = std::max(bounds.maxX, x);
            bounds.maxY = std::max(bounds.maxY, y);
        }
    }
    return bounds;
}

QRect toDeviceRect(const QRect &logicalRect, qreal devicePixelRatio) {
    const qreal dpr = std::max(devicePixelRatio, 1.0);
    return QRect(static_cast<int>(std::lround(logicalRect.x() * dpr)),
                 static_cast<int>(std::lround(logicalRect.y() * dpr)),
                 static_cast<int>(std::lround(logicalRect.width() * dpr)),
                 static_cast<int>(std::lround(logicalRect.height() * dpr)));
}

const char *graphicsApiName(QSGRendererInterface::GraphicsApi api) {
    switch (api) {
    case QSGRendererInterface::Unknown:
        return "Unknown";
    case QSGRendererInterface::Software:
        return "Software";
    case QSGRendererInterface::OpenVG:
        return "OpenVG";
    case QSGRendererInterface::OpenGL:
        return "OpenGL";
    case QSGRendererInterface::Direct3D11:
        return "Direct3D11";
    case QSGRendererInterface::Direct3D12:
        return "Direct3D12";
    case QSGRendererInterface::Vulkan:
        return "Vulkan";
    case QSGRendererInterface::Metal:
        return "Metal";
    case QSGRendererInterface::Null:
        return "Null";
    }

    return "Unrecognized";
}
} // namespace

class RenderNodeAlignmentE2E : public QObject {
    Q_OBJECT

  private slots:
    void renderNodeRespectsItemTranslation();
    void recreatedNodeRestoresActivePixels();
    void rebindingControllerClearsRetainedPixels();
};

void RenderNodeAlignmentE2E::renderNodeRespectsItemTranslation() {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    qputenv("NICONEON_SIMD_MODE", "scalar");
    // DanmakuRenderNodeItem uses OpenGL-backed QSGRenderNode implementation.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);

    qmlRegisterType<DanmakuController>("NiconeonTest", 1, 0, "DanmakuController");
    qmlRegisterType<DanmakuRenderNodeItem>("NiconeonTest", 1, 0, "DanmakuRenderNodeItem");

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        R"(
import QtQuick
import NiconeonTest 1.0

Item {
    id: root
    width: 800
    height: 480

    // Match Main.qml's ordinary background geometry before the custom render node.
    // Qt 6.8's custom-node-only path can calculate clipping from an uninitialized
    // cached native projection and leave the GL viewport at its initial 100x100.
    // The pixel-count and translated-container assertions remain unchanged.
    Rectangle {
        anchors.fill: parent
        color: "#33AA77"
        z: -1
    }

    DanmakuController {
        id: controller
        objectName: "controller"
    }

    Item {
        id: container
        objectName: "container"
        x: 80
        y: 60
        width: 420
        height: 220
        clip: true

        DanmakuRenderNodeItem {
            anchors.fill: parent
            controller: controller
        }
    }
}
)",
        QUrl(QStringLiteral("inline:rendernode_alignment_e2e.qml")));
    for (int attempt = 0; attempt < 200 && component.status() == QQmlComponent::Loading; ++attempt) {
        QTest::qWait(10);
    }
    QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));

    std::unique_ptr<QObject> root(component.create());
    QVERIFY2(root, qPrintable(component.errorString()));

    auto *rootItem = qobject_cast<QQuickItem *>(root.get());
    QVERIFY(rootItem);

    QQuickWindow window;
    window.resize(800, 480);
    window.setColor(QColor(QStringLiteral("#33AA77")));
    rootItem->setParentItem(window.contentItem());
    root->setParent(window.contentItem());
    root.release();
    window.show();
    QVERIFY2(QTest::qWaitForWindowExposed(&window), "failed to expose test window");
    const QSGRendererInterface::GraphicsApi graphicsApi = window.rendererInterface()->graphicsApi();
    if (graphicsApi != QSGRendererInterface::OpenGL) {
        QVERIFY2(!qEnvironmentVariableIsSet("NICONEON_REQUIRE_OPENGL"), "Required OpenGL backend is unavailable");
        QSKIP(qPrintable(QStringLiteral("OpenGL scenegraph backend is required for this test (actual: %1)")
                             .arg(QString::fromLatin1(graphicsApiName(graphicsApi)))));
    }

    auto *controller = rootItem->findChild<DanmakuController *>(QStringLiteral("controller"));
    auto *container = rootItem->findChild<QQuickItem *>(QStringLiteral("container"));
    auto *renderNode = rootItem->findChild<DanmakuRenderNodeItem *>();
    QVERIFY(controller);
    QVERIFY(container);
    QVERIFY(renderNode);
    QCOMPARE(renderNode->controller(), controller);

    controller->setViewportSize(container->width(), container->height());
    controller->setLaneMetrics(36, 6);
    controller->setPlaybackPaused(true);

    QVariantMap comment;
    comment.insert(QStringLiteral("comment_id"), QStringLiteral("e2e-comment-1"));
    comment.insert(QStringLiteral("user_id"), QStringLiteral("e2e-user-1"));
    comment.insert(QStringLiteral("text"), QStringLiteral("rendernode alignment"));
    comment.insert(QStringLiteral("at_ms"), 0);

    QVariantList comments;
    comments.push_back(comment);
    controller->appendComments(comments, 2000);

    const QPointF containerTopLeft = container->mapToScene(QPointF(0.0, 0.0));
    const QRect containerRect(
        static_cast<int>(std::lround(containerTopLeft.x())), static_cast<int>(std::lround(containerTopLeft.y())),
        static_cast<int>(std::lround(container->width())), static_cast<int>(std::lround(container->height())));
    const QColor background(QStringLiteral("#33AA77"));

    ForegroundBounds bounds;
    QImage lastFrame;
    qreal detectedDevicePixelRatio = 1.0;
    for (int attempt = 0; attempt < 60; ++attempt) {
        QTest::qWait(25);
        window.requestUpdate();
        const QImage frame = window.grabWindow();
        if (frame.isNull()) {
            continue;
        }
        lastFrame = frame;

        detectedDevicePixelRatio = std::max(frame.devicePixelRatio(), 1.0);
        const QRect deviceContainerRect = toDeviceRect(containerRect, detectedDevicePixelRatio);
        bounds = detectForeground(frame, deviceContainerRect, background);
        if (bounds.pixelCount >= kForegroundPixelMin) {
            break;
        }
    }

    if (bounds.pixelCount < kForegroundPixelMin && !lastFrame.isNull()) {
        const auto path = QDir::current().absoluteFilePath(QStringLiteral("rendernode-alignment-failure.png"));
        qWarning() << "alignment failure capture=" << path << "saved=" << lastFrame.save(path)
                   << "foregroundPixels=" << bounds.pixelCount << "container=" << containerRect;
    }
    QVERIFY2(bounds.pixelCount >= kForegroundPixelMin, "danmaku pixels were not rendered inside the viewport");
    const qreal minYInLogical = bounds.minY / detectedDevicePixelRatio;
    QVERIFY2(minYInLogical >= containerRect.top() + 6, "danmaku was rendered without item Y translation");
}

void RenderNodeAlignmentE2E::recreatedNodeRestoresActivePixels() {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    DanmakuController controller;
    std::atomic_int invalidations{0};
    QQuickWindow window;
    window.resize(640, 192);
    const QColor background(QStringLiteral("#33AA77"));
    window.setColor(background);
    QObject::connect(
        &window, &QQuickWindow::sceneGraphInvalidated, &window, [&invalidations] { ++invalidations; },
        Qt::DirectConnection);
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(import QtQuick
Rectangle { width: 640; height: 192; color: "#33AA77" })",
                      QUrl(QStringLiteral("inline:node_recreation.qml")));
    QTRY_VERIFY_WITH_TIMEOUT(component.status() != QQmlComponent::Loading, 2000);
    QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));
    std::unique_ptr<QObject> backgroundOwner(component.create());
    auto *layer = qobject_cast<QQuickItem *>(backgroundOwner.get());
    QVERIFY(layer);
    layer->setParentItem(window.contentItem());

    class ProbeItem : public DanmakuRenderNodeItem {
      public:
        std::atomic_int creations{0};

      protected:
        QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override {
            if (!oldNode) {
                ++creations;
            }
            return DanmakuRenderNodeItem::updatePaintNode(oldNode, data);
        }
    } overlay;
    const auto detachOverlay = qScopeGuard([&] {
        overlay.setController(nullptr);
        overlay.setParentItem(nullptr);
    });
    overlay.setParentItem(layer);
    overlay.setSize({640, 192});
    overlay.setController(&controller);
    controller.setViewportSize(640, 192);
    controller.setPlaybackPaused(true);
    window.show();
    QVERIFY2(QTest::qWaitForWindowExposed(&window), "failed to expose recreation test window");
    if (window.rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL) {
        QVERIFY2(!qEnvironmentVariableIsSet("NICONEON_REQUIRE_OPENGL"), "Required OpenGL backend is unavailable");
        QSKIP("OpenGL scenegraph backend is required");
    }

    controller.appendComments({QVariantMap{{"comment_id", "visible-a"},
                                           {"user_id", "a"},
                                           {"text", "same raster across node generations"},
                                           {"at_ms", 0}},
                               QVariantMap{{"comment_id", "visible-b"},
                                           {"user_id", "b"},
                                           {"text", "same raster across node generations"},
                                           {"at_ms", 0}}},
                              2000);
    const auto snapshot = controller.renderSnapshot();
    QCOMPARE(snapshot->instances.size(), 2);
    QCOMPARE(snapshot->instances[0].commentId, QStringLiteral("visible-a"));
    QCOMPARE(snapshot->instances[1].commentId, QStringLiteral("visible-b"));
    QCOMPARE(snapshot->instances[0].spriteId, snapshot->instances[1].spriteId);
    QVERIFY(snapshot->instances[0].y != snapshot->instances[1].y);
    auto sample = [&window] { return window.grabWindow().convertToFormat(QImage::Format_RGBA8888); };
    auto foreground = [&background](const QImage &image) {
        return detectForeground(image, image.rect(), background).pixelCount;
    };
    auto digest = [](const QImage &image) {
        return QCryptographicHash::hash(
                   QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()),
                   QCryptographicHash::Sha256)
            .toHex();
    };
    QImage before;
    QTRY_VERIFY_WITH_TIMEOUT(foreground(before = sample()) >= kForegroundPixelMin, 2000);
    for (const auto &instance : snapshot->instances) {
        const QRect row(0, static_cast<int>(instance.y), 640, 42);
        QVERIFY(detectForeground(before, toDeviceRect(row, before.devicePixelRatio()), background).pixelCount > 120);
    }
    const int beforePixels = foreground(before);
    const auto beforeHash = digest(before);
    const int oldCreations = overlay.creations.load();
    QVERIFY(oldCreations > 0);
    const int oldInvalidations = invalidations.load();

    // Dropping the visual parent releases this item's node while the window stays exposed.
    overlay.setParentItem(nullptr);
    QImage detached;
    QTRY_VERIFY_WITH_TIMEOUT(!(detached = sample()).isNull() && foreground(detached) == 0, 2000);
    overlay.setParentItem(layer);
    QTRY_VERIFY_WITH_TIMEOUT((sample(), overlay.creations.load() > oldCreations), 2000);
    QCOMPARE(invalidations.load(), oldInvalidations);
    QCOMPARE(controller.renderSnapshot().get(), snapshot.get());

    QImage after;
    for (int attempt = 0; attempt < 40; ++attempt) {
        after = sample();
        if (after == before) {
            break;
        }
        QTest::qWait(25);
    }
    qInfo().noquote() << "NODE_RECREATION_PIXELS" << "ids=visible-a,visible-b" << "before_count=" << beforePixels
                      << "recreated_count=" << foreground(after) << "before_sha256=" << beforeHash
                      << "recreated_sha256=" << digest(after) << "nodes=" << oldCreations << overlay.creations.load()
                      << "scene_invalidations=" << invalidations.load() - oldInvalidations;
    QVERIFY2(after == before, "the recreated node did not draw the same paused, accepted comments");

    QSignalSpy rasterUpdates(&controller, &DanmakuController::renderSnapshotChanged);
    for (int frame = 0; frame < 8; ++frame) {
        overlay.update();
        QCOMPARE(sample(), before);
        QTest::qWait(20);
    }
    QCOMPARE(rasterUpdates.count(), 0);
}

void RenderNodeAlignmentE2E::rebindingControllerClearsRetainedPixels() {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    DanmakuController controllerA;
    DanmakuController controllerB;
    QQuickWindow window;
    window.resize(640, 192);
    const QColor background(QStringLiteral("#33AA77"));
    window.setColor(background);
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(import QtQuick
Rectangle { width: 640; height: 192; color: "#33AA77" })",
                      QUrl(QStringLiteral("inline:node_rebind.qml")));
    QTRY_VERIFY_WITH_TIMEOUT(component.status() != QQmlComponent::Loading, 2000);
    QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));
    std::unique_ptr<QObject> backgroundOwner(component.create());
    auto *layer = qobject_cast<QQuickItem *>(backgroundOwner.get());
    QVERIFY(layer);
    layer->setParentItem(window.contentItem());

    class ProbeItem : public DanmakuRenderNodeItem {
      public:
        std::atomic_int creations{0};

      protected:
        QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override {
            if (!oldNode) {
                ++creations;
            }
            return DanmakuRenderNodeItem::updatePaintNode(oldNode, data);
        }
    } overlay;
    const auto detachOverlay = qScopeGuard([&] {
        overlay.setController(nullptr);
        overlay.setParentItem(nullptr);
    });
    overlay.setParentItem(layer);
    overlay.setSize({640, 192});
    for (auto *controller : {&controllerA, &controllerB}) {
        controller->setViewportSize(640, 192);
        controller->setPlaybackPaused(true);
    }
    window.show();
    QVERIFY2(QTest::qWaitForWindowExposed(&window), "failed to expose rebinding test window");
    if (window.rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL) {
        QVERIFY2(!qEnvironmentVariableIsSet("NICONEON_REQUIRE_OPENGL"), "Required OpenGL backend is unavailable");
        QSKIP("OpenGL scenegraph backend is required");
    }
    auto sample = [&window] { return window.grabWindow().convertToFormat(QImage::Format_RGBA8888); };
    auto hasPixels = [&background](const QImage &image) {
        return detectForeground(image, image.rect(), background).pixelCount >= kForegroundPixelMin;
    };
    auto append = [](DanmakuController &controller, const QString &text) {
        controller.appendComments(
            {QVariantMap{{"comment_id", "same-position"}, {"user_id", "rebind"}, {"text", text}, {"at_ms", 0}}}, 2000);
    };
    // Equal text metrics and the same controller-local ID make stale pixels distinguishable from geometry.
    append(controllerB, QStringLiteral("7 6 5 4 3 2 1"));
    overlay.setController(&controllerB);
    QImage expectedB;
    QTRY_VERIFY_WITH_TIMEOUT(hasPixels(expectedB = sample()), 2000);
    const auto unchangedB = controllerB.renderSnapshot();
    QCOMPARE(unchangedB->instances.size(), 1);

    append(controllerA, QStringLiteral("1 2 3 4 5 6 7"));
    const auto originalA = controllerA.renderSnapshot();
    QCOMPARE(originalA->instances.size(), 1);
    QCOMPARE(originalA->instances.front().spriteId, unchangedB->instances.front().spriteId);
    QCOMPARE(originalA->instances.front().widthEstimate, unchangedB->instances.front().widthEstimate);
    overlay.setController(&controllerA);
    QImage expectedA;
    QTRY_VERIFY_WITH_TIMEOUT(hasPixels(expectedA = sample()) && expectedA != expectedB, 2000);
    const int creations = overlay.creations.load();

    // Leave unrelated work queued for A. B has no image queued on its previous binding.
    controllerA.appendComments(
        {QVariantMap{
            {"comment_id", "foreign-new-row"}, {"user_id", "rebind"}, {"text", "not part of B"}, {"at_ms", 0}}},
        2000);
    overlay.setController(&controllerB);
    const QImage first = sample();
    QVERIFY(!first.isNull());
    qInfo() << "NODE_REBIND_PIXELS" << "same_local_id=" << unchangedB->instances.front().spriteId
            << "first_is_foreign=" << (first == expectedA) << "first_has_text=" << hasPixels(first)
            << "node_creations=" << creations << overlay.creations.load();
    QVERIFY2(!hasPixels(first) || first == expectedB, "a new controller binding drew foreign pixels");
    QTRY_VERIFY_WITH_TIMEOUT(sample() == expectedB, 2000);
    QCOMPARE(controllerB.renderSnapshot().get(), unchangedB.get());
    QCOMPARE(overlay.creations.load(), creations);
    const auto queuedA = controllerA.takePendingSpriteUploads(1000);
    QCOMPARE(queuedA.size(), 1);
    QCOMPARE(queuedA.front().spriteId, controllerA.renderSnapshot()->instances.back().spriteId);
    QCOMPARE(controllerA.renderSnapshot()->instances.back().commentId, QStringLiteral("foreign-new-row"));
}

int main(int argc, char **argv) {
    niconeon::configureGraphicsEnvironment();
    QGuiApplication app(argc, argv);
    RenderNodeAlignmentE2E test;
    return QTest::qExec(&test, argc, argv);
}

#include "rendernode_alignment_e2e.moc"

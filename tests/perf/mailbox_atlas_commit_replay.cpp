#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "danmaku/MailboxAtlasReplay.hpp"
#include "playback/GraphicsEnvironment.hpp"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHashFunctions>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QPainter>
#include <QQuickGraphicsDevice>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSGSimpleRectNode>
#include <QSaveFile>
#include <QSet>
#include <QSurfaceFormat>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <thread>
#include <utility>

namespace {
constexpr int Pages = 8;
constexpr int Slots = 5;
constexpr int ChurnFrames = 8;
constexpr auto Period = std::chrono::milliseconds(33);
const QSize Viewport(1280, 720);
const QColor Background(25, 45, 80);
class BackgroundItem final : public QQuickItem {
  public:
    explicit BackgroundItem(QQuickItem *parent) : QQuickItem(parent) {
        setFlag(ItemHasContents);
        setSize(Viewport);
    }

  protected:
    QSGNode *updatePaintNode(QSGNode *node, UpdatePaintNodeData *) override {
        return node ? node : new QSGSimpleRectNode(boundingRect(), Background);
    }
};

QImage makeSprite(const QColor &color, int width) {
    QImage image(width, 400, QImage::Format_RGBA8888_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.fillRect(0, 0, 28, 24, color);
    auto translucent = color;
    translucent.setAlpha(128);
    painter.fillRect(44, 0, 25, 24, translucent);
    painter.fillRect(width - 1, 399, 1, 1, color);
    return image;
}

using KeyGrid = std::array<std::array<DanmakuSpriteId, Slots>, Pages>;

bool nearColor(const QColor &actual, const QColor &expected) {
    return std::abs(actual.red() - expected.red()) <= 2 && std::abs(actual.green() - expected.green()) <= 2 &&
           std::abs(actual.blue() - expected.blue()) <= 2;
}

bool saveJson(const QString &path, const QJsonObject &result) {
    QSaveFile file(path);
    const auto bytes = QJsonDocument(result).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

int replay(const QString &mode, bool pixels, const QString &output) {
    QOpenGLContext context;
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    context.setFormat(format);
    if (!context.create() || context.isOpenGLES()) {
        qCritical("A desktop OpenGL context is required");
        return 2;
    }
    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    if (!context.makeCurrent(&surface))
        return 2;
    auto *gl = context.functions();
    const auto glString = [gl](GLenum key) {
        return QString::fromLatin1(reinterpret_cast<const char *>(gl->glGetString(key)));
    };
    const auto vendor = glString(GL_VENDOR);
    const auto renderer = glString(GL_RENDERER);
    qInfo().noquote() << "Atlas replay OpenGL:" << vendor << renderer;
    QOpenGLFramebufferObject target(Viewport, QOpenGLFramebufferObject::CombinedDepthStencil);
    if (!target.isValid())
        return 2;

    QQuickRenderControl control;
    QQuickWindow window(&control);
    window.setGeometry(0, 0, Viewport.width(), Viewport.height());
    window.setColor(Background);
    window.setGraphicsDevice(QQuickGraphicsDevice::fromOpenGLContext(&context));
    auto renderTarget = QQuickRenderTarget::fromOpenGLTexture(target.texture(), Viewport);
    renderTarget.setDevicePixelRatio(1);
    window.setRenderTarget(renderTarget);
    if (!control.initialize() || window.effectiveDevicePixelRatio() != 1 ||
        window.rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL)
        return 2;
    auto *background = new BackgroundItem(window.contentItem());
    auto *item = new DanmakuRenderNodeItem(window.contentItem());
    item->setSize(Viewport);
    item->setZ(background->z() + 1);
    const auto state = QSharedPointer<MailboxAtlasReplay>::create();
    state->coalesce = mode == QStringLiteral("coalesced");
    state->hashPages = pixels;
    item->setMailboxAtlasReplay(state);
    constexpr int Count = Pages * Slots;
    std::array<QImage, Count> palette;
    std::array<QColor, Count> colors;
    for (int i = 0; i < Count; ++i) {
        colors[i] = QColor(55 + (i * 41) % 195, 30 + (i * 61) % 185, 20 + (i * 31) % 225);
        palette[i] = makeSprite(colors[i], 1800);
    }
    KeyGrid active{};
    std::array<int, Count> colorKeys{};
    DanmakuSpriteId nextId = 0;
    const int reset = ChurnFrames + 1;
    QJsonArray frames;
    QString error;
    auto deadline = std::chrono::steady_clock::now();
    for (int step = 0; step <= reset + 2 && error.isEmpty(); ++step) {
        const bool empty = step == reset;
        const bool seed = step == 0 || step == reset + 1;
        const auto frame = DanmakuRenderFramePtr::create();
        QSet<DanmakuSpriteId> expected;
        QVector<DanmakuSpriteUpload> uploads;
        for (int index = 0; !empty && index < Count; ++index) {
            const int page = index / Slots;
            const int slot = index % Slots;
            auto &id = active[page][slot];
            if (seed || slot != 0) {
                id = ++nextId;
                colorKeys[index] = (index + step * 7) % Count;
                const auto &image = palette[colorKeys[index]];
                uploads.push_back({id, image.size(), image});
            }
            expected.insert(id);
            frame->instances.push_back({QString::number(id), id, 8.0 + page * 150, 8.0 + slot * 125, 1.0, 1800, false});
        }
        if (!pixels && step)
            std::this_thread::sleep_until(deadline);
        deadline = std::chrono::steady_clock::now() + Period;
        if (!context.makeCurrent(&surface))
            return 2;
        QElapsedTimer clock;
        state->frame = frame;
        state->uploads = std::move(uploads);
        item->update();
        control.polishItems();
        control.beginFrame();
        clock.start();
        const bool synchronized = control.sync();
        const auto syncNs = clock.nsecsElapsed();
        control.render();
        control.endFrame();
        const auto totalNs = clock.nsecsElapsed();
        QJsonArray draws;
        QSet<int> pages;
        for (const auto &draw : std::as_const(state->draws)) {
            if (draw.commentId != QString::number(draw.spriteId) || !expected.remove(draw.spriteId) ||
                draw.page < 0 || draw.page >= Pages || draw.pixels.size() != QSize(1800, 400) ||
                !QRect(0, 0, 2048, 2048).contains(draw.pixels)) {
                error = QStringLiteral("Invalid or duplicate GL draw");
                break;
            }
            pages.insert(draw.page);
            draws.append(QJsonArray{draw.commentId, qint64(draw.spriteId), draw.page, draw.pixels.x(), draw.pixels.y(),
                                    draw.pixels.width(), draw.pixels.height()});
        }
        if (!synchronized || !expected.isEmpty() || (!empty && pages.size() != Pages) ||
            state->syncSequence != quint64(step + 1) || state->usedFrameImage ||
            (!empty && !seed && state->logicalRebuilds <= Pages) ||
            (state->coalesce ? state->committedRebuilds > Pages ||
                                   (state->logicalRebuilds && !state->committedRebuilds)
                             : state->logicalRebuilds != state->committedRebuilds) ||
            (pixels && !empty && state->pageDigests.size() != Pages)) {
            error = QStringLiteral("Sync, page, draw or rebuild witness failed");
        }
        QJsonObject record{{"step", step}, {"empty", empty}, {"seed", seed}, {"sequence", qint64(state->syncSequence)},
                           {"draws", draws}, {"logical_rebuilds", qint64(state->logicalRebuilds)},
                           {"committed_rebuilds", qint64(state->committedRebuilds)}, {"sync_ns", syncNs},
                           {"sync_render_ns", totalNs}};
        if (pixels) {
            const auto view = target.toImage().convertToFormat(QImage::Format_RGBA8888);
            if (view.size() != Viewport)
                return 2;
            for (int i = 0; i < Count; ++i) {
                const QPoint origin(8 + i / Slots * 150, 8 + i % Slots * 125);
                // The playback atlas shader uses raster alpha as a mask.
                const QColor color(Qt::white);
                const QColor blend((color.red() + Background.red()) / 2, (color.green() + Background.green()) / 2,
                                   (color.blue() + Background.blue()) / 2);
                if (!nearColor(view.pixelColor(origin + QPoint(10, 10)), empty ? Background : color) ||
                    !nearColor(view.pixelColor(origin + QPoint(34, 10)), Background) ||
                    !nearColor(view.pixelColor(origin + QPoint(50, 10)), empty ? Background : blend)) {
                    error = QStringLiteral("Viewport color, transparent gap or blended pixel mismatch");
                    break;
                }
            }
            const QByteArrayView bytes(reinterpret_cast<const char *>(view.constBits()), view.sizeInBytes());
            record.insert("viewport_sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
            record.insert("page_sha256", QJsonArray::fromStringList(state->pageDigests));
        }
        frames.append(record);
    }
    control.invalidate();
    if (!error.isEmpty())
        qCritical() << frames.size() - 1 << error;
    const QJsonObject result{{"schema", 1}, {"mode", mode}, {"phase", pixels ? "pixels" : "timing"},
                             {"renderer", renderer}, {"vendor", vendor}, {"viewport", QJsonArray{1280, 720, 1}},
                             {"success", error.isEmpty()}, {"error", error}, {"frames", frames}};
    return saveJson(output, result) && error.isEmpty() ? 0 : 3;
}
} // namespace

int main(int argc, char **argv) {
    niconeon::configureGraphicsEnvironment();
    QHashSeed::setDeterministicGlobalSeed();
    qputenv("NICONEON_DANMAKU_RENDERER", "atlas");
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    const auto args = app.arguments();
    if (args.size() != 4 || (args[1] != "full" && args[1] != "coalesced") ||
        (args[2] != "pixels" && args[2] != "timing")) {
        qCritical("Usage: mailbox_atlas_commit_replay full|coalesced pixels|timing output.json");
        return 1;
    }
    return replay(args[1], args[2] == "pixels", args[3]);
}

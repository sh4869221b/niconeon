// QA-only: use the exact private scene graph node with fixed uploads and
// snapshots, bypassing media, admission, window timing and font availability.
#include "danmaku/DanmakuRenderNodeItem.cpp"
#include "playback/GraphicsEnvironment.hpp"

#include <QCryptographicHash>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QOpenGLFramebufferObject>
#include <QQuickGraphicsDevice>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QSGSimpleRectNode>
#include <QSaveFile>
#include <QTemporaryDir>

namespace {
const QSize Viewport(256, 144);
const QColor Background(25, 45, 80);
using Backend = DanmakuRendererBackend;
class ReplayItem final : public QQuickItem {
  public:
    explicit ReplayItem(QQuickItem *p) : QQuickItem(p) {
        setFlag(ItemHasContents);
        setSize(Viewport);
    }
    DanmakuRenderFramePtr frame;
    QVector<DanmakuSpriteUpload> uploads;
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override {
        auto *n = old ? static_cast<DanmakuRenderNode *>(old) : new DanmakuRenderNode;
        n->setFrame(frame, uploads, Viewport, 1, Backend::Atlas);
        return n;
    }
};
class BackgroundItem final : public QQuickItem {
  public:
    explicit BackgroundItem(QQuickItem *parent) : QQuickItem(parent) {
        setFlag(ItemHasContents);
        setSize(Viewport);
    }

  protected:
    QSGNode *updatePaintNode(QSGNode *previous, UpdatePaintNodeData *) override {
        return previous ? previous : new QSGSimpleRectNode(boundingRect(), Background);
    }
};

DanmakuRenderInstance makeInstance(int id, int sprite, QPoint point, qreal alpha = .5, bool hover = false) {
    return {QString::number(id), DanmakuSpriteId(sprite), qreal(point.x()), qreal(point.y()), alpha, 64, hover};
}
DanmakuSpriteUpload sprite(int id) {
    QImage img(1025, 1025, QImage::Format_RGBA8888_Premultiplied);
    img.fill(QColor(255, 255, 255, 48 + id * 4));
    QPainter pen(&img);
    pen.setCompositionMode(QPainter::CompositionMode_Source);
    pen.fillRect(20 + id * 42, 100, 92, 600, Qt::transparent);
    pen.fillRect(0, 800, 1025, 84, QColor(255, 255, 255, 24 + id * 6));
    pen.end();
    return {DanmakuSpriteId(id), {22, 18}, img};
}
struct Evidence {
    bool ok = false;
    QVector<QImage> pixels;
    QJsonObject report;
};
Evidence run(QString mode, int frames, int fallback = 0, bool probeState = false) {
    qa::mode = mode;
    qa::replay = true;
    qa::unitLimit = fallback == 1 ? 4 : 0;
    qa::rejectProgram = fallback == 2;
    qa::vertices = fallback == 3;
    auto &r = qa::render;
    r.rows.clear();
    r.order.clear();
    r.bad = r.duplicate = 0;
    r.ids.fill({});
    r.renderer.clear();
    Evidence out;
    QOpenGLContext context;
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    context.setFormat(format);
    if (!context.create()) {
        qCritical("Atlas replay could not create its OpenGL context");
        return out;
    }
    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    if (!context.makeCurrent(&surface)) {
        qCritical("Atlas replay could not make its offscreen context current");
        return out;
    }
    const auto glInfo = [&](GLenum key) {
        return QString::fromLatin1(reinterpret_cast<const char *>(context.functions()->glGetString(key)));
    };
    const auto renderer = glInfo(GL_RENDERER);
    const auto version = glInfo(GL_VERSION);
    QOpenGLFramebufferObject target(Viewport, QOpenGLFramebufferObject::CombinedDepthStencil);
    QQuickRenderControl control;
    QQuickWindow window(&control);
    window.setGeometry(0, 0, Viewport.width(), Viewport.height());
    window.setGraphicsDevice(QQuickGraphicsDevice::fromOpenGLContext(&context));
    auto renderTarget = QQuickRenderTarget::fromOpenGLTexture(target.texture(), Viewport);
    renderTarget.setDevicePixelRatio(1);
    window.setRenderTarget(renderTarget);
    if (!target.isValid() || !control.initialize() || window.effectiveDevicePixelRatio() != 1 ||
        window.rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL) {
        qCritical("Atlas replay could not initialize its Qt Quick OpenGL target at DPR 1");
        return out;
    }
    auto *background = new BackgroundItem(window.contentItem());
    auto *item = new ReplayItem(window.contentItem());
    item->setZ(background->z() + 1);
    int stateChecks = 0;
    bool stateOk = true;
    if (probeState) {
        // Deliberately contaminate only the private replay context. Check
        // restoration directly around the overlay, before Qt can reset it.
        auto *gl = context.extraFunctions();
        qa::probe = [&, gl, foreign = std::array<GLuint, 12>{}, sampler = GLuint{}, pbo = GLuint{},
                     saved = std::array<GLint, 12>{}, oldSamplers = std::array<GLint, 12>{}, oldActive = GLint{},
                     oldPbo = GLint{}, oldRow = GLint{}](bool before) mutable {
            const auto read = [gl](GLenum name) {
                GLint result = 0;
                gl->glGetIntegerv(name, &result);
                return result;
            };
            if (before) {
                oldActive = read(GL_ACTIVE_TEXTURE);
                oldPbo = read(GL_PIXEL_UNPACK_BUFFER_BINDING);
                oldRow = read(GL_UNPACK_ROW_LENGTH);
                gl->glGenTextures(12, foreign.data());
                gl->glGenSamplers(1, &sampler);
                gl->glGenBuffers(1, &pbo);
                gl->glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
                gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 41);
                for (int i = 0; i < 12; ++i) {
                    gl->glActiveTexture(GL_TEXTURE0 + i);
                    saved[i] = read(GL_TEXTURE_BINDING_2D);
                    oldSamplers[i] = read(GL_SAMPLER_BINDING);
                    gl->glBindTexture(GL_TEXTURE_2D, foreign[i]);
                    gl->glBindSampler(i, sampler);
                }
                return;
            }
            ++stateChecks;
            stateOk &= read(GL_ACTIVE_TEXTURE) == GL_TEXTURE0 + 12 - 1 &&
                       read(GL_PIXEL_UNPACK_BUFFER_BINDING) == GLint(pbo) && read(GL_UNPACK_ROW_LENGTH) == 41;
            for (int i = 0; i < 12; ++i) {
                gl->glActiveTexture(GL_TEXTURE0 + i);
                stateOk &=
                    read(GL_TEXTURE_BINDING_2D) == GLint(foreign[i]) && read(GL_SAMPLER_BINDING) == GLint(sampler);
                gl->glBindTexture(GL_TEXTURE_2D, saved[i]);
                gl->glBindSampler(i, oldSamplers[i]);
            }
            gl->glActiveTexture(oldActive);
            gl->glBindBuffer(GL_PIXEL_UNPACK_BUFFER, oldPbo);
            gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, oldRow);
            gl->glDeleteBuffers(1, &pbo);
            gl->glDeleteSamplers(1, &sampler);
            gl->glDeleteTextures(12, foreign.data());
            stateOk &= gl->glGetError() == GL_NO_ERROR;
        };
    }
    const auto reset = qScopeGuard([] { qa::probe = {}; });
    bool valid = true;
    QJsonArray steps;
    auto paint = [&](DanmakuRenderFramePtr frame, QVector<DanmakuSpriteUpload> uploads, bool sample,
                     int expectedUploads) {
        if (!context.makeCurrent(&surface))
            return false;
        auto count = r.rows.size();
        item->frame = frame;
        item->uploads = uploads;
        item->update();
        control.polishItems();
        control.beginFrame();
        const bool synced = control.sync();
        control.render();
        control.endFrame();
        if (!synced || r.rows.size() != count + 1)
            return false;
        auto expected = frame->instances;
        if (!qa::logical()) {
            std::stable_sort(expected.begin(), expected.end(), [](const auto &a, const auto &b) {
                return (a.spriteId - 1) % qa::cap() < (b.spriteId - 1) % qa::cap();
            });
        }
        QVector<int> order;
        int runs = 0;
        unsigned last = 0;
        for (const auto &i : expected) {
            order.push_back(i.commentId.toInt());
            if (i.spriteId != last) {
                ++runs;
                last = i.spriteId;
            }
        }
        const auto &row = r.rows.back();
        const bool single = qa::named() && !fallback && row.pages > 1 && !expected.isEmpty();
        if (r.order != order || row.submitted != order.size() || row.uploads != expectedUploads ||
            row.single != single || row.draws != (single ? 1 : runs) || row.error || r.bad || r.duplicate) {
            qWarning() << "replay mismatch" << mode << fallback << count << order.size() << row.submitted << row.draws
                       << runs << row.pages << row.uploads << expectedUploads << row.error << r.bad << r.duplicate;
            return false;
        }
        if (sample) {
            auto image = target.toImage().convertToFormat(QImage::Format_RGBA8888);
            if (image.isNull())
                return false;
            out.pixels.append(image);
            const auto bytes = QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes());
            steps.append(QJsonObject{
                {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())},
                {"pages", row.pages},
                {"uploads", row.uploads},
                {"draws", row.draws},
                {"submitted", row.submitted},
                {"named", row.single},
                {"fallback", row.fallback},
                {"render_ns", row.render},
                {"setup_ns", row.setup},
                {"upload_ns", row.upload}});
        }
        return true;
    };
    const int cap = qa::cap();
    auto seed = DanmakuRenderFramePtr::create();
    seed->instances.append(makeInstance(1, 1, {8, 8}));
    valid &= paint(seed, {sprite(1)}, true, 1);
    auto full = DanmakuRenderFramePtr::create();
    QVector<DanmakuSpriteUpload> more;
    for (int i = 1; i <= cap; ++i) {
        if (i != 1)
            more.append(sprite(i));
        full->instances.append(makeInstance(i, i, {(i - 1) * 20, 70}, .8, i % 2));
    }
    valid &= paint(full, more, true, cap - 1);
    auto repack = DanmakuRenderFramePtr::create();
    repack->instances.append(makeInstance(90, cap + 1, {10, 10}, .35));
    repack->instances.append(makeInstance(91, 2, {10, 10}, .7, true));
    repack->instances.append(makeInstance(92, cap + 1, {14, 13}, .4));
    for (int i = 2; i <= cap; ++i)
        repack->instances.append(makeInstance(i, i, {(i - 1) * 20, 70}, .8, i % 2));
    valid &= paint(repack, {sprite(cap + 1)}, true, 1);
    auto reverse = DanmakuRenderFramePtr::create(*repack);
    std::reverse(reverse->instances.begin(), reverse->instances.end());
    valid &= paint(reverse, {}, true, 0);
    valid &= paint(DanmakuRenderFramePtr::create(), {}, true, 0);
    valid &= paint(repack, {}, true, 0);
    auto dense = DanmakuRenderFramePtr::create();
    for (int i = 0; i < 256; ++i) {
        const int image = i % cap ? i % cap + 1 : cap + 1;
        dense->instances.append(makeInstance(1000 + i, image, {i % 24 * 10, i / 24 * 11}, .5, i % 2));
    }
    valid &= paint(dense, {}, true, 0);
    QJsonArray samples;
    for (int i = 0; i < frames && valid; ++i) {
        valid &= paint(dense, {}, false, 0);
        if (valid)
            samples.append(QJsonArray{r.rows.back().sync, r.rows.back().render, r.rows.back().draws});
    }
    valid &= out.pixels.size() == 7 && out.pixels[2] == out.pixels[5] && out.pixels[2] != out.pixels[4] &&
             out.pixels[0] != out.pixels[4] && out.pixels[1] != out.pixels[4] && out.pixels[6] != out.pixels[4];
    if (valid)
        for (int y = 0; y < Viewport.height(); ++y)
            for (int x = 0; x < Viewport.width(); ++x)
                valid &= out.pixels[4].pixelColor(x, y) == Background;
    valid &= !probeState || (stateOk && stateChecks >= 6);
    out.report = {{"mode", mode},         {"simulated_fallback", fallback},
                  {"renderer", renderer}, {"gl_version", version},
                  {"ok", valid},          {"state_checks", stateChecks},
                  {"checkpoints", steps}, {"timing_sync_render_ns_draws", samples}};
    out.ok = valid;
    control.invalidate();
    return out;
}
} // namespace
int main(int argc, char **argv) {
    niconeon::configureGraphicsEnvironment();
    qputenv("QT_DISABLE_SHADER_DISK_CACHE", "1");
    qputenv("QSG_RHI_DISABLE_SHADER_DISK_CACHE", "1");
    qunsetenv("QSG_RHI_PIPELINE_CACHE_LOAD");
    qunsetenv("QSG_RHI_PIPELINE_CACHE_SAVE");
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    if (argc != 3)
        return 2;
    const int frames = app.arguments().at(2).toInt();
    if (frames < 8 || frames > 500)
        return 2;
    QJsonArray arms;
    bool passed = true;
    auto check = [&](QString mode, int n, int fallback = 0, bool probe = false) {
        auto e = run(mode, n, fallback, probe);
        arms.append(e.report);
        passed &= e.ok;
        return e.pixels;
    };
    for (QString cap : {"8", "12"}) {
        const auto pages = check("pages" + cap, frames);
        const auto named = check("named" + cap, frames);
        passed &= pages == named;
        const auto repeat = check("named" + cap, frames);
        passed &= repeat == pages;
        const auto control = check("pages" + cap, frames);
        passed &= control == pages;
        const auto ref = check("runs" + cap, frames);
        const auto logical = check("logical" + cap, frames);
        passed &= ref == logical && ref.size() == 7 && pages.size() == 7 && ref[2] != pages[2] && ref[2] != ref[3];
        for (int f = 0; f <= 3; ++f) {
            passed &= check("named" + cap, 0, f, f == 0 || f == 1) == pages;
            passed &= check("logical" + cap, 0, f, f == 0 || f == 1) == ref;
        }
    }
    QSaveFile output(app.arguments().at(1));
    if (!output.open(QIODevice::WriteOnly))
        return 2;
    const auto data = QJsonDocument(QJsonObject{{"success", passed}, {"arms", arms}}).toJson();
    if (output.write(data) != data.size() || !output.commit())
        return 2;
    return passed ? 0 : 3;
}

// Disposable test-only experiment. No platform font identifiers leave this process.
#include "danmaku/DanmakuRasterWorker.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"
#include "danmaku/DanmakuTextSpriteCache.hpp"
#include <QScopeGuard>
#include <QSemaphore>

#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QPainter>
#include <QRawFont>
#include <QTest>
#include <QTextLayout>
#include <QThread>
#include <memory>

// INSERT_METRICS

namespace {
using Cache = DanmakuTextSpriteCache;
using Recipe = Cache::PaintRecipe;
using Upload = DanmakuSpriteUpload;

// Only synthetic glyph IDs, scalar layout and value keys can cross the boundary.
// Never transfer a QRawFont, QGlyphRun, font engine or layout to another thread.
struct Face {
    QString family;
    QString style;
    int weight;
    QFont::Style slant;
    QFont::HintingPreference hint;
    qreal px;
    QByteArray identity;
    bool operator==(const Face &) const = default;
};
Face identify(const QRawFont &font) {
    Face f{font.familyName(),
           font.styleName(),
           font.weight(),
           font.style(),
           font.hintingPreference(),
           font.pixelSize(),
           {}};
    if (font.isValid()) {
        const auto head = font.fontTable("head");
        const auto maxp = font.fontTable("maxp");
        const auto cmap = font.fontTable("cmap");
        if (!head.isEmpty() && !maxp.isEmpty() && !cmap.isEmpty())
            f.identity = QCryptographicHash::hash(head + maxp + cmap, QCryptographicHash::Sha256);
    }
    return f;
}

struct Segment {
    Face face;
    QList<quint32> glyphs;
    QList<QPointF> points;
    QGlyphRun::GlyphRunFlags flags;
};
struct Plan {
    QList<Segment> runs;
    QPointF origin;
    bool clip = false;
    qreal advance = 0, ascent = 0, descent = 0, leading = 0;
    int glyphs = 0, missing = 0, bytes = 0;
    bool usable = false;
};
struct Reading {
    Upload first;
    Plan plan;
    qint64 beforeNs = 0, paintNs = 0, shapeNs = 0, resolveNs = 0;
    int width = -1;
    bool repeatOk = false, layoutOk = false, localRunsOk = false, resolved = false, replayOk = false;
};
QImage blank(const Recipe &r) {
    QImage image(r.pixelSize, QImage::Format_RGBA8888_Premultiplied);
    image.setDevicePixelRatio(r.dpr);
    image.fill(Qt::transparent);
    return image;
}
void configure(QPainter &p, const Recipe &r) {
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setFont(r.font);
    p.setPen(Qt::white);
}
void draw(QPainter &p, const Plan &plan, const Recipe &r, const QList<QGlyphRun> &runs) {
    if (plan.clip)
        p.setClipRect(QRectF(QPointF(), QSizeF(r.logicalSize)), Qt::IntersectClip);
    for (const auto &run : runs)
        p.drawGlyphRun(plan.origin, run);
}

// Fixed, single-line controls only. Compare QTextLine::draw with the actual sprite before
// interpreting this indirect observation of QPainter's layout (qt_format_text).
void inspect(const Recipe &r, Reading &out) {
    out.repeatOk = Cache::paint(r).image == out.first.image;
    auto lineImage = blank(r);
    QPainter p(&lineImage);
    configure(p, r);
    QElapsedTimer clock;
    clock.start();
    QTextLayout layout(r.text, p.font());
    QTextOption option;
    option.setTextDirection(p.layoutDirection());
    option.setAlignment(Qt::AlignLeft);
    layout.setTextOption(option);
    layout.setCacheEnabled(true);
    layout.beginLayout();
    auto line = layout.createLine();
    line.setLineWidth(0x01000000);
    line.setPosition(QPointF());
    layout.endLayout();
    auto &plan = out.plan;
    plan.advance = line.horizontalAdvance();
    plan.ascent = line.ascent();
    plan.descent = line.descent();
    plan.leading = line.leading();
    const qreal height = plan.ascent + plan.descent;
    const qreal y = (r.logicalSize.height() - height) / 2;
    const qreal w = line.naturalTextWidth();
    const QRectF rect(QPointF(), QSizeF(r.logicalSize));
    plan.clip = !rect.contains(QRectF((rect.width() - w) / 2, y, w, height));
    plan.origin = QPointF((rect.width() - plan.advance) / 2, y);
    const auto runs = line.glyphRuns();
    if (runs.isEmpty() || runs.size() > 32)
        return;
    plan.usable = true;
    for (const auto &run : runs) {
        Segment s{identify(run.rawFont()), run.glyphIndexes(), run.positions(), run.flags()};
        plan.glyphs += int(s.glyphs.size());
        plan.missing += int(s.glyphs.count(0));
        plan.bytes += int(sizeof(Segment) + 2 * (s.face.family.size() + s.face.style.size()) + s.face.identity.size() +
                          s.glyphs.size() * sizeof(quint32) + s.points.size() * sizeof(QPointF));
        if (s.face.identity.isEmpty() || s.points.size() != s.glyphs.size() || plan.bytes > 16384 || plan.glyphs > 128)
            plan.usable = false;
        plan.runs.append(std::move(s));
    }
    out.shapeNs = clock.nsecsElapsed();
    if (plan.clip)
        p.setClipRect(rect, Qt::IntersectClip);
    line.draw(&p, plan.origin);
    p.end();
    out.layoutOk = lineImage == out.first.image;
    auto local = blank(r);
    QPainter q(&local);
    configure(q, r);
    draw(q, plan, r, runs);
    q.end();
    out.localRunsOk = local == out.first.image;
}

// A feasibility control, never used by the candidate. Follow only GUI-selected face descriptors,
// verify table/size/style match locally, and decline a missing face rather than silently substituting.
bool replay(const Recipe &r, const Plan &plan, QImage &image) {
    if (!plan.usable)
        return false;
    QList<QGlyphRun> runs;
    for (const auto &s : plan.runs) {
        QFont font = r.font;
        font.setFamilies({s.face.family});
        font.setStyleName(s.face.style);
        font.setPixelSize(qRound(s.face.px));
        font.setWeight(QFont::Weight(s.face.weight));
        font.setStyle(s.face.slant);
        font.setHintingPreference(s.face.hint);
        font.setStyleStrategy(QFont::NoFontMerging);
        auto raw = QRawFont::fromFont(font);
        if (!raw.isValid() || identify(raw) != s.face)
            return false;
        QGlyphRun run;
        run.setRawFont(raw);
        run.setGlyphIndexes(s.glyphs);
        run.setPositions(s.points);
        run.setFlags(s.flags);
        runs.append(run);
    }
    image = blank(r);
    QPainter p(&image);
    configure(p, r);
    draw(p, plan, r, runs);
    return true;
}
void paint(const Recipe &r, Reading &out, const QString &mode) {
    QElapsedTimer timer;
    timer.start();
    if (mode == "width")
        out.width = Cache::measureWidth(r.text, r.font);
    else if (mode == "leading")
        out.width = qRound(QFontMetricsF(r.font).leading());
    out.beforeNs = timer.nsecsElapsed();
    timer.start();
    out.first = Cache::paint(r);
    out.paintNs = timer.nsecsElapsed();
}
QJsonObject describe(const Reading &sample) {
    const auto &p = sample.plan;
    QJsonArray runs;
    for (const auto &s : p.runs)
        runs.append(QJsonArray{int(s.glyphs.size()), int(s.flags), s.face.px, !s.face.identity.isEmpty()});
    return {{"runs", runs},
            {"missing", p.missing},
            {"advance", p.advance},
            {"ascent", p.ascent},
            {"descent", p.descent},
            {"leading", p.leading},
            {"x", p.origin.x()},
            {"y", p.origin.y()},
            {"clip", p.clip},
            {"metrics", sample.width},
            {"repeat", sample.repeatOk},
            {"lineMatches", sample.layoutOk},
            {"localRunsMatch", sample.localRunsOk},
            {"planBytes", p.bytes},
            {"beforeNs", sample.beforeNs},
            {"paintNs", sample.paintNs},
            {"planNs", sample.shapeNs}};
}
QJsonObject differences(const Plan &a, const Plan &b) {
    const bool sameCount = a.runs.size() == b.runs.size() && !a.runs.isEmpty();
    bool faces = sameCount, tables = sameCount, ids = sameCount, points = sameCount, flags = sameCount;
    QJsonArray byRun;
    for (int i = 0; i < qMin(a.runs.size(), b.runs.size()); ++i) {
        const auto &x = a.runs.at(i);
        const auto &y = b.runs.at(i);
        const bool sameTable = !x.face.identity.isEmpty() && x.face.identity == y.face.identity;
        faces &= x.face == y.face;
        tables &= sameTable;
        ids &= x.glyphs == y.glyphs;
        points &= x.points == y.points;
        flags &= x.flags == y.flags;
        byRun.append(
            QJsonArray{x.face == y.face, sameTable, x.glyphs == y.glyphs, x.points == y.points, x.flags == y.flags});
    }
    return {{"sameCount", sameCount},
            {"faces", faces},
            {"tables", tables},
            {"ids", ids},
            {"points", points},
            {"flags", flags},
            {"origin", a.origin == b.origin},
            {"byRun", byRun}};
}
} // namespace

class FontProbeTest : public QObject {
    Q_OBJECT
  private slots:
    void resolution() {
        const auto mode = qEnvironmentVariable("NICONEON_FONT_MODE");
        const auto order = qEnvironmentVariable("NICONEON_FONT_ORDER");
        QCOMPARE(QGuiApplication::platformName(), qEnvironmentVariable("NICONEON_FONT_PLATFORM"));
        QVERIFY(mode == "none" || mode == "leading" || mode == "width");
        const QStringList labels{"mixed", "ja", "ar", "ascii", "accent", "emoji", "ja1", "ar1"};
        const QStringList texts{QStringLiteral("日本語 e\u0301 العربية 👩‍💻 0"),
                                QStringLiteral("日本語"),
                                QStringLiteral("العربية"),
                                QStringLiteral("ABC 123"),
                                QStringLiteral("e\u0301"),
                                QStringLiteral("👩‍💻"),
                                QStringLiteral("日本語"),
                                QStringLiteral("العربية")};
        QList<int> sequence{0, 1, 2, 3, 4, 5, 6, 7};
        QVERIFY(labels.indexOf(order) >= 0 && labels.indexOf(order) <= 2);
        sequence.swapItemsAt(0, labels.indexOf(order));
        QList<Recipe> recipes;
        QList<Reading> gui;
        for (auto index : sequence) {
            Cache cache;
            const auto key =
                cache.ensureSprite(texts.at(index), DanmakuRenderStyle::kTextPixelSize, index >= 6 ? 1 : 1.25);
            auto batch = cache.takePaintRecipes(1, 512 * 1024, {});
            QCOMPARE(batch.size(), 1);
            QCOMPARE(batch.first().id, key.spriteId);
            recipes.append(batch.first());
            gui.append(Reading{});
            paint(recipes.last(), gui.last(), "none");
        }
        // Capture *all* direct paints before inspecting fallback or drawing a diagnostic glyph run.
        struct StageCut {
            QSemaphore done;
            QSemaphore resume;
            QList<Plan> plans;
            QList<QImage> references;
            bool replayFinished = false;
        };
        const auto barrier = std::make_shared<StageCut>();
        auto readings = std::make_shared<QList<Reading>>();
        auto *worker = QThread::create([recipes, barrier, mode, readings] {
            for (const auto &r : recipes) {
                readings->append(Reading{});
                paint(r, readings->last(), mode);
            }
            for (int i = 0; i < recipes.size(); ++i)
                inspect(recipes.at(i), (*readings)[i]);
            barrier->done.release();
            if (!barrier->resume.tryAcquire(1, 10000))
                return;
            for (int i = 0; i < recipes.size(); ++i) {
                auto &result = (*readings)[i];
                QImage image;
                QElapsedTimer t;
                t.start();
                result.resolved = replay(recipes.at(i), barrier->plans.at(i), image);
                result.resolveNs = t.nsecsElapsed();
                result.replayOk = result.resolved && image == barrier->references.at(i);
            }
            barrier->replayFinished = true;
        });
        worker->start();
        const bool arrived = barrier->done.tryAcquire(1, 10000);
        if (arrived) {
            for (int i = 0; i < recipes.size(); ++i) {
                inspect(recipes.at(i), gui[i]);
                barrier->plans.append(gui.at(i).plan);
                barrier->references.append(gui.at(i).first.image);
            }
            barrier->resume.release();
        }
        if (!worker->wait(10000)) {
            connect(worker, &QThread::finished, worker, &QObject::deleteLater);
            QFAIL("bounded diagnostic timed out");
        }
        delete worker;
        QVERIFY(arrived && barrier->replayFinished);
        QCOMPARE(readings->size(), 8);
        bool negative = false;
        for (int i = 0; i < recipes.size(); ++i) {
            const auto &g = gui.at(i);
            const auto &w = readings->at(i);
            const auto pixel = PixelAudit::compare("font-probe", i, w.first, g.first);
            const auto delta = differences(g.plan, w.plan);
            QImage control;
            if (!negative && g.plan.usable && !g.plan.runs.first().points.isEmpty() &&
                replay(recipes.at(i), g.plan, control) && control == g.first.image) {
                auto bad = g.plan;
                bad.runs.first().face.identity[0] ^= 1;
                QImage image;
                QVERIFY(!replay(recipes.at(i), bad, image));
                bad = g.plan;
                for (auto &run : bad.runs)
                    for (auto &point : run.points)
                        point.rx() += 2;
                QVERIFY(!differences(g.plan, bad)["points"].toBool());
                QVERIFY(replay(recipes.at(i), bad, image));
                QVERIFY(image != control);
                negative = true;
            }
            QJsonObject row{{"mode", mode},
                            {"order", order},
                            {"qpa", QGuiApplication::platformName()},
                            {"index", i},
                            {"key", labels.at(sequence.at(i))},
                            {"dpr", recipes.at(i).dpr},
                            {"controlValidated", negative},
                            {"equal", pixel["equal"]},
                            {"changed", pixel["changed"]},
                            {"delta", delta},
                            {"gui", describe(g)},
                            {"worker", describe(w)},
                            {"resolved", w.resolved},
                            {"replayEqualsGui", w.replayOk},
                            {"resolveNs", w.resolveNs}};
            qInfo().noquote() << "FONT_PROBE" << QJsonDocument(row).toJson(QJsonDocument::Compact);
            QVERIFY(!g.first.image.isNull() && !w.first.image.isNull());
        }

        // A deterministic cut after the extra metric call and before real paint.
        // This test driver alone waits. Check cancellation, ownership and the 128-unit boundary.
        Cache cache;
        const auto first = cache.ensureSprite(QString(128, 'a'), 24, 1.0);
        const auto requests = cache.takePaintRecipes(1, 512 * 1024, {});
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().id, first.spriteId);
        QSemaphore cut, release, published;
        std::atomic<int> attempts{0};
        std::atomic<bool> timedOut{false};
        DanmakuRasterWorker actual([&] {
            if (++attempts == 1) {
                cut.release();
                if (!release.tryAcquire(1, 3000))
                    timedOut = true;
            }
        });
        connect(
            &actual, &DanmakuRasterWorker::resultReady, &actual, [&] { published.release(); }, Qt::DirectConnection);
        const auto shutdown = qScopeGuard([&] {
            release.release();
            actual.stop();
            actual.wait(2000);
        });
        actual.start();
        actual.submit(0, requests);
        QVERIFY(cut.tryAcquire(1, 2000));
        QCOMPARE(actual.m_metricCalls.load(), quint64(1));
        const auto firstNs = actual.m_metricNs.load();
        QElapsedTimer t;
        t.start();
        actual.cancelBefore(1);
        release.release();
        QVERIFY(published.tryAcquire(1, 2000));
        const auto cancellationNs = t.nsecsElapsed();
        auto prior = actual.takeResult(true);
        QVERIFY(prior && prior->generation == 0 && prior->uploads.isEmpty());
        QCOMPARE(attempts.load(), 1);
        cache.cancelPaint(first.spriteId);
        QVERIFY(cache.requestRaster(first.spriteId));
        const auto second = cache.ensureSprite(QString(129, 'a'), 24, 1.0);
        qint64 pairBytes = 0;
        // Width and thus combined bytes depend on platform fonts. Use two FIFO receipts.
        for (const auto id : {first.spriteId, second.spriteId}) {
            const auto one = cache.takePaintRecipes(1, 512 * 1024, {});
            QCOMPARE(one.size(), 1);
            QCOMPARE(one.first().id, id);
            actual.submit(1, one);
            QVERIFY(published.tryAcquire(1, 2000));
            auto fresh = actual.takeResult(true);
            QVERIFY(fresh && fresh->generation == 1 && fresh->uploads.size() == 1 && !timedOut.load());
            const auto &upload = fresh->uploads.first();
            QCOMPARE(upload.spriteId, id);
            QCOMPARE(upload.image, Cache::paint(one.first()).image);
            pairBytes += upload.image.sizeInBytes();
            QVERIFY(cache.finishPaint(upload));
            cache.markDelivered(id, 1);
        }
        QVERIFY(!cache.hasPendingRasters());
        QCOMPARE(actual.m_metricCalls.load(), quint64(2));
        QCOMPARE(actual.m_metricSkipped.load(), quint64(1));
        QCOMPARE(attempts.load(), 3);
        t.start();
        actual.stop();
        QVERIFY(actual.wait(2000));
        const auto joinNs = t.nsecsElapsed();
        qInfo() << "METRIC_CANCEL firstNs" << firstNs << "afterCutNs" << cancellationNs << "idleJoinNs" << joinNs
                << "pairBytes" << pairBytes;

        QVERIFY(negative);
        // This command collects evidence only. Independent strict CPU/GL jobs retain every assertion.
    }
};
QTEST_MAIN(FontProbeTest)
#include "font_probe_test.moc"

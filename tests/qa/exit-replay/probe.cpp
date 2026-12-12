#include "comments/SyntheticComments.hpp"
#include "danmaku/DanmakuController.hpp"

#include "atlas.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"
#include "hooks.hpp"
#include <QCryptographicHash>
#include <QFile>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPainter>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
void require(bool, const char *);
struct Stamp {
    int admission = -1;
    int firstReady = -1;
    int lastReady = -1;
    int withdrawals = 0;
    int taken = -1;
    int lastSnapshot = -1;
    bool activeAtTake = false;
    int ordinal = 0;
    QByteArray digest;
    int firstPlaced = -1, placedInk = -1;
    int leftInk = 0, rightInk = 0, topInk = 0, bottomInk = 0;
    int firstSync = -1, firstRect = -1, lastRect = -1;
    int firstInk = -1, lastInk = -1, firstInkReceipt = -1;
    qreal originX = 0, sampleX = 0, y = 0, dx = 0;
    int width = 0;
    void readRaster(const QImage &img) {
        require(img.format() == QImage::Format_RGBA8888_Premultiplied && img.devicePixelRatio() == 1 &&
                    img.width() < 1264 && img.height() == DanmakuRenderStyle::kItemHeightPx,
                "raster dimensions");
        leftInk = img.width();
        topInk = img.height();
        for (int row = 0; row < img.height(); ++row) {
            const auto *line = img.constScanLine(row);
            for (int col = 0; col < img.width(); ++col)
                if (line[4 * col + 3]) {
                    leftInk = std::min(leftInk, col);
                    rightInk = std::max(rightInk, col + 1);
                    topInk = std::min(topInk, row);
                    bottomInk = std::max(bottomInk, row + 1);
                }
        }
        require(rightInk > leftInk, "blank text raster");
    }
    void sample(const DanmakuRenderInstance &i, int t, int period) {
        sampleX = i.x;
        if (firstSync < 0) {
            firstSync = t;
            originX = i.x;
            y = i.y;
            width = i.widthEstimate;
            dx = (120 + int(qHash(i.commentId) % 70)) * (17 / 1000.0);
        } else {
            require(t == lastSnapshot + period && y == i.y && width == i.widthEstimate, "unexpected trajectory");
        }
        require(std::abs(i.x - (originX - dx * ((t - firstSync) / 17))) < 1e-6 && i.alpha == 1 && !i.ngDropHovered,
                "invalid motion");
        if (i.x < 1264 && i.x + width > 0 && y < 661 && y + 42 > 0) {
            if (firstRect < 0)
                firstRect = t;
            lastRect = t;
        }
    }
    void classify(int period) {
        // Replay this ID's measured initial x and validated sequence of 17 ms steps.
        // All nonempty alpha rows must be vertically inside the viewport so that
        // the two horizontal extrema are exact even for the lowest lane.
        require(firstSync >= 0 && rightInk <= width && y + topInk >= 0 && y + bottomInk <= 661,
                "clipped vertical glyph requires a different oracle");
        auto x = originX;
        for (int t = firstSync; t <= lastSnapshot; t += period) {
            if (x + leftInk < 1264 && x + rightInk > 0) {
                if (firstInk < 0)
                    firstInk = t;
                lastInk = t;
                if (taken <= t && firstInkReceipt < 0)
                    firstInkReceipt = t;
            }
            for (int j = 0; j < period; j += 17)
                x -= dx;
        }
        require(firstRect >= 0 && firstRect <= firstInk && firstInk <= lastInk && lastInk <= lastRect,
                "no matching glyph interval");
    }
};

void require(bool ok, const char *what) {
    if (!ok)
        qFatal("probe: %s", what);
}
} // namespace

// Reuse the unit fixture's private access in this standalone process. There is
// no event pump or second thread. The clock models opportunities, not CPU time.
class DanmakuSpriteCacheTest {
  public:
    static quint64 order(const DanmakuTextSpriteCache &cache, trial::Id id) {
        return cache.m_rasters.constFind(id)->requestOrder;
    }
    static const auto &pending(const DanmakuTextSpriteCache &cache) {
        return cache.m_pendingRasters;
    }
};

class DanmakuRasterHandoffTest {
  public:
    // clang-format off
#include "policy.inc"
    // clang-format on
    static QVariantMap row(int index, int speed, const QString &text, int lag) {
        for (int suffix = 0; suffix < 5000; ++suffix) {
            const auto id = QStringLiteral("edge-%1-%2").arg(index).arg(suffix);
            if (120 + int(qHash(id) % 70) == speed)
                return {{"comment_id", id}, {"user_id", id}, {"text", text}, {"at_ms", 12000 - lag}};
        }
        qFatal("fixed speed ID");
    }

    static void fitControls(const QString &path);
    static void run(const niconeon::CommentList &comments, int period, QTextStream &out, bool candidate,
                    const QString &target) {
        QCryptographicHash snapshots(QCryptographicHash::Sha256);
        QFile meta(target + ".json");
        require(meta.open(QIODevice::WriteOnly | QIODevice::NewOnly), "new metadata path required");
        AtlasProof atlas;
        FitAudit fit;
        fit.open(target);
        DanmakuController c;
        attach(c, candidate);
        c.m_frameTimer.stop();
        require(!c.m_workerEnabled && c.m_renderDevicePixelRatio == 1, "unexpected configuration");
        c.setViewportSize(1264, 661);
        c.setPlaybackPaused(false);
        const int step = 17;
        QVector<Stamp> stamps(comments.size() + 1);
        QSet<DanmakuSpriteId> held;
        int sent = 0;
        int takes = 0;
        int peakPending = 0;
        int peakHeld = 0;
        qint64 peakBytes = 0;
        auto observe = [&](int t) {
            // No take occurs inside a GUI callback. A disappearance without a
            // take is a withdrawal. Never retain or copy an image for tracing.
            QSet<DanmakuSpriteId> next;
            qint64 bytes = 0;
            for (const auto &u : std::as_const(c.m_pendingSpriteUploads)) {
                const auto id = u.spriteId;
                require(id && id <= DanmakuSpriteId(sent) && !next.contains(id) && !u.image.isNull(), "ready identity");
                next.insert(id);
                bytes += u.image.sizeInBytes();
                auto &r = stamps[id];
                require(r.taken < 0 && r.admission >= 0, "invalid ready state");
                if (!held.contains(id)) {
                    auto digest =
                        QCryptographicHash::hash(
                            QByteArrayView(reinterpret_cast<const char *>(u.image.constBits()), u.image.sizeInBytes()),
                            QCryptographicHash::Sha256)
                            .toHex();
                    require(r.digest.isEmpty() || r.digest == digest, "changed pixels on retry");
                    r.digest = digest;
                    if (r.firstReady < 0)
                        r.firstReady = t;
                    r.lastReady = t;
                }
            }
            require(next.size() <= 8 && (next.size() == 1 || bytes <= 512 * 1024), "batch bound");
            for (auto id : std::as_const(held))
                if (!next.contains(id))
                    ++stamps[id].withdrawals;
            held.swap(next);
            peakBytes = std::max(peakBytes, bytes);
            peakHeld = std::max(peakHeld, int(held.size()));
            peakPending = std::max(peakPending, c.m_textSpriteCache.pendingRasterCountForTesting());
        };
        for (int t = 0; t <= 120000; ++t) {
            if (t % step == 0 && t) {
                c.rasterizePendingSpritesWithinBudget();
                observe(t);
                c.runFrameSingleThread(step, t);
            }
            if (t % 50 == 0 && sent < comments.size()) {
                QVariantList rows;
                const int before = sent;
                while (sent < comments.size() && comments[sent].atMs <= t) {
                    const auto &row = comments[sent++];
                    rows.append(QVariantMap{{"comment_id", row.commentId},
                                            {"user_id", row.userId},
                                            {"text", row.text},
                                            {"at_ms", row.atMs}});
                }
                c.appendComments(rows, t);
                // The synthetic column has one unique style key per source
                // row. Check the identity mapping rather than assuming it.
                int newlySeen = 0;
                for (const auto &i : c.renderSnapshot()->instances) {
                    require(i.spriteId > 0 && i.spriteId <= DanmakuSpriteId(sent), "unexpected sprite");
                    if (int(i.spriteId) <= before)
                        continue;
                    auto &r = stamps[i.spriteId];
                    require(r.admission < 0 && comments[i.spriteId - 1].commentId == i.commentId, "admission ID");
                    r.admission = t;
                    ++newlySeen;
                }
                require(newlySeen == sent - before, "missing admission");
                observe(t);
            }
            if (t % (step * period))
                continue;
            for (const auto &i : c.renderSnapshot()->instances) {
                require(i.spriteId && i.spriteId <= DanmakuSpriteId(sent) &&
                            comments[i.spriteId - 1].commentId == i.commentId,
                        "snapshot ID");
                auto &r = stamps[i.spriteId];
                require(r.lastSnapshot != t, "duplicate active ID");
                r.sample(i, t, step * period);
                const double args[]{double(t), double(i.spriteId), i.x, i.y, double(i.widthEstimate), i.alpha};
                snapshots.addData(QByteArrayView(reinterpret_cast<const char *>(args), sizeof(args)));
                r.lastSnapshot = t;
            }
            const auto batch = c.takePendingSpriteUploads(1);
            for (const auto &u : batch) {
                require(held.remove(u.spriteId), "unknown take");
                auto &r = stamps[u.spriteId];
                require(r.lastReady >= r.admission && r.taken < 0, "invalid take");
                r.taken = t;
                r.activeAtTake = r.lastSnapshot == t;
                r.ordinal = ++takes;
                r.readRaster(u.image);
                require(u.image.width() == r.width, "layout differs from uploaded dimensions");
                fit.ink.insert(u.spriteId, QRect(r.leftInk, r.topInk, r.rightInk - r.leftInk, r.bottomInk - r.topInk));
                require(r.digest ==
                            QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(u.image.constBits()),
                                                                    u.image.sizeInBytes()),
                                                     QCryptographicHash::Sha256)
                                .toHex(),
                        "changed pixels during transfer");
            }
            require(held.isEmpty(), "partial take");
            atlas.sync(c.renderSnapshot(), batch, t);
            for (const auto key : std::as_const(atlas.placed)) {
                auto &r = stamps[key];
                require(r.taken >= 0 && r.lastSnapshot == t, "placed stale reference");
                if (r.firstPlaced < 0)
                    r.firstPlaced = t;
                const auto x = r.sampleX;
                if (r.placedInk < 0 && x + r.leftInk < 1264 && x + r.rightInk > 0)
                    r.placedInk = t;
            }
            if (sent == comments.size() && !c.activeItemCount() && !c.m_textSpriteCache.hasPendingRasters())
                break;
        }
        require(sent == comments.size() && !c.activeItemCount() && !c.m_textSpriteCache.hasPendingRasters(),
                "observation truncated");
        c.rasterizePendingSpritesWithinBudget();
        require(c.m_receivedSpriteUploads.isEmpty() && c.m_pendingSpriteUploads.isEmpty(), "pending acknowledgement");
        qInfo() << "cadence_ms" << step * period << "admitted" << sent << "taken" << takes << "peak pending"
                << peakPending << "held" << peakHeld << "bytes" << peakBytes;
        for (int i = 1; i <= sent; ++i) {
            const auto &row = comments[i - 1];
            auto &r = stamps[i];
            r.classify(step * period);
            require(r.taken >= 0 && r.firstReady >= r.admission && r.lastReady <= r.taken,
                    "unaccounted hold at end of fixed replay");
            out << step * period << ',' << row.commentId << ',' << row.atMs << ',' << r.admission << ',' << r.firstReady
                << ',' << r.lastReady << ',' << r.withdrawals << ',' << r.taken << ',' << r.lastSnapshot << ','
                << int(r.activeAtTake) << ',' << r.ordinal << ',' << r.digest << ',' << r.firstSync << ','
                << r.firstRect << ',' << r.lastRect << ',' << r.firstInk << ',' << r.lastInk << ',' << r.firstInkReceipt
                << ',' << r.firstPlaced << ',' << r.placedInk << '\n';
        }
        fit.finish();
        QFile widths(target + ".widths");
        require(widths.open(QIODevice::NewOnly | QIODevice::WriteOnly), "new dimension file");
        QTextStream w(&widths);
        for (int i = 1; i <= sent; ++i)
            w << i << ',' << stamps[i].width << '\n';
        w.flush();
        require(w.status() == QTextStream::Ok && widths.flush(), "dimensions incomplete");
        const auto result =
            QJsonDocument(QJsonObject{{"page_commands", QString::fromLatin1(atlas.commands.result().toHex())},
                                      {"pixel_checks", atlas.checks},
                                      {"peak_pages", atlas.peak},
                                      {"ordered_instances", QString::fromLatin1(snapshots.result().toHex())},
                                      {"pending_peak", peakPending},
                                      {"held_peak", peakHeld},
                                      {"byte_peak", peakBytes},
                                      {"with_exited_retry", opportunity},
                                      {"other_live_work", hasOtherActive},
                                      {"visible_full", alreadyFull},
                                      {"one_to_seven_other_active", competing},
                                      {"rebaked_active_exit", selectedActive},
                                      {"rebaked_retired_exit", selectedRetired},
                                      {"rebakes_while_live_pending", selectedWithLiveAlternative},
                                      {"rebakes_while_fresh_live_pending", selectedWithFreshAlternative}})
                .toJson();
        require(meta.write(result) == result.size() && meta.flush(), "metadata incomplete");
    }
};

int main(int argc, char **argv) {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 3 && args[1] == "shelves") {
        AtlasProof::controls(args[2]);
        return 0;
    }
    if (args.size() == 3 && args[1] == "controls") {
        DanmakuRasterHandoffTest::fitControls(args[2]);
        return 0;
    }
    require(args.size() == 5 && (args[2] == "17" || args[2] == "34") && (args[1] == "40" || args[1] == "400"),
            "expected 40|400 17|34 current output.csv");
    qputenv("NICONEON_SYNTHETIC_DURATION_SEC", "30");
    qputenv("NICONEON_SYNTHETIC_BASE_PER_SEC", args[1].toLatin1());
    qputenv("NICONEON_SYNTHETIC_RAMP_PER_SEC", "0");
    qputenv("NICONEON_SYNTHETIC_MAX_PER_SEC", args[1].toLatin1());
    qputenv("NICONEON_SYNTHETIC_USER_SPAN", "200");
    const auto rows = niconeon::generateSyntheticComments(QStringLiteral("sm90001"));
    require(rows && rows->size() == 30 * args[1].toInt(), "bad source");
    require(args[3] == "current", "unknown policy");
    QFile file(args[4]);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), "new output file required");
    QTextStream out(&file);
    out << "period_ms,id,source_ms,admit_ms,first_ready_ms,last_ready_ms,withdrawals,take_ms,last_snapshot_ms,active_"
           "at_take,ordinal,image_sha256,first_snapshot_ms,first_rect_ms,last_rect_ms,first_ink_ms,last_ink_ms,first_"
           "ink_receipt_ms,first_placed_ms,placed_ink_ms\n";
    DanmakuRasterHandoffTest::run(*rows, args[2].toInt() / 17, out, false, args[4]);
    out.flush();
    require(out.status() == QTextStream::Ok && file.flush(), "output truncated");
}

void DanmakuRasterHandoffTest::fitControls(const QString &path) {
    DanmakuController c;
    attach(c, false);
    c.m_frameTimer.stop();
    c.setViewportSize(1264, 661);
    c.setPlaybackPaused(false);
    const auto text = QStringLiteral("W-shared");
    const auto outside = row(1, 120, text, 0), inside = row(2, 120, text, 1100);
    c.appendComments({outside, inside}, 12000);
    const auto uploads = c.takePendingSpriteUploads(1);
    require(uploads.size() == 1 && c.activeItemCount() == 2, "shared key");
    const auto id = uploads.first().spriteId;
    Stamp ink;
    ink.readRaster(uploads.first().image);
    FitAudit fit;
    fit.open(path);
    fit.ink.insert(id, QRect(ink.leftInk, ink.topInk, ink.rightInk - ink.leftInk, ink.bottomInk - ink.topInk));
    AtlasProof a;
    a.sync(c.renderSnapshot(), uploads, 1);
    require(fit.active.size() == 1 && fit.visible.size() == 1 && a.placed.size() == 2, "deduplicated mixed visibility");
    c.rasterizePendingSpritesWithinBudget();
    c.resetForSeek();
    a.sync(c.renderSnapshot(), {}, 2);
    require(fit.active.isEmpty() && fit.visible.isEmpty() && a.placed.isEmpty(), "seek cleared visibility");
    c.appendComments({outside}, 12000);
    require(c.takePendingSpriteUploads(1).isEmpty(), "seek re-uploaded same key");
    a.sync(c.renderSnapshot(), {}, 3);
    require(fit.active.contains(id) && fit.visible.isEmpty(), "offscreen key");
    require(c.beginDragInternal(0, 0, 0, false), "start edge control");
    c.moveActiveDrag(-ink.rightInk + 1., 10);
    c.cancelActiveDrag();
    a.sync(c.renderSnapshot(), {}, 4);
    require(fit.visible.contains(id) && a.placed == QVector<Id>{id}, "missing last ink column");
    const auto &i = c.renderSnapshot()->instances.first();
    QImage canvas(1264, 661, QImage::Format_RGBA8888_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.drawImage(QPointF(i.x, i.y), uploads.first().image);
    painter.end();
    int visible = 0;
    for (int y = 0; y < 661; ++y) {
        visible += canvas.pixelColor(0, y).alpha() != 0;
        require(canvas.pixelColor(1, y).alpha() == 0, "more than one column");
    }
    require(visible > 0, "no edge pixel");
    c.runFrameSingleThread(17, 12017);
    a.sync(c.renderSnapshot(), {}, 5);
    require(fit.active.contains(id) && fit.visible.isEmpty(), "transparent margin");
    fit.finish();
    qInfo() << "shared sprite, seek, retained CPU image, single alpha column and transparent edge passed";
}

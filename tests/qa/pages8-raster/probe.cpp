#include "comments/SyntheticComments.hpp"
#include "danmaku/DanmakuController.hpp"

#include <QCryptographicHash>
#include <QFile>
#ifdef QA_INSTRUMENTED
#include "receipts.hpp"
#endif
#include <QGuiApplication>
#include <QTextStream>

namespace {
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
};

void require(bool ok, const char *what) {
    if (!ok)
        qFatal("probe: %s", what);
}
} // namespace

// Reuse the unit fixture's private access in this standalone process. There is
// no event pump or second thread. The clock models opportunities, not CPU time.
class DanmakuRasterHandoffTest {
  public:
    static void run(const niconeon::CommentList &comments, int period, QTextStream &out) {
        DanmakuController c;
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
                r.lastSnapshot = t;
            }
            for (const auto &u : c.takePendingSpriteUploads(1)) {
                require(held.remove(u.spriteId), "unknown take");
                auto &r = stamps[u.spriteId];
                require(r.lastReady >= r.admission && r.taken < 0, "invalid take");
                r.taken = t;
                r.activeAtTake = r.lastSnapshot == t;
                r.ordinal = ++takes;
                r.digest = QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(u.image.constBits()),
                                                                   u.image.sizeInBytes()),
                                                    QCryptographicHash::Sha256)
                               .toHex();
            }
            require(held.isEmpty(), "partial take");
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
            const auto &r = stamps[i];
            require(r.taken >= 0 && r.firstReady >= r.admission && r.lastReady <= r.taken,
                    "unaccounted hold at end of fixed replay");
#ifdef QA_INSTRUMENTED
            require(!qa::guiOverflow && qa::sprites[i - 1] == DanmakuSpriteId(i), "observer missed identity");
            if (qa::detail) {
                const auto &p = qa::produced[i];
                require(p.count == r.withdrawals + 1 && p.withdrawn == r.withdrawals &&
                            qa::taken[i] >= qa::attempts[p.latest].ready,
                        "observer disagrees with independent batch transitions");
            }
#endif
            out << step * period << ',' << row.commentId << ',' << row.atMs << ',' << r.admission << ',' << r.firstReady
                << ',' << r.lastReady << ',' << r.withdrawals << ',' << r.taken << ',' << r.lastSnapshot << ','
                << int(r.activeAtTake) << ',' << r.ordinal << ',' << r.digest << '\n';
        }
    }
};

int main(int argc, char **argv) {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    require(args.size() == 5 && (args[2] == "17" || args[2] == "34") && (args[1] == "40" || args[1] == "400"),
            "expected 40|400 17|34 pristine|control|trace output.csv");
    qputenv("NICONEON_SYNTHETIC_DURATION_SEC", "30");
    qputenv("NICONEON_SYNTHETIC_BASE_PER_SEC", args[1].toLatin1());
    qputenv("NICONEON_SYNTHETIC_RAMP_PER_SEC", "0");
    qputenv("NICONEON_SYNTHETIC_MAX_PER_SEC", args[1].toLatin1());
    qputenv("NICONEON_SYNTHETIC_USER_SPAN", "200");
    const auto rows = niconeon::generateSyntheticComments(QStringLiteral("sm90001"));
    require(rows && rows->size() == 30 * args[1].toInt(), "bad source");
#ifdef QA_INSTRUMENTED
    qa::rate = args[1].toInt();
    qa::detail = args[3] == "trace";
    require(qa::detail || args[3] == "control", "wrong instrumented arm");
#else
    require(args[3] == "pristine", "wrong reference arm");
#endif
    QFile file(args[4]);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), "new output file required");
    QTextStream out(&file);
    out << "period_ms,id,source_ms,admit_ms,first_ready_ms,last_ready_ms,withdrawals,take_ms,last_snapshot_ms,active_"
           "at_take,ordinal,image_sha256\n";
    DanmakuRasterHandoffTest::run(*rows, args[2].toInt() / 17, out);
    out.flush();
    require(out.status() == QTextStream::Ok && file.flush(), "output truncated");
}

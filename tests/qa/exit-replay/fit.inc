#include <QJsonDocument>
#include <QJsonObject>

namespace {
void mustFit(bool ok, const char *why) {
    if (!ok)
        qFatal("atlas proof: %s", why);
}
using Fit = FitAudit;
using FitId = Fit::Id;
using Rects = QHash<FitId, QRect>;
constexpr int S = Fit::Side, H = Fit::Height;
static_assert(S == kAtlasPagePixelSize && Fit::Pages == kMaxAtlasPages);

// A constructive sufficient condition only. A failed heuristic is never an impossibility result.
template <class Images>
Rects layout(const QVector<FitId> &keys, const Images &images, FitId requested, const QSet<FitId> *subset) {
    QVector<FitId> ids;
    for (auto id : keys)
        if (!subset || subset->contains(id))
            ids.append(id);
    ids.append(requested);
    std::sort(ids.begin(), ids.end(), [&](FitId a, FitId b) {
        const int wa = images.constFind(a)->image.width(), wb = images.constFind(b)->image.width();
        return wa == wb ? a < b : wa > wb;
    });
    DanmakuAtlasPacker packer({S, S});
    Rects rects;
    for (auto id : std::as_const(ids)) {
        const QRect r = packer.insert(images.constFind(id)->image.size());
        if (!r.isValid())
            return {};
        rects.insert(id, r);
    }
    return rects;
}

QString hashImage(const QImage &image) {
    return QString::fromLatin1(
        QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()),
                                 QCryptographicHash::Sha256)
            .toHex());
}

// Rebuild one page in isolation. Compare each source rectangle, then composite all
// pages in the exact page/snapshot order, first without and then with the added ID.
template <class Images, class Pages>
void prove(const Fit &a, const Images &images, const Pages &backings, const QVector<DanmakuRenderInstance> &frame,
           int page, FitId requested, bool inkOnly) {
    const auto rects = layout(a.pages[page].active, images, requested, inkOnly ? &a.visible : nullptr);
    mustFit(rects.contains(requested), "missing witness");
    QImage changed(S, S, QImage::Format_RGBA8888_Premultiplied);
    changed.fill(Qt::transparent);
    QJsonArray placements;
    QPainter p(&changed);
    mustFit(p.isActive(), "could not open scratch atlas");
    std::array<QVector<QRect>, Fit::Rows> lanes;
    for (auto it = rects.cbegin(); it != rects.cend(); ++it) {
        const auto &src = images.constFind(it.key())->image;
        const QRect r = it.value();
        mustFit(changed.rect().contains(r) && r.size() == src.size() && r.height() == H && r.y() % H == 0,
                "rotated or out of bounds");
        auto &row = lanes[r.y() / H];
        for (const auto &prior : std::as_const(row))
            mustFit(!prior.intersects(r), "overlap");
        row.append(r);
        p.drawImage(r, src);
        placements.append(QJsonArray{int(it.key()), r.x(), r.y(), r.width(), r.height(), hashImage(src)});
    }
    p.end();
    for (auto it = rects.cbegin(); it != rects.cend(); ++it)
        mustFit(changed.copy(it.value()) == images.constFind(it.key())->image, "raster changed");
    auto composite = [&](bool add, int mode) {
        QImage canvas(1264, 661, QImage::Format_RGBA8888_Premultiplied);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        mustFit(painter.isActive(), "missing compositor");
        int seen = 0;
        for (int i = 0; i < backings.size(); ++i) {
            for (const auto &item : frame) {
                const auto id = item.spriteId;
                const auto r = images.constFind(id);
                if (r == images.cend() || ((id == requested) ? (!add || page != i) : r->pageIndex != i))
                    continue;
                const QRectF dst(item.x, item.y, item.widthEstimate, H);
                if (mode == 2 && i == page && !rects.contains(id)) {
                    mustFit(inkOnly && !a.visible.contains(id), "visible image omitted");
                    continue;
                }
                if (id == requested)
                    ++seen;
                if (mode == 0)
                    painter.drawImage(dst, r->image);
                else if (mode == 2 && i == page)
                    painter.drawImage(dst, changed, rects.value(id));
                else
                    painter.drawImage(dst, backings[i].image, r->pixelRect);
            }
        }
        painter.end();
        mustFit(seen == int(add), "requested ID multiplicity");
        return canvas;
    };
    const auto before = composite(false, 0), after = composite(true, 0);
    mustFit(before == composite(false, 1) && before == composite(false, 2) && after == composite(true, 2),
            "pixel difference under fixed draw order");
    QJsonArray order;
    // Physical page and frame order for the witness, including all visible overlaps.
    for (const auto &item : frame) {
        const auto r = images.constFind(item.spriteId);
        if (r == images.cend() || (r->pageIndex < 0 && item.spriteId != requested))
            continue;
        order.append(QJsonArray{int(item.spriteId), r->pageIndex, item.x, item.y, item.widthEstimate,
                                a.visible.contains(item.spriteId)});
    }
    QJsonObject meta{{"instances", order},
                     {"sync_ms", a.time},
                     {"requested", int(requested)},
                     {"ink_only", inkOnly},
                     {"page", page},
                     {"protected", a.protectedLoad.count},
                     {"protected_ink", a.visibleLoad.count},
                     {"before", hashImage(before)},
                     {"after", hashImage(after)},
                     {"packed", placements}};
    QFile file(a.prefix + (inkOnly ? ".ink.json" : ".full.json"));
    const auto data = QJsonDocument(meta).toJson(QJsonDocument::Compact);
    mustFit(file.open(QIODevice::NewOnly | QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush(),
            "proof write");
}
} // namespace

void FitAudit::open(const QString &path) {
    mustFit(!current, "multiple probes");
    current = this;
    prefix = path;
    file.setFileName(prefix + ".frames");
    mustFit(file.open(QIODevice::NewOnly | QIODevice::WriteOnly), "new frame file");
    stream.setDevice(&file);
    stream << "ms,active,ready_ink,ready_ink_px,resident,placed_ink,blocked_ink,states,pages,active_px,ready_px,"
              "protected_px,placed_ink_px,offscreen_protected_px\n";
}

void FitAudit::start(const DanmakuRenderFrameConstPtr &frame, int t) {
    time = t;
    changed = true;
    active.clear();
    visible.clear();
    failures.clear();
    lastColumn.clear();
    failedVisible = failStateCount = 0;
    for (const auto &i : frame->instances) {
        active.insert(i.spriteId);
        const auto b = ink.constFind(i.spriteId);
        if (b == ink.cend())
            continue;
        mustFit(i.alpha == 1 && i.y + b->top() >= 0 && i.y + b->bottom() + 1 <= 661 && i.widthEstimate < 1264,
                "non-horizontal ink clipping");
        if (i.x + b->left() < 1264 && i.x + b->right() + 1 > 0) {
            visible.insert(i.spriteId);
            // Deterministic last-opportunity witness. Verified against the measured
            // per-ID final ink interval again by the independent reader.
            const double edge = i.x + b->right() + 1;
            if (edge >= 1 && edge < (120 + int(qHash(i.commentId) % 70)) * .017)
                lastColumn.insert(i.spriteId);
        }
    }
}

void FitAudit::finish() {
    stream.flush();
    mustFit(stream.status() == QTextStream::Ok && file.flush(), "truncated frames");
    stream.setDevice(nullptr);
    file.close();
    file.setFileName(prefix + ".failed");
    mustFit(file.open(QIODevice::NewOnly | QIODevice::WriteOnly), "new rejection file");
    stream.setDevice(&file);
    stream << "sprite,first_block_ms,last_block_ms,last_reason,dimension,area,strip,count,proved_fit,unknown,sealed,"
              "evictable,ink_impossible,ink_fit,ink_unknown,protected_offscreen,first_ink_fit_ms,last_protected_px,"
              "last_protected_ink_px,last_max_tail,last_evictable_pages,min_protected,max_protected,max_with_request_"
              "px,max_tail,last_ink_fit_ms\n";
    auto keys = stats.keys();
    std::sort(keys.begin(), keys.end());
    for (auto id : std::as_const(keys)) {
        const auto &v = stats[id];
        stream << id << ',' << v.first << ',' << v.last << ',' << v.lastReason;
        for (int n : v.counts)
            stream << ',' << n;
        stream << ',' << v.sealed << ',' << v.evictable << ',' << v.inkImpossible << ',' << v.inkFit << ','
               << v.inkUndecided << ',' << v.blockedOffscreen << ',' << v.firstInkFit << ',' << v.lastProtected << ','
               << v.lastVisible << ',' << v.lastTail << ',' << v.lastEvictable << ',' << v.minProtected << ','
               << v.maxProtected << ',' << v.maxWithRequest << ',' << v.maxTail << ',' << v.lastInkFit << '\n';
    }
    stream.flush();
    mustFit(stream.status() == QTextStream::Ok && file.flush(), "truncated failures");
    stream.setDevice(nullptr);
    file.close();
    current = nullptr;
}

void AtlasProof::blocked(const QSGRenderNode &base, DanmakuSpriteId requested) {
    auto &a = *Fit::current;
    if (!a.visible.contains(requested) || a.failures.contains(requested))
        return;
    ++a.failedVisible;
    a.failures.insert(requested);
    const auto &n = static_cast<const DanmakuRenderNode &>(base);
    const int w = n.m_sprites.constFind(requested)->image.width();
    mustFit(n.m_atlasPages.size() == Fit::Pages && w <= S, "unexpected failed dimension or page count");
    if (std::exchange(a.changed, false)) {
        ++a.failStateCount;
        a.decisions.clear();
        a.protectedLoad = {};
        a.visibleLoad = {};
        a.largestTail = a.inactivePages = 0;
        for (int p = 0; p < Fit::Pages; ++p) {
            auto &slot = a.pages[p];
            slot.active.clear();
            slot.evictable = false;
            slot.edges.fill(0);
            for (auto id : n.m_atlasPages[p].residents) {
                const auto r = n.m_sprites.constFind(id);
                const auto &rect = r->pixelRect;
                mustFit(r->pageIndex == p && rect.height() == H && rect.y() % H == 0 &&
                            rect.size() == r->image.size() && QRect(0, 0, S, S).contains(rect),
                        "bad resident");
                int &edge = slot.edges[rect.top() / H];
                edge = std::max(edge, rect.right() + 1);
                if (!a.active.contains(id)) {
                    slot.evictable = true;
                    continue;
                }
                slot.active.append(id);
                a.protectedLoad.add(rect.width());
                if (a.visible.contains(id))
                    a.visibleLoad.add(rect.width());
            }
            a.inactivePages += slot.evictable;
            for (auto edge : slot.edges)
                a.largestTail = std::max(a.largestTail, S - edge);
        }
    }
    mustFit(w > a.largestTail, "room on an untouched shelf");
    if (!a.decisions.contains(w)) {
        Fit::Decision d{a.protectedLoad.bound(w), a.visibleLoad.bound(w)};
        auto tryPage = [&](bool ink, Fit::Outcome &status, int &page) {
            if (status != Fit::Undecided)
                return;
            for (int p = 0; p < Fit::Pages; ++p) {
                const auto &keys = a.pages[p].active;
                Fit::Load local;
                for (auto id : keys)
                    if (!ink || a.visible.contains(id))
                        local.add(n.m_sprites.constFind(id)->image.width());
                if (local.width + w > S * Fit::Rows || local.count + 1 > Fit::Rows * (S / std::min(w, local.min)) ||
                    local.aboveSixth + int(w * 6 > S) > Fit::Rows * 5)
                    continue;
                if (layout(keys, n.m_sprites, requested, ink ? &a.visible : nullptr).isEmpty())
                    continue;
                status = Fit::Rearranged;
                page = p;
                break;
            }
        };
        tryPage(false, d.reason, d.page);
        if (d.reason == Fit::Rearranged)
            d.ink = Fit::Rearranged;
        else
            tryPage(true, d.ink, d.inkPage);
        a.decisions.insert(w, d);
    }
    const auto d = a.decisions.value(w);
    const bool inkOnly = d.reason != Fit::Rearranged;
    bool &wrote = inkOnly ? a.wroteInk : a.wroteFull;
    if (!wrote && d.ink == Fit::Rearranged && (!inkOnly || a.lastColumn.contains(requested)) &&
        std::none_of(n.m_atlasPages.cbegin(), n.m_atlasPages.cend(),
                     [](const auto &page) { return page.repaintPending; })) {
        prove(a, n.m_sprites, n.m_atlasPages, n.currentInstances(), inkOnly ? d.inkPage : d.page, requested, inkOnly);
        wrote = true;
    }
    auto &v = a.stats[requested];
    if (v.first < 0)
        v.first = a.time;
    ++v.counts[d.reason];
    v.last = a.time;
    v.lastReason = d.reason;
    v.minProtected = std::min(v.minProtected, a.protectedLoad.count);
    v.maxProtected = std::max(v.maxProtected, a.protectedLoad.count);
    v.maxWithRequest = std::max(v.maxWithRequest, (a.protectedLoad.width + w) * H);
    v.maxTail = std::max(v.maxTail, a.largestTail);
    v.lastProtected = a.protectedLoad.width * H;
    v.lastVisible = a.visibleLoad.width * H;
    v.lastTail = a.largestTail;
    v.lastEvictable = a.inactivePages;
    if (a.inactivePages)
        ++v.evictable;
    else
        ++v.sealed;
    if (a.visibleLoad.count < a.protectedLoad.count)
        ++v.blockedOffscreen;
    if (d.ink == Fit::Rearranged) {
        ++v.inkFit;
        v.lastInkFit = a.time;
        if (v.firstInkFit < 0)
            v.firstInkFit = a.time;
    } else if (d.ink == Fit::Undecided)
        ++v.inkUndecided;
    else
        ++v.inkImpossible;
}

// End-of-feed control, after actual page paints. An alternative layout for
// *all* ink-visible keys, preserving the page and order of every prior draw.
// No claim about current eviction eligibility or the next frame.
void AtlasProof::whole(const QSGRenderNode &base) {
    auto &a = *Fit::current;
    const auto &n = static_cast<const DanmakuRenderNode &>(base);
    const auto &frame = n.currentInstances();
    if (n.m_atlasPages.size() != 8 || frame.size() != a.active.size())
        return;
    std::array<DanmakuAtlasPacker, 8> packers;
    for (auto &p : packers)
        p.reset(QSize(S, S));
    Rects rects;
    QHash<FitId, int> pages;
    for (bool extra : {false, true}) {
        for (const auto &i : frame) {
            const auto key = i.spriteId;
            if (!a.visible.contains(key))
                continue;
            const auto r = n.m_sprites.constFind(key);
            if ((r->pageIndex < 0) != extra)
                continue;
            for (int p = extra ? 0 : r->pageIndex; p < (extra ? 8 : r->pageIndex + 1); ++p) {
                const auto rect = packers[p].insert(r->image.size());
                if (!rect.isValid())
                    continue;
                pages.insert(key, p);
                rects.insert(key, rect);
                break;
            }
            if (!pages.contains(key))
                return; // failed construction is inconclusive
        }
    }
    mustFit(rects.size() == a.visible.size(), "incomplete visible-cohort layout");
    QImage old(1264, 661, QImage::Format_RGBA8888_Premultiplied);
    old.fill(Qt::transparent);
    QImage kept = old, direct = old, test = old;
    QPainter original(&old), prior(&kept), reference(&direct), candidate(&test);
    QJsonArray layout;
    for (int p = 0; p < 8; ++p) {
        QImage sheet(S, S, QImage::Format_RGBA8888_Premultiplied);
        sheet.fill(Qt::transparent);
        QPainter paint(&sheet);
        for (const auto &i : frame)
            if (pages.value(i.spriteId, -1) == p)
                paint.drawImage(rects.value(i.spriteId), n.m_sprites.constFind(i.spriteId)->image);
        paint.end();
        for (const auto &i : frame) {
            const auto key = i.spriteId;
            const auto r = n.m_sprites.constFind(key);
            const QRectF dst(i.x, i.y, i.widthEstimate, H);
            if (r->pageIndex == p)
                original.drawImage(dst, n.m_atlasPages[p].image, r->pixelRect);
            if (pages.value(key, -1) != p)
                continue;
            const QRect rect = rects.value(key);
            mustFit(sheet.copy(rect) == r->image, "sheet pixels changed");
            if (r->pageIndex >= 0)
                prior.drawImage(dst, sheet, rect);
            reference.drawImage(dst, r->image);
            candidate.drawImage(dst, sheet, rect);
            layout.append(QJsonArray{int(key), r->pageIndex, p, rect.x(), rect.y(), rect.width(), rect.height(), i.x,
                                     i.y, hashImage(r->image)});
        }
    }
    original.end();
    prior.end();
    reference.end();
    candidate.end();
    mustFit(old == kept && direct == test, "changed cohort pixels");
    QJsonObject doc{{"sync_ms", a.time},
                    {"active", int(a.active.size())},
                    {"ink", int(a.visible.size())},
                    {"added", a.failedVisible},
                    {"order", layout},
                    {"before", hashImage(old)},
                    {"after", hashImage(test)}};
    QFile file(a.prefix + ".whole.json");
    const auto data = QJsonDocument(doc).toJson(QJsonDocument::Compact);
    mustFit(file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size() && file.flush(),
            "whole proof");
    a.wroteWhole = true;
}

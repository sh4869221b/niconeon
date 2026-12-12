// Appended only to the disposable translation unit to reach its anonymous node type.
void AtlasProof::sync(const DanmakuRenderFrameConstPtr &frame, const QVector<DanmakuSpriteUpload> &uploads, int t) {
    static_assert(kMaxAtlasPages == 8 && kAtlasPagePixelSize == 2048);
    if (!node)
        node.reset(new DanmakuRenderNode);
    auto &n = static_cast<DanmakuRenderNode &>(*node);
    if (n.bindController(1) != 1)
        qFatal("unexpected consumer");
    if (FitAudit::current)
        FitAudit::current->start(frame, t);
    n.setFrame(frame, uploads, QSize(1264, 661), 1, DanmakuRendererBackend::Atlas);
    if (n.m_atlasPages.size() > 8 || n.m_atlasPages.size() != n.m_pageInstances.size() ||
        n.m_runtimeBackend != DanmakuRendererBackend::Atlas || n.m_atlasInstancingUnsupported)
        qFatal("atlas limit or backend changed");

    placed.clear();
    peak = std::max(peak, int(n.m_atlasPages.size()));
    const bool sample = t == 510 || t == 2040 || t == 5100 || t == 8092 || t == 15300 || t == 25500 || t == 29988 ||
                        t == 34000 || t == 40800;
    QImage canvas;
    QPainter painter;
    QCryptographicHash pixels(QCryptographicHash::Sha256);
    if (sample) {
        canvas = QImage(1264, 661, QImage::Format_RGBA8888_Premultiplied);
        canvas.fill(Qt::transparent);
        if (!painter.begin(&canvas))
            qFatal("cannot create CPU pixel reference");
    }
    std::array<int, 8> index{};
    // Verify membership and order against the page-grouped instance stream.
    for (const auto &item : frame->instances) {
        const auto record = n.m_sprites.constFind(item.spriteId);
        if (record == n.m_sprites.cend() || record->pageIndex < 0)
            continue;
        const int page = record->pageIndex;
        if (page >= n.m_atlasPages.size() || index[page] >= n.m_pageInstances[page].size())
            qFatal("invalid page or instance offset");
        const auto &quad = n.m_pageInstances[page][index[page]++];
        const auto &rect = record->pixelRect;
        if (quad.x != float(item.x) || quad.y != float(item.y) || quad.width != item.widthEstimate ||
            quad.height != 42 || quad.u0 * 2048 != rect.x() || quad.v0 * 2048 != rect.y() ||
            quad.u1 * 2048 != rect.x() + rect.width() || quad.v1 * 2048 != rect.y() + rect.height() || quad.r != 1 ||
            quad.g != 1 || quad.b != 1 || quad.a != 1)
            qFatal("wrong quad geometry, color or order");
        placed.append(item.spriteId);
        const quint32 receipt[]{item.spriteId, quint32(page)};
        commands.addData(QByteArrayView(reinterpret_cast<const char *>(receipt), sizeof(receipt)));
    }
    for (int page = 0; page < n.m_atlasPages.size(); ++page) {
        const auto &list = n.m_pageInstances[page];
        if (list.size() != index[page])
            qFatal("extra instance");
        static_assert(sizeof(DanmakuRenderNode::InstanceData) == 12 * sizeof(float));
        if (frame->instances.isEmpty())
            continue; // no draw during the post-scene drain
        const int header[]{t, page, index[page]};
        commands.addData(QByteArrayView(reinterpret_cast<const char *>(header), sizeof(header)));
        commands.addData(
            QByteArrayView(reinterpret_cast<const char *>(list.constData()), list.size() * sizeof(list[0])));
        if (!sample)
            continue;
        const auto &image = n.m_atlasPages[page].image;
        if (image.size() != QSize(2048, 2048))
            qFatal("missing page backing");
        pixels.addData(QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()));
        for (const auto &q : list)
            painter.drawImage(QRectF(q.x, q.y, q.width, q.height), image,
                              QRectF(q.u0 * 2048, q.v0 * 2048, (q.u1 - q.u0) * 2048, (q.v1 - q.v0) * 2048));
    }
    if (FitAudit::current) {
        auto &a = *FitAudit::current;
        int ready = 0, locked = 0, placedInk = 0, visiblePx = 0, placedPx = 0, area = 0;
        QSet<DanmakuSpriteId> seen;
        for (const auto &i : frame->instances) {
            if (seen.contains(i.spriteId))
                continue;
            seen.insert(i.spriteId);
            area += i.widthEstimate * 42;
            const auto it = n.m_sprites.constFind(i.spriteId);
            if (it == n.m_sprites.cend())
                continue;
            const int px = it->image.width() * it->image.height();
            const bool inside = a.visible.contains(i.spriteId);
            ready += px;
            if (inside)
                visiblePx += px;
            if (it->pageIndex < 0)
                continue;
            locked += px;
            if (inside) {
                ++placedInk;
                placedPx += px;
            }
        }
        if (a.visible.size() != placedInk + a.failedVisible)
            qFatal("ink placement accounting");
        if (!a.wroteWhole && t >= 30000 && ready == area && a.failedVisible && a.visible.size() <= 1920)
            whole(n);
        a.stream << t << ',' << a.active.size() << ',' << a.visible.size() << ',' << visiblePx << ','
                 << QSet<DanmakuSpriteId>(placed.cbegin(), placed.cend()).size() << ',' << placedInk << ','
                 << a.failedVisible << ',' << a.failStateCount << ',' << n.m_atlasPages.size() << ',' << area << ','
                 << ready << ',' << locked << ',' << placedPx << ',' << locked - placedPx << '\n';
    }
    if (sample) {
        painter.end();
        const auto view = QByteArrayView(reinterpret_cast<const char *>(canvas.constBits()), canvas.sizeInBytes());
        checks.append(
            QJsonArray{t, int(n.m_atlasPages.size()), int(placed.size()), QString::fromLatin1(pixels.result().toHex()),
                       QString::fromLatin1(QCryptographicHash::hash(view, QCryptographicHash::Sha256).toHex())});
    }
}

#include "fit.inc"

#include "fit-controls.inc"

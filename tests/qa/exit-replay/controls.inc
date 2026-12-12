// Included in the same test friend. The fixed 12,000-ID comparison never calls this.
static QVariantMap row(int index, int speed, const QString &text, int lag) {
    for (int suffix = 0; suffix < 5000; ++suffix) {
        const auto id = QStringLiteral("edge-%1-%2").arg(index).arg(suffix);
        if (120 + int(qHash(id) % 70) == speed)
            return {{"comment_id", id}, {"user_id", id}, {"text", text}, {"at_ms", 12000 - lag}};
    }
    qFatal("unable to construct a fixed speed ID");
}

static int width(const QString &text) {
    QFont font;
    font.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
    return std::max(DanmakuRenderStyle::kMinWidthPx,
                    QFontMetrics(font).horizontalAdvance(text) + 2 * DanmakuRenderStyle::kHorizontalPaddingPx);
}

static void budget(const QVector<DanmakuSpriteUpload> &batch) {
    qint64 bytes = 0;
    QSet<Id> seen;
    for (const auto &u : batch) {
        require(!seen.contains(u.spriteId) && !u.image.isNull(), "duplicate or missing pixels");
        seen.insert(u.spriteId);
        bytes += u.image.sizeInBytes();
    }
    require(batch.size() <= 8 && (batch.size() == 1 || bytes <= 524288), "control batch overflow");
}

static QByteArray digest(const QImage &image) {
    return QCryptographicHash::hash(
        QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()),
        QCryptographicHash::Sha256);
}

enum Case { Entry, Shared, Drag, Resize, Seek, HideShow, Dpr, Source, Recreate, Edge, EdgeInk };

static QMap<Id, QByteArray> witness(bool candidate, Case mode) {
    DanmakuController c;
    attach(c, candidate);
    c.m_frameTimer.stop();
    c.setViewportSize(1264, 661);
    c.setPlaybackRate(3);
    c.setPlaybackPaused(false);
    const auto text = QStringLiteral("W0");
    const int lag = int((1276 + width(text)) / 0.36) - 48;
    QVariantList old{row(0, 120, text, lag)};
    auto urgent = [](int i) {
        const QString s = QStringLiteral("E%1").arg(i);
        return row(i, 189, s, int((1276 + width(s)) / 0.567) - 160);
    };
    for (int i = 1; i <= 7; ++i)
        old.append(urgent(i));
    c.appendComments(old, 12000);
    budget(c.m_pendingSpriteUploads);
    require(c.m_pendingSpriteUploads.size() == 8, "seed incomplete");
    const auto a = c.m_items.at(0).spriteId;
    const auto original = digest(c.m_pendingSpriteUploads.first().image);
    Stamp ink;
    ink.readRaster(c.m_pendingSpriteUploads.first().image);
    require(c.m_pendingSpriteUploads.first().spriteId == a && !left(c, a), "invalid seed order");
    for (int i = 1; i <= 3; ++i)
        c.runFrameSingleThread(17, 12000 + 17 * i);
    require(left(c, a), "seed did not cross the left edge");
    c.appendComments({urgent(8)}, 12000);
    require(c.m_textSpriteCache.isPending(a) && retries.contains(a), "real withdrawal required");
    const auto urgentBatch = c.takePendingSpriteUploads(1);
    budget(urgentBatch);
    require(urgentBatch.size() == 8, "urgent batch not retained");
    QMap<Id, QByteArray> pixels;
    for (const auto &upload : urgentBatch) {
        require(upload.spriteId != a, "old image was handed off");
        pixels.insert(upload.spriteId, digest(upload.image));
    }
    if (mode == Recreate) {
        require(c.takePendingSpriteUploads(2).isEmpty(), "unexpected consumer batch");
        c.rasterizePendingSpritesWithinBudget();
        require(c.m_pendingSpriteUploads.size() == 8 && c.takePendingSpriteUploads(1).isEmpty(),
                "old consumer must not steal a ready batch");
        const auto replay = c.takePendingSpriteUploads(2);
        budget(replay);
        require(replay.size() == 8, "consumer replay missing");
        for (const auto &u : replay)
            require(pixels.value(u.spriteId) == digest(u.image), "consumer replay pixels");
        require(c.takePendingSpriteUploads(1).isEmpty(), "stale consumer took work");
        c.rasterizePendingSpritesWithinBudget();
        const auto last = c.takePendingSpriteUploads(2);
        require(last.size() == 1 && last[0].spriteId == a && digest(last[0].image) == original, "retained retry");
        return pixels;
    }
    QVariantList rows;
    if (mode == Dpr || mode == Source) {
        c.resetForSeek();
        if (mode == Dpr)
            c.setRenderDevicePixelRatio(1.5);
        else
            c.resetGlyphSession();
        c.appendComments({row(50, 189, text, 120)}, 12000);
        const auto fresh = c.takePendingSpriteUploads(1);
        require(fresh.size() == 1 && fresh[0].spriteId > 9 &&
                    fresh[0].image.devicePixelRatio() == (mode == Dpr ? 1.5 : 1.0),
                "stale generation");
        pixels.insert(fresh[0].spriteId, digest(fresh[0].image));
        return pixels;
    }
    if (mode == Seek || mode == HideShow) {
        c.resetForSeek();
        if (mode == HideShow) {
            require(c.renderSnapshot()->instances.isEmpty(), "hidden snapshot not empty");
            c.rasterizePendingSpritesWithinBudget();
            require(c.takePendingSpriteUploads(1).isEmpty(), "hidden sprite resurrected");
        }
        rows.append(row(60, 189, text, 120));
    }
    if (mode == Shared)
        rows.append(row(61, 189, text, 21));
    if (mode == Drag || mode == Resize || mode == Edge || mode == EdgeInk) {
        require(c.beginDragInternal(0, 0, 0, false), "cannot restore dragged row");
        if (mode == Resize)
            c.setViewportSize(620, 661);
        // Edge probes a .125 pixel rectangle sliver at selection. EdgeInk leaves
        // the last actual alpha column on screen at the 34 ms consumer boundary.
        const qreal x = mode == EdgeInk  ? -ink.rightInk + 1.25 + .36 * 34
                        : mode == Edge   ? -width(text) + .125
                        : mode == Resize ? 800
                                         : 12;
        c.moveActiveDrag(x, 10);
        if (mode == Resize) {
            c.cancelActiveDrag();
            require(!c.m_items.at(0).frozen && c.m_items.at(0).x >= c.m_viewportWidth,
                    "expected an offscreen unfrozen reference before widening");
            c.setViewportSize(1264, 661);
            require(c.m_items.at(0).x + ink.leftInk < c.m_viewportWidth, "missing re-entry");
        }
        if (mode == Edge || mode == EdgeInk) {
            c.cancelActiveDrag();
            require(!c.m_items.at(0).frozen && c.m_items.at(0).x + width(text) > 0, "edge not restored");
        }
        require(!left(c, a), "returned key incorrectly classified");
    }
    for (int i = 0; i < 8; ++i)
        rows.append(row(i + 10, 189, QStringLiteral("WW%1").arg(i), 21));
    c.appendComments(rows, 12000);
    if (mode == Shared)
        require(c.m_activeSpriteReferences.value(a) == 2, "two IDs should use one key");
    for (int step = 1; step <= 2; ++step) {
        c.rasterizePendingSpritesWithinBudget();
        c.runFrameSingleThread(17, 12051 + 17 * step);
    }
    const auto first = c.takePendingSpriteUploads(1);
    budget(first);
    require(first.size() == 8, "entry handoff did not fill available slots");
    const bool postponed = mode == Entry && candidate;
    int enteringInk = 0;
    for (const auto &u : first) {
        pixels.insert(u.spriteId, digest(u.image));
        if (mode == EdgeInk && u.spriteId == a) {
            const auto &restored = c.m_items.at(0);
            require(restored.active && restored.spriteId == a && !restored.frozen &&
                        std::abs(restored.x + ink.rightInk - 1.25) < .000001,
                    "glyph left the viewport");
            QImage viewport(1264, 661, QImage::Format_RGBA8888_Premultiplied);
            viewport.fill(Qt::transparent);
            QPainter painter(&viewport);
            require(painter.isActive(), "cannot paint edge reference");
            painter.drawImage(QPointF(restored.x, restored.y), u.image);
            painter.end();
            bool visible = false;
            for (int y = 0; y < viewport.height(); ++y)
                visible |= viewport.pixelColor(0, y).alpha() != 0;
            require(visible, "no actual edge ink at receipt");
        }
        if (u.spriteId <= 9)
            continue;
        for (const auto &i : c.renderSnapshot()->instances) {
            if (i.spriteId != u.spriteId)
                continue;
            bool ink = false;
            for (int x = 0; x < u.image.width() && i.x + x + 1 <= 1264; ++x)
                for (int y = 0; y < u.image.height(); ++y)
                    ink |= u.image.pixelColor(x, y).alpha() > 0;
            enteringInk += int(ink);
        }
    }
    require(enteringInk == (postponed ? 8 : 7), "incorrect entering glyph delivery");
    require(pixels.contains(a) == !postponed, "unnecessary postponement or missing positive control");
    c.rasterizePendingSpritesWithinBudget();
    const auto tail = c.takePendingSpriteUploads(1);
    budget(tail);
    require(tail.size() == 1 && !pixels.contains(tail[0].spriteId), "retry did not drain once");
    pixels.insert(tail[0].spriteId, digest(tail[0].image));
    require(pixels.size() == 17 && pixels.value(a) == original, "final pixels missing");
    c.rasterizePendingSpritesWithinBudget();
    require(!c.m_textSpriteCache.hasPendingRasters() && c.takePendingSpriteUploads(1).isEmpty(), "unbounded retry");
    return pixels;
}

static void controls() {
    for (auto mode : {Entry, Shared, Drag, Resize, Seek, HideShow, Dpr, Source, Recreate, Edge, EdgeInk}) {
        const auto control = witness(false, mode);
        require(control == witness(true, mode), "different control pixels");
        qInfo() << "control" << int(mode) << "passed";
    }
    qInfo() << "positive control: 7 -> 8 entering rasters with visible ink. All final pixels equal.";
}

// This is the same node and the real insert/repack path. Two uploads per
// sync, within the stock eight-image and byte budgets. All images are live.
void AtlasProof::controls(const QString &path) {
    static_assert(Fit::Rows == 48);
    Fit::Load load;
    mustFit(load.bound(S + 1) == Fit::Dimension && load.bound(S) == Fit::Undecided, "dimension control");
    for (int i = 0; i < 384; ++i)
        load.add(S);
    mustFit(load.bound(1) == Fit::Strip, "unused bottom strip control");
    for (int i = 0; i < 8; ++i)
        load.add(S);
    mustFit(load.bound(S) == Fit::Area, "area control");
    AtlasProof a;
    Fit audit;
    audit.open(path);
    auto frame = DanmakuRenderFramePtr::create();
    QVector<DanmakuSpriteUpload> batch;
    for (FitId id = 1; id <= 409; ++id) {
        const int width = id <= 48 ? 850 : 1150;
        QImage src(width, H, QImage::Format_RGBA8888_Premultiplied);
        src.fill(QColor::fromRgb((13 * id) % 255, (41 * id) % 255, (71 * id) % 255, 127));
        batch.append({id, src.size(), src});
        audit.ink.insert(id, src.rect());
        frame->instances.append({QString::number(id), id, double(id % 70), double((id * 7) % 570), 1., width, false});
        if (batch.size() == 2 || id == 409) {
            mustFit(batch.size() * 1150 * 42 * 4 <= 524288, "control handoff cap");
            a.sync(frame, batch, id);
            mustFit(a.placed.size() == std::min(int(id), 408), "unexpected shelf occupancy");
            batch.clear();
        }
    }
    const auto v = audit.stats.value(409);
    mustFit(v.counts[Fit::Rearranged] == 1 && v.sealed == 1 && v.lastTail == 898 && v.inkFit == 1 && a.peak == 8,
            "positive fit not proved");
    // Leave one inactive image on the mixed page. Repack can now run for
    // this exact request, with the remaining keys protected.
    frame->instances.removeFirst();
    a.sync(frame, {}, 410);
    mustFit(a.placed.size() == 408 && a.placed.contains(409) && !a.placed.contains(1), "inactive eviction control");
    audit.finish();
    qInfo() << "constructive control: 408 protected + 1, same page, tail 898, width 1150; inactive re-entry passed";
}

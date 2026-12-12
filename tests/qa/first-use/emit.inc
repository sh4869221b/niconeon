    if (observer.joinable()) {
        observer.join(); // after all screen observations
        InkUse::mark("postLookupBegin");
        (void)QFontDatabase::applicationFallbackFontFamilies(QChar::Script_Common);
        InkUse::mark("postLookupEnd");
    }
    InkUse::mark("done");
    const auto length = InkUse::tail.load();
    QVERIFY(length < InkUse::points.size());
    for (unsigned i = 0; i < length; ++i) {
        const auto &p = InkUse::points[i];
        QVERIFY(p.ready.load(std::memory_order_acquire));
        // Keep each line small. Never serialize paths, text, font names or glyphs.
        const QJsonArray row{int(i), QString::fromLatin1(p.name), p.ns, p.lane, p.index, p.cpu};
        qInfo().noquote() << "USE_TRACE" << QJsonDocument(row).toJson(QJsonDocument::Compact);
    }

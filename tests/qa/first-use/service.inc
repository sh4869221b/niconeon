    // Real CommentService thread, application 50 ms timer and GUI delivery.
    // Only the four synthetic rows and the media clock are substituted.
    if (serviceCase) {
        auto *service = app->findChild<niconeon::CommentService *>();
        QVERIFY(service);
        QEventLoop loop;
        QList<int> ticks;
        int offered = 0, accepted = 0, drops = 0;
        connect(service, &niconeon::CommentService::opened, &loop,
                [&](quint64, niconeon::CommentSource, qsizetype count) {
                    InkUse::mark("opened", int(count));
                    if (count == 4)
                        InkUse::nextTick = 950;
                });
        connect(service, &niconeon::CommentService::commentsReady, &loop,
                [&](const niconeon::PlaybackBatchResult &result) {
                    ticks.append(int(result.lastPositionMs));
                    InkUse::mark("delivered", ticks.last());
                    if (ticks.size() == 1)
                        offered = int(result.upcomingText.size());
                    if (ticks.size() == 2)
                        firstState = int(c.m_previewImages.size());
                    drops += int(result.coalescedComments + result.droppedComments);
                    accepted += int(result.emitComments.size());
                    if (accepted)
                        loop.quit();
                });
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        service->openVideo("sm90001.mp4", "sm90001");
        loop.exec();
        QCOMPARE(ticks, QList<int>({950, 1000, 1050}));
        QCOMPARE(accepted, 4);
        QCOMPARE(drops, 0);
        QCOMPARE(offered, 3);
        firstOffer = offered;
        admit = InkUse::admit;
        appendEnd = InkUse::appendEnd;
        busy = InkUse::busy;
        ready = InkUse::ready;
        published = InkUse::published;
    } else {

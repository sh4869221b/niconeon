    void peekIsReadOnlyAndBounded() {
        using namespace niconeon;
        FilterEngine filters;
        filters.addNgUser("hidden");
        CommentList events{{"1",9999,"a","old"},{"2",10000,"b","first"},{"3",22000,"hidden","hidden"},
                           {"4",23000,"c","first"},{"5",24999,"d","last"},{"6",25000,"e","boundary"}};
        CommentTimeline timeline("fixture",events);
        QVERIFY(timeline.restoreKeys(0,filters).isEmpty());
        QCOMPARE(timeline.restoreKeys(25000,filters),QStringList({"first","last"}));
        QCOMPARE(timeline.restoreKeys(10000,filters),QStringList({"old"}));
        const auto real=timeline.process({{25000,false,true}},filters,{});
        QVERIFY(real && real->replacesOverlay);
        QCOMPARE(real->emitComments.size(),3);
        QCOMPARE(real->emitComments[0].commentId,QString("2"));
        QCOMPARE(real->emitComments[1].commentId,QString("4"));
        QCOMPARE(real->emitComments[2].commentId,QString("5"));
        const auto boundary=timeline.process({{25000,false,false}},filters,{});
        QVERIFY(boundary && boundary->emitComments.size()==1);
        QCOMPARE(boundary->emitComments.front().commentId,QString("6"));
        CommentList many;
        for (int i=1;i<=9;++i) many.append({QString::number(i),0,"a",QString::number(i)});
        QVERIFY(CommentTimeline("large",many).restoreKeys(1,filters).isEmpty());
        for (auto &e:many) e.text="shared";
        many+=many;
        QVERIFY(CommentTimeline("scan",many).restoreKeys(1,filters).isEmpty());
        QVERIFY(filters.addRegexFilter({1,"last",{}}));
        QVERIFY(timeline.restoreKeys(25000,filters).isEmpty());
    }

    void carryAndFirstReceipt_data() {
        QTest::addColumn<bool>("hint");
        QTest::newRow("confirmed-baseline-negative")<<false;
        QTest::newRow("peek-during-seek")<<true;
    }
    void carryAndFirstReceipt() {
        QFETCH(bool,hint);
        PaintGate gate(hint?3:1);
        DanmakuController c(nullptr,[&]{gate.beforePaint();});
        const auto release=qScopeGuard([&]{gate.release.release();});
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.setRenderDevicePixelRatio(1.25);
        c.setViewportSize(1000,380);
        c.resetForSeek();
        if (hint) {
            c.prepareRestoration({"A","B"},2);
            QVERIFY(published(c)); // Deterministic publication before real admission.
            QCOMPARE(c.activeItemCount(),0);
            QVERIFY(c.m_pendingSpriteUploads.isEmpty());
        }
        const niconeon::CommentList events{{"1",23500,"u","A"},{"2",23900,"v","B"},{"3",24000,"w","A"}};
        c.resetForRestoration(events);
        const QVariantList batch{comment("1","A",23500),comment("2","B",23900),comment("3","A",24000)};
        c.prepareConfirmed(batch);
        c.appendComments(batch,25000);
        const auto snapshot=c.renderSnapshot();
        QCOMPARE(snapshot->instances.size(),3);
        QCOMPARE(snapshot->instances[0].spriteId,snapshot->instances[2].spriteId);
        QVERIFY(snapshot->instances[0].x<1000);
        QCOMPARE(snapshot->instances[0].commentId,QString("1"));
        if (!hint) {
            QTRY_VERIFY(gate.entered.load());
            QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
            gate.release.release();
            QVERIFY(published(c));
            QVERIFY(c.collectReadySpriteRaster());
        }
        const auto images=c.takePendingSpriteUploads(1);
        QCOMPARE(images.size(),2);
        QCOMPARE(c.previewHitsForTesting(),2);
        Cache oracle;
        for (const auto &text:QStringList{"A","B"}) oracle.ensureSprite(text,DanmakuRenderStyle::kTextPixelSize,1.25);
        auto expected=oracle.rasterizePendingSprites(8,kBatchBytes);
        QCOMPARE(expected.size(),2);
        for (int i=0;i<2;++i) {
            QCOMPARE(images[i].spriteId,snapshot->instances[i].spriteId);
            QCOMPARE(images[i].image,expected[i].image);
        }
        QCOMPARE(gate.attempts.load(),2);
        QVERIFY(gate.offGui.load());
        QCoreApplication::processEvents();
        c.rasterizePendingSpritesWithinBudget();
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
    }

    void discardPreview_data() {
        QTest::addColumn<int>("cause");
        const char *cases[]={"different-landing","pause","seek-again","DPR","source","filter","unfinished","partial"};
        for (int i=0;i<8;++i) QTest::newRow(cases[i])<<i;
    }
    void discardPreview() {
        QFETCH(int,cause);
        PaintGate gate(cause==6?1:99);
        DanmakuController c(nullptr,[&]{gate.beforePaint();});
        const auto release=qScopeGuard([&]{gate.release.release();});
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.prepareRestoration({"A","B"},2);
        if (cause==6) QTRY_VERIFY(gate.entered.load());
        else QTRY_COMPARE(c.preparedCountForTesting(),2);
        if (cause==1) c.setPlaybackPaused(true);
        if (cause==2) c.resetForSeek();
        if (cause==3) c.setRenderDevicePixelRatio(1.25);
        if (cause==4) c.resetGlyphSession();
        if (cause==5) c.expirePreview();
        if (cause==7) c.m_previewImages.removeLast();
        c.resetForRestoration({{"1",1,"a","A"},{"2",2,"b",cause==0?"X":"B"}});
        QVERIFY(!c.m_restorePreview);
        QVERIFY(c.m_previewImages.isEmpty() && c.m_previewTexts.isEmpty());
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
        QCOMPARE(c.activeItemCount(),0);
        gate.release.release();
        QTRY_VERIFY(!c.m_previewBusy);
        QVERIFY(c.m_previewImages.isEmpty());
    }

    void sameTurnUpdate_data() {
        QTest::addColumn<bool>("direct");
        QTest::newRow("queued-control")<<false;
        QTest::newRow("same-turn-receipt")<<true;
    }
    void sameTurnUpdate() {
        QFETCH(bool,direct);
        Natural::direct=direct;
        const auto reset=qScopeGuard([]{Natural::direct=false;});
        PaintGate gate(1);
        DanmakuController c(nullptr,[&]{gate.beforePaint();});
        const auto release=qScopeGuard([&]{gate.release.release();});
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.appendComments({comment("1","once")},0);
        QTRY_VERIFY(gate.entered.load());
        int calls=0;
        QObject receiver;
        connect(&c,&DanmakuController::completedRasterBatch,&receiver,[&]{++calls;});
        connect(&c,&DanmakuController::renderSnapshotChanged,&receiver,[&]{++calls;},Qt::QueuedConnection);
        gate.release.release();
        QVERIFY(published(c));
        c.finishSpriteRaster(); // Handoff point; no GUI event-loop advance.
        QCOMPARE(calls,int(direct));
        QCoreApplication::processEvents();
        QCOMPARE(calls,1);
        QCOMPARE(c.takePendingSpriteUploads(1).size(),1);
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
    }

    void noPartialWarmOrReplay() {
        DanmakuController c;
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.m_textSpriteCache.registerSprite("seen",DanmakuRenderStyle::kTextPixelSize,1);
        c.prepareRestoration({"new","seen"},2);
        QVERIFY(!c.m_previewBusy && c.m_previewTexts.isEmpty());
        QVERIFY(!c.m_rasterWorker.isRunning());
        c.setPlaybackPaused(true);
        c.conditionIfIdle();
        QVERIFY(!c.m_rasterWorker.isRunning());
    }
    void joinAtLanding_data() {
        QTest::addColumn<int>("pose");
        QTest::newRow("held-through-admission")<<0;
        QTest::newRow("published-during-layout")<<1;
        QTest::newRow("ready-but-first-culled")<<2;
        QTest::newRow("in-flight-seek-again")<<3;
        QTest::newRow("in-flight-dpr-change")<<4;
        QTest::newRow("over-budget")<<5;
    }
    void joinAtLanding() {
        QFETCH(int,pose);
        PaintGate gate(1);
        DanmakuController c(nullptr,[&]{gate.beforePaint();});
        const auto release=qScopeGuard([&]{gate.release.release();});
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.setViewportSize(1000,380);
        c.setRenderDevicePixelRatio(pose==5 ? 2.0 : 1.25);
        c.resetForSeek();
        const auto generation=c.m_rasterGeneration;
        const auto firstTime=pose==2 ? 10000 : 23500;
        const auto second=pose==5 ? QString(120,'W') : QStringLiteral("B");
        c.prepareRestoration({"A",second},2);
        QTRY_VERIFY(gate.entered.load());
        const niconeon::CommentList events{{"1",firstTime,"a","A"},{"2",24000,"b",second}};
        c.resetForRestoration(events,true);
        QCOMPARE(c.m_rasterGeneration,generation);
        QVERIFY(c.m_previewBusy && c.m_validateRestore);
        if (pose==1 || pose==2) {
            gate.release.release();
            QVERIFY(published(c)); // Ready by the post-layout check, wake not delivered yet.
        }
        c.appendComments({comment("1","A",firstTime),comment("2",second,24000)},24999);
        QVERIFY(!c.m_validateRestore);
        if (pose==2) {
            QCOMPARE(c.activeItemCount(),1);
            QCOMPARE(c.m_previewHits,0);
            QTRY_COMPARE(c.m_pendingSpriteUploads.size(),1);
            const auto image=c.takePendingSpriteUploads(1);
            QCOMPARE(image[0].spriteId,c.renderSnapshot()->instances[0].spriteId);
            QCOMPARE(c.renderSnapshot()->instances[0].commentId,QString("2"));
            QCOMPARE(gate.attempts.load(),3);
            return;
        }
        if (pose==5) {
            QVERIFY(c.m_admittedPreview.isEmpty());
            gate.release.release();
            QTRY_COMPARE(c.m_pendingSpriteUploads.size(),1);
            QVERIFY(batchBytes(c.takePendingSpriteUploads(1))<=kBatchBytes);
            c.rasterizePendingSpritesWithinBudget();
            QTRY_COMPARE(c.m_pendingSpriteUploads.size(),1);
            QVERIFY(batchBytes(c.takePendingSpriteUploads(1))>kBatchBytes);
            QCOMPARE(c.m_previewHits,0);
            return;
        }
        if (pose==3 || pose==4) {
            QCOMPARE(c.m_admittedPreview.size(),2);
            if (pose==3) c.resetForSeek();
            else c.setRenderDevicePixelRatio(1.5);
            gate.release.release();
            QVERIFY(published(c));
            QVERIFY(!c.collectReadySpriteRaster());
            QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
            QCOMPARE(c.m_previewHits,0);
            if (pose==4) {
                QTRY_COMPARE(c.m_pendingSpriteUploads.size(),2);
                for (const auto &image:c.takePendingSpriteUploads(1))
                    QCOMPARE(image.image.devicePixelRatio(),1.5);
            }
            return;
        }
        if (pose==0) {
            QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
            QCOMPARE(c.m_admittedPreview.size(),2);
            gate.release.release();
            QVERIFY(published(c));
            QVERIFY(c.collectReadySpriteRaster());
        }
        const auto batch=c.takePendingSpriteUploads(1);
        QCOMPARE(batch.size(),2);
        QCOMPARE(c.m_previewHits,2);
        QCOMPARE(gate.attempts.load(),2);
        Cache ref;
        for (const auto &text:QStringList{"A","B"}) ref.ensureSprite(text,DanmakuRenderStyle::kTextPixelSize,1.25);
        const auto expected=ref.rasterizePendingSprites(8,kBatchBytes);
        QCOMPARE(expected.size(),2);
        for (int i=0;i<2;++i) {
            QCOMPARE(batch[i].spriteId,c.renderSnapshot()->instances[i].spriteId);
            QCOMPARE(batch[i].image,expected[i].image);
        }
        QCoreApplication::processEvents();
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
    }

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

    void denseEntry_data() {
        QTest::addColumn<int>("pose");
        const char *labels[]={"fifo-original-negative","entry-ready","entry-held","seek-after-take",
                              "cancel-held","DPR-after-take","changed-identity","paused-before-transfer",
                              "clock-crosses-entire-preview","preview-ready-before-queued-update"};
        for(int i=0;i<10;++i) QTest::newRow(labels[i])<<i;
    }
    void denseEntry() {
        QFETCH(int,pose);
        using namespace niconeon;
        rankSameTimeEntry=pose!=0;
        const auto reset=qScopeGuard([]{rankSameTimeEntry=false;});
        FilterEngine filters;
        CommentList rows;
        for(int i=0;i<12;++i) rows.push_back({QString::number(i+14),26500,"user"+QString::number(i),
                                               QStringLiteral("初見%1 ไทย 한글").arg(i)});
        CommentTimeline t("burst",rows);
        const PlaybackTick before{26466,false,false};
        QVERIFY(t.process({before},filters,{}));
        EntryHint hint;
        const auto keys=t.previewFor(before,filters,&hint);
        QCOMPARE(keys.size(),8);
        QCOMPARE(hint.rows,pose?12:0);
        QCOMPARE(t.previewFor(before,filters,&hint),keys);
        auto batch=t.process({{26599,false,false}},filters,{});
        QVERIFY(batch);
        QCOMPARE(batch->emitComments.size(),12);
        PaintGate gate(pose==2||pose==4?1:99);
        DanmakuController c(nullptr,[&]{gate.beforePaint();});
        const auto release=qScopeGuard([&]{gate.release.release();});
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.setViewportSize(1012,610);
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
        c.rasterizePendingSpritesWithinBudget();
        if (pose!=8) {
            c.prepareUpcoming(keys,hint);
            if (pose==2 || pose==4) QTRY_VERIFY(gate.entered.load());
            else QTRY_COMPARE(c.preparedCountForTesting(),8);
            c.prepareUpcoming(keys,hint);
        }
        QVERIFY(!c.hasReadyEntryTransfer());
        QVariantList admitted;
        if (pose==6)
            batch->emitComments[6].text="changed";
        for (const auto &e:std::as_const(batch->emitComments))
            admitted.append(comment(e.commentId,e.text,e.atMs));
        c.appendComments(admitted,26599);
        auto frame=c.renderSnapshot();
        QCOMPARE(frame->instances.size(),12);
        for (int i=0;i<12;++i)
            QCOMPARE(frame->instances[i].commentId,QString::number(i+14));
        if (pose==6) {
            QCOMPARE(c.m_splitLeader.load(),0u);
            QCOMPARE(c.previewHitsForTesting(),0);
            QTRY_COMPARE(c.m_pendingSpriteUploads.size(),8);
            return;
        }
        if (pose==2 || pose==4) {
            QCOMPARE(c.m_admittedPreview.size(),8);
            QCOMPARE(gate.attempts.load(),1);
            QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
            if (pose==4) c.resetForSeek();
            gate.release.release();
            QVERIFY(published(c));
            if (pose==4) {
                QVERIFY(!c.collectReadySpriteRaster());
                QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
                QCOMPARE(c.m_splitLeader.load(),0u);
                return;
            }
            QVERIFY(c.collectReadySpriteRaster());
        }
        if (pose==8) QTRY_COMPARE(c.m_pendingSpriteUploads.size(),8);
        if (pose==9) {
            // Admission and pre-sync in the same GUI turn. The worker
            // result is already claimed, so a fresh claim cannot signal it.
            QVERIFY(!c.collectReadySpriteRaster());
            QVERIFY(c.hasReadyEntryTransfer());
        }
        QCOMPARE(c.m_pendingSpriteUploads.size(),8);
        QCOMPARE(gate.attempts.load(),8);
        QCOMPARE(c.previewHitsForTesting(),pose==8 ? 0 : 8);
        if (pose==7) c.setPlaybackPaused(true);
        quint64 ticket=0;
        const auto first=c.takePendingSpriteUploads(1,&ticket);
        QCOMPARE(first.size(),8);
        QVERIFY(!c.hasReadyEntryTransfer());
        QVERIFY(batchBytes(first)<=kBatchBytes);
        QCOMPARE(bool(ticket),pose!=0);
        if (pose==3 || pose==5) {
            if (pose==3) c.resetForSeek();
            else c.setRenderDevicePixelRatio(1.5);
            c.resumeAfterTransfer(1,ticket);
            if (pose==3) {
                QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
                QCOMPARE(gate.attempts.load(),8);
            } else {
                QTRY_VERIFY(!c.m_pendingSpriteUploads.isEmpty());
                for (const auto &image:c.takePendingSpriteUploads(1))
                    QCOMPARE(image.image.devicePixelRatio(),1.5);
            }
            return;
        }
        c.resumeAfterTransfer(2,ticket);
        QVERIFY(c.m_paintingSpriteIds.isEmpty());
        if (pose) {
            c.resumeAfterTransfer(1,ticket);
            c.resumeAfterTransfer(1,ticket);
        } else c.rasterizePendingSpritesWithinBudget();
        QTRY_COMPARE(c.m_pendingSpriteUploads.size(),4);
        quint64 stale=999;
        const auto second=c.takePendingSpriteUploads(1,&stale);
        QCOMPARE(second.size(),4);
        QCOMPARE(stale,0ull);
        QVERIFY(batchBytes(second)<=kBatchBytes);
        QCOMPARE(gate.attempts.load(),12);
        QVERIFY(gate.offGui.load());
        c.resumeAfterTransfer(1,ticket);
        c.rasterizePendingSpritesWithinBudget();
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
        const auto all=first+second;
        // Independent GUI reference. Reordering preparation must not renumber a single row.
        QSet<int> leading;
        for (int i=0;i<12;++i) {
            const auto &e=rows[i];
            const auto id=frame->instances[i].spriteId;
            Cache oracle;
            oracle.ensureSprite(e.text,DanmakuRenderStyle::kTextPixelSize,1);
            auto match=std::find_if(all.cbegin(),all.cend(),[id](const auto &u){return u.spriteId==id;});
            QVERIFY(match!=all.cend());
            QCOMPARE(match->image,oracle.rasterizePendingSprites(1,kBatchBytes).front().image);
            if (match-all.cbegin()<8) leading.insert(i+14);
        }
        // Two original hosted first-sync witnesses. Replay the fixed eligible sets.
        const QSet<int> a{18,19,20,23,25}, b{18,19,20,22,23,25};
        QCOMPARE((a-leading).size(),pose?0:2);
        QCOMPARE((b-leading).size(),pose?0:3);
        // c8e2ddc2: ten eligible at once if a real pre-sync is missed.
        const QSet<int> ten{15,16,18,19,20,21,22,23,24,25};
        if (pose) QCOMPARE((ten-leading).size(),2);
        if (pose) QCOMPARE(leading,QSet<int>({20,25,23,18,19,22,16,21}));
    }
    void entryScope() {
        using namespace niconeon;
        rankSameTimeEntry=true;
        const auto reset=qScopeGuard([]{rankSameTimeEntry=false;});
        CommentList rows;
        for(int i=0;i<12;++i) rows.push_back({QString::number(i+14),26500,"u"+QString::number(i),QString::number(i)});
        rows[6].text=rows[0].text;
        FilterEngine filters;
        EntryHint hint;
        auto forecast=[&]{
            CommentTimeline timeline("fixture",rows);
            const PlaybackTick tick{26466,false,false};
            if (!timeline.process({tick},filters,{})) return QStringList{};
            return timeline.previewFor(tick,filters,&hint);
        };
        QCOMPARE(forecast().front(),QString("0"));
        QCOMPARE(hint.unique,11);
        filters.addNgUser("u0");
        forecast();
        QCOMPARE(hint.rows,0);
        rows[0].userId="other";
        rows.back().atMs+=1;
        forecast();
        QCOMPARE(hint.rows,11);
        rows.back().atMs-=1;
        for(int i=0;i<5;++i) rows.push_back({QString::number(i+26),26500,"extra",QString::number(i+12)});
        forecast();
        QCOMPARE(hint.rows,0);
        EntryKeys stable;
        stable.add("a",150); stable.add("b",150); stable.add("c",170);
        QCOMPARE(stable.leading(),QStringList({"c","a","b"}));
    }

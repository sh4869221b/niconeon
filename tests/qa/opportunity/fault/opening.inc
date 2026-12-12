    void sampledOpeningBoundaries() {
        using namespace niconeon;
        FilterEngine filters;
        CommentTimeline timeline("fixture",Natural::fixture());
        const auto plan=timeline.openingPlan(900,filters,48);
        QCOMPARE(plan.keys.size(),8);
        for (qint64 pos : {900,999,1000,1001,1233,1266,2001,2333,2334,2666})
            QCOMPARE(plan.select(pos),timeline.restoreKeys(pos,filters));
        QCOMPARE(plan.select(1000).size(),3);
        QCOMPARE(plan.select(1001).size(),4);
        QVERIFY(plan.select(899).isEmpty() && plan.select(0).isEmpty());
        QVERIFY(plan.select(2667).isEmpty());
        QVERIFY(timeline.openingPlan(900,filters,15).keys.isEmpty());
        auto at=timeline.process({{1000,false,true}},filters,{});
        QVERIFY(at && at->emitComments.size()==4);
        auto next=timeline.process({{1000,false,false}},filters,{});
        QVERIFY(next && next->emitComments.size()==1);
        QCOMPARE(next->emitComments.front().commentId,QString("5"));
        CommentList repeated{{"a",0,"a","key"},{"b",1000,"b","key"}};
        const auto duplicate=CommentTimeline("repeat",repeated).openingPlan(500,filters,0);
        QCOMPARE(duplicate.select(15000),QStringList{"key"});
        QVERIFY(duplicate.select(15001).isEmpty());
        for(int i=0;i<16;++i) repeated.append({QString::number(i),1200,"b","repeat"});
        auto limited=CommentTimeline("rows",repeated).openingPlan(500,filters,16);
        QCOMPARE(limited.select(1200),QStringList{"key"});
        QVERIFY(limited.select(1201).isEmpty());
        CommentList many;
        for(int i=0;i<9;++i) many.append({QString::number(i),i<7 ? 0 : 1000,"u",QString::number(i)});
        const auto tied=CommentTimeline("tied",many).openingPlan(500,filters,48);
        QCOMPARE(tied.select(1000).size(),7);
        QVERIFY(tied.select(1001).isEmpty());
        const auto last=std::numeric_limits<qint64>::max();
        CommentTimeline end("end",{{"a",last-1,"u","A"}});
        QCOMPARE(end.openingPlan(last,filters,16).select(last),QStringList{"A"});
        QVERIFY(filters.addNgUser("u5"));
        QCOMPARE(timeline.openingPlan(900,filters,48).select(1233).size(),3);
        QVERIFY(filters.addRegexFilter({1,"filter",{}}));
        QVERIFY(timeline.openingPlan(900,filters,48).keys.isEmpty());
    }

    void drift_data() {
        QTest::addColumn<bool>("window");
        QTest::newRow("sample-900-open-1233-prior")<<false;
        QTest::newRow("sample-900-open-1233-aligned")<<true;
    }
    void drift() {
        QFETCH(bool,window);
        using namespace niconeon;
        CommentTimeline timeline("replay",Natural::fixture());
        FilterEngine filters;
        const auto keys=window ? timeline.openingPlan(900,filters,48).select(1233)
                               : timeline.restoreKeys(900,filters);
        const auto packet=timeline.process({{1233,false,true}},filters,{});
        QVERIFY(packet && packet->replacesOverlay && packet->emitComments.size()==5);
        QCOMPARE(packet->lastPositionMs,1232);
        QVariantList batch;
        for (const auto &e:packet->emitComments) batch.append(comment(e.commentId,e.text,e.atMs));
        PaintGate gate(99);
        DanmakuController c(nullptr,[&]{gate.beforePaint();});
        c.m_frameTimer.stop();
        c.setPlaybackPaused(false);
        c.setViewportSize(1012,610);
        c.setLaneMetrics(36,6);
        c.resetForSeek();
        c.prepareRestoration(keys,1);
        QVERIFY(published(c));
        QCOMPARE(gate.attempts.load(),window?4:3);
        c.resetForRestoration(packet->emitComments,true);
        QCOMPARE(c.prepareConfirmed(batch),window?-2:4);
        if (!window) QVERIFY(published(c)); // Old second request must really execute.
        c.appendComments(batch,packet->lastPositionMs);
        QCOMPARE(c.m_previewHits,4);
        QCOMPARE(gate.attempts.load(),window?4:7);
        QVERIFY(gate.offGui.load());
        const auto frame=c.renderSnapshot();
        QVERIFY(frame && frame->instances.size()==5);
        const auto uploads=c.takePendingSpriteUploads(1);
        QCOMPARE(uploads.size(),4);
        QVERIFY(batchBytes(uploads)<=kBatchBytes);
        Cache gui;
        for (int i=0;i<5;++i) {
            const auto &event=packet->emitComments[i];
            const auto &item=frame->instances[i];
            QCOMPARE(event.commentId,QString::number(i+1));
            QCOMPARE(item.commentId,event.commentId);
            QCOMPARE(item.spriteId,uploads[std::max(0,i-1)].spriteId);
            const auto px=DanmakuRenderStyle::kTextPixelSize;
            gui.ensureSprite(event.text,px,1.);
            const auto ref=gui.takePendingUpload(event.text,px,1.);
            if (i!=1) QCOMPARE(uploads[std::max(0,i-1)].image,ref.image);
        }
        QCoreApplication::sendPostedEvents(&c,QEvent::MetaCall);
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
        QCOMPARE(gate.attempts.load(),window?4:7);
    }

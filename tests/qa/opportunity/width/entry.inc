
class RenderNodeAlignmentE2E : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        QVERIFY(localQt());
        qputenv("NICONEON_DANMAKU_WORKER","off"); // position updates only
        qunsetenv("NICONEON_DANMAKU_RENDERER");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
        QCOMPARE(QGuiApplication::primaryScreen()->devicePixelRatio(),1.);
    }
    void compare_data() {
        QTest::addColumn<int>("iteration");
        QTest::newRow("first")<<0;
        if (qEnvironmentVariable("NICONEON_CASE")!="font")
            QTest::newRow("repeat")<<1;
    }
    void compare() {
        QFETCH(int,iteration);
        const auto arm=qEnvironmentVariable("NICONEON_ARM");
        const auto scene=qEnvironmentVariable("NICONEON_CASE");
        if (scene=="font") {
            const auto text=Natural::fixture().first().text;
            const bool split=arm.endsWith("split");
            QJsonArray passes;
            FaceCheck local;
            auto doProfile=[&] {
                for (int i=0;i<3;++i) passes.append(profile(text,split));
                local=runs(text);
            };
            if (arm.startsWith("font-after-")) {
                const QSize viewport(1012,610);
    // INSERT_GL_SETUP
                QVERIFY(attestGl(&context));
                renderControl.polishItems();
                renderControl.beginFrame();
                renderControl.sync();
                renderControl.render();
                renderControl.endFrame();
                QCOMPARE(target.toImage().size(),viewport);
                doProfile();
            } else if (arm.contains("thread")) {
                std::thread probe(doProfile);
                probe.join(); // standalone profiler only, no controller or playback
            } else doProfile();
            const auto other=runs(text);
            const bool match=!local.exact.isEmpty() && local.exact==other.exact &&
                !local.merged.isEmpty() && local.merged==other.merged;
            report({{"arm",arm},{"passes",passes},{"matchGuiRuns",match},{"mem",memory()},
                {"legacyOrder",local.legacy==other.legacy},{"sameMerged",local.merged==other.merged},
                {"sameLine",local.exact==other.exact},{"parts",int(local.merged.size())}});
            QVERIFY(match);
            return;
        }
        const auto start=Counters::read();
        const auto mem0=memory();
        Natural::length=0;
        Natural::hashes={};
        Natural::draws=Natural::syncs=Natural::snapshots=0;
        Natural::invalid=false;
        Natural::measuring=true;
        const auto stop=qScopeGuard([]{Natural::measuring=false;});
        const bool cancel=scene=="cancel", seek=scene=="seek" || cancel;
        const int position=seek?25033:1266;
        const QStringList expected=seek?QStringList{"12","13"}:QStringList{"1","2","3","4","5"};
        const QSize viewport(1012,610);
        niconeon::FilterEngine filters;
        int prior=0,offered=0,ready=0,claimKeys=0,hit=0;
        std::atomic_bool guiPaint{false};
#if FAULT_WORKER
        Natural::rescue=true;
        niconeon::rankSameTimeEntry=true;
        DanmakuController c(nullptr,[&] { if (QThread::currentThread()==qApp->thread()) guiPaint=true; });
        c.m_useClaimedWidth=arm.startsWith("ink-width-");
#else
        QVERIFY(arm.startsWith("ink-gui-"));
        DanmakuController c;
#endif
        c.setViewportSize(viewport.width(),viewport.height());
        c.setLaneMetrics(36,6);
        c.setPlaybackPaused(false);
        c.m_frameTimer.stop();
        c.resetForSeek();
        // Only the rows known and eligible at this point are given to the
        // advisor. No full timeline, width, or later entry is sent to it.
        QStringList keys;
        const auto supply=Counters::read();
#if FAULT_WORKER
        if (scene!="unknown" && !arm.startsWith("ink-jit-")) {
            const int n=(scene=="mixed" || scene=="drift")?4:scene=="seek"?13:5;
            niconeon::CommentTimeline partial("qa",Natural::fixture().first(n));
            keys=partial.restoreKeys(cancel?1266:position,filters);
            QCOMPARE(keys.size(),n==4?3:n==13?2:4);
        }
        if (!keys.isEmpty()) {
            if (scene=="mixed") c.prepareUpcoming(keys);
            else c.prepareRestoration(keys,scene=="seek"?2:1);
            QVERIFY(c.m_previewBusy);
            offered=int(c.m_previewTexts.size());
            QCOMPARE(offered,keys.size());
        }
#endif
        if (cancel) {
            c.resetForSeek();
#if FAULT_WORKER
            QVERIFY(c.m_previewImages.isEmpty() && c.m_previewTexts.isEmpty());
#endif
        }
        const auto dispatch=Counters::read();
    // INSERT_GL_SETUP
        QVERIFY(attestGl(&context));
        int pulses=0;
        const auto connection=connect(&window,&QQuickWindow::afterAnimating,this,[&]{++pulses;},Qt::DirectConnection);
        const auto disconnectEnd=qScopeGuard([&]{disconnect(connection);});
        const auto begin=[&]() -> bool {
            if (!context.makeCurrent(&surface))
                return false;
            backdrop->update();
            pulses=0;
            renderControl.polishItems();
            if (!pulses)
                window.afterAnimating();
            renderControl.beginFrame();
            renderControl.sync();
            return pulses==1;
        };
        const auto end=[&] {
            renderControl.render();
            renderControl.endFrame();
        };
        const auto unbind=qScopeGuard([&]{overlay->setController(nullptr);});
        overlay->setController(&c);
        QVERIFY(begin());
        end();
        const auto blank=target.toImage();
        QCOMPARE(blank.size(),viewport);
        c.rasterizePendingSpritesWithinBudget();
        const auto setup=Counters::read();
        const auto mem1=memory();
        // The final/fresh payload is first traversed here. The producer
        // has no other opportunity to see any previously unknown text.
        const auto provided=Counters::read();
        niconeon::CommentTimeline timeline("qa",Natural::fixture());
        const auto packet=timeline.process({{position,false,true}},filters,{});
        QVERIFY(packet && packet->replacesOverlay);
        QCOMPARE(packet->lastPositionMs,position-1);
        QCOMPARE(packet->emitComments.size(),expected.size());
        QVariantList batch;
        for (const auto &e:packet->emitComments) {
            QCOMPARE(e.commentId,expected.at(batch.size()));
            batch.append(QVariantMap{{"comment_id",e.commentId},{"at_ms",e.atMs},{"user_id",e.userId},{"text",e.text}});
        }
        const auto admission=Counters::read();
        const auto origin=admission.wall;
        auto marker=[&](){return double(Natural::now()-origin);};
#if FAULT_WORKER
        c.collectReadySpriteRaster();
        prior=int(c.m_previewImages.size());
        // A direct mixed admission on an already reset overlay is distinct
        // from a changed restoration, which must decline the stale forecast.
        if (scene=="revoked")
            c.resetForSeek();
        else if (scene!="mixed")
            c.resetForRestoration(packet->emitComments,true);
        ready=int(c.m_previewImages.size());
        if (cancel || scene=="unknown" || scene=="revoked" || scene=="drift") QCOMPARE(ready,0);
        claimKeys=c.prepareConfirmed(batch);
#else
        if (scene!="mixed") c.resetForSeek();
#endif
        c.appendComments(batch,packet->lastPositionMs);
        const auto appended=Counters::read();
        QJsonArray frames;
        std::array<QImage,4> samples;
        const int at[]={0,17,34,60};
        const auto base=QDateTime::currentMSecsSinceEpoch();
        for (int j=0;j<4;++j) {
            if (j) {
                QCoreApplication::sendPostedEvents(&c,QEvent::MetaCall);
                c.rasterizePendingSpritesWithinBudget();
                c.runFrameSingleThread(at[j]-at[j-1],base+at[j]);
            }
            QCoreApplication::sendPostedEvents(overlay,QEvent::MetaCall);
            const auto frame=c.renderSnapshot();
            QVERIFY(frame);
            QCOMPARE(frame->instances.size(),expected.size());
            QJsonArray poses;
            for (const auto &i:frame->instances) {
                QCOMPARE(i.commentId,expected.at(poses.size()));
                QVERIFY(i.x<viewport.width() && i.x+i.widthEstimate>0);
                poses.append(QJsonArray{i.commentId.toInt(),i.x,i.y,i.widthEstimate,int(i.spriteId)});
            }
            const auto s0=marker();
            QVERIFY(begin());
            const auto s1=marker();
            const auto r0=marker();
            end();
            const auto r1=marker();
            samples[j]=target.toImage();
            const auto rb=marker();
            QCOMPARE(samples[j].size(),viewport);
            frames.append(QJsonObject{{"media",position+at[j]},{"poses",poses},{"sync",Natural::syncs},
                {"draw",Natural::draws},{"s0",s0},{"s1",s1},{"r0",r0},{"r1",r1},{"read",rb}});
        }
        const auto done=Counters::read();
        const auto mem2=memory();
#if FAULT_WORKER
        hit=int(c.m_previewHits);
        c.stopRasterWorker();
        QVERIFY(c.m_rasterWorker.wait(10000));
        QVERIFY(!guiPaint);
#endif
        const auto stopped=Counters::read();
        QVERIFY(Natural::length.load()<=Natural::events.size());
        QJsonArray hashes;
        for (int id=1;id<=(seek?2:4);++id)
            hashes.append(QString::fromLatin1(Natural::hashes[id]));
        for (int j=0;j<frames.size();++j) {
            auto one=frames.at(j).toObject();
            const auto stamp=one["draw"].toInt(), synced=one["sync"].toInt();
            const auto poses=one["poses"].toArray();
            const auto &img=samples[j];
            QJsonArray lanes;
            QImage rest=img.copy();
            int bottom=0;
            for (const auto &pose:poses) {
                const int top=int(pose.toArray().at(2).toDouble());
                QVERIFY(top>=bottom);
                bottom=top+DanmakuRenderStyle::kItemHeightPx;
                QVERIFY(bottom<=viewport.height()/2);
                QJsonArray halves;
                for (int y:{top,viewport.height()-bottom}) {
                    const QRect area(0,y,viewport.width(),bottom-top);
                    const auto band=img.copy(area);
                    const auto clean=blank.copy(area);
                    halves.append(band==clean?QString{}:QString::fromLatin1(frameSha(band)));
                    for (int k=y;k<y+area.height();++k)
                        std::memcpy(rest.scanLine(k),blank.constScanLine(k),size_t(rest.bytesPerLine()));
                }
                lanes.append(halves);
            }
            QVERIFY(rest==blank);
            one["lanes"]=lanes;
            one["hash"]=QString::fromLatin1(frameSha(img));
            QJsonArray gl,observed;
            QJsonArray syncPoses,drawPoses;
            for (unsigned i=0;i<Natural::length.load();++i) {
                const auto &e=Natural::events[i];
                const QByteArrayView name(e.name);
                if (name=="gl" && e.arg==stamp) gl.append(e.id);
                if (name=="sync" && e.arg==synced) syncPoses.append(QJsonArray{e.id,e.x,e.y,e.w,e.h});
                if (name=="pose" && e.arg==stamp) {
                    observed.append(e.id);
                    drawPoses.append(QJsonArray{e.id,e.x,e.y,e.w,e.h});
                }
            }
            QCOMPARE(syncPoses,poses);
            QCOMPARE(drawPoses,poses);
            one["observed"]=observed;
            one["gl"]=gl;
            frames[j]=one;
        }
        QJsonArray markers;
        for (unsigned j=0;j<Natural::length.load();++j) {
            const auto &e=Natural::events[j];
            markers.append(QJsonArray{double(e.time-origin),QString::fromLatin1(e.name),e.id,e.arg,e.x,e.y,e.w,e.h});
        }
        report({{"arm",arm},{"scene",scene},{"position",position},{"repeat",iteration},
            {"cases",frames},{"blank",QString::fromLatin1(frameSha(blank))},{"hashes",hashes},
            {"events",markers},{"prior",prior},{"offer",offered},{"keys",claimKeys},{"ready",ready},{"hits",hit},
            {"qtNs",double(qtReady-entered)},{"arrivalNs",double(provided.wall-origin)},
            {"processToAdmission",double(origin-entered)},{"beforeLead",supply.delta(start)},
            {"dispatch",dispatch.delta(supply)},{"setup",setup.delta(dispatch)},{"append",appended.delta(admission)},
            {"leadNs",double(origin-dispatch.wall)},{"untilAdmission",admission.delta(start)},
            {"total",done.delta(start)},{"teardown",stopped.delta(done)},{"mem",QJsonArray{mem0,mem1,mem2}}});
        QVERIFY(!Natural::invalid);
#if FAULT_WORKER
        if (iteration==1 && arm=="ink-width-revoked") {
            // Negative controls use their own cache only after all draw
            // samples and counters. A false hit would change width by >1 px.
            Natural::measuring=false;
            QFont f;
            f.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
            const auto text=Natural::fixture().first().text;
            const int px=f.pixelSize();
            const int expectedWidth=DanmakuTextSpriteCache::measureWidth(text,f);
            const QSize wrong(expectedWidth+13,DanmakuRenderStyle::kItemHeightPx);
            for (int i=0;i<6;++i) {
                DanmakuTextSpriteCache cache;
                auto font=f;
                DanmakuSpriteUpload invalid{0,wrong,QImage(wrong,QImage::Format_RGBA8888_Premultiplied)};
                if (i==0) invalid.spriteId=42;
                if (i==1) invalid.logicalSize.rheight()+=1;
                if (i==2) invalid.image.setDevicePixelRatio(1.25);
                if (i==3) font.setPixelSize(px+1);
                if (i==4) invalid.image=QImage();
                if (i==5) cache.registerSprite(text,px,1.25);
                auto observed=cache.registerSprite(text,px,1.,&invalid,&font);
                QCOMPARE(observed.widthEstimate,expectedWidth);
                QCOMPARE(cache.widthMeasurementCountForTesting(),1);
                QCOMPARE(cache.registerSprite(text,px,1.,&invalid,&font).spriteId,observed.spriteId);
                QCOMPARE(cache.widthMeasurementCountForTesting(),1);
            }
        }
#endif
    }
};

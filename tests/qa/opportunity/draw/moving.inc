#include "natural/Trace.hpp"
#include "natural/Fixture.hpp"
#include "comments/CommentTimeline.hpp"
#include <QSemaphore>
#include <QDateTime>
#include <thread>
#include <barrier>

// Frame position is advanced by the real single-thread integrator. This
// driver owns presentation opportunities, never the callback under test.
class RenderNodeAlignmentE2E : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        QVERIFY(localQt());
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    }
    void moving_data() {
        QTest::addColumn<int>("position");
        QTest::addColumn<QString>("stage");
        for (int pos : {1266,25033}) {
#if FAULT_WORKER
            for (const auto name : {"free","before","between","claimed","after","two","three","again","reset"}) {
#else
            for (const auto name : {"free","again"}) {
#endif
                if (QByteArrayView(name)=="reset" && qEnvironmentVariable("NICONEON_ARM")!="draw-ticket") continue;
                const auto tag = QByteArray::number(pos)+"-"+name;
                QTest::newRow(tag.constData()) << pos << QString::fromLatin1(name);
            }
        }
    }
    void moving() {
        QFETCH(int,position);
        QFETCH(QString,stage);
        Natural::length=0;
        Natural::hashes={};
        Natural::draws=Natural::syncs=Natural::snapshots=0;
        Natural::invalid=false;
        Natural::measuring=true;
        const auto stop=qScopeGuard([] { Natural::measuring=false; });
        const bool seek=position==25033;
        [[maybe_unused]] const int unique=seek?2:4;
        const QStringList expected=seek?QStringList{"12","13"}:QStringList{"1","2","3","4","5"};
        niconeon::CommentTimeline timeline("qa",Natural::fixture());
        niconeon::FilterEngine filters;
        const auto packet=timeline.process({{position,false,true}},filters,{});
        QVERIFY(packet && packet->replacesOverlay);
        QCOMPARE(packet->lastPositionMs,position-1);
        QCOMPARE(packet->emitComments.size(),expected.size());
        QVariantList batch;
        for (const auto &e:packet->emitComments) {
            QCOMPARE(e.commentId,expected.at(batch.size()));
            batch.append(QVariantMap{{"comment_id",e.commentId},{"at_ms",e.atMs},{"user_id",e.userId},{"text",e.text}});
        }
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
        const auto arm=qEnvironmentVariable("NICONEON_ARM");
        [[maybe_unused]] const bool ticket=arm=="draw-ticket";
        [[maybe_unused]] const bool live=stage=="free" || stage=="again";
        qint64 setupNs=0,armNs=0;
        int offerBytes=0;
#if FAULT_WORKER
        QVERIFY(ticket || arm=="draw-async");
        Natural::direct=false;
        Natural::rescue=true;
        niconeon::rankSameTimeEntry=true;
        QSemaphore enter,release,published;
        std::atomic_int paint{0};
        std::atomic_bool timeout{false},guiPaint{false};
        DanmakuController c(nullptr,[&] {
            if (QThread::currentThread()==qApp->thread())
                guiPaint=true;
            if (++paint==1 && !live) {
                enter.release();
                if (!release.tryAcquire(1,10000))
                    timeout=true;
            }
        });
        const auto unblock=qScopeGuard([&]{release.release();});
        connect(&c.m_rasterWorker,&DanmakuRasterWorker::resultReady,&c,[&]{published.release();},Qt::DirectConnection);
#else
        QCOMPARE(arm,QStringLiteral("draw-gui"));
        DanmakuController c;
#endif
        const auto unbind=qScopeGuard([&]{overlay->setController(nullptr);});
        overlay->setController(&c);
        c.setViewportSize(viewport.width(),viewport.height());
        c.setLaneMetrics(36,6);
        c.setPlaybackPaused(false);
        c.m_frameTimer.stop();
        QVERIFY(begin());
        end();
        const auto blank=target.toImage();
        QVERIFY(!blank.isNull());
        QCOMPARE(blank.size(),viewport);
        c.rasterizePendingSpritesWithinBudget();
        c.resetForSeek();
#if FAULT_WORKER
        if (ticket) {
            const auto t=Natural::now();
            c.m_trial=std::make_shared<FirstDraw>();
            setupNs=Natural::now()-t;
            offerBytes=sizeof(FirstDraw)+sizeof(FirstDrawTicket)*2;
        }
#endif
        const auto origin=Natural::now();
#if FAULT_WORKER
        const int keys=c.prepareConfirmed(batch);
        armNs=Natural::now()-origin;
        QCOMPARE(keys,unique);
#endif
        c.appendComments(batch,packet->lastPositionMs);
        const auto appendNs=Natural::now()-origin;
        qint64 gateNs=0;
        auto marker=[&]() { return double(Natural::now()-origin); };
#if FAULT_WORKER
        if (!live) {
            auto t=Natural::now();
            QVERIFY(enter.tryAcquire(1,10000));
            gateNs+=Natural::now()-t;
            QCOMPARE(c.heldLivePublication(),quint64(0));
        }
        const auto finish=[&]() -> bool {
            const auto t=Natural::now();
            if (!live) release.release();
            if (!published.tryAcquire(1,10000))
                return false;
            gateNs+=Natural::now()-t;
            return true;
        };
#endif
        QJsonArray frames;
        const int at[]={0,17,34,60};
        const auto base=QDateTime::currentMSecsSinceEpoch();
        for (int j=0;j<4;++j) {
#if FAULT_WORKER
            if ((j==0 && stage=="before") || (j==1 && stage=="after") ||
                (j==2 && stage=="two") || (j==3 && (stage=="three" || live)))
                QVERIFY(finish());
#endif
            if (j==1 && stage=="reset") {
                c.resetForSeek();
                c.appendComments(batch,packet->lastPositionMs);
            }
            if (j) c.runFrameSingleThread(at[j]-at[j-1],base+at[j]);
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
#if FAULT_WORKER
            if (!j && (stage=="between" || stage=="claimed" || stage=="reset")) {
                QVERIFY(finish());
                if (stage=="claimed") QVERIFY(c.collectReadySpriteRaster());
            }
#endif
            const auto r0=marker();
            end();
            const auto r1=marker();
            const auto image=target.toImage();
            const auto rb=marker();
            QCOMPARE(image.size(),viewport);
            const auto stamp=Natural::draws;
            QJsonArray ink,mirror;
            // y bands are disjoint in this fixture, including near the
            // viewport edge. Keep both orientations to detect a wrong ROI.
            int bottom=0;
            for (const auto &i:frame->instances) {
                const int top=int(i.y);
                QVERIFY(top>=bottom);
                bottom=top+DanmakuRenderStyle::kItemHeightPx;
                QVERIFY(bottom<=viewport.height()/2);
                int changed=0,flipped=0;
                for (int y=top;y<bottom;++y)
                    for (int x=std::max(0,int(i.x));x<std::min(int(i.x+i.widthEstimate+1),viewport.width());++x) {
                        changed+=image.pixel(x,y)!=blank.pixel(x,y);
                        const int yy=viewport.height()-1-y;
                        flipped+=image.pixel(x,yy)!=blank.pixel(x,yy);
                    }
                ink.append(changed);
                mirror.append(flipped);
            }
            frames.append(QJsonObject{{"media",position+at[j]},{"poses",poses},
                {"sync",Natural::syncs},{"draw",stamp},{"s0",s0},{"s1",s1},{"r0",r0},{"r1",r1},{"read",rb},
                {"hash",QString::fromLatin1(frameSha(image))},{"ink",ink},{"mirror",mirror}});
        }
        QCoreApplication::sendPostedEvents(&c,QEvent::MetaCall);
        QCoreApplication::sendPostedEvents(overlay,QEvent::MetaCall);
        c.rasterizePendingSpritesWithinBudget();
        QVERIFY(c.m_pendingSpriteUploads.isEmpty());
        for (const auto &i:c.renderSnapshot()->instances)
            QVERIFY(!c.m_textSpriteCache.awaitsDelivery(i.spriteId));
#if FAULT_WORKER
        QVERIFY(!c.m_rasterWorker.hasReadyResult());
        QCOMPARE(c.heldLivePublication(),quint64(0));
        c.stopRasterWorker();
        QVERIFY(c.m_rasterWorker.wait(10000));
#endif
        // Trace slots are reserved before their payload is written. No
        // observation is read until the last possible writer has joined.
        QVERIFY(Natural::length.load()<=Natural::events.size());
        for (int j=0;j<frames.size();++j) {
            auto one=frames.at(j).toObject();
            const auto stamp=one["draw"].toInt(), synced=one["sync"].toInt();
            const auto poses=one["poses"].toArray();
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
            if (e.time>=origin)
                markers.append(QJsonArray{double(e.time-origin),QString::fromLatin1(e.name),e.id,e.arg,e.x,e.y,e.w});
        }
        const QJsonObject row{{"stage",stage},{"position",position},{"arm",arm},{"setupNs",double(setupNs)},
             {"armNs",double(armNs)},{"gateNs",double(gateNs)},{"storage",offerBytes},{"cases",frames},
             {"events",markers},{"appendNs",double(appendNs)},{"blank",QString::fromLatin1(frameSha(blank))}};
        const auto bytes=qCompress(QJsonDocument(row).toJson(QJsonDocument::Compact)).toBase64();
        for (int offset=0;offset<bytes.size();offset+=1200) {
            const QJsonObject part{{"offset",offset},{"length",int(bytes.size())},
                {"value",QString::fromLatin1(bytes.mid(offset,1200))}};
            qInfo().noquote()<<"DRAW_JSON"<<QJsonDocument(part).toJson(QJsonDocument::Compact);
        }
        QVERIFY(!Natural::invalid);
#if FAULT_WORKER
        QVERIFY(!timeout && !guiPaint);
        QCOMPARE(paint.load(),unique);
        QVERIFY(!c.m_rasterWorker.hasReadyResult());
        QCOMPARE(c.heldLivePublication(),quint64(0));
#endif
    }
#if FAULT_WORKER
    void ownership() {
        QImage image(32,8,QImage::Format_RGBA8888_Premultiplied);
        image.fill(Qt::white);
        const QVector<DanmakuSpriteUpload> rows{{0,image.size(),image}};
        const auto admission=[&] {
            FirstDraw::Admission a;
            a.consumer=3;
            a.count=1;
            a.keys[0]={7,0,{image.size(),image.size(),1.}};
            return a;
        }();
        QVector<DanmakuSpriteUpload> got;
        FirstDraw canceled;
        QCOMPARE(canceled.close(),quint64(0));
        QVERIFY(!canceled.publish(rows));
        QVERIFY(!canceled.take(admission,3,got));
        FirstDraw bad;
        QVERIFY(bad.publish(rows));
        QVERIFY(!bad.take(admission,4,got));
        auto stale=admission;
        stale.keys[0].expected.dpr=1.25;
        QVERIFY(!bad.take(stale,3,got));
        stale=admission;
        stale.keys[0].expected.pixels.rwidth()++;
        QVERIFY(!bad.take(stale,3,got));
        QCOMPARE(bad.close(),quint64(0));
        QVERIFY(!bad.take(admission,3,got));
        FirstDraw oversized;
        QVERIFY(!oversized.publish(QVector<DanmakuSpriteUpload>(9,rows[0])));
        QVERIFY(!oversized.publish({{0,{513,256},QImage(513,256,QImage::Format_RGBA8888_Premultiplied)}}));
        FirstDraw limit;
        const QVector<DanmakuSpriteUpload> maximum(8,{0,{128,128},QImage(128,128,QImage::Format_RGBA8888_Premultiplied)});
        QVERIFY(limit.publish(maximum));
        QVERIFY(!limit.publish(maximum));
        QCOMPARE(limit.close(),quint64(0));
        FirstDraw accepted;
        QVERIFY(accepted.publish(rows));
        QVERIFY(accepted.take(admission,3,got));
        QCOMPARE(got.size(),1);
        QCOMPARE(got.front().image.constBits(),image.constBits());
        QVERIFY(!accepted.take(admission,3,got));
        QCOMPARE(accepted.close(),quint64(3));
        QCOMPARE(accepted.close(),quint64(0));
        got.clear();
        std::barrier fence(2);
        FirstDraw *current=nullptr;
        bool won=false;
        constexpr int tries=256;
        std::thread reader([&] {
            for (int i=0;i<tries;++i) {
                fence.arrive_and_wait();
                won=current->take(admission,3,got);
                fence.arrive_and_wait();
            }
        });
        int faults=0;
        for (int i=0;i<tries;++i) {
            FirstDraw racing;
            current=&racing;
            if (!current->publish(rows)) ++faults;
            fence.arrive_and_wait();
            const auto receipt=current->close();
            fence.arrive_and_wait();
            if (receipt!=(won?3U:0U) || got.size()!=int(won) || (won && got.front().image!=image))
                ++faults;
            got.clear();
        }
        reader.join();
        QCOMPARE(faults,0);
    }
#endif
};

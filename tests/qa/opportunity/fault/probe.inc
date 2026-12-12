#include "natural/Trace.hpp"
#include "natural/Fixture.hpp"
#include "comments/CommentTimeline.hpp"
#include <QSemaphore>

// Only the driver controls the worker's completion and Qt event delivery.
// No call to processEvents or unconditional overlay update between exposures.
class RenderNodeAlignmentE2E : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        QVERIFY(localQt());
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    }
    void resume_data() {
        QTest::addColumn<int>("position");
        QTest::addColumn<QString>("stage");
        QTest::addColumn<bool>("rescue");
        for (int pos : {1266,25033}) {
#if FAULT_WORKER
            for (const auto name : {"after-ack","before-ack","after-pull","before-pull",
                                     "after-direct","before-presync","lead"}) {
                for (bool rescue : {false,true}) {
                    const auto tag = QByteArray::number(pos)+"-"+name+(rescue ? "-one" : "-prior");
                    QTest::newRow(tag.constData()) << pos << QString::fromLatin1(name) << rescue;
                }
            }
#else
            QTest::newRow(pos==1266 ? "late" : "seek") << pos << QStringLiteral("gui") << false;
#endif
        }
    }
    void resume() {
        QFETCH(int,position);
        QFETCH(QString,stage);
        QFETCH(bool,rescue);
        Natural::length=0;
        Natural::hashes={};
        Natural::draws=Natural::syncs=Natural::snapshots=0;
        Natural::invalid=false;
        Natural::measuring=true;
        const auto stop=qScopeGuard([] { Natural::measuring=false; });
        const bool seek=position==25033;
        const int unique=seek?2:4;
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
        const auto draw=[&]() -> QImage {
            if (!context.makeCurrent(&surface))
                return {};
            backdrop->update(); // Independent video repaint, never dirty the overlay here.
            pulses=0;
            renderControl.polishItems();
            if (!pulses)
                window.afterAnimating();
            renderControl.beginFrame();
            renderControl.sync();
            renderControl.render();
            renderControl.endFrame();
            return target.toImage();
        };
#if FAULT_WORKER
        const bool lead=stage=="lead";
        const bool before=stage.startsWith("before");
        Natural::direct=stage=="after-direct";
        Natural::rescue=rescue;
        niconeon::rankSameTimeEntry=true;
        QSemaphore enter,release,published;
        std::atomic_int paint{0};
        std::atomic_bool timeout{false},guiPaint{false};
        DanmakuController c(nullptr,[&] {
            if (QThread::currentThread()==qApp->thread())
                guiPaint=true;
            if (++paint==1) {
                enter.release();
                if (!release.tryAcquire(1,10000))
                    timeout=true;
            }
        });
        const auto unblock=qScopeGuard([&]{release.release();});
        connect(&c.m_rasterWorker,&DanmakuRasterWorker::resultReady,&c,[&]{published.release();},Qt::DirectConnection);
#else
        DanmakuController c;
#endif
        const auto unbind=qScopeGuard([&]{overlay->setController(nullptr);});
        overlay->setController(&c);
        c.setViewportSize(viewport.width(),viewport.height());
        c.setLaneMetrics(36,6);
        c.setPlaybackPaused(false);
        c.m_frameTimer.stop();
        const auto blank=draw();
        QVERIFY(!blank.isNull());
        QCOMPARE(pulses,1);
        const auto d0=Natural::draws,s0=Natural::syncs;
        c.rasterizePendingSpritesWithinBudget(); // observe the actual live consumer
        c.resetForSeek();
#if FAULT_WORKER
        if (lead) {
            const auto keys=timeline.restoreKeys(seek?25000:position,filters);
            QCOMPARE(keys.size(),unique);
            c.prepareRestoration(keys,seek?2:1);
            QVERIFY(enter.tryAcquire(1,10000));
            release.release();
            QVERIFY(published.tryAcquire(1,10000));
            QVERIFY(c.m_pendingSpriteUploads.isEmpty());
            c.resetForRestoration(packet->emitComments,true);
        }
#endif
        const auto start=Natural::now();
#if FAULT_WORKER
        if (!lead)
            QCOMPARE(c.prepareConfirmed(batch),unique);
#endif
        c.appendComments(batch,packet->lastPositionMs);
        const auto appendNs=Natural::now()-start;
        const auto frame=c.renderSnapshot();
        QVERIFY(frame);
        QCOMPARE(frame->instances.size(),expected.size());
        QJsonArray poses;
        for (const auto &i:frame->instances) {
            QCOMPARE(i.commentId,expected.at(poses.size()));
            QVERIFY(i.x < viewport.width() && i.x + i.widthEstimate > 0);
            poses.append(QJsonArray{i.commentId.toInt(),i.x,i.y,i.widthEstimate});
        }
        // Deliver only the initial snapshot. In the fault condition the
        // worker is still blocked at its first paint, with no result yet.
        QCoreApplication::sendPostedEvents(overlay,QEvent::MetaCall);
#if FAULT_WORKER
        const auto complete=[&]() -> bool {
            release.release();
            if (!published.tryAcquire(1,10000)) return false;
            if (stage.endsWith("ack") || Natural::direct)
                QCoreApplication::sendPostedEvents(&c,QEvent::MetaCall);
            else if (stage.endsWith("pull") && !c.collectReadySpriteRaster())
                return false;
            return stage=="before-presync" || c.heldLivePublication()!=0;
        };
        if (!lead) {
            QVERIFY(enter.tryAcquire(1,10000));
            QCOMPARE(c.heldLivePublication(),quint64(0));
            if (before) QVERIFY(complete());
        }
#endif
        const auto first=draw();
        QCOMPARE(pulses,1);
        const auto d1=Natural::draws,s1=Natural::syncs;
#if FAULT_WORKER
        if (!lead && !before) QVERIFY(complete());
#endif
        const auto next=draw();
        QCOMPARE(pulses,1);
        const auto d2=Natural::draws,s2=Natural::syncs;
        QCoreApplication::sendPostedEvents(&c,QEvent::MetaCall);
        QCoreApplication::sendPostedEvents(overlay,QEvent::MetaCall);
        const auto final=draw();
        QCOMPARE(pulses,1);
        QVERIFY(!first.isNull() && !next.isNull() && !final.isNull());
        QVERIFY(!Natural::invalid.load());
        QVERIFY(final!=blank);
        QVERIFY(d1>d0 && s1>s0 && d2>d1 && Natural::draws>d2);
        QJsonArray one,two,three,handoffs,received;
        QJsonArray pose1,pose2,pose3,firstSync,drawSync;
        int nudges=0,built=0,reissued=0;
        qint64 bytes=0;
        for (unsigned i=0;i<Natural::length.load();++i) {
            const auto &e=Natural::events[i];
            const QByteArrayView name(e.name);
            if (name=="sync" && e.arg==s1) firstSync.append(e.id);
            if (name=="draw" && e.id>d0) drawSync.append(e.arg);
            if (name=="pose") {
                if (e.arg==d1) pose1.append(e.id);
                if (e.arg==d2) pose2.append(e.id);
                if (e.arg==Natural::draws) pose3.append(e.id);
            }
            if (name=="gl") {
                if (e.arg==d1) one.append(e.id);
                if (e.arg==d2) two.append(e.id);
                if (e.arg==Natural::draws) three.append(e.id);
            }
            if (name=="heldPulse") ++nudges;
            if (name=="handoff") handoffs.append(e.arg);
            if (name=="receive") {received.append(e.id); bytes+=qint64(e.y);}
            if (name=="built") ++built;
            if (name=="dispatch") ++reissued;
        }
        QJsonObject row{{"stage",stage},{"position",position},{"one",rescue},{"poses",poses},
             {"first",one},{"next",two},{"final",three},{"received",received},{"bytes",bytes},
             {"nudges",nudges},{"handoffs",handoffs},{"builds",built},{"dispatches",reissued},
             {"sync",QJsonArray{s1,s2,Natural::syncs}},{"draw",QJsonArray{d1,d2,Natural::draws}},
             {"initial",QJsonArray{d0,s0}},{"firstSync",firstSync},{"drawSync",drawSync},
             {"observed",QJsonArray{pose1,pose2,pose3}},
             {"appendNs",double(appendNs)},{"hashes",QJsonArray{QString::fromLatin1(frameSha(blank)),
                QString::fromLatin1(frameSha(first)),QString::fromLatin1(frameSha(next)),
                QString::fromLatin1(frameSha(final))}}};
        qInfo().noquote()<<"FAULT_JSON"<<QJsonDocument(row).toJson(QJsonDocument::Compact);
        QCOMPARE(received.size(),unique);
        QVERIFY(bytes>0 && bytes<=524288);
        QCOMPARE(three.size(),expected.size());
#if FAULT_WORKER
        QVERIFY(!timeout && !guiPaint);
        QCOMPARE(paint.load(),unique);
        QCOMPARE(built,1);
        QCOMPARE(reissued,0);
        QCOMPARE(c.heldLivePublication(),quint64(0));
        QCOMPARE(first,(lead || before) ? final : blank);
        QCOMPARE(next,(lead || before || rescue || Natural::direct) ? final : blank);
        QVERIFY(nudges<=1);
#else
        QCOMPARE(first,final);
        QCOMPARE(next,final);
#endif
    }
};
// Use exactly the same pre-QGuiApplication GPU selection as production and
// rendernode_alignment_e2e. A default QTEST_MAIN bypasses Mesa selection.
int main(int argc, char **argv) {
    niconeon::configureGraphicsEnvironment();
    QGuiApplication app(argc,argv);
    if (QGuiApplication::platformName()!="windows" || QByteArray(qVersion())!="6.12.1" || !localQt())
        return 79;
    RenderNodeAlignmentE2E test;
    return QTest::qExec(&test,argc,argv);
}
#include "fault_test.moc"

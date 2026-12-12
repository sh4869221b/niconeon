        // QA only. These are integer motion steps reconstructed from raw
        // poses (not waits). Zero marks a sync. No animation clock runs.
        const bool fresh=scene=="fresh55", late=scene=="late49";
        QVERIFY(fresh || late || scene=="zero");
        const int pre=fresh ? 1407 : late ? 1409 : 1305;
        const QVector<int> steps=fresh ? QVector<int>{59,0,29,0,50} :
            late ? QVector<int>{25,0,33,0,50} : QVector<int>{62,0,54,0,51,29,1,0,54};
        const auto frame=[&]() -> QImage {
            QCoreApplication::sendPostedEvents(overlay,QEvent::MetaCall);
            if (!begin()) return {};
            end();
            return target.toImage();
        };
        const auto fixture=Natural::fixture();
        auto batch=[&](int lo,int hi) {
            QVariantList values;
            for (int id=lo;id<=hi;++id) {
                const auto &e=fixture[id-1];
                values.append(QVariantMap{{"comment_id",e.commentId},{"at_ms",e.atMs},
                                          {"user_id",e.userId},{"text",e.text}});
            }
            return values;
        };
        // Warm case by design. Only recreate the registry for the older
        // pre-seek keys. No active row, upload, or image for those keys.
        for (int i=0;i<11;++i)
            c.m_textSpriteCache.registerSprite(fixture[i].text,DanmakuRenderStyle::kTextPixelSize,1.);
        c.appendComments(batch(12,13),25032);
        QCOMPARE(frame().size(),viewport);
        c.rasterizePendingSpritesWithinBudget();
        qint64 clock=QDateTime::currentMSecsSinceEpoch();
        c.runFrameSingleThread(pre,clock+=pre);
        QCOMPARE(frame().size(),viewport);
        QStringList planned;
        for (int i=13;i<21;++i)
            planned.append(fixture[i].text);
#if FAULT_WORKER
        c.prepareUpcoming(planned);
        QVERIFY(c.m_previewBusy);
#endif
        for (int delta:steps) {
            if (delta) c.runFrameSingleThread(delta,clock+=delta);
            else QCOMPARE(frame().size(),viewport);
        }
        const auto input=batch(14,25);
        const auto admission=Counters::read();
        c.appendComments(input,26599);
        const auto appended=Counters::read();
        if (fresh) {
            c.runFrameSingleThread(51,clock+=51);
            c.runFrameSingleThread(4,clock+=4);
        } else if (late) {
            c.runFrameSingleThread(49,clock+=49);
        }
        QJsonArray observations;
        for (int step=0;step<2;++step) {
            if (step) {
                // Independent static pixel reference at the *same* pose
                // after the next legal handoff. Not a playback sample.
                QCoreApplication::sendPostedEvents(&c,QEvent::MetaCall);
                c.rasterizePendingSpritesWithinBudget();
            }
            const auto image=frame();
            QCOMPARE(image.size(),viewport);
            const auto pose=c.renderSnapshot();
            QVERIFY(pose && pose->instances.size()==14);
            QJsonArray lanes;
            for (const auto &instance:pose->instances) {
                const QRect box(0,int(instance.y),viewport.width(),DanmakuRenderStyle::kItemHeightPx);
                QVERIFY(image.rect().contains(box));
                const auto band=image.copy(box);
                const auto base=blank.copy(box);
                lanes.append(QJsonArray{instance.commentId.toInt(),band!=base,QString::fromLatin1(frameSha(band))});
            }
            observations.append(QJsonObject{{"hash",QString::fromLatin1(frameSha(image))},{"lanes",lanes},
                                            {"sync",Natural::syncs},{"draw",Natural::draws}});
        }
#if FAULT_WORKER
        c.stopRasterWorker();
        QVERIFY(c.m_rasterWorker.wait(10000));
        QVERIFY(!guiPaint);
#endif
        QVERIFY(!Natural::invalid && Natural::length.load()<=Natural::events.size());
        QJsonArray markers,hashes;
        for (unsigned j=0;j<Natural::length.load();++j) {
            const auto &e=Natural::events[j];
            markers.append(QJsonArray{double(e.time-admission.wall),QString::fromLatin1(e.name),e.id,e.arg,
                                      e.x,e.y,e.w,e.h});
        }
        for (int i=11;i<=24;++i) hashes.append(QString::fromLatin1(Natural::hashes[i]));
        report({{"arm",arm},{"scene",scene},{"repeat",iteration},{"events",markers},{"hashes",hashes},
                {"append",appended.delta(admission)},{"frames",observations}});
    }
};

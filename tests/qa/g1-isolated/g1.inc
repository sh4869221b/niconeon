#include "Cadence.hpp"
#include <QScreen>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
namespace cadence {
thread_local Row row;
thread_local QSet<QString> cohort;
thread_local QString gpu;
} // namespace cadence
namespace {
void qaSmoke(QQuickWindow *window, niconeon::ApplicationController &controller, const QString &clip) {
    using namespace cadence;
    auto *player = window->findChild<MpvItem *>(QStringLiteral("player"));
    if (!player) qFatal("No media item");
    rows.reserve(8192);
    QObject::connect(window, &QQuickWindow::beforeFrameBegin, window, &cadence::begin, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::afterAnimating, window, [motion=controller.danmaku()]{ note("animate"); motion->qaBeforeSync(); }, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::beforeSynchronizing, window, []{
        row.syncBegin = now();
        row.cut = fence.load(std::memory_order_acquire);
        ++row.syncs;
    }, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::afterSynchronizing, window, []{
        row.afterCut = fence.load(std::memory_order_acquire);
        row.syncEnd = now();
    }, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::afterRendering, window, []{ row.rendered = now(); }, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::frameSwapped, window, &cadence::swap, Qt::DirectConnection);
    auto *timer = new QTimer(window);
    QObject::connect(timer, &QTimer::timeout, window,
                     [=, &controller, samples = QJsonArray{}, start = now()]() mutable {
        const auto t = now();
        if (t - start > 45000000) qFatal("QA timed out");
        samples.append(QJsonArray{t-start, player->positionMs(), player->paused(), player->videoFps(),
                                  controller.perfProfile(), controller.targetFps(), controller.danmaku()->targetFps(),
                                  player->width(), player->height(), window->devicePixelRatio()});
        if (player->positionMs() < 14500) return;
        timer->stop();
        if (controller.totalComments()!=36 || controller.selectedVideoPath()!=clip || !controller.commentsVisible()
            || player->durationMs()<15900 || player->paused()) qFatal("Unexpected clip state");
        QVector<Row> frozen;
        QSet<QString> drawn;
        QJsonObject report;
        {
            QMutexLocker guard(&lock);
            frozen.swap(rows);
            drawn.swap(submitted);
            QJsonArray gaps;
            for (const auto &r : std::as_const(unswapped)) {
                gaps.append(QJsonArray{r.begin-start,r.cut,r.paints,r.pub,r.quads});
            }
            report["unpaired"] = gaps;
            report["orphan"] = orphan;
            report["overflow"] = overflow;
            report["renderer"] = renderer;
        }
        QJsonArray frames, ids, gui, cuts;
        const int total = fence.load(std::memory_order_acquire);
        for (int i=0; i<total; ++i) {
            const auto &e = events[i];
            const bool ack = QString::fromLatin1(e.kind)==QStringLiteral("ack");
            gui.append(QJsonArray{e.stamp-start, QString::fromLatin1(e.kind), e.a, e.b,
                                  (ack || QByteArray(e.kind)=="receipt") ? e.c-start : e.c, ack ? e.d-start : e.d});
        }

        {
            for (const auto &r : frozen) {
                auto offset = [start](qint64 stamp){return stamp ? stamp-start : -1;};
                QJsonArray positions;
                for (const auto &p : r.positions)
                    positions.append(QJsonArray{p.id,p.x,p.y,double(p.vx),double(p.vy),p.inBounds});
                cuts.append(QJsonArray{offset(r.syncBegin),offset(r.syncEnd),r.cut,r.afterCut,r.syncs,
                                        offset(r.paint),r.paints,r.consumer,r.pub,positions});
                frames.append(QJsonArray{offset(r.begin),offset(r.video),r.flags,r.status,offset(r.overlay),
                           qint64(r.sequence),r.quads,r.visibleBounds,r.id,r.anchor,offset(r.rendered),offset(r.swap)});
            }
            for (const auto &id : drawn) ids.append(id);
        }
        QJsonArray admittedIds;
        for (const auto &id : std::as_const(admitted)) admittedIds.append(id);
        report["arm"] = qEnvironmentVariable("NICONEON_G1_ARM");
        report["admitted"] = admittedIds;
        report["frames"] = frames;
        report["gui"] = gui;
        report["cuts"] = cuts;
        report["event_overflow"] = eventOverflow;
        report["samples"] = samples;
        report["submitted"] = ids;
        report["screens"] = QGuiApplication::screens().size();
        report["refresh_hz"] = window->screen()->refreshRate();
        report["screen_width"] = window->screen()->size().width();
        report["screen_height"] = window->screen()->size().height();
        report["os"] = QSysInfo::prettyProductName();
        const bool local = qgetenv("NICONEON_G1_LOCAL") == "1";
        report["input"] = local ? "local-pinned" : "synthetic";
        report["duration_ms"] = player->durationMs();
        if (local && qAbs(player->durationMs()-676833)>1500) qFatal("Unexpected local duration");
        if (!local) report["source_frames"] = 960;
        QFile receipt(qEnvironmentVariable("NICONEON_G1_PROOF"));
        const auto json = QJsonDocument(report).toJson(QJsonDocument::Compact);
        if (!receipt.open(QIODevice::WriteOnly|QIODevice::NewOnly) || receipt.write(json)!=json.size() || !receipt.flush())
            qFatal("QA receipt failed");
        receipt.close();
        window->close();
    });
    timer->start(100);
}
}

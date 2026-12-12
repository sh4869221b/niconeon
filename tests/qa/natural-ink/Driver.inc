#include "natural/Trace.hpp"
#include "natural/Fixture.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"
#include "danmaku/DanmakuTextSpriteCache.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace Natural {
void drive(QQuickWindow *window, niconeon::ApplicationController &controller, const QString &clip) {
    auto *player = window->findChild<MpvItem *>(QStringLiteral("player"));
    auto *svc = controller.findChild<niconeon::CommentService *>();
    if (!player || !svc || QFileInfo(controller.selectedVideoPath())!=QFileInfo(clip) || !controller.commentsVisible())
        qFatal("Natural setup mismatch");
    QObject::connect(window, &QQuickWindow::frameSwapped,window,[]{ note("swap"); },Qt::DirectConnection);
    QObject::connect(player,&MpvItem::seekLanded,window,[](quint64,qint64 pos){note("landed",int(pos));});
    QObject::connect(player,&MpvItem::errorOccurred,window,[]{invalid.store(true);});
    QObject::connect(player,&MpvItem::seekFailed,window,[]{invalid.store(true);});
    QObject::connect(svc,&niconeon::CommentService::warning,window,[]{invalid.store(true);});
    QObject::connect(player,&MpvItem::positionMsChanged,window,
       [=,&controller,released=false,seek=false,done=false]() mutable {
        const int pos = int(player->positionMs());
        media.store(pos);
        note("pos",pos,player->paused());
        if (late && !released && pos >= 1200) {
            released = true;
            note("releaseFetch",pos);
            svc->completeSyntheticFetch();
        }
        if (!seek && pos >= 4500) {
            seek = true;
            note("seek",pos);
            QMetaObject::invokeMethod(window,[&controller]{ controller.seek(25000); },Qt::QueuedConnection);
        }
        if (!done && seek && pos >= 28500) {
            done = true;
            note("end",pos,int(controller.totalComments()),player->durationMs());
            QMetaObject::invokeMethod(window,[window]{window->close();},Qt::QueuedConnection);
        }
    });
    QTimer::singleShot(45000,window,[]{qFatal("Natural media timeout");});
}

int finish(const QString &arm, const QString &file) {
    measuring.store(false);
    QJsonArray rows, oracle;
    const auto n = length.load();
    if (n>=events.size()) return 80;
    double dpr = 0;
    for (unsigned i=0;i<n;++i) {
        const auto &p=events[i];
        rows.append(QJsonArray{p.time,QString::fromLatin1(p.name),p.id,p.arg,p.x,p.y,p.w,p.h});
        if (QByteArrayView(p.name)=="view" && p.x>0) {
            if (dpr>0 && dpr!=p.w) invalid.store(true);
            dpr=p.w;
        }
    }
    if (dpr<=0 || dpr>8) return 81;
    // Never run this reference before playback. It would warm exactly the
    // fallback and script engines the cold study is designed to measure.
    for (const auto &item : fixture()) {
        DanmakuTextSpriteCache cache;
        const auto px=DanmakuRenderStyle::kTextPixelSize;
        cache.ensureSprite(item.text,px,dpr);
        const auto upload=cache.takePendingUpload(item.text,px,dpr);
        const auto &img=upload.image;
        if (img.isNull()) return 82;
        int l=img.width(),r=-1,y0=img.height(),y1=-1;
        for (int y=0;y<img.height();++y)
            for (int x=0;x<img.width();++x)
                if (img.constScanLine(y)[x*4+3]) {
                    l=std::min(l,x); r=std::max(r,x); y0=std::min(y0,y); y1=std::max(y1,y);
                }
        if (r<l) return 83;
        oracle.append(QJsonArray{item.commentId.toInt(),item.atMs,upload.logicalSize.width(),
             upload.logicalSize.height(),l,r+1,y0,y1+1,img.width(),img.height(),QString::fromLatin1(hashImage(img))});
    }
    QJsonObject actual;
    for (unsigned i=1;i<hashes.size();++i)
        if (!hashes[i].isEmpty()) actual.insert(QString::number(i),QString::fromLatin1(hashes[i]));
    const QJsonObject report{{"arm",arm},{"pixels",pixels},{"late",late},{"qpa",QGuiApplication::platformName()},
        {"qt",QString::fromLatin1(qVersion())},{"renderer",QString::fromLatin1(renderer)},
        {"vendor",QString::fromLatin1(vendor)},{"gl",QString::fromLatin1(version)},
        {"oracle",oracle},{"sprites",actual},{"events",rows},{"invalid",invalid.load()}};
    QFile data(file);
    auto payload=QJsonDocument(report).toJson(QJsonDocument::Compact);
    if (!data.open(QIODevice::WriteOnly|QIODevice::NewOnly) || data.write(payload)!=payload.size() ||
        !data.flush()) return 84;
    return invalid.load()?85:0;
}
} // namespace Natural

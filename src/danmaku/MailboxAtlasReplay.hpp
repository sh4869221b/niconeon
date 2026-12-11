#pragma once

#include "danmaku/DanmakuRenderFrame.hpp"

#include <QRect>
#include <QStringList>

struct MailboxAtlasReplay {
    struct GLDraw {
        QString commentId;
        DanmakuSpriteId spriteId;
        int page;
        QRect pixels;
    };

    DanmakuRenderFrameConstPtr frame;
    QVector<DanmakuSpriteUpload> uploads;
    bool hashPages = false;
    bool coalesce = false;
    QVector<GLDraw> draws;
    QStringList pageDigests;
    quint64 logicalRebuilds = 0;
    quint64 committedRebuilds = 0;
    quint64 syncSequence = 0;
    bool usedFrameImage = false;
};

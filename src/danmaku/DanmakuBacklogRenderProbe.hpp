#pragma once

#include "danmaku/DanmakuRenderFrame.hpp"

#include <QHash>

struct DanmakuBacklogRenderProbe {
    QVector<DanmakuSpriteId> lastTransfer;
    qint64 transferredBytes = 0;
    int sharedAtTransfer = 0;
    QHash<DanmakuSpriteId, qint64> rasterImageBytes;
    int exclusivelyHeld = 0;
    qint64 atlasImageBytes = 0;
    QVector<QString> frameComments;
};

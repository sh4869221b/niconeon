#pragma once

#include "danmaku/DanmakuRenderFrame.hpp"

#include <QJsonObject>

class QOpenGLContext;

namespace startupqa {
qint64 nowUs();
void frameBegin();
void frameSwap();
void video(qint64 begin, qint64 done, quint64 flags, int result, QOpenGLContext *context);
void quads(const QStringList &ids, qsizetype submitted);
void setPreparationOwnsResult(bool owns);
bool preparationOwnsResult();
void fallback();
void cpuHandoff(const QVector<DanmakuSpriteUpload> &uploads);
void paint(DanmakuSpriteId sprite, qsizetype bytes, qint64 begin);
void av(double position, bool audio, bool syncValid, double sync);
qint64 firstVideoSwap();
bool hasMpvOptionsError();
void mpvOptionsError();
QJsonObject report();
} // namespace startupqa

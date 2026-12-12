#pragma once
#include "danmaku/DanmakuRenderFrame.hpp"
#include "fit.hpp"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QSGRenderNode>
#include <array>
#include <memory>

// The actual atlas setFrame() on one thread. Do not initialize GL or claim a GPU submission.
struct AtlasProof {
    std::unique_ptr<QSGRenderNode> node;
    QCryptographicHash commands{QCryptographicHash::Sha256};
    QJsonArray checks;
    int peak = 0;
    QVector<DanmakuSpriteId> placed;
    static void whole(const QSGRenderNode &);
    static void blocked(const QSGRenderNode &, DanmakuSpriteId);
    static void controls(const QString &);
    void sync(const DanmakuRenderFrameConstPtr &, const QVector<DanmakuSpriteUpload> &, int);
};

#pragma once
#include "danmaku/DanmakuController.hpp"

namespace trial {
using Id = DanmakuSpriteId;
using Priorities = DanmakuTextSpriteCache::RasterPriorities;
// Only installed by the synchronous probe. The product and ordinary unit tests have no callbacks.
inline void (*withdraw)(DanmakuController &, Id) = nullptr;
inline void (*select)(DanmakuController &, Priorities &) = nullptr;
inline void (*selected)(const QVector<DanmakuSpriteUpload> &) = nullptr;
} // namespace trial

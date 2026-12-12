#pragma once
#include "danmaku/DanmakuRenderFrame.hpp"
#include <QFile>
#include <QHash>
#include <QSet>
#include <QTextStream>
#include <array>

// One synchronous synthetic process, no event loop or cross-thread hooks.
struct FitAudit {
    using Id = DanmakuSpriteId;
    static inline FitAudit *current = nullptr;
    static constexpr int Side = 2048, Height = 42, Rows = Side / Height, Pages = 8;
    enum Outcome { Dimension, Area, Strip, Count, Rearranged, Undecided, N };
    struct Load {
        int count = 0, width = 0, min = Side, aboveSixth = 0;
        void add(int w) {
            ++count;
            width += w;
            min = std::min(min, w);
            aboveSixth += (6 * w > Side);
        }
        Outcome bound(int w) const {
            if (w <= 0 || w > Side)
                return Dimension;
            if ((width + w) * Height > Side * Side * Pages)
                return Area;
            // All h=42, integral, no rotation. Every sprite meets exactly
            // one of the 48 horizontal lines at 41, 83, ..., 2015 per page.
            if (width + w > Rows * Side * Pages)
                return Strip;
            if (count + 1 > Rows * Pages * (Side / std::min(w, min)) ||
                aboveSixth + int(w * 6 > Side) > Rows * Pages * 5)
                return Count;
            return Undecided;
        }
    };
    struct IdStats {
        std::array<int, N> counts{};
        int first = -1, last = -1, lastReason = -1, sealed = 0, evictable = 0;
        int inkImpossible = 0, inkFit = 0, inkUndecided = 0, blockedOffscreen = 0;
        int minProtected = 12001, maxProtected = 0, maxWithRequest = 0, maxTail = 0, lastInkFit = -1;
        int firstInkFit = -1, lastProtected = 0, lastVisible = 0, lastTail = 0, lastEvictable = 0;
    };
    struct ShelfPage {
        QVector<Id> active;
        bool evictable = false;
        std::array<int, Rows> edges{};
    };
    struct Decision {
        Outcome reason, ink;
        int page = -1, inkPage = -1;
    };
    QHash<Id, QRect> ink;
    QHash<Id, IdStats> stats;
    QSet<Id> active, visible, failures, lastColumn;
    std::array<ShelfPage, Pages> pages;
    QHash<int, Decision> decisions;
    Load protectedLoad, visibleLoad;
    int time = -1, largestTail = 0, inactivePages = 0, failedVisible = 0;
    bool changed = true, wroteWhole = false, wroteInk = false, wroteFull = false;
    int failStateCount = 0;
    QFile file;
    QTextStream stream;
    QString prefix;
    void open(const QString &name);
    void start(const DanmakuRenderFrameConstPtr &frame, int t);
    void finish();
};

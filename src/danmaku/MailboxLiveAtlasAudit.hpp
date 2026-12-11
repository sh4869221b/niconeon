#pragma once

#include "danmaku/DanmakuRenderFrame.hpp"

#include <QMutex>
#include <QSize>
#include <QStringList>
#include <atomic>

struct MailboxLiveAtlasAudit {
    struct Draw {
        quint64 ticket = 0;
        quint64 sync = 0;
        QSize viewport;
        QString renderer;
        qreal dpr = 0;
        DanmakuRenderFrameConstPtr snapshot;
        QStringList ids;
        QStringList expectedResidentIds;
        int logicalRebuilds = 0;
        int physicalCommits = 0;
        int repeatedPages = 0;
        int pagesRebuilt = 0;
        int pixelWitnesses = 0;
        int repeatedPageWitnesses = 0;
        int uvErrors = 0;
        int pixelErrors = 0;
        bool usedAtlas = false;
        bool overflow = false;
    };

    void publish(Draw draw) {
        QMutexLocker lock(&mutex);
        latest = std::move(draw);
    }

    Draw result() const {
        QMutexLocker lock(&mutex);
        return latest;
    }

    // Ticket 1 waits for a repeated rebuild in a single synchronization.
    std::atomic<quint64> requested{0};
    std::atomic<quint64> renderedPasses{0};
    std::atomic<quint64> completed{0};

  private:
    mutable QMutex mutex;
    Draw latest;
};

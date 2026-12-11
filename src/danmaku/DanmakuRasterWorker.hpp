#pragma once

#include "danmaku/DanmakuTextSpriteCache.hpp"

#include <QMutex>
#include <QThread>
#include <QWaitCondition>

#include <atomic>
#include <functional>
#include <optional>

class DanmakuRasterWorker final : public QThread {
    Q_OBJECT

  public:
    using BeforePaint = std::function<void()>;

    struct Result {
        quint64 generation;
        QVector<DanmakuSpriteUpload> uploads;
    };

    explicit DanmakuRasterWorker(BeforePaint beforePaint = {});
    ~DanmakuRasterWorker() override;
    // Result claims and worker control are confined to the GUI thread.
    void submit(quint64 generation, QVector<DanmakuTextSpriteCache::PaintRecipe> recipes,
                qint64 initialPreflightBytes = 0);
    void cancelBefore(quint64 generation);
    bool hasReadyResult() const;
    std::optional<Result> takeResult(bool acknowledgeWake);
    void stop();

  signals:
    void resultReady();

  private:
    void run() override;
    std::optional<Result> claimResult();

    struct Work {
        quint64 generation;
        QVector<DanmakuTextSpriteCache::PaintRecipe> recipes;
        qint64 initialPreflightBytes;
    };

    const BeforePaint m_beforePaint;
    std::atomic<quint64> m_generation{0};
    std::atomic<bool> m_stopping{false};
    QMutex m_mutex;
    QWaitCondition m_wake;
    std::optional<Work> m_work;
    std::optional<Result> m_result;
    std::atomic<bool> m_resultAvailable{false};
    bool m_wakePosted = false;
    bool m_busy = false; // Only the GUI submits and claims work.
};

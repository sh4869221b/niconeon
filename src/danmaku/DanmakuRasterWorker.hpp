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
    void submit(quint64 generation, QVector<DanmakuTextSpriteCache::PaintRecipe> recipes);
    void cancelBefore(quint64 generation);
    Result takeResult();
    void stop();

  signals:
    void resultReady();

  private:
    void run() override;

    struct Work {
        quint64 generation;
        QVector<DanmakuTextSpriteCache::PaintRecipe> recipes;
    };

    const BeforePaint m_beforePaint;
    std::atomic<quint64> m_generation{0};
    std::atomic<bool> m_stopping{false};
    QMutex m_mutex;
    QWaitCondition m_wake;
    std::optional<Work> m_work;
    std::optional<Result> m_result;
    bool m_busy = false;
};

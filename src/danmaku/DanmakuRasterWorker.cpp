#include "danmaku/DanmakuRasterWorker.hpp"

#include <utility>

DanmakuRasterWorker::DanmakuRasterWorker(BeforePaint beforePaint) : m_beforePaint(std::move(beforePaint)) {}

DanmakuRasterWorker::~DanmakuRasterWorker() {
    stop();
    // Normal application close waits asynchronously for finished. Direct destruction
    // must retain Qt/font ownership until the one current paint returns.
    wait();
}

void DanmakuRasterWorker::submit(quint64 generation, QVector<DanmakuTextSpriteCache::PaintRecipe> recipes,
                                 qint64 initialPreflightBytes) {
    QMutexLocker lock(&m_mutex);
    Q_ASSERT(!m_busy && !m_stopping.load() && !recipes.isEmpty());
    m_busy = true;
    m_work.emplace(Work{generation, std::move(recipes), initialPreflightBytes});
    m_wake.wakeOne();
}

void DanmakuRasterWorker::cancelBefore(quint64 generation) {
    m_generation.store(generation);
}

bool DanmakuRasterWorker::hasReadyResult() const {
    return m_resultAvailable.load(std::memory_order_acquire);
}

std::optional<DanmakuRasterWorker::Result> DanmakuRasterWorker::takeResult(bool acknowledgeWake) {
    if (!acknowledgeWake)
        return claimResult();

    QMutexLocker lock(&m_mutex);
    m_wakePosted = false;
    return claimResult();
}

std::optional<DanmakuRasterWorker::Result> DanmakuRasterWorker::claimResult() {
    if (!hasReadyResult())
        return std::nullopt;
    // Acquire hands the completed result to the single GUI consumer. The
    // worker cannot touch this slot again until the GUI submits a new job.
    Q_ASSERT(m_busy && m_result);
    auto result = std::exchange(m_result, std::nullopt);
    m_busy = false;
    m_resultAvailable.store(false, std::memory_order_release);
    return result;
}

void DanmakuRasterWorker::stop() {
    QMutexLocker lock(&m_mutex);
    m_stopping.store(true);
    m_work.reset();
    m_result.reset();
    m_resultAvailable.store(false, std::memory_order_release);
    m_wake.wakeOne();
}

void DanmakuRasterWorker::run() {
    for (;;) {
        Work work;
        {
            QMutexLocker lock(&m_mutex);
            while (!m_work && !m_stopping.load())
                m_wake.wait(&m_mutex);
            if (m_stopping.load())
                return;
            work = std::move(*m_work);
            m_work.reset();
        }

        Result result{work.generation, {}};
        auto remaining = work.initialPreflightBytes;
        for (auto &recipe : work.recipes) {
            if (m_stopping.load() || m_generation.load() != work.generation)
                break;
            if (m_beforePaint)
                m_beforePaint();
            if (m_stopping.load() || m_generation.load() != work.generation)
                break;
            if (work.initialPreflightBytes > 0) {
                if (!DanmakuTextSpriteCache::measureInitialRecipe(recipe))
                    continue;
                if (!result.uploads.isEmpty() && !DanmakuTextSpriteCache::fitsUploadBudget(recipe.pixelSize, remaining))
                    break;
            }
            auto upload = DanmakuTextSpriteCache::paint(recipe);
            if (upload.image.isNull() && work.initialPreflightBytes > 0)
                continue;
            if (work.initialPreflightBytes > 0)
                remaining -= upload.image.sizeInBytes();
            result.uploads.append(std::move(upload));
            if (work.initialPreflightBytes > 0 && remaining <= 0)
                break;
        }
        work.recipes.clear();

        bool postWake;
        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping.load())
                return;
            if (m_generation.load() != result.generation)
                result.uploads.clear();
            m_result.emplace(std::move(result));
            // A GUI pre-sync take leaves this reservation for its queued
            // callback. A newer result can reuse the same pending callback.
            postWake = !std::exchange(m_wakePosted, true);
            m_resultAvailable.store(true, std::memory_order_release);
        }
        if (postWake)
            emit resultReady();
    }
}

#include "danmaku/DanmakuRasterWorker.hpp"

#include <utility>

DanmakuRasterWorker::DanmakuRasterWorker(BeforePaint beforePaint) : m_beforePaint(std::move(beforePaint)) {}

DanmakuRasterWorker::~DanmakuRasterWorker() {
    stop();
    // Normal application close waits asynchronously for finished. Direct destruction
    // must retain Qt/font ownership until the one current paint returns.
    wait();
}

void DanmakuRasterWorker::submit(quint64 generation, QVector<DanmakuTextSpriteCache::PaintRecipe> recipes) {
    QMutexLocker lock(&m_mutex);
    Q_ASSERT(!m_busy && !m_stopping.load() && !recipes.isEmpty());
    m_busy = true;
    m_work.emplace(Work{generation, std::move(recipes)});
    m_wake.wakeOne();
}

void DanmakuRasterWorker::cancelBefore(quint64 generation) {
    m_generation.store(generation);
}

DanmakuRasterWorker::Result DanmakuRasterWorker::takeResult() {
    QMutexLocker lock(&m_mutex);
    Q_ASSERT(m_result && m_busy);
    m_busy = false;
    auto result = std::move(*m_result);
    m_result.reset();
    return result;
}

void DanmakuRasterWorker::stop() {
    QMutexLocker lock(&m_mutex);
    m_stopping.store(true);
    m_work.reset();
    m_result.reset();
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
        for (const auto &recipe : std::as_const(work.recipes)) {
            if (m_stopping.load() || m_generation.load() != work.generation)
                break;
            if (m_beforePaint)
                m_beforePaint();
            if (m_stopping.load() || m_generation.load() != work.generation)
                break;
            result.uploads.append(DanmakuTextSpriteCache::paint(recipe));
        }
        work.recipes.clear();

        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping.load())
                return;
            if (m_generation.load() != result.generation)
                result.uploads.clear();
            m_result.emplace(std::move(result));
        }
        emit resultReady();
    }
}

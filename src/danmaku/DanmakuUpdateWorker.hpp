#pragma once

#include "danmaku/DanmakuSimdUpdater.hpp"
#include "danmaku/DanmakuSoAState.hpp"

#include <QHash>
#include <QObject>
#include <QVector>
#include <QtGlobal>
#include <atomic>
#include <functional>

class DanmakuUpdateWorker : public QObject {
    Q_OBJECT

  public:
    static constexpr qsizetype maxRows = 4608;
    using MotionCheckpoint = std::function<void()>;
    explicit DanmakuUpdateWorker(QObject *parent = nullptr, MotionCheckpoint checkpoint = {});

    void setSimdMode(DanmakuSimdMode mode);
    void setGeneration(quint64 generation);

    void processFrame(const DanmakuWorkerSyncBatch &batch, DanmakuWorkerFramePtr frame);

  signals:
    void frameProcessed(DanmakuWorkerFramePtr frame);

  private:
    bool discardObsoleteFrame(const DanmakuWorkerFramePtr &frame);
    void clearState();
    void upsertRows(const QVector<DanmakuWorkerRowState> &rows);
    void removeRows(const QVector<int> &rows);
    void removeIndex(int index);
    DanmakuWorkerRowState buildRowStateAt(int index) const;

    DanmakuSoAState m_state;
    QHash<int, int> m_rowToIndex;
    QVector<quint8> m_movableMask;
    QVector<quint8> m_changedMask;
    DanmakuSimdMode m_simdMode = DanmakuSimdMode::Scalar;
    std::atomic<quint64> m_generation{0};
    const MotionCheckpoint m_motionCheckpoint;
};

#pragma once

#include "danmaku/DanmakuRenderFrame.hpp"
#include "danmaku/DanmakuSoAState.hpp"
#include "danmaku/DanmakuSpatialGrid.hpp"
#include "danmaku/DanmakuTextSpriteCache.hpp"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QVariantList>
#include <QVector>
#include <memory>
#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
#include <QElapsedTimer>
#include <array>
#include <bitset>
#endif

class DanmakuUpdateWorker;

class DanmakuController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ngDropZoneVisible READ ngDropZoneVisible NOTIFY ngDropZoneVisibleChanged)
    Q_PROPERTY(bool playbackPaused READ playbackPaused NOTIFY playbackPausedChanged)
    Q_PROPERTY(double playbackRate READ playbackRate NOTIFY playbackRateChanged)
    Q_PROPERTY(int targetFps READ targetFps WRITE setTargetFps NOTIFY targetFpsChanged)
    Q_PROPERTY(bool perfLogEnabled READ perfLogEnabled WRITE setPerfLogEnabled NOTIFY perfLogEnabledChanged)
    Q_PROPERTY(
        bool glyphWarmupEnabled READ glyphWarmupEnabled WRITE setGlyphWarmupEnabled NOTIFY glyphWarmupEnabledChanged)
    Q_PROPERTY(QString glyphWarmupText READ glyphWarmupText NOTIFY glyphWarmupTextChanged)
    Q_PROPERTY(double commentRenderFps READ commentRenderFps NOTIFY commentRenderFpsChanged)
    Q_PROPERTY(int activeCommentCount READ activeCommentCountMetric NOTIFY activeCommentCountChanged)
    Q_PROPERTY(qint64 overlayMetricsUpdatedAtMs READ overlayMetricsUpdatedAtMs NOTIFY overlayMetricsUpdatedAtMsChanged)

  public:
    explicit DanmakuController(QObject *parent = nullptr);
    ~DanmakuController() override;
    void stopBoundedWorker();
    bool boundedWorkerStopped() const;
    bool boundedWorkerEnabled() const {
        return bool(m_workerControl);
    }
    struct BoundedWorkerStats {
        qsizetype pendingRowsHighWater = 0;
        qsizetype requestBytesHighWater = 0;
        qsizetype replyBytesHighWater = 0;
        quint64 dispatched = 0;
        quint64 acknowledged = 0;
        quint64 stale = 0;
        quint64 fullSyncs = 0;
        quint64 pendingOverflows = 0;
        quint64 guiFallbacks = 0;
#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
        qsizetype requestCapacityBytesHighWater = 0;
        qsizetype replyCapacityBytesHighWater = 0;
#endif
    };
    BoundedWorkerStats boundedWorkerStats() const {
        return m_boundedWorkerStats;
    }
    static constexpr qsizetype BoundedEditLimit = 512;
    static constexpr qsizetype BoundedRowLimit = 4096;
#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
    static constexpr qsizetype EnvelopeRowLimit = 4608;
    void setMailboxPhaseTimings(QSharedPointer<struct MailboxPhaseTimings> timings) {
        m_phaseTimings = std::move(timings);
    }
    static constexpr int SustainedFixtureRows = 4416;
    qsizetype boundedRowLimit() const {
        return m_boundedRowLimit;
    }
    struct CommitProbe {
        static constexpr qint64 BucketNs = 250000;
        std::array<quint64, 513> histogram{};
        quint64 samples = 0;
        qint64 totalNs = 0;
        qint64 worstNs = 0;
        qsizetype maxRowsApplied = 0;
        quint64 movingFixtureFrames = 0;
        quint64 movingFramesOutsideFixture = 0;
    };
    void enableSustainedProbe() {
        m_sustainedProbe = true;
    }
    void setSustainedMeasurement(bool enabled) {
        m_sustainedMeasurement = enabled;
    }
    const CommitProbe &sustainedCommits() const {
        return m_sustainedCommits;
    }
    struct PlaybackProbeFrames {
        quint64 frames = 0;
        quint64 movingFrames = 0;
        quint64 fallbackFrames = 0;
        quint64 movingFallbackFrames = 0;
        quint64 acceptedAcks = 0;
        quint64 acceptedFullAcks = 0;
        qint64 fallbackTotalNs = 0;
        qint64 worstFallbackNs = 0;
        qint64 worstCallbackNs = 0;
        qint64 worstIntervalNs = 0;
        qint64 longestFallbackSpanNs = 0;
        int peakRows = 0;
    };
    struct WorkloadRows {
        static constexpr int Count = 12000;
        struct Crossing {
            qint64 elapsedNs = 0;
            int previousRows = 0;
            int rows = 0;
            bool moving = false;
        };
        std::bitset<Count> admitted;
        qsizetype activations = 0;
        qsizetype invalidIds = 0;
        qsizetype outOfOrderIds = 0;
        std::array<Crossing, 128> crossings{};
        qsizetype crossingCount = 0;
        bool crossingOverflow = false;
    };
    void enablePlaybackProbe() {
        m_probeClock.start();
    }
    PlaybackProbeFrames playbackProbeFrames(int exactRows = 0) const;
    PlaybackProbeFrames workloadBandFrames(bool above) const {
        return m_probeFrames.at(above ? 5 : 4);
    }
    void enableWorkloadRows(const QString &videoId) {
        m_workloadPrefix = videoId + QStringLiteral("-dummy-");
    }
    const WorkloadRows &workloadRows() const {
        return m_workloadRows;
    }
#endif

    Q_INVOKABLE void setViewportSize(qreal width, qreal height);
    Q_INVOKABLE void setLaneMetrics(int fontPx, int laneGap);
    Q_INVOKABLE void setPlaybackPaused(bool paused);
    Q_INVOKABLE void setPlaybackRate(double rate);
    Q_INVOKABLE void setTargetFps(int fps);
    Q_INVOKABLE void setPerfLogEnabled(bool enabled);
    Q_INVOKABLE void setGlyphWarmupEnabled(bool enabled);
    Q_INVOKABLE void appendComments(const QVariantList &comments, qint64 playbackPositionMs);
    Q_INVOKABLE void resetForSeek();
    Q_INVOKABLE void resetGlyphSession();
    Q_INVOKABLE void setRenderDevicePixelRatio(qreal devicePixelRatio);

    Q_INVOKABLE bool beginDragAt(qreal x, qreal y);
    Q_INVOKABLE void moveActiveDrag(qreal x, qreal y);
    Q_INVOKABLE void dropActiveDrag(bool inNgZone);
    Q_INVOKABLE void cancelActiveDrag();
    Q_INVOKABLE void setNgDropZoneRect(qreal x, qreal y, qreal width, qreal height);

    Q_INVOKABLE void applyNgUserFade(const QString &userId);
    Q_INVOKABLE void rollbackPendingNgUserFade(const QString &userId);
    DanmakuRenderFrameConstPtr renderSnapshot() const;
    QVector<DanmakuSpriteUpload> takePendingSpriteUploads();

    bool ngDropZoneVisible() const;
    bool playbackPaused() const;
    double playbackRate() const;
    int targetFps() const;
    bool perfLogEnabled() const;
    bool glyphWarmupEnabled() const;
    QString glyphWarmupText() const;
    double commentRenderFps() const;
    int activeCommentCountMetric() const;
    qint64 overlayMetricsUpdatedAtMs() const;
    void recordPresentedCommentFrame(qint64 presentedAtMs = 0);
    int widthMeasurementCountForTesting() const;

  signals:
    void boundedWorkerFinished();
    void ngDropZoneVisibleChanged();
    void playbackPausedChanged();
    void playbackRateChanged();
    void targetFpsChanged();
    void perfLogEnabledChanged();
    void glyphWarmupEnabledChanged();
    void glyphWarmupTextChanged();
    void commentRenderFpsChanged();
    void activeCommentCountChanged();
    void overlayMetricsUpdatedAtMsChanged();
    void ngDropRequested(const QString &userId);
    void renderSnapshotChanged();

  private:
    friend class UpdateMailboxControllerTest;
    struct LaneState {
        qint64 nextAvailableAtMs = 0;
        int lastAssignedRow = -1;
    };

    struct Item {
        QString commentId;
        QString userId;
        QString text;
        DanmakuSpriteId spriteId = 0;
        qreal x = 0;
        qreal y = 0;
        qreal speedPxPerSec = 120;
        qreal alpha = 1.0;
        int lane = 0;
        int originalLane = 0;
        int widthEstimate = 120;
        bool frozen = false;
        bool dragging = false;
        bool fading = false;
        bool ngDropHovered = false;
        bool active = false;
        int fadeRemainingMs = 0;
        bool pendingNgFade = false;
        bool pendingNgDraggedOrigin = false;
    };

    void onFrame();
    int laneCount() const;
    int pickLane(qint64 nowMs);
    bool laneHasCollision(int lane, const Item &candidate);
    void recoverToLane(Item &item);
    void ensureLaneStateSize();
    void resetLaneStates();
    qint64 estimateLaneCooldownMs(const Item &item) const;
    int findItemIndexAt(qreal x, qreal y);
    int acquireRow();
    void releaseRow(int row);
    void releaseRowsDescending(const QVector<int> &rowsDescending, bool synchronize = true);
    bool maybeCompactRows();
    int activeItemCount() const;
    bool hasDragging() const;
    void updateNgZoneVisibility();
    bool isItemInNgZone(const Item &item) const;
    void observeGlyphText(const QString &text);
    void queueGlyphCodepoint(char32_t codepoint);
    void queueGlyphSeedCharacters();
    void dispatchGlyphWarmupIfDue(qint64 nowMs);
    void clearGlyphWarmupText();
    void updateOverlayMetrics(qint64 nowMs);
    void maybeWritePerfLog(qint64 nowMs);
    void runFrameSingleThread(int elapsedMs, qint64 nowMs);
    void rebuildSpatialIndex();
    void rebuildRenderSnapshot();
    DanmakuRenderInstance buildRenderInstance(const Item &item) const;
    void queueSpatialUpsertRow(int row);
    void queueSpatialUpsertRows(const QVector<int> &rows);
    void queueSpatialRemoveRow(int row);
    void queueSpatialRemoveRows(const QVector<int> &rows);
    void queueSnapshotUpsertRow(int row);
    void queueSnapshotUpsertRows(const QVector<int> &rows);
    void queueSnapshotRemoveRow(int row);
    void queueSnapshotRemoveRows(const QVector<int> &rows);
    void queueFullSpatialRebuild();
    void queueFullSnapshotRebuild();
    bool applySnapshotRowUpsert(int row);
    bool applySnapshotRowRemoval(int row);
    void ensureRowToRenderIndexSize();
    void ensureSpatialIndexFresh();
    void markSpatialIndexDirty();
    void publishRenderSnapshot();
    void flushPendingDiffs(bool emitSnapshotSignal);
    void scheduleWorkerFrame(int elapsedMs, qint64 nowMs);
    void handleWorkerFrame(DanmakuWorkerFramePtr frame);
    void invalidateWorkerGeneration();
    DanmakuWorkerRowState buildWorkerRowState(int row) const;
    QVector<DanmakuWorkerRowState> buildWorkerRowStates(const QVector<int> &rows) const;
    QVector<DanmakuWorkerRowState> buildAllWorkerRowStates() const;
    void syncWorkerRows(const QVector<int> &rows);
    void syncWorkerRemoveRows(const QVector<int> &rows);
    void syncWorkerFullState();
    void queueBoundedWorkerEdits(const QVector<int> &rows, bool remove);
    DanmakuWorkerSyncBatchPtr boundedWorkerSyncBatch() const;
    bool workerRowEdited(int row) const;
    void markWorkerRowsDirty(const QVector<int> &rows);
    void markWorkerRowsRemoved(const QVector<int> &rows);
    void updateFrameTimerInterval();
    bool beginDragInternal(int index, qreal pointerX, qreal pointerY, bool hasPointerPosition);
    void moveDragInternal(int index, qreal pointerX, qreal pointerY, bool hasPointerPosition);
    void dropDragInternal(int index, bool inNgZone);
    void refreshActiveSpriteIds();
    void enqueueSpriteUpload(const DanmakuSpriteUpload &upload);
    bool rasterizePendingSpritesWithinBudget();

    QVector<Item> m_items;
    QVector<LaneState> m_laneStates;
    QVector<int> m_freeRows;
    DanmakuSpatialGrid m_spatialGrid;
    QSet<int> m_pendingSpatialUpsertRows;
    QSet<int> m_pendingSpatialRemoveRows;
    QSet<int> m_pendingSnapshotUpsertRows;
    QSet<int> m_pendingSnapshotRemoveRows;
    bool m_pendingFullSpatialRebuild = true;
    bool m_pendingFullSnapshotRebuild = true;
    bool m_spatialIndexDirty = false;

    qreal m_viewportWidth = 1280;
    qreal m_viewportHeight = 720;
    int m_fontPx = 36;
    int m_laneGap = 6;
    int m_laneCursor = 0;

    bool m_ngDropZoneVisible = false;
    bool m_playbackPaused = true;
    double m_playbackRate = 1.0;
    int m_targetFps = 60;
    qreal m_ngZoneX = 0;
    qreal m_ngZoneY = 0;
    qreal m_ngZoneWidth = 0;
    qreal m_ngZoneHeight = 0;
    bool m_perfLogEnabled = false;
    qint64 m_perfLogWindowStartMs = 0;
    int m_perfLogFrameCount = 0;
    QVector<int> m_perfFrameSamplesMs;
    int m_perfLogAppendCount = 0;
    int m_perfLogGeometryUpdateCount = 0;
    int m_perfLogRemovedCount = 0;
    int m_perfLanePickCount = 0;
    int m_perfLaneReadyCount = 0;
    int m_perfLaneForcedCount = 0;
    qint64 m_perfLaneWaitTotalMs = 0;
    qint64 m_perfLaneWaitMaxMs = 0;
    bool m_perfCompactedSinceLastLog = false;
    bool m_glyphWarmupEnabled = true;
    QString m_glyphWarmupText;
    QSet<char32_t> m_seenGlyphCodepoints;
    QSet<char32_t> m_warmedGlyphCodepoints;
    QSet<char32_t> m_queuedGlyphCodepoints;
    QQueue<char32_t> m_glyphWarmupQueue;
    qint64 m_lastGlyphWarmupDispatchMs = 0;
    int m_perfGlyphNewCodepoints = 0;
    int m_perfGlyphNewNonAsciiCodepoints = 0;
    int m_perfGlyphWarmupSentCodepoints = 0;
    int m_perfGlyphWarmupBatchCount = 0;
    int m_perfGlyphWarmupDroppedCodepoints = 0;
    int m_activeDragRow = -1;
    qreal m_activeDragOffsetX = 0;
    qreal m_activeDragOffsetY = 0;
    mutable QMutex m_renderSnapshotMutex;
    QMutex m_pendingSpriteUploadsMutex;
    QVector<DanmakuRenderInstance> m_renderCache;
    QVector<int> m_renderRows;
    QVector<int> m_rowToRenderIndex;
    QVector<DanmakuSpriteUpload> m_pendingSpriteUploads;
    DanmakuRenderFrameConstPtr m_renderSnapshot;
    DanmakuTextSpriteCache m_textSpriteCache;
    qreal m_renderDevicePixelRatio = 1.0;
    bool m_workerEnabled = true;
    bool m_workerBusy = false;
    qint64 m_workerSeq = 0;
    int m_workerAccumulatedElapsedMs = 0;
    DanmakuWorkerFramePtr m_workerReusableFrame;
    DanmakuUpdateWorker *m_updateWorker = nullptr;
    QThread m_updateThread;
    std::shared_ptr<DanmakuWorkerControl> m_workerControl;
    qsizetype m_boundedRowLimit = BoundedRowLimit;
    QHash<int, bool> m_boundedWorkerEdits; // Value retains remove-before-upsert across edits.
    BoundedWorkerStats m_boundedWorkerStats;
    bool m_boundedWorkerReset = false;
    bool m_boundedWorkerGuiFallback = false;
#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
    QElapsedTimer m_probeClock;
    qint64 m_probeLastFrameNs = -1;
    qint64 m_probeFallbackStartNs = -1;
    int m_probeRowsInFlight = 0;
    bool m_probeFullInFlight = false;
    std::array<PlaybackProbeFrames, 6> m_probeFrames{};
    bool m_sustainedProbe = false;
    bool m_sustainedMeasurement = false;
    CommitProbe m_sustainedCommits;
    QSharedPointer<struct MailboxPhaseTimings> m_phaseTimings;
    QString m_workloadPrefix;
    WorkloadRows m_workloadRows;
    int m_previousWorkloadRows = 0;
    void observeWorkloadAdmission(QStringView id, qint64 atMs);
    void recordProbeFrame(qint64 started, int rows, bool usedFallback, bool moving);
    void recordProbeAck();
    static int probeFrameIndex(int rows);
#endif
    bool m_boundedWorkerFinished = false;
    qint64 m_boundedWorkerInFlightSeq = 0;
    QString m_simdModeName = QStringLiteral("auto");
    QSet<int> m_workerPendingDirtyRows;
    QSet<int> m_workerPendingRemovedRows;

    QTimer m_frameTimer;
    qint64 m_lastTickMs = 0;
    int m_perfSpatialFullRebuildCount = 0;
    int m_perfSpatialRowUpdateCount = 0;
    int m_perfSnapshotFullRebuildCount = 0;
    int m_perfSnapshotRowUpdateCount = 0;
    qint64 m_overlayMetricWindowStartMs = 0;
    int m_presentedCommentFrameCount = 0;
    double m_commentRenderFps = 0.0;
    int m_activeCommentCount = 0;
    qint64 m_overlayMetricsUpdatedAtMs = 0;
};

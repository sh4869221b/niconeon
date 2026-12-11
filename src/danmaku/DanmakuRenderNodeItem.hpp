#pragma once
#ifdef NICONEON_ATLAS_REASON_QA
#include "danmaku/DanmakuAtlasPlacementPolicy.hpp"
#include <optional>
#endif

#include "danmaku/DanmakuAtlasResidencyTrace.hpp"
#include "danmaku/DanmakuRenderFrame.hpp"

#include <QMetaObject>
#include <QPointer>
#include <QQuickItem>
#include <QSharedPointer>
#include <QString>
#include <QVector>
#include <atomic>

class DanmakuController;
class QSGNode;
class QQuickWindow;
struct DanmakuRenderDiagnosticsState;

// Opt-in observer data. CPU durations and delayed GL timestamp observations are separate.
struct DanmakuRenderFrameDiagnostics {
    quint64 frameSequence = 0;
    qint64 capturedAtNs = 0; // std::chrono::steady_clock epoch, shared with the perf harness.
    qint64 setFrameNs = 0;
    qint64 normalizeNs = 0;
    qint64 residencyNs = 0;
    qint64 repackNs = 0;
    qint64 spriteCopyNs = 0;
    qint64 pageClearNs = 0;
    qint64 glAllocationNs = 0;
    qint64 glUploadNs = 0;
    qint64 renderCpuNs = 0;
    // Optional GL timestamp pair for an EARLIER frame, never charged to this frame.
    // The interval can include command-producer gaps; it is not physical scanout.
    bool gpuTimingRequested = false;
    bool gpuTimingSupported = false;
    bool gpuResultAvailable = false;
    quint64 gpuMeasuredFrameSequence = 0;
    qint64 gpuMeasuredCpuStartNs = 0;
    qint64 gpuElapsedNs = 0;
    int gpuMeasuredDrawCalls = 0;
    int gpuPendingQueries = 0;
    int gpuSkippedQueries = 0;
    int gpuInvalidResults = 0;
    quint64 glAllocationBytes = 0;
    quint64 glUploadBytes = 0;
    quint64 pageClearBytes = 0;
    quint64 spriteCopyBytes = 0;
    quint64 receivedSpriteBytes = 0;
    int receivedSprites = 0;
    int glAllocationCount = 0;
    int glUploadCount = 0;
    int atlasPagesUploaded = 0;
    int repackPageAttempts = 0;
    int repackAttempts = 0;
    int repackSuccesses = 0;
    int repackedSprites = 0;
    int repackProtectedSprites = 0;
    int atlasPageCount = 0;
    quint32 activeAtlasPageMask = 0;
    int activeInstances = 0;
    int activeUniqueSprites = 0;
    int missingImageUnique = 0;
    int unresidentUnique = 0;
    int submittedInstances = 0;
    int submittedQuads = 0;
    int drawCalls = 0;
    int placementPressureTicks = 0;
    int adoptedWithoutResidentImage = 0;
#ifdef NICONEON_ATLAS_REASON_QA
    qsizetype freeRectTests = 0;
    qsizetype freeRectPeak = 0;
    qsizetype freeRectRectangleStops = 0;
    qsizetype freeRectWorkStops = 0;
    qsizetype inactiveMappingsCleared = 0;
    qint64 backingPlanNs = 0;
    qsizetype backingDeltaRebuilds = 0;
    qsizetype backingDeltaFallbacks = 0;
    qsizetype backingTilesPreserved = 0;
    qsizetype backingRowCopies = 0;
    qsizetype backingRowCopyFallbacks = 0;
    quint64 backingRowCopyBytes = 0;
    qsizetype backingFootprintRebuilds = 0;
    qsizetype backingFootprintFallbacks = 0;
    qsizetype backingFootprintRectsPeak = 0;
    quint64 backingFootprintClearBytes = 0;
    qint64 backingFootprintWriteNs = 0;
    quint64 replayShelfDigest = 0;
    quint64 replaySubmissionDigest = 0;
    QVector<quint64> replaySubmittedIds;
    QString replayRebuiltPageSha256;
    bool replaySubmittedAtlas = false;
    bool replaySubmissionInvalid = false;
#endif
    DanmakuAtlasResidencyFrameTrace residencyTrace;
};

struct DanmakuRenderSubmissionEvent {
    quint64 frameSequence = 0;
    qint64 capturedAtNs = 0;
    QString commentId;
    quint64 spriteId = 0;
    quint32 atlasPageMask = 0;
};

struct DanmakuRenderDiagnosticsBatch {
    enum class Placement { Adopted, CapacitySkip, DuplicateId, AllocationFailure };
    struct PlacementEvent {
        QString commentId;
        quint64 instance;
        DanmakuSpriteId sprite;
        quint64 sourceTick;
        Placement outcome;
        bool pressured = false;
        bool reusePriority = false;
        quint64 snapshotSequence = 0;
#ifdef NICONEON_ATLAS_REASON_QA
        std::optional<DanmakuAtlasPlacementPolicy::Rejection> rejection = std::nullopt;
#endif
    };

    bool enabled = false;
    QVector<DanmakuRenderFrameDiagnostics> frames;
    QVector<DanmakuRenderSubmissionEvent> submissions;
    QVector<PlacementEvent> placements;
    // Cumulative run counters; draining does not reset the hard run limits.
    quint64 recordedFrames = 0;
    quint64 recordedSubmissions = 0;
    quint64 droppedFrames = 0;
    quint64 droppedSubmissionObservations = 0;
    quint64 placementFailures = 0;
    static constexpr int FrameCapacity = 16384;
    static constexpr int SubmissionCapacity = 65536;
};

class DanmakuRenderNodeItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(DanmakuController *controller READ controller WRITE setController NOTIFY controllerChanged)

  public:
    explicit DanmakuRenderNodeItem(QQuickItem *parent = nullptr);

    DanmakuController *controller() const;
    void setController(DanmakuController *controller);

    // GUI-thread drain. Enable before item creation with NICONEON_RENDER_DIAGNOSTICS=1.
    // One event per distinct comment ID that reached a draw call, not pixel/presentation proof.
    DanmakuRenderDiagnosticsBatch takeRenderDiagnostics();
    // Benchmark-only opt-in before the item can synchronize with the render thread.
    void configureAtlasDiagnostics(bool traceResidency, bool tryJointRepack, bool placementPolicy = false,
                                   int placementPageLimit = 8);
#ifdef NICONEON_ATLAS_REASON_QA
    void enableAtlasRejectionDiagnostics(bool freeRectangles = false, bool backingDelta = false,
                                        bool backingRowCopy = false, bool backingFootprint = false);
    void enableBackingReplayPageReadback();
    void setAtlasBackingReplayFrame(DanmakuRenderFrameConstPtr frame, QVector<DanmakuSpriteUpload> uploads);
#endif
    DanmakuAtlasInteractionUpdate takeAtlasPlacementInteraction();
    DanmakuAtlasResidencyTrace::Result finishAtlasResidencyTrace(DanmakuRenderDiagnosticsBatch *batch = nullptr);

  signals:
    void controllerChanged();

  protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *updatePaintNodeData) override;

  private:
    void handleControllerRenderSnapshotChanged();
    void handleWindowChanged(QQuickWindow *window);
    void handleWindowFrameSwapped();

    QPointer<DanmakuController> m_controller;
    QMetaObject::Connection m_frameSwappedConnection;
    std::atomic_bool m_pendingPresentedFrame = false;
    qreal m_lastRenderDevicePixelRatio = 0.0;
    QSharedPointer<DanmakuRenderDiagnosticsState> m_diagnostics;
#ifdef NICONEON_ATLAS_REASON_QA
    DanmakuRenderFrameConstPtr m_replayFrame;
    QVector<DanmakuSpriteUpload> m_replayUploads;
#endif
};

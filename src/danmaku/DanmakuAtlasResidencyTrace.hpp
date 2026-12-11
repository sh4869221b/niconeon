#pragma once

#include "danmaku/DanmakuAtlasStageTrace.hpp"
#include <QHash>
#include <optional>
#include <QRect>
#include <QSize>
#include <QString>
#include <QVector>
#include <QtGlobal>
#include <algorithm>
#include <utility>

// Opt-in benchmark bookkeeping. A render pass can repeat a synchronized snapshot.
struct DanmakuAtlasResidencyFrameTrace {
    quint64 renderSequence = 0;
    int unresidentSpritesBeforeFirstDraw = 0;
    int unresidentSpritesAfterFirstDraw = 0;
    int unresidentSpritesMixed = 0;
    int unresidentCommentsBeforeFirstDraw = 0;
    int unresidentCommentsAfterFirstDraw = 0;
    int missingImageComments = 0;
    int placedWithoutDrawComments = 0;
    int fallbackDrawsWhileUnresident = 0;
    bool allocationAttempted = false;
    quint64 activeTilePixels = 0;
    int unplacedTilesBeforeRepack = 0;
    int reclaimablePages = 0;
    int unplacedTilesAfterRepack = 0;
    int jointRepackAttempts = 0;
    int jointRepackSuccesses = 0;
};

class DanmakuAtlasResidencyTrace {
  public:
    enum class Observation { MissingImage, Unresident, UnresidentWithFallbackDraw, PlacedWithoutDraw, Submitted };

    struct Comment {
        quint64 lastObservedPass = 0;
        quint64 lastUnresidentPass = 0;
        qint64 episodeStartedNs = 0;
        qint64 firstUnresidentNs = 0;
        qint64 lastUnresidentNs = 0;
        qint64 maxUnresidentSpanNs = 0;
        int framesBeforeFirstDraw = 0;
        int framesAfterFirstDraw = 0;
        int episodesBeforeFirstDraw = 0;
        int episodesAfterFirstDraw = 0;
        int drewOnNextObservation = 0;
        int drewThroughFallback = 0;
        int otherWaitOnNextObservation = 0;
        int leftActive = 0;
        bool submittedByTraceEnd = false;
        bool episodeOpen = false;
    };

    struct Result {
        struct Tile {
            quint64 key;
            QSize size;
            int page;
            QRect pixels;
        };
        struct PressureSnapshot {
            quint64 snapshotSequence = 0;
            int unplacedTiles = 0;
            QVector<Tile> activeTiles;
        } peakPressure;
        QHash<QString, Comment> comments;
        quint64 renderPasses = 0;
        quint64 droppedObservations = 0;
        DanmakuAtlasStageTrace::Result stages;
    };

    static constexpr qsizetype CommentCapacity = 65536;
    static constexpr qsizetype PressureTileCapacity = 16384;

    explicit DanmakuAtlasResidencyTrace(qsizetype capacity = CommentCapacity) : m_capacity(capacity) {}

    void enableStages() { m_stages.emplace(); }
    auto *stages() { return m_stages ? &*m_stages : nullptr; }

    quint64 beginPass() {
        return m_finished ? 0 : ++m_result.renderPasses;
    }

    Result::PressureSnapshot *replacePeakPressure(quint64 sequence, int unplaced, qsizetype activeTiles) {
        if (m_finished || unplaced <= m_result.peakPressure.unplacedTiles)
            return nullptr;
        auto &peak = m_result.peakPressure;
        peak = {sequence, unplaced, {}};
        if (activeTiles > PressureTileCapacity) {
            ++m_result.droppedObservations;
            return nullptr;
        }
        peak.activeTiles.reserve(activeTiles);
        return &peak;
    }

    void observe(const QString &id, Observation observation, bool drewBefore, qint64 atNs) {
        const bool fallbackDraw = observation == Observation::UnresidentWithFallbackDraw;
        const bool unresident = observation == Observation::Unresident || fallbackDraw;
        auto found = m_result.comments.find(id);
        if (found == m_result.comments.end()) {
            if (!unresident)
                return;
            if (m_result.comments.size() >= m_capacity) {
                ++m_result.droppedObservations;
                return;
            }
            found = m_result.comments.insert(id, {});
        }
        auto &comment = found.value();
        const quint64 pass = m_result.renderPasses;
        if (comment.lastObservedPass == pass) {
            ++m_result.droppedObservations; // Ambiguous identity in one snapshot.
            return;
        }
        comment.lastObservedPass = pass;
        if (comment.episodeOpen && comment.lastUnresidentPass + 1 != pass) {
            ++comment.leftActive;
            comment.episodeOpen = false;
        }
        if (unresident) {
            if (!comment.episodeOpen) {
                ++(drewBefore ? comment.episodesAfterFirstDraw : comment.episodesBeforeFirstDraw);
                comment.episodeStartedNs = atNs;
                comment.episodeOpen = true;
            }
            if (!comment.firstUnresidentNs)
                comment.firstUnresidentNs = atNs;
            comment.lastUnresidentNs = atNs;
            comment.lastUnresidentPass = pass;
            ++(drewBefore ? comment.framesAfterFirstDraw : comment.framesBeforeFirstDraw);
            comment.maxUnresidentSpanNs = std::max(comment.maxUnresidentSpanNs, atNs - comment.episodeStartedNs);
            if (fallbackDraw) {
                ++comment.drewThroughFallback;
                comment.episodeOpen = false;
            }
        } else if (comment.episodeOpen) {
            ++(observation == Observation::Submitted ? comment.drewOnNextObservation
                                                     : comment.otherWaitOnNextObservation);
            comment.episodeOpen = false;
        }
        comment.submittedByTraceEnd |= drewBefore || fallbackDraw || observation == Observation::Submitted;
    }

    Result finish(qint64 at = 0) {
        m_finished = true;
        for (auto &comment : m_result.comments) {
            if (comment.episodeOpen && comment.lastUnresidentPass != m_result.renderPasses) {
                ++comment.leftActive;
                comment.episodeOpen = false;
            }
        }
        if (m_stages)
            m_result.stages = m_stages->finish(at);
        return std::move(m_result);
    }

  private:
    qsizetype m_capacity;
    Result m_result;
    bool m_finished = false;
    std::optional<DanmakuAtlasStageTrace> m_stages;
};

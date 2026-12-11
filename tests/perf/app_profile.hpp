#pragma once
// Explicit opt-in observer for normal application/QoS trials. No timings or I/O
// are collected without NICONEON_APP_PROFILE_OUTPUT. All JSON/I/O is after exit.
#include "app/ApplicationController.hpp"
#include "atlas_residency_json.hpp"
#include "comment_timing_json.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "frame_phases.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickWindow>
#include <QSaveFile>
#include <QSet>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>

namespace niconeon::perf {
inline qint64 steadyNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
class AppProfile final {
  public:
    explicit AppProfile(const QList<QObject *> &roots, bool traceResidency, DanmakuController *placementController,
                        int placementPageLimit)
        : m_output(qEnvironmentVariable("NICONEON_APP_PROFILE_OUTPUT")), m_traceResidency(traceResidency),
          m_placementController(placementController), m_placementPageLimit(placementPageLimit) {
        if (m_output.isEmpty())
            return;
        if (m_placementController)
            m_placementController->enableAtlasPlacementInteraction();
        m_state->frames.reserve(capacity);
        m_heartbeats.reserve(capacity);
        m_state->epoch = steadyNs();
        for (auto *root : roots) {
            if (auto *window = qobject_cast<QQuickWindow *>(root)) {
                m_window = window;
                m_phases = std::make_unique<FramePhases>(window);
                m_overlay = window->findChild<DanmakuRenderNodeItem *>();
                if (m_overlay && (m_traceResidency || m_placementController))
                    m_overlay->configureAtlasDiagnostics(m_traceResidency, false, m_placementController,
                                                         m_placementPageLimit);
#ifdef NICONEON_ATLAS_REASON_QA
                if (m_overlay && m_traceRejections)
                    m_overlay->enableAtlasRejectionDiagnostics(m_freeRectangles, m_backingDelta, false, m_backingFootprint);
#endif
                m_player = window->findChild<MpvItem *>();
                m_connection = QObject::connect(
                    window, &QQuickWindow::frameSwapped, window,
                    [state = m_state] {
                        std::lock_guard guard(state->mutex);
                        if (state->stopped)
                            return;
                        if (state->frames.size() < capacity)
                            state->frames.push_back(steadyNs() - state->epoch);
                        else
                            ++state->overflow;
                    },
                    Qt::DirectConnection);
                break;
            }
        }
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(16);
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
            if (m_placementController && m_overlay)
                m_placementController->applyAtlasPlacementInteraction(m_overlay->takeAtlasPlacementInteraction());
            if (m_heartbeats.size() < capacity)
                m_heartbeats.push_back({steadyNs() - m_state->epoch, m_player ? m_player->positionMs() : -1});
            else
                ++m_state->overflow;
        });
        m_timer.start();
    }
    ~AppProfile() {
        QObject::disconnect(m_connection);
    }
    template <typename Controller> bool finish(Controller &controller) {
        if (m_output.isEmpty())
            return true;
        m_timer.stop();
        QObject::disconnect(m_connection);
        DanmakuRenderDiagnosticsBatch diagnostics;
        std::optional<DanmakuAtlasResidencyTrace::Result> residencyTrace;
        if (m_overlay && m_traceResidency)
            residencyTrace = m_overlay->finishAtlasResidencyTrace(&diagnostics);
        else if (m_overlay)
            diagnostics = m_overlay->takeRenderDiagnostics();
        const auto totals = controller.performanceTotals();
        QJsonArray frames, heartbeat, renders, submissions, placements;
        qint64 adoptedNotResident = 0;
        qint64 placementPressureTicks = 0;
        {
            std::lock_guard guard(m_state->mutex);
            m_state->stopped = true;
            qint64 last = 0;
            for (qint64 time : std::as_const(m_state->frames)) {
                frames.append(QJsonObject{{"elapsed_ns", time}, {"interval_ns", last ? time - last : 0}});
                last = time;
            }
        }
        qint64 last = 0;
        for (const auto &sample : std::as_const(m_heartbeats)) {
            heartbeat.append(QJsonObject{{"elapsed_ns", sample.first},
                                         {"interval_ns", last ? sample.first - last : 0},
                                         {"media_ms", sample.second}});
            last = sample.first;
        }
        for (const auto &f : diagnostics.frames) {
            adoptedNotResident += f.adoptedWithoutResidentImage;
            placementPressureTicks += f.placementPressureTicks;
            QJsonObject render{{"elapsed_ns", f.capturedAtNs - m_state->epoch},
                               {"frame_sequence", qint64(f.frameSequence)},
                               {"atlas_page_count", f.atlasPageCount},
                               {"set_frame_ns", f.setFrameNs},
                               {"residency_ns", f.residencyNs},
                               {"repack_ns", f.repackNs},
                               {"gl_upload_ns", f.glUploadNs},
                               {"gl_allocation_ns", f.glAllocationNs},
                               {"render_cpu_ns", f.renderCpuNs},
                               {"gpu_timing_requested", f.gpuTimingRequested},
                               {"gpu_timing_supported", f.gpuTimingSupported},
                               {"gpu_result_available", f.gpuResultAvailable},
                               {"gpu_measured_frame_sequence", qint64(f.gpuMeasuredFrameSequence)},
                               {"gpu_measured_cpu_start_elapsed_ns",
                                f.gpuMeasuredCpuStartNs ? f.gpuMeasuredCpuStartNs - m_state->epoch : 0},
                               {"gpu_elapsed_ns", f.gpuElapsedNs},
                               {"gpu_measured_draw_calls", f.gpuMeasuredDrawCalls},
                               {"gpu_pending_queries", f.gpuPendingQueries},
                               {"gpu_skipped_queries", f.gpuSkippedQueries},
                               {"gpu_invalid_results", f.gpuInvalidResults},
                               {"gl_upload_bytes", qint64(f.glUploadBytes)},
                               {"gl_allocation_bytes", qint64(f.glAllocationBytes)},
                               {"repack_attempts", f.repackAttempts},
                               {"repack_successes", f.repackSuccesses},
                               {"repacked_sprites", f.repackedSprites},
                               {"received_sprites", f.receivedSprites},
                               {"received_sprite_bytes", qint64(f.receivedSpriteBytes)},
                               {"missing_image_unique", f.missingImageUnique},
                               {"unresident_unique", f.unresidentUnique},
                               {"placement_pressure_ticks", f.placementPressureTicks},
                               {"adopted_without_resident_image", f.adoptedWithoutResidentImage},
                               {"active_instances", f.activeInstances},
                               {"submitted_instances", f.submittedInstances}};
#ifdef NICONEON_ATLAS_REASON_QA
            if (m_traceRejections) {
                render.insert("page_clear_ns", f.pageClearNs);
                render.insert("page_clear_bytes", qint64(f.pageClearBytes));
                render.insert("sprite_copy_ns", f.spriteCopyNs);
                render.insert("sprite_copy_bytes", qint64(f.spriteCopyBytes));
                render.insert("backing_plan_ns", f.backingPlanNs);
                render.insert("backing_delta_rebuilds", f.backingDeltaRebuilds);
                render.insert("backing_delta_fallbacks", f.backingDeltaFallbacks);
                render.insert("backing_tiles_preserved", f.backingTilesPreserved);
                render.insert("backing_footprint_rebuilds", f.backingFootprintRebuilds);
                render.insert("backing_footprint_fallbacks", f.backingFootprintFallbacks);
                render.insert("backing_footprint_write_ns", f.backingFootprintWriteNs);
                render.insert("backing_footprint_clear_bytes", qint64(f.backingFootprintClearBytes));
                render.insert("backing_footprint_regions_peak", f.backingFootprintRectsPeak);
            }
#endif
            renders.append(render);
        }
        QSet<QString> displayAdopted, capacitySkipped, duplicateSkipped, allocationFailed;
#ifdef NICONEON_ATLAS_REASON_QA
        bool invalidRejection = false;
#endif
        for (const auto &event : diagnostics.placements) {
            using Placement = DanmakuRenderDiagnosticsBatch::Placement;
            auto &ids = event.outcome == Placement::Adopted        ? displayAdopted
                        : event.outcome == Placement::CapacitySkip ? capacitySkipped
                        : event.outcome == Placement::DuplicateId  ? duplicateSkipped
                                                                   : allocationFailed;
            ids.insert(event.commentId);
            QJsonObject placement{{"comment_id", event.commentId},
                                  {"instance", qint64(event.instance)},
                                  {"sprite_id", qint64(event.sprite)},
                                  {"source_tick", qint64(event.sourceTick)},
                                  {"snapshot_sequence", qint64(event.snapshotSequence)},
                                  {"pressured", event.pressured},
                                  {"reuse_priority", event.reusePriority},
                                  {"outcome", event.outcome == Placement::Adopted        ? "adopted"
                                              : event.outcome == Placement::CapacitySkip ? "capacity_skip"
                                              : event.outcome == Placement::DuplicateId  ? "duplicate_id"
                                                                                         : "allocation_failure"}};
#ifdef NICONEON_ATLAS_REASON_QA
            if (m_traceRejections && event.outcome == Placement::CapacitySkip) {
                if (!event.rejection ||
                    event.rejection->reason == DanmakuAtlasPlacementPolicy::RejectReason::InvalidTiles) {
                    invalidRejection = true;
                } else {
                    const auto &reason = *event.rejection;
                    placement["rejection"] = QJsonObject{
                        {"reason", rejectionName(reason.reason)},
                        {"protected_pixels", qint64(reason.protectedPixels)},
                        {"additional_pixels", qint64(reason.additionalPixels)},
                        {"budget_pixels", qint64(reason.budgetPixels)},
                        {"first_failed_tile_width", reason.firstFailedTile.width()},
                        {"first_failed_tile_height", reason.firstFailedTile.height()},
                        {"max_candidate_tile_width", reason.maxCandidateTile.width()},
                        {"max_candidate_tile_height", reason.maxCandidateTile.height()},
                        {"tested_recovery_pages", reason.testedRecoveryPages},
                        {"search_limit", reason.searchLimit == DanmakuAtlasFreeRects::Limit::Work         ? "work"
                                         : reason.searchLimit == DanmakuAtlasFreeRects::Limit::Rectangles ? "rectangles"
                                                                                                          : "none"}};
                }
            }
#endif
            placements.append(placement);
        }
        for (const auto &event : diagnostics.submissions)
            submissions.append(QJsonObject{{"elapsed_ns", event.capturedAtNs - m_state->epoch},
                                           {"comment_id", event.commentId},
                                           {"sprite_id", qint64(event.spriteId)},
                                           {"atlas_page_mask", qint64(event.atlasPageMask)}});
        const QJsonObject summary{
            {"offered", qint64(controller.totalComments())},
            {"source_emitted", qint64(totals.sourceEmitted)},
            {"source_qos_dropped", qint64(totals.sourceQosDropped)},
            {"source_queue_dropped", qint64(totals.sourceQueueDropped)},
            {"source_coalesced", qint64(totals.sourceCoalesced)},
            {"admitted", qint64(totals.admitted)},
            {"discarded_at_shutdown", qint64(totals.discardedAtShutdown)},
            {"source_position_ms", totals.sourcePositionMs},
            {"raster_counters_available", totals.rasterCountersAvailable},
            {"pending_raster_at_shutdown", qint64(totals.pendingRasterAtShutdown)},
            {"pending_comments_at_shutdown", qint64(totals.pendingCommentsAtShutdown)},
            {"raster_failed", qint64(totals.rasterFailed)},
            {"raster_expired", qint64(totals.rasterExpired)},
            {"raster_cancelled_before_shutdown", qint64(totals.rasterCancelledBeforeShutdown)},
            {"submitted_unique", diagnostics.submissions.size()},
            {"media_position_ms", m_player ? m_player->positionMs() : -1},
            {"final_profile", controller.perfProfile()},
            {"final_cap", controller.maxEmitPerTick()},
            {"isolated_atlas_residency_trace", m_traceResidency},
            {"atlas_placement_policy", bool(m_placementController)},
            {"policy_atlas_page_budget", m_placementPageLimit},
            {"overlay_width", m_overlay ? m_overlay->width() : 0},
            {"overlay_height", m_overlay ? m_overlay->height() : 0},
            {"device_pixel_ratio", m_window ? m_window->effectiveDevicePixelRatio() : 0},
            {"placement_pressure_tick_cohorts", placementPressureTicks},
            {"display_adopted", displayAdopted.size()},
            {"atlas_capacity_skipped", capacitySkipped.size()},
            {"atlas_duplicate_ids_skipped", duplicateSkipped.size()},
            {"atlas_allocation_failed", allocationFailed.size()},
            {"placement_failures", qint64(diagnostics.placementFailures)},
            {"adopted_without_resident_image_observations", adoptedNotResident},
            {"diagnostics_enabled", diagnostics.enabled},
            {"diagnostics_overflow", qint64(diagnostics.droppedFrames + diagnostics.droppedSubmissionObservations)},
            {"sample_overflow", qint64(m_state->overflow.load())}};
        QStringList errors;
#ifdef NICONEON_ATLAS_REASON_QA
        if (invalidRejection)
            errors.append(QStringLiteral("A terminal placement skip lacks a valid reason"));
#endif
        if (!m_window || !m_overlay || !m_player)
            errors.append(QStringLiteral("Application observer could not resolve window, overlay, or player"));
        if (!diagnostics.enabled || diagnostics.frames.size() < 10 || frames.size() < 10)
            errors.append(QStringLiteral("Missing actual renderer/frameSwapped samples"));
        if (m_traceResidency && std::none_of(diagnostics.submissions.cbegin(), diagnostics.submissions.cend(),
                                             [](const auto &event) { return event.atlasPageMask != 0; }))
            errors.append(QStringLiteral("Application observer did not capture any actual atlas GL submissions"));
        if (m_state->overflow.load() || diagnostics.droppedFrames || diagnostics.droppedSubmissionObservations)
            errors.append(QStringLiteral("Bounded observer capacity exceeded"));
        if (!m_player || m_player->positionMs() < 1000)
            errors.append(QStringLiteral("Video did not advance"));
        const int duration = qEnvironmentVariableIntValue("NICONEON_SYNTHETIC_DURATION_SEC");
        if (duration > 0 && totals.sourcePositionMs < qint64(duration) * 1000)
            errors.append(QStringLiteral("Source did not reach the end of the offered workload"));
        if (totals.admitted + totals.sourceQueueDropped + totals.discardedAtShutdown != totals.sourceEmitted)
            errors.append(QStringLiteral("Source emission/admission accounting does not close"));
        if (duration > 0 && totals.sourceEmitted + totals.sourceQosDropped + totals.sourceCoalesced !=
                                quint64(controller.totalComments()))
            errors.append(QStringLiteral("Offered/emitted/QoS accounting does not close"));
        constexpr bool exactAdmissionIds = requires { controller.profileAdmittedIds(); };
        QStringList admittedIds;
        quint64 admissionOverflow = 0;
        if constexpr (exactAdmissionIds) {
            admittedIds = controller.profileAdmittedIds();
            admissionOverflow = totals.admissionObserverOverflow;
            const QSet<QString> admitted(admittedIds.begin(), admittedIds.end());
            QSet<QString> submitted;
            for (const auto &event : diagnostics.submissions)
                submitted.insert(event.commentId);
            if (admissionOverflow || quint64(admittedIds.size()) != totals.admitted ||
                admitted.size() != admittedIds.size() || admitted.contains(QString{}))
                errors.append(
                    QStringLiteral("Missing, overflowing, or duplicate admission IDs in the no-seek workload"));
            if (m_placementController) {
                if (displayAdopted != submitted || adoptedNotResident ||
                    std::any_of(diagnostics.submissions.cbegin(), diagnostics.submissions.cend(),
                                [](const auto &event) { return event.atlasPageMask == 0; }))
                    errors.append(
                        QStringLiteral("A display-adopted ID lacked an atlas GL submission or lost residency"));
                if ((displayAdopted | capacitySkipped | duplicateSkipped) != admitted ||
                    displayAdopted.intersects(capacitySkipped) || displayAdopted.intersects(duplicateSkipped) ||
                    capacitySkipped.intersects(duplicateSkipped) || !duplicateSkipped.isEmpty() ||
                    diagnostics.placementFailures ||
                    placements.size() != displayAdopted.size() + capacitySkipped.size() + duplicateSkipped.size())
                    errors.append(QStringLiteral("Placement dispositions do not close the exact source-admission set"));
            } else if (admitted != submitted) {
                errors.append(QStringLiteral("Admitted IDs differ from first GL draw IDs"));
            }
        } else if (quint64(diagnostics.submissions.size()) != totals.admitted) {
            // The fixed historical baseline has a count-only observer.
            errors.append(QStringLiteral("Some admitted comments never reached a GL draw before shutdown"));
        }
        if (totals.rasterCountersAvailable && (totals.rasterFailed || totals.rasterExpired ||
                                               totals.pendingCommentsAtShutdown || totals.pendingRasterAtShutdown))
            errors.append(QStringLiteral("Raster failure, expiry, or unfinished work at shutdown"));
        const auto commentTimings = commentTimingJson(*controller.danmaku(), m_state->epoch);
        if (commentTimings["available"].toBool() &&
            (!commentTimings["enabled"].toBool() || commentTimings["overflow"].toInteger()))
            errors.append(QStringLiteral("Comment timing observer disabled or overflowed"));
        const auto mpvTrace = m_player ? m_player->takeDiagnostics() : MpvDiagnostics{};
        QJsonArray mpvSamples;
        for (const auto &sample : mpvTrace.samples)
            mpvSamples.append(QJsonObject{{"elapsed_ns", sample.startedAtNs - m_state->epoch},
                                          {"duration_ns", sample.elapsedNs},
                                          {"operation", QString::fromLatin1(sample.operation)}});
        if (!mpvTrace.enabled || mpvTrace.overflow)
            errors.append(QStringLiteral("mpv observer missing or overflowed"));
        const auto phases = m_phases ? m_phases->finish(m_state->epoch) : QJsonObject{};
        if (!phases.value("enabled").toBool() || phases.value("overflow").toInteger())
            errors.append(QStringLiteral("Frame phase observer missing or overflowed"));
        QJsonObject residency;
        if (residencyTrace)
            residency = atlasResidencyJson(diagnostics.frames, *residencyTrace, m_state->epoch, errors);
        QSaveFile file(m_output);
        QJsonObject profile{
            {"schema_version", 1},
            {"success", errors.isEmpty()},
            {"errors", QJsonArray::fromStringList(errors)},
            {"mode", m_placementController ? "normal_adaptive_qos_atlas_placement_experiment" : "normal_adaptive_qos"},
            {"timing", "steady-clock frameSwapped intervals; not physical scanout"},
            {"summary", summary},
            {"frame_samples", frames},
            {"heartbeat_samples", heartbeat},
            {"render_samples", renders},
            {"window_phases", phases},
            {"mpv_samples", mpvSamples},
            {"comment_timings", commentTimings},
            {"mpv_overflow", qint64(mpvTrace.overflow)},
            {"exact_admission_ids", exactAdmissionIds},
            {"admitted_ids", QJsonArray::fromStringList(admittedIds)},
            {"admission_observer_overflow", qint64(admissionOverflow)},
            {"atlas_placement_events", placements},
            {"submission_samples", submissions}};
        if (residencyTrace)
            profile["atlas_residency_trace"] = residency;
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_traceRejections)
            profile["atlas_rejection_reasons_schema"] = 1;
        if (m_traceRejections)
            profile["atlas_backing_update"] = m_backingFootprint ? "footprint" : m_backingDelta ? "delta" : "full";
        if (m_freeRectangles) {
            profile["atlas_allocator"] = "free_rectangles";
            QJsonArray samples;
            QSet<quint64> writtenSyncs;
            for (const auto &frame : diagnostics.frames) {
                if (writtenSyncs.contains(frame.frameSequence) ||
                    (!frame.freeRectTests && !frame.freeRectWorkStops && !frame.freeRectRectangleStops))
                    continue;
                writtenSyncs.insert(frame.frameSequence);
                samples.append(QJsonObject{{"frame_sequence", qint64(frame.frameSequence)},
                                           {"work_tests", frame.freeRectTests},
                                           {"scratch_rectangles_peak", frame.freeRectPeak},
                                           {"rectangle_limit_stops", frame.freeRectRectangleStops},
                                           {"work_limit_stops", frame.freeRectWorkStops},
                                           {"inactive_mappings_cleared", frame.inactiveMappingsCleared}});
            }
            profile["free_rectangle_sync_samples"] = samples;
        }
#endif
        const QJsonDocument document(profile);
        const bool written = file.open(QIODevice::WriteOnly) && file.write(document.toJson()) >= 0 && file.commit();
        return written && errors.isEmpty();
    }

  private:
    static constexpr qsizetype capacity = 32768;
    QString m_output;
    bool m_traceResidency;
    QPointer<DanmakuController> m_placementController;
    int m_placementPageLimit;
#ifdef NICONEON_ATLAS_REASON_QA
    const bool m_traceRejections = qEnvironmentVariableIntValue("NICONEON_APP_ATLAS_REJECTION_REASONS") == 1;
    const bool m_freeRectangles = qEnvironmentVariableIntValue("NICONEON_APP_ATLAS_FREE_RECTS") == 1;
    const bool m_backingDelta = qEnvironmentVariableIntValue("NICONEON_APP_ATLAS_BACKING_DELTA") == 1;
    const bool m_backingFootprint = qEnvironmentVariableIntValue("NICONEON_APP_ATLAS_BACKING_FOOTPRINT") == 1;
    static QString rejectionName(DanmakuAtlasPlacementPolicy::RejectReason reason) {
        using Reason = DanmakuAtlasPlacementPolicy::RejectReason;
        switch (reason) {
        case Reason::OversizeTile:
            return QStringLiteral("oversize_tile");
        case Reason::AreaLimit:
            return QStringLiteral("area_limit");
        case Reason::ShelfGeometry:
            return QStringLiteral("shelf_geometry");
        case Reason::RecoveryExhausted:
            return QStringLiteral("recovery_exhausted");
        case Reason::FreeGeometry:
            return QStringLiteral("free_geometry");
        case Reason::RectangleLimit:
            return QStringLiteral("rectangle_limit");
        case Reason::WorkLimit:
            return QStringLiteral("work_limit");
        case Reason::InvalidTiles:
            return QStringLiteral("invalid_tiles");
        }
        Q_UNREACHABLE_RETURN(QString{});
    }
#endif
    QPointer<QQuickWindow> m_window;
    QPointer<DanmakuRenderNodeItem> m_overlay;
    QPointer<MpvItem> m_player;
    QMetaObject::Connection m_connection;
    QTimer m_timer;
    std::unique_ptr<FramePhases> m_phases;
    struct SharedSamples {
        std::mutex mutex;
        qint64 epoch = 0;
        bool stopped = false;
        std::atomic<quint64> overflow = 0;
        QVector<qint64> frames;
    };
    std::shared_ptr<SharedSamples> m_state = std::make_shared<SharedSamples>();
    QVector<QPair<qint64, qint64>> m_heartbeats;
};
} // namespace niconeon::perf

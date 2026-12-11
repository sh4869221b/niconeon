#pragma once

#include <QtGlobal>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>

struct MailboxPhaseTimings {
    using Clock = std::chrono::steady_clock;
    static constexpr qint64 BinNs = 250000;
    static constexpr int LastBin = 1024;
    enum Metric { GuiAppend, GuiFrame, GuiFallback, GuiReply, QtSync, OverlaySync, QtRender, OverlayRender, AtlasUpload,
                  OverlayOtherCpu, SnapshotTake, AtlasPlacement, AtlasRepack, AtlasClear, AtlasCopy, OverlaySyncOther,
                  Count };
    enum Phase { Startup, Feed, Drain, PhaseCount };

    struct SyncParts {
        qint64 snapshotNs = 0, residencyNs = 0, repackNs = 0;
        qint64 normalFillNs = 0, normalCopyNs = 0, repackFillNs = 0, repackCopyNs = 0;
        quint64 clearBytes = 0, copyBytes = 0, repackAttempts = 0, repackSuccesses = 0, repackCommits = 0;
        bool repacking = false;
    };

    struct SlowSync {
        qint64 totalNs, snapshotNs, placementNs, repackNs, clearNs, copyNs, otherNs;
        quint64 repackAttempts, repackSuccesses, repackCommits;
    };

    class Scope {
      public:
        explicit Scope(qint64 *total) : m_total(total), m_start(total ? Clock::now() : Clock::time_point{}) {}
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;
        ~Scope() {
            if (m_total)
                *m_total += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - m_start).count();
        }

      private:
        qint64 *m_total;
        Clock::time_point m_start;
    };

    struct Series {
        std::array<std::atomic<quint64>, LastBin + 1> histogram{};
        std::atomic<quint64> sumNs{0};
        std::atomic<qint64> maxNs{0};

        void add(qint64 ns) {
            if (ns < 0)
                return;
            histogram[std::min(ns / BinNs + (ns % BinNs != 0), qint64(LastBin))].fetch_add(1, std::memory_order_relaxed);
            sumNs.fetch_add(ns, std::memory_order_relaxed);
            auto previous = maxNs.load(std::memory_order_relaxed);
            while (ns > previous && !maxNs.compare_exchange_weak(previous, ns, std::memory_order_relaxed)) {
            }
        }
    };

    void add(Metric metric, Phase samplePhase, Clock::time_point started) {
        stats[samplePhase][metric].add(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started).count());
    }

    void recordSync(Phase samplePhase, Clock::time_point started, const SyncParts &parts) {
        const auto total = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started).count();
        const auto placement = parts.residencyNs - parts.repackNs - parts.normalFillNs - parts.normalCopyNs;
        const auto repack = parts.repackNs - parts.repackFillNs - parts.repackCopyNs;
        const auto other = total - parts.snapshotNs - parts.residencyNs;
        auto &phaseStats = stats[samplePhase];
        phaseStats[OverlaySync].add(total);
        if (placement < 0 || repack < 0 || other < 0) {
            invalidSyncParts[samplePhase].fetch_add(1, std::memory_order_relaxed);
            return;
        }
        phaseStats[SnapshotTake].add(parts.snapshotNs);
        phaseStats[AtlasPlacement].add(placement);
        phaseStats[AtlasRepack].add(repack);
        phaseStats[AtlasClear].add(parts.normalFillNs + parts.repackFillNs);
        phaseStats[AtlasCopy].add(parts.normalCopyNs + parts.repackCopyNs);
        phaseStats[OverlaySyncOther].add(other);
        atlasSyncClearBytes[samplePhase].fetch_add(parts.clearBytes, std::memory_order_relaxed);
        atlasSyncCopyBytes[samplePhase].fetch_add(parts.copyBytes, std::memory_order_relaxed);
        atlasSyncRepackAttempts[samplePhase].fetch_add(parts.repackAttempts, std::memory_order_relaxed);
        atlasSyncRepackSuccesses[samplePhase].fetch_add(parts.repackSuccesses, std::memory_order_relaxed);
        atlasSyncRepackCommits[samplePhase].fetch_add(parts.repackCommits, std::memory_order_relaxed);
        if (samplePhase == Feed && total >= 40'000'000) {
            const auto index = slowSyncCount.load(std::memory_order_relaxed);
            if (index < qsizetype(slowSyncs.size())) {
                slowSyncs[index] = {total, parts.snapshotNs, placement, repack, parts.normalFillNs + parts.repackFillNs,
                                    parts.normalCopyNs + parts.repackCopyNs, other,
                                    parts.repackAttempts, parts.repackSuccesses, parts.repackCommits};
                slowSyncCount.store(index + 1, std::memory_order_release);
            } else {
                slowSyncOverflow.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    std::array<std::array<Series, Count>, PhaseCount> stats;
    std::array<std::atomic<quint64>, PhaseCount> atlasUploadBytes{};
    std::array<std::atomic<quint64>, PhaseCount> atlasSyncClearBytes{}, atlasSyncCopyBytes{};
    std::array<std::atomic<quint64>, PhaseCount> atlasSyncRepackAttempts{}, atlasSyncRepackSuccesses{}, invalidSyncParts{};
    std::array<std::atomic<quint64>, PhaseCount> atlasSyncRepackCommits{};
    bool coalesceAtlasRebuilds = false;
    std::array<SlowSync, 512> slowSyncs{}; // Render owner writes each slot once, then publishes its count.
    std::atomic<qsizetype> slowSyncCount{0};
    std::atomic<quint64> slowSyncOverflow{0};
    std::atomic<Phase> phase{Startup};
};

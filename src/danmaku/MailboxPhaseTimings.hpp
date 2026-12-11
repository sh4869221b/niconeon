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
                  OverlayOtherCpu, Count };
    enum Phase { Startup, Feed, Drain, PhaseCount };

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

    std::array<std::array<Series, Count>, PhaseCount> stats;
    std::array<std::atomic<quint64>, PhaseCount> atlasUploadBytes{};
    std::atomic<Phase> phase{Startup};
};

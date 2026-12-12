// Post-capture only. Detect each landmark independently of clocks, pilot, and packet boundaries.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace anchors {
using Frames = std::vector<std::array<std::int16_t, 2>>;
constexpr int period = 48, chips = 63, length = period * chips;
struct Match {
    int ordinal;
    double correlation;
};

inline std::vector<Match> locate(const Frames &pcm, unsigned channel) {
    std::array<int, chips> signs{};
    unsigned state = 63;
    for (int &sign : signs) {
        sign = (state & 1) ? 1 : -1;
        state = (state >> 1) | (((state ^ (state >> 1)) & 1) << 5);
    }
    std::array<double, length> wave{};
    double norm = 0;
    for (int i = 0; i < length; ++i) {
        const int phase = (i + 12) % period;
        wave[i] = signs[i / period] * (4 * std::min(phase, period - phase) - period);
        norm += wave[i] * wave[i];
    }
    std::vector<Match> found;
    const int last = static_cast<int>(pcm.size()) - length;
    unsigned refinements = 0;
    for (int start = 0; start <= last; start += 4) {
        double dot = 0, energy = 0;
        for (int j = 0; j < chips; ++j) {
            const int k = start + j * period;
            const double d = pcm[k + 12][channel] - pcm[k + 36][channel];
            dot += d * signs[j];
            energy += d * d;
        }
        if (dot < 100 * chips || dot * dot < 0.64 * chips * energy)
            continue;
        if (++refinements > 256)
            throw std::runtime_error("excess landmark candidates");
        Match best{-1, 0};
        for (int k = std::max(0, start - 12); k <= std::min(last, start + 12); ++k) {
            dot = energy = 0;
            for (int j = 0; j < length; ++j) {
                const double value = pcm[k + j][channel];
                dot += value * wave[j];
                energy += value * value;
            }
            if (energy > 0) {
                const auto score = dot / std::sqrt(norm * energy);
                if (score > best.correlation)
                    best = {k, score};
            }
        }
        if (best.correlation < 0.90)
            continue;
        if (!found.empty() && best.ordinal - found.back().ordinal <= 96) {
            if (best.correlation > found.back().correlation)
                found.back() = best;
        } else {
            found.push_back(best);
        }
    }
    return found;
}

inline void write(const std::filesystem::path &root, const Frames &pcm) {
    std::ofstream out(root / "anchors.json");
    out << std::setprecision(12) << "{\"frames\":" << pcm.size() << ",\"channels\":[";
    for (unsigned channel = 0; channel < 2; ++channel) {
        const auto hits = locate(pcm, channel);
        out << (channel ? "," : "") << "{\"markers\":[";
        for (size_t i = 0; i < hits.size(); ++i)
            out << (i ? "," : "") << "{\"ordinal\":" << hits[i].ordinal << ",\"correlation\":" << hits[i].correlation
                << '}';
        out << "],\"steps\":[";
        // Center 80 ms of each 160 ms block. No search for a better level or time.
        if (hits.size() == 3) {
            constexpr int count = 80 * period;
            for (int block = 0; block < 6; ++block) {
                const int first = hits.back().ordinal + (8100 + block * 320 + 40 - 10800) * period;
                if (first < 0 || first + count > static_cast<int>(pcm.size()))
                    break;
                double s = 0, c = 0, sq = 0;
                for (int j = 0; j < count; ++j) {
                    const double value = pcm[first + j][channel] / 32768.0;
                    const double angle = 2 * std::numbers::pi * 400 * j / 48000;
                    s += value * std::sin(angle);
                    c += value * std::cos(angle);
                    sq += value * value;
                }
                out << (block ? "," : "") << "{\"first\":" << first
                    << ",\"fundamental\":" << 2 * std::hypot(c, s) / count << ",\"rms\":" << std::sqrt(sq / count)
                    << '}';
            }
        }
        out << "]}";
    }
    out << "]}\n";
    out.close();
    if (!out)
        throw std::runtime_error("landmark receipt failed");
}
} // namespace anchors

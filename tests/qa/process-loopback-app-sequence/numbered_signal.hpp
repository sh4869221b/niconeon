// Decode the fixed synthetic stimulus after capture. Raw PCM stays in bounded RAM.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <vector>

class NumberedSignal {
  public:
    explicit NumberedSignal(unsigned limit) : m_limit(limit) {
        m_frames.reserve(limit);
    }

    bool add(const BYTE *data, unsigned frames, bool silent) {
        if (m_frames.size() + frames > m_limit)
            return false;
        const auto *pcm = reinterpret_cast<const std::int16_t *>(data);
        for (auto i = 0u; i < frames; ++i)
            m_frames.push_back(silent ? Frame{} : Frame{pcm[i * 2], pcm[i * 2 + 1]});
        return true;
    }

    void write(const std::filesystem::path &root) const {
        std::ofstream out(root / "numbered-signal.json");
        out << "{\"version\":1,\"captured_frames\":" << m_frames.size() << ",\"channels\":[";
        const auto deadline = GetTickCount64() + 2000;
        try {
            for (unsigned channel = 0; channel < 2; ++channel) {
                if (channel)
                    out << ',';
                writeChannel(out, channel, deadline);
            }
            out << "],\"analysis_complete\":true}\n";
        } catch (...) {
            // A partial JSON record is deliberately unusable as a content receipt.
            out.close();
            throw;
        }
        out.close();
        if (!out)
            throw std::runtime_error("could not save numbered-signal observations");
    }

  private:
    static constexpr unsigned rate = 48000;
    static constexpr unsigned ms = 48;
    static constexpr unsigned window = 10 * ms;
    static constexpr unsigned slot = 20 * ms;
    using Frame = std::array<std::int16_t, 2>;
    using Basis = std::array<std::array<double, window>, 2>;

    static Basis coefficients(unsigned frequency) {
        Basis basis{};
        for (unsigned i = 0; i < window; ++i) {
            const auto angle = 2 * std::numbers::pi * frequency * i / rate;
            basis[0][i] = std::cos(angle);
            basis[1][i] = std::sin(angle);
        }
        return basis;
    }

    static const std::array<std::array<Basis, 10>, 3> &table() {
        static const auto result = [] {
            std::array<std::array<Basis, 10>, 3> bands{};
            constexpr std::array base{500u, 1800u, 3100u};
            for (unsigned band = 0; band < bands.size(); ++band) {
                for (unsigned digit = 0; digit < bands[band].size(); ++digit)
                    bands[band][digit] = coefficients(base[band] + 100 * digit);
            }
            return bands;
        }();
        return result;
    }

    double strength(unsigned first, unsigned channel, const Basis &basis) const {
        double c = 0, s = 0;
        for (unsigned index = 0; index < window; ++index) {
            const double sample = m_frames[first + index][channel] / 32768.0;
            c += sample * basis[0][index];
            s += sample * basis[1][index];
        }
        return 2 * std::hypot(c, s) / window;
    }

    int label(unsigned first, unsigned channel) const {
        double squares = 0;
        for (unsigned index = 0; index < window; ++index) {
            const double sample = m_frames[first + index][channel] / 32768.0;
            squares += sample * sample;
        }
        if (std::sqrt(squares / window) < 0.01)
            return -1;

        int symbol = 0;
        for (const auto &band : table()) {
            double peak = 0, runnerUp = 0;
            int selected = 0;
            for (unsigned digit = 0; digit < band.size(); ++digit) {
                const double amplitude = strength(first, channel, band[digit]);
                if (amplitude > peak) {
                    runnerUp = peak;
                    peak = amplitude;
                    selected = static_cast<int>(digit);
                } else {
                    runnerUp = (std::max)(runnerUp, amplitude);
                }
            }
            if (peak < 0.025 || peak < 2.5 * runnerUp)
                return -2;
            symbol = 10 * symbol + selected;
        }
        return symbol;
    }

    static void checkDeadline(ULONGLONG deadline) {
        if (GetTickCount64() >= deadline)
            throw std::runtime_error("numbered content analysis deadline expired");
    }

    void writeChannel(std::ostream &out, unsigned channel, ULONGLONG deadline) const {
        const auto pilot = coefficients(400);
        std::array<double, 7000> levels{};
        unsigned count = 0;
        for (unsigned first = 0; first + window <= m_frames.size() && count < levels.size(); first += ms) {
            checkDeadline(deadline);
            levels[count++] = strength(first, channel, pilot);
        }
        const auto threshold = (std::max)(0.035, *std::max_element(levels.begin(), levels.end()) * 0.5);
        unsigned start = 0;
        unsigned hits = 0;
        bool ended = false;
        bool ambiguous = false;
        for (unsigned index = 0; index < count; ++index) {
            if (levels[index] >= threshold) {
                if (ended) {
                    ambiguous = true;
                    break;
                }
                if (!hits)
                    start = index;
                ++hits;
            } else if (hits) {
                ended = true;
            }
        }
        const bool found = !ambiguous && hits >= 180 && hits <= 220;
        const unsigned origin = found ? start * ms + window / 2 + (hits + 200) * ms / 2 : 0;
        out << "{\"origin_frame\":" << origin << ",\"pilot_windows\":" << hits << ",\"slots\":[";
        if (found) {
            for (unsigned index = 0; index < 200 && origin + (index + 1) * slot <= m_frames.size(); ++index) {
                checkDeadline(deadline);
                if (index)
                    out << ',';
                out << label(origin + index * slot + (slot - window) / 2, channel);
            }
        }
        out << "]}";
    }

    unsigned m_limit;
    std::vector<Frame> m_frames;
};

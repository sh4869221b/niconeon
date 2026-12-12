// Decode the fixed synthetic stimulus after capture. Raw PCM stays in bounded RAM.
#pragma once
#ifdef NICONEON_AUDIO_CLOCK
#include "../process-loopback-clock/anchors.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numbers>
#include <stdexcept>
#include <utility>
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

    void write(const std::filesystem::path &root, bool fault = false) const {
        std::ofstream out(root / "numbered-signal.json");
        out << "{\"version\":1,\"captured_frames\":" << m_frames.size() << ",\"channels\":[";
        const auto deadline = GetTickCount64() + 2000;
        std::array<Pilot, 2> pilots{};
        try {
            for (unsigned channel = 0; channel < 2; ++channel) {
                if (channel)
                    out << ',';
                pilots[channel] = writeChannel(out, channel, deadline);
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
        writeCalibration(root, pilots, fault);
#ifdef NICONEON_AUDIO_CLOCK
        anchors::write(root, m_frames);
#endif
    }

  private:
    static constexpr unsigned rate = 48000;
    static constexpr unsigned ms = 48;
    static constexpr unsigned window = 10 * ms;
    static constexpr unsigned slot = 20 * ms;
    using Frame = std::array<std::int16_t, 2>;
    using Basis = std::array<std::array<double, window>, 2>;
    static constexpr std::array bandBase{500u, 1800u, 3100u};
    struct Pilot {
        unsigned origin = 0;
        unsigned firstWindow = 0;
        unsigned windows = 0;
        double peak = 0;
        double threshold = 0;
        bool ambiguous = false;
    };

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
            for (unsigned band = 0; band < bands.size(); ++band) {
                for (unsigned digit = 0; digit < bands[band].size(); ++digit)
                    bands[band][digit] = coefficients(bandBase[band] + 100 * digit);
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

    Pilot writeChannel(std::ostream &out, unsigned channel, ULONGLONG deadline) const {
        const auto pilot = coefficients(400);
        std::array<double, 7000> levels{};
        unsigned count = 0;
        for (unsigned first = 0; first + window <= m_frames.size() && count < levels.size(); first += ms) {
            checkDeadline(deadline);
            levels[count++] = strength(first, channel, pilot);
        }
        const auto peak = *std::max_element(levels.begin(), levels.end());
        const auto threshold = (std::max)(0.035, peak * 0.5);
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
        return {origin, start, hits, peak, threshold, ambiguous};
    }

    double rms(unsigned first, unsigned channel) const {
        double squares = 0;
        for (unsigned i = 0; i < window; ++i) {
            const double sample = m_frames[first + i][channel] / 32768.0;
            squares += sample * sample;
        }
        return std::sqrt(squares / window);
    }

    static unsigned expectedSymbol(unsigned index, bool fault) {
        constexpr std::array trailer{943u, 879u, 965u, 827u};
        if (index >= 180)
            return trailer[index - 180];
        return fault && index >= 99 && index <= 140 ? index + 1 : index;
    }

    void writeSlot(std::ostream &out, unsigned channel, unsigned origin, unsigned index, bool fault) const {
        constexpr std::array offsets{-10, -6, -4, -2, 0, 2, 4, 6, 10};
        const auto symbol = expectedSymbol(index, fault);
        const std::array digits{symbol / 100, symbol / 10 % 10, symbol % 10};
        out << "{\"slot\":" << index << ",\"expected_symbol\":" << symbol << ",\"offsets\":[";
        bool firstOffset = true;
        for (const auto offset : offsets) {
            if (!std::exchange(firstOffset, false))
                out << ',';
            const auto start = static_cast<std::int64_t>(origin) + index * slot + (slot - window) / 2 +
                               offset * static_cast<int>(ms);
            out << "{\"offset_ms\":" << offset;
            if (!origin || start < 0 || static_cast<std::size_t>(start) + window > m_frames.size()) {
                out << ",\"available\":false}";
                continue;
            }
            const auto first = static_cast<unsigned>(start);
            out << ",\"available\":true,\"rms\":" << rms(first, channel) << ",\"bands\":[";
            for (unsigned band = 0; band < bandBase.size(); ++band) {
                if (band)
                    out << ',';
                std::array<double, 10> magnitudes{};
                std::array<unsigned, 10> order{};
                for (unsigned digit = 0; digit < order.size(); ++digit) {
                    order[digit] = digit;
                    magnitudes[digit] = strength(first, channel, table()[band][digit]);
                }
                std::stable_sort(order.begin(), order.end(),
                                 [&](unsigned a, unsigned b) { return magnitudes[a] > magnitudes[b]; });
                const auto hz = [&](unsigned digit) { return bandBase[band] + 100 * digit; };
                const auto peak = magnitudes[order[0]];
                const auto next = magnitudes[order[1]];
                out << "{\"peak_hz\":" << hz(order[0]) << ",\"peak\":" << peak
                    << ",\"runner_up_hz\":" << hz(order[1]) << ",\"runner_up\":" << next
                    << ",\"expected_hz\":" << hz(digits[band]) << ",\"expected_magnitude\":" << magnitudes[digits[band]]
                    << ",\"peak_to_runner_up\":";
                if (next > 0)
                    out << peak / next;
                else
                    out << "null";
                out << '}';
            }
            out << "]}";
        }
        out << "]}";
    }

    void writeCalibration(const std::filesystem::path &root, const std::array<Pilot, 2> &pilots,
                          bool fault) const {
        constexpr std::array calibration{0u, 1u, 9u, 55u, 98u, 99u, 100u, 140u, 141u, 142u, 179u, 180u, 181u, 182u, 183u};
        constexpr std::array holdout{17u, 72u, 101u, 143u, 157u, 172u};
        std::ofstream out(root / "numbered-calibration.json");
        out << std::setprecision(9) << "{\"version\":1,\"stimulus\":\"" << (fault ? "fault" : "clean")
            << "\",\"window_frames\":" << window << ",\"channels\":[";
        for (unsigned channel = 0; channel < pilots.size(); ++channel) {
            if (channel)
                out << ',';
            const auto &pilot = pilots[channel];
            out << "{\"channel\":" << channel << ",\"pilot\":{\"origin_frame\":" << pilot.origin
                << ",\"first_window_frame\":" << pilot.firstWindow * ms << ",\"windows\":" << pilot.windows
                << ",\"ambiguous\":" << (pilot.ambiguous ? "true" : "false")
                << ",\"peak_400hz\":" << pilot.peak << ",\"scan_threshold\":" << pilot.threshold
                << ",\"center_rms\":";
            if (pilot.origin) {
                const auto first = (pilot.firstWindow + pilot.windows / 2) * ms;
                out << rms(first, channel);
            } else {
                out << "null";
            }
            out << '}';
            const auto writeGroup = [&](const char *name, const auto &indices) {
                out << ",\"" << name << "\":[";
                bool first = true;
                for (const auto index : indices) {
                    if (!std::exchange(first, false))
                        out << ',';
                    writeSlot(out, channel, pilot.origin, index, fault);
                }
                out << ']';
            };
            writeGroup("calibration", calibration);
            writeGroup("holdout", holdout);
            out << '}';
        }
        out << "]}\n";
        out.close();
        // This optional diagnostic never upgrades or invalidates the original
        // numbered-signal receipt.
    }

    unsigned m_limit;
    std::vector<Frame> m_frames;
};

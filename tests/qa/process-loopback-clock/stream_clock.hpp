// SDK-only QA. Called by the owning stream thread outside GetBuffer / ReleaseBuffer.
#pragma once
#include <audioclient.h>
#include <windows.h>
#include <wrl.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

class StreamClock {
  public:
    explicit StreamClock(IAudioClient &client) {
        m_rows.reserve(8192);
        m_service = client.GetService(IID_PPV_ARGS(m_clock.GetAddressOf()));
        if (m_service == S_OK && m_clock)
            m_frequencyStatus = m_clock->GetFrequency(&m_frequency);
    }

    void observe(UINT64 frames, UINT32 padding = 0) {
        if (m_rows.size() >= 8192) {
            m_overflow = true;
            return;
        }
        Row row{};
        row.count = frames;
        row.padding = padding;
        row.status = m_service == S_OK && m_clock ? m_clock->GetPosition(&row.position, &row.qpc) : E_NOINTERFACE;
        m_rows.push_back(row);
    }

    // Read only this dedicated render stream. Never read or change endpoint levels.
    void levels(IAudioClient &client, unsigned point) {
        Microsoft::WRL::ComPtr<IAudioStreamVolume> volume;
        auto &probe = m_levels[point];
        probe.status = client.GetService(IID_PPV_ARGS(volume.GetAddressOf()));
        if (probe.status == S_OK && volume)
            probe.status = volume->GetAllVolumes(2, probe.channels);
    }

    void write(const std::filesystem::path &root, bool render, UINT32 bufferFrames = 0) const {
        std::ofstream file(root / (render ? "render-clock.json" : "capture-clock.json"));
        file << "{\"role\":\"" << (render ? "render" : "virtual_capture") << "\",\"pid\":" << GetCurrentProcessId()
             << ",\"service_hr\":" << m_service << ",\"frequency_hr\":" << m_frequencyStatus
             << ",\"frequency\":" << m_frequency << ",\"buffer_frames\":" << bufferFrames << ",\"stream_levels\":[";
        if (render) {
            for (unsigned i = 0; i < 2; ++i) {
                const auto &probe = m_levels[i];
                file << (i ? "," : "") << "{\"hr\":" << probe.status;
                if (probe.status == S_OK)
                    file << ",\"channels\":[" << probe.channels[0] << ',' << probe.channels[1] << ']';
                file << '}';
            }
        }
        file << "],\"overflow\":" << (m_overflow ? "true" : "false") << ",\"samples\":[";
        bool first = true;
        for (const auto &row : m_rows) {
            if (!first)
                file << ',';
            first = false;
            file << "{\"hr\":" << row.status << ",\"position\":" << row.position << ",\"qpc_100ns\":" << row.qpc
                 << (render ? ",\"sent\":" : ",\"drained\":") << row.count;
            if (render)
                file << ",\"padding\":" << row.padding;
            file << '}';
        }
        file << "]}\n";
        file.close();
        if (!file)
            throw std::runtime_error("writing stream clock receipts failed");
    }

  private:
    struct Gain {
        HRESULT status = E_FAIL;
        float channels[2]{};
    } m_levels[2];
    struct Row {
        UINT64 count, position, qpc;
        UINT32 padding;
        HRESULT status;
    };
    Microsoft::WRL::ComPtr<IAudioClock> m_clock;
    UINT64 m_frequency = 0;
    HRESULT m_service = E_FAIL;
    HRESULT m_frequencyStatus = E_FAIL;
    bool m_overflow = false;
    std::vector<Row> m_rows;
};

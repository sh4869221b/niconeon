// Opt-in, read-only observation of the single session of the launched QA child.
#pragma once

#include <windows.h>
#include <audiopolicy.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl.h>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <utility>

class SessionEvidence {
  public:
    SessionEvidence(HANDLE process, DWORD pid) : m_state(std::make_shared<State>()) {
        auto state = m_state;
        state->pid = pid;
        state->epoch = GetTickCount64();
        state->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        state->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const HANDLE self = GetCurrentProcess();
        if (!state->stop || !state->done ||
            !DuplicateHandle(self, process, self, &state->process, SYNCHRONIZE, FALSE, 0))
            return;
        try {
            std::thread([state] { run(*state); }).detach();
            m_started = true;
        } catch (...) {
            // A failed diagnostic setup is an unavailable reading.
        }
    }

    ~SessionEvidence() {
        if (m_state->stop)
            SetEvent(m_state->stop);
    }

    void write(const std::filesystem::path &root) const {
        const auto &state = *m_state;
        if (state.stop)
            SetEvent(state.stop);
        const bool ready = m_started && WaitForSingleObject(state.done, 125) == WAIT_OBJECT_0;
        std::ofstream out(root / "session-evidence.json");
        out << "{\"version\":1,\"scope\":\"child_only_default_multimedia_render_session\",\"child_pid\":"
            << state.pid << ",\"player_volume\":null,\"player_muted\":null,"
            << "\"player_reason\":\"pinned_executable_exposes_neither_property\",\"observer\":\""
            << (ready ? "finished" : m_started ? "deadline" : "unavailable") << "\",\"samples\":[";
        if (ready) {
            for (unsigned i = 0; i < state.count; ++i) {
                const auto &sample = state.samples[i];
                if (i)
                    out << ',';
                out << "{\"at_ms\":" << sample.atMs << ",\"qpc_begin\":" << sample.begin
                    << ",\"qpc_end\":" << sample.end << ",\"status\":\"" << sample.status
                    << "\",\"hresult\":" << sample.result << ",\"session_gain\":";
                if (sample.volumeAvailable)
                    out << sample.volume;
                else
                    out << "null";
                out << ",\"session_muted\":";
                if (sample.muteAvailable)
                    out << (sample.muted ? "true" : "false");
                else
                    out << "null";
                out << '}';
            }
        }
        out << "]}\n";
    }

  private:
    struct Sample {
        ULONGLONG atMs = 0;
        LONGLONG begin = 0;
        LONGLONG end = 0;
        const char *status = "unavailable";
        HRESULT result = S_OK;
        float volume = 0;
        bool volumeAvailable = false;
        bool muted = false;
        bool muteAvailable = false;
    };
    struct State {
        HANDLE process = nullptr;
        HANDLE stop = nullptr;
        HANDLE done = nullptr;
        DWORD pid = 0;
        ULONGLONG epoch = 0;
        std::array<Sample, 7> samples{};
        unsigned count = 0;

        ~State() {
            if (process)
                CloseHandle(process);
            if (stop)
                CloseHandle(stop);
            if (done)
                CloseHandle(done);
        }
    };

    static bool step(Sample &sample, HRESULT hr, const char *stage) {
        if (SUCCEEDED(hr))
            return true;
        sample.status = stage;
        sample.result = hr;
        return false;
    }

    static bool active(const State &state) {
        return WaitForSingleObject(state.process, 0) == WAIT_TIMEOUT;
    }

    static void read(State &state, Sample &sample) {
        using Microsoft::WRL::ComPtr;
        ComPtr<IMMDeviceEnumerator> devices;
        if (!step(sample, CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           IID_PPV_ARGS(devices.GetAddressOf())), "device_enumerator"))
            return;
        ComPtr<IMMDevice> endpoint;
        if (!step(sample, devices->GetDefaultAudioEndpoint(eRender, eMultimedia, endpoint.GetAddressOf()),
                  "default_render_unavailable"))
            return;
        ComPtr<IAudioSessionManager2> manager;
        if (!step(sample, endpoint->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                            reinterpret_cast<void **>(manager.GetAddressOf())), "session_manager"))
            return;
        ComPtr<IAudioSessionEnumerator> sessions;
        if (!step(sample, manager->GetSessionEnumerator(sessions.GetAddressOf()), "session_enumerator"))
            return;
        int count = 0;
        if (!step(sample, sessions->GetCount(&count), "session_count"))
            return;
        if (count < 0 || count > 128) {
            sample.status = "session_count_limit";
            return;
        }
        ComPtr<IAudioSessionControl2> match;
        for (int i = 0; i < count; ++i) {
            ComPtr<IAudioSessionControl> control;
            ComPtr<IAudioSessionControl2> identity;
            if (!step(sample, sessions->GetSession(i, control.GetAddressOf()), "identity_scan_incomplete") ||
                !step(sample, control.As(&identity), "identity_scan_incomplete"))
                return;
            // The only field read on another session is the owner PID.
            DWORD pid = 0;
            const HRESULT hr = identity->GetProcessId(&pid);
            if (!step(sample, hr, "identity_scan_incomplete"))
                return;
            if (pid != state.pid)
                continue;
            if (hr != S_OK || match) {
                sample.status = "ambiguous_target_session";
                sample.result = hr;
                return;
            }
            match = std::move(identity);
        }
        if (!match || !active(state)) {
            sample.status = match ? "child_exited" : "no_target_session";
            return;
        }
        AudioSessionState sessionState{};
        if (!step(sample, match->GetState(&sessionState), "target_session_state"))
            return;
        if (sessionState != AudioSessionStateActive) {
            sample.status = "target_session_inactive";
            return;
        }
        ComPtr<ISimpleAudioVolume> volume;
        if (!step(sample, match.As(&volume), "target_session_volume_interface"))
            return;
        DWORD pid = 0;
        if (match->GetProcessId(&pid) != S_OK || pid != state.pid || !active(state)) {
            sample.status = "target_identity_changed";
            return;
        }
        const auto level = volume->GetMasterVolume(&sample.volume);
        BOOL mute = FALSE;
        const auto muted = volume->GetMute(&mute);
        if (!active(state)) {
            sample.status = "child_exited";
            return;
        }
        sample.volumeAvailable = level == S_OK && std::isfinite(sample.volume) && sample.volume >= 0 && sample.volume <= 1;
        sample.muteAvailable = muted == S_OK;
        sample.muted = mute != FALSE;
        sample.status = sample.volumeAvailable && sample.muteAvailable ? "target_session_read" : "target_session_partial";
        sample.result = FAILED(level) ? level : muted;
    }

    static LONGLONG nowQpc() {
        LARGE_INTEGER now{};
        return QueryPerformanceCounter(&now) ? now.QuadPart : 0;
    }

    static void run(State &state) {
        const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(initialized)) {
            constexpr std::array schedule{400u, 1200u, 2500u, 4000u, 6000u, 9000u, 12000u};
            for (const auto target : schedule) {
                const auto elapsed = GetTickCount64() - state.epoch;
                const auto wait = elapsed < target ? static_cast<DWORD>(target - elapsed) : 0;
                if (WaitForSingleObject(state.stop, wait) != WAIT_TIMEOUT || !active(state))
                    break;
                auto &sample = state.samples[state.count++];
                sample.atMs = GetTickCount64() - state.epoch;
                sample.begin = nowQpc();
                read(state, sample);
                sample.end = nowQpc();
            }
            CoUninitialize();
        } else {
            auto &sample = state.samples[state.count++];
            sample.status = "com_unavailable";
            sample.result = initialized;
        }
        SetEvent(state.done);
    }

    // If a COM call stalls the observer may outlive the bounded wait; its
    // distinct pinned handles/state remain owned by the worker until exit.
    std::shared_ptr<State> m_state;
    bool m_started = false;
};

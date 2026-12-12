// QA process-tree loopback. No PCM is persisted.
#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <wrl.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(NICONEON_AUDIO_REFERENCE) || defined(NICONEON_AUDIO_NUMBERED)
#include "../process-loopback-reference/job_trace.hpp"
#endif
#ifdef NICONEON_AUDIO_NUMBERED
#include "../process-loopback-app-sequence/numbered_signal.hpp"
#ifdef NICONEON_AUDIO_CLOCK
#include "../process-loopback-clock/stream_clock.hpp"
#else
#include "../process-loopback-app-sequence/session_evidence.hpp"
#endif
#endif

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
namespace {
constexpr unsigned sampleRate = 48000;
constexpr unsigned binFrames = 240; // Five milliseconds, with whole cycles of both tones.
constexpr unsigned captureLimitMs = 24000;

class Handle {
  public:
    explicit Handle(HANDLE handle = nullptr) : m_handle(handle) {}
    ~Handle() { if (m_handle) CloseHandle(m_handle); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    HANDLE get() const { return m_handle; }
  private:
    HANDLE m_handle;
};

void require(bool condition, const char *stage) {
    if (!condition)
        throw std::runtime_error(stage);
}

void check(HRESULT hr, const char *stage) {
    if (FAILED(hr)) {
        std::cerr << stage << ": HRESULT 0x" << std::hex << static_cast<unsigned long>(hr) << '\n';
        throw std::runtime_error(stage);
    }
}

struct Apartment {
    Apartment() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitializeEx"); }
    ~Apartment() { CoUninitialize(); }
};

struct RunningCapture {
    IAudioClient *client;
    ~RunningCapture() { if (client) client->Stop(); }
    void stop() {
        check(client->Stop(), "stop capture");
        client = nullptr;
    }
};

class Activation final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IActivateAudioInterfaceCompletionHandler, Microsoft::WRL::FtmBase> {
  public:
    Activation() : ready(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation *operation) override {
        ComPtr<IUnknown> service;
        HRESULT activation = E_UNEXPECTED;
        result = operation->GetActivateResult(&activation, service.GetAddressOf());
        if (SUCCEEDED(result))
            result = activation;
        if (SUCCEEDED(result))
            result = service.As(&client);
        SetEvent(ready.get());
        return S_OK;
    }

    // Keep the activation arguments and event alive even if the caller times out.
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    PROPVARIANT argument{};
    Handle ready;
    HRESULT result = E_UNEXPECTED;
    ComPtr<IAudioClient> client;
};

struct Packet {
    std::uint64_t ordinal, deviceFrame, qpc100ns;
    UINT32 frames;
    DWORD flags;
};
struct Channel {
    double rms, tone1k, tone2k;
};
struct Bin {
    std::uint64_t ordinal;
    std::array<Channel, 2> channels;
};

class AudioSummary {
  public:
    AudioSummary() {
        packets.reserve(50000);
        bins.reserve((captureLimitMs + 1000) / 5);
        for (auto i = 0u; i < binFrames; ++i) {
            const double angle = 2 * std::numbers::pi * i / 48;
            m_basis[0][i] = std::cos(angle);
            m_basis[1][i] = std::sin(angle);
            m_basis[2][i] = std::cos(2 * angle);
            m_basis[3][i] = std::sin(2 * angle);
        }
    }

    bool add(const BYTE *data, UINT32 frames, DWORD flags, UINT64 device, UINT64 qpc) {
        if (packets.size() >= 50000 || m_total + frames > sampleRate * (captureLimitMs + 1000) / 1000)
            return false;
        const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
        if (!silent && !data)
            return false;
#ifdef NICONEON_AUDIO_NUMBERED
        if (!numbered.add(data, frames, silent))
            return false;
#endif
        packets.push_back({m_total, device, qpc, frames, flags});
        const auto *pcm = reinterpret_cast<const std::int16_t *>(data);
        for (auto i = 0u; i < frames; ++i) {
            for (auto channel = 0u; channel < 2; ++channel) {
                const double value = silent ? 0.0 : pcm[i * 2 + channel] / 32768.0;
                m_squares[channel] += value * value;
                for (auto term = 0u; term < m_basis.size(); ++term)
                    m_projection[channel][term] += value * m_basis[term][m_binUsed];
            }
            ++m_total;
            if (++m_binUsed == binFrames) {
                bins.push_back({m_total - binFrames, {channelSummary(0), channelSummary(1)}});
                m_binUsed = 0;
                m_squares = {};
                m_projection = {};
            }
        }
        return true;
    }

#ifdef NICONEON_AUDIO_CLOCK
    std::uint64_t drained() const { return m_total; }
#endif
    std::vector<Packet> packets;
    std::vector<Bin> bins;
#ifdef NICONEON_AUDIO_NUMBERED
    NumberedSignal numbered{sampleRate * (captureLimitMs + 1000) / 1000};
#endif

  private:
    Channel channelSummary(unsigned index) const {
        const auto &tone = m_projection[index];
        return {std::sqrt(m_squares[index] / binFrames), 2 * std::hypot(tone[0], tone[1]) / binFrames,
                2 * std::hypot(tone[2], tone[3]) / binFrames};
    }
    std::array<std::array<double, binFrames>, 4> m_basis{};
    std::array<std::array<double, 4>, 2> m_projection{};
    std::array<double, 2> m_squares{};
    unsigned m_binUsed = 0;
    std::uint64_t m_total = 0;
};

std::wstring env(const wchar_t *name) {
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size || size > 32768)
        return {};
    std::wstring value(size, L'\0');
    const auto written = GetEnvironmentVariableW(name, value.data(), size);
    if (written >= size)
        return {};
    value.resize(written);
    return value;
}

void drain(IAudioCaptureClient &client, AudioSummary &summary) {
    for (;;) {
        UINT32 available = 0;
        check(client.GetNextPacketSize(&available), "GetNextPacketSize");
        if (!available)
            return;
        BYTE *data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        UINT64 device = 0, qpc = 0;
        check(client.GetBuffer(&data, &frames, &flags, &device, &qpc), "GetBuffer");
        if (!frames)
            return;
        const bool accepted = summary.add(data, frames, flags, device, qpc);
        check(client.ReleaseBuffer(frames), "ReleaseBuffer");
        require(accepted, "packet bounds or data invalid");
    }
}

void writeReport(const fs::path &root, const AudioSummary &summary, DWORD pid, DWORD exit, DWORD totalProcesses,
                 DWORD activeProcesses, bool completed, LONGLONG resumeQpc, LONGLONG frequency) {
    std::ofstream packets(root / "packets.csv");
    packets << "ordinal,device_frame,qpc_100ns,frames,flags\n";
    for (const auto &packet : summary.packets)
        packets << packet.ordinal << ',' << packet.deviceFrame << ',' << packet.qpc100ns << ',' << packet.frames
                << ',' << packet.flags << '\n';
    std::ofstream bins(root / "bins.csv");
    bins << "ordinal,rms_left,tone_1k_left,tone_2k_left,rms_right,tone_1k_right,tone_2k_right\n"
         << std::setprecision(9);
    for (const auto &bin : summary.bins) {
        bins << bin.ordinal;
        for (const auto &channel : bin.channels)
            bins << ',' << channel.rms << ',' << channel.tone1k << ',' << channel.tone2k;
        bins << '\n';
    }
    std::ofstream capture(root / "capture.json");
    capture << "{\"mode\":\"PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE\",\"pid\":" << pid
            << ",\"exit_code\":" << exit << ",\"total_processes\":" << totalProcesses
            << ",\"active_processes\":" << activeProcesses << ",\"capture_completed\":"
            << (completed ? "true" : "false")
            << ",\"rate\":" << sampleRate << ",\"bin_frames\":" << binFrames
            << ",\"resume_qpc\":" << resumeQpc << ",\"qpc_hz\":" << frequency << "}\n";
    packets.close();
    bins.close();
    capture.close();
    require(packets && bins && capture, "writing capture evidence failed");
}

void capture() {
    const fs::path root = fs::current_path();
#ifdef NICONEON_AUDIO_REFERENCE
    require(env(L"NICONEON_AUDIO_QA_GUARD") == L"synthetic-process-loopback-reference" &&
                fs::equivalent(root, fs::path(env(L"NICONEON_AUDIO_QA_PRIVATE"))),
            "isolated reference guard failed");
    constexpr auto executable = L"render-reference.exe";
    for (auto name : {"reference-render.log", "job-events.csv", "job-events-summary.json"})
        require(!fs::exists(root / name), "reference evidence paths must be fresh");
#else
    const fs::path clip = env(L"NICONEON_AUTO_VIDEO_PATH");
    require(env(L"NICONEON_AUDIO_QA_GUARD") == L"synthetic-process-loopback-v1" &&
                env(L"NICONEON_MPV_AO") == L"wasapi" &&
                fs::equivalent(root, fs::path(env(L"NICONEON_AUDIO_QA_PRIVATE"))) &&
                fs::equivalent(root, clip.parent_path()) &&
                (clip.filename() == L"fixture-continuous.avi" || clip.filename() == L"fixture-gap.avi") &&
                fs::is_regular_file(clip),
            "isolated synthetic fixture guard failed");
#ifdef NICONEON_AUDIO_NUMBERED
    const auto arm = env(L"NICONEON_AUDIO_QA_REFERENCE");
#ifdef NICONEON_AUDIO_CLOCK
    require(arm == L"coded-wasapi", "clock experiment accepts only the generated renderer");
    for (auto name : {"render-clock.json", "capture-clock.json", "anchors.json"})
        require(!fs::exists(root / name), "clock evidence paths must be fresh");
#else
    require(arm.empty() || arm == L"coded-wasapi", "unknown playback arm");
#endif
    const auto executable = arm.empty() ? L"niconeon-audio-qa.exe" : L"render-coded-reference.exe";
    require(!fs::exists(root / "reference-render.log") && !fs::exists(root / "mpv-levels.tsv"),
            "level probe evidence paths must be fresh");
#else
    constexpr auto executable = L"niconeon-audio-qa.exe";
#endif
#endif
#ifdef NICONEON_AUDIO_NUMBERED
    for (auto name : {"numbered-signal.json", "numbered-calibration.json", "session-evidence.json",
                      "job-events.csv", "job-events-summary.json"})
        require(!fs::exists(root / name), "numbered evidence paths must be fresh");
#endif
    for (auto name : {"capture.json", "packets.csv", "bins.csv", "playback.log", "audio-init.log"})
        require(!fs::exists(root / name), "evidence paths must be fresh");

    wchar_t self[32768]{};
    const DWORD size = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    require(size && size < std::size(self), "capture executable path unavailable");
    const auto app = fs::path(self).parent_path() / executable;
    require(fs::is_regular_file(app), "QA playback sibling is missing");

    Apartment apartment;
    const Handle job(CreateJobObjectW(nullptr, nullptr));
    require(job.get() != nullptr, "CreateJobObjectW");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    require(SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
            "SetInformationJobObject");
#if defined(NICONEON_AUDIO_REFERENCE) || defined(NICONEON_AUDIO_NUMBERED)
    JobTrace jobTrace(job.get(), app);
#endif

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    require(CreateProcessW(app.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                           nullptr, root.c_str(), &startup, &child),
            "CreateProcessW");
    const Handle process(child.hProcess), thread(child.hThread);
    if (!AssignProcessToJobObject(job.get(), process.get())) {
        TerminateProcess(process.get(), 1);
        WaitForSingleObject(process.get(), 2000);
        throw std::runtime_error("could not contain suspended test child");
    }

    const Handle samples(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    require(samples.get() != nullptr, "sample event unavailable");
    auto handler = Microsoft::WRL::Make<Activation>();
    require(handler && handler->ready.get(), "activation handler allocation");
    handler->params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    handler->params.ProcessLoopbackParams.TargetProcessId = child.dwProcessId;
    handler->params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    handler->argument.vt = VT_BLOB;
    handler->argument.blob.cbSize = sizeof(handler->params);
    handler->argument.blob.pBlobData = reinterpret_cast<BYTE *>(&handler->params);
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    check(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient),
                                      &handler->argument, handler.Get(), operation.GetAddressOf()),
          "ActivateAudioInterfaceAsync(process loopback)");
    require(WaitForSingleObject(handler->ready.get(), 6000) == WAIT_OBJECT_0, "activation deadline expired");
    check(handler->result, "activate process capture client");

    ComPtr<IAudioClient> audio = handler->client;
    const WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, sampleRate, sampleRate * 4, 4, 16, 0};
    check(audio->Initialize(AUDCLNT_SHAREMODE_SHARED,
                            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                            0, 0, &format, nullptr),
          "initialize process loopback stream");
    check(audio->SetEventHandle(samples.get()), "SetEventHandle");
    ComPtr<IAudioCaptureClient> reader;
    check(audio->GetService(IID_PPV_ARGS(reader.GetAddressOf())), "GetService(IAudioCaptureClient)");
#ifdef NICONEON_AUDIO_CLOCK
    StreamClock clock(*audio.Get());
#endif
    AudioSummary summary;
    LARGE_INTEGER frequency{}, resume{};
    require(QueryPerformanceFrequency(&frequency), "QueryPerformanceFrequency");
    check(audio->Start(), "start capture before resuming child");
    RunningCapture running{audio.Get()};
    require(QueryPerformanceCounter(&resume) && ResumeThread(thread.get()) != DWORD(-1), "resume test child");
    std::cout << "CAPTURE_STARTED pid=" << child.dwProcessId << '\n' << std::flush;
#if defined(NICONEON_AUDIO_NUMBERED) && !defined(NICONEON_AUDIO_CLOCK)
    SessionEvidence sessionEvidence(process.get(), child.dwProcessId);
#endif

    const auto deadline = GetTickCount64() + captureLimitMs;
    const HANDLE waits[]{process.get(), samples.get()};
    std::exception_ptr failure;
    try {
        for (;;) {
            require(GetTickCount64() < deadline, "capture deadline expired");
            const DWORD signal = WaitForMultipleObjects(2, waits, FALSE, 200);
            require(signal == WAIT_OBJECT_0 || signal == WAIT_OBJECT_0 + 1 || signal == WAIT_TIMEOUT,
                    "wait for capture packet");
            drain(*reader.Get(), summary);
#ifdef NICONEON_AUDIO_CLOCK
            clock.observe(summary.drained());
#endif
            if (signal == WAIT_OBJECT_0)
                break;
        }
        running.stop();
    } catch (...) {
        failure = std::current_exception();
    }

    DWORD exit = 0;
    require(GetExitCodeProcess(process.get(), &exit), "GetExitCodeProcess");
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
#if defined(NICONEON_AUDIO_REFERENCE) || defined(NICONEON_AUDIO_NUMBERED)
    require(JobTrace::finalAccounting(job.get(), accounting), "query final child process containment");
#else
    require(QueryInformationJobObject(job.get(), JobObjectBasicAccountingInformation, &accounting,
                                      sizeof(accounting), nullptr),
            "query child process containment");
#endif
    writeReport(root, summary, child.dwProcessId, exit, accounting.TotalProcesses, accounting.ActiveProcesses,
                !failure, resume.QuadPart, frequency.QuadPart);
#if defined(NICONEON_AUDIO_REFERENCE) || defined(NICONEON_AUDIO_NUMBERED)
    const bool verified = jobTrace.write(root, process.get(), accounting.TotalProcesses, accounting.ActiveProcesses,
#ifdef NICONEON_AUDIO_NUMBERED
                                         arm.empty()
#else
                                         false
#endif
    );
#endif
#ifdef NICONEON_AUDIO_NUMBERED
#ifdef NICONEON_AUDIO_CLOCK
    clock.write(root, false);
#else
    sessionEvidence.write(root);
#endif
    summary.numbered.write(root, clip.filename() == L"fixture-gap.avi");
#endif
    if (failure)
        std::rethrow_exception(failure);
#if defined(NICONEON_AUDIO_REFERENCE) || defined(NICONEON_AUDIO_NUMBERED)
    require(exit == 0 && verified && accounting.ActiveProcesses == 0,
#else
    require(exit == 0 && accounting.TotalProcesses == 1 && accounting.ActiveProcesses == 0,
#endif
            "test app exit or unexpected child process");
}

} // namespace

int wmain(int argc, wchar_t **) {
    if (argc != 1) {
        std::cerr << "This QA launcher does not accept a PID or application path.\n";
        return 2;
    }
    try {
        capture();
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

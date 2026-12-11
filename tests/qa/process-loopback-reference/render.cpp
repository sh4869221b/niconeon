// Fixed synthetic WASAPI output. No input, capture, or playback file is opened.
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <string_view>

using Microsoft::WRL::ComPtr;

namespace {
constexpr unsigned rate = 48000;
constexpr unsigned frames = 12 * rate;

void check(HRESULT status, const char *step, std::ostream &log) {
    if (FAILED(status)) {
        log << step << " HRESULT=0x" << std::hex << static_cast<unsigned long>(status) << '\n' << std::flush;
        throw std::runtime_error(step);
    }
}

struct Event {
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Event() { if (handle) CloseHandle(handle); }
};
struct ThreadCom {
    ~ThreadCom() { CoUninitialize(); }
};
struct Stream {
    IAudioClient *client;
    ~Stream() { client->Stop(); }
};

short syntheticSample(unsigned frame) {
    const unsigned time = frame / 48;
    const bool marker = (1000 <= time && time < 1200) || (11000 <= time && time < 11200);
    const unsigned period = marker ? 24 : 48;
    return static_cast<short>(4096 * std::sin(2 * std::numbers::pi * (frame % period) / period));
}

void render(std::ostream &log) {
    check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM", log);
    const ThreadCom apartment{};
    const Event ready;
    if (!ready.handle)
        throw std::runtime_error("render event creation failed");
    ComPtr<IMMDeviceEnumerator> enumerator;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(enumerator.GetAddressOf())),
          "create output enumerator", log);
    ComPtr<IMMDevice> device;
    check(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, device.GetAddressOf()), "get default output endpoint", log);
    ComPtr<IAudioClient> audio;
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void **>(audio.GetAddressOf())), "activate output", log);
    const WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, rate, rate * 4, 4, 16, 0};
    check(audio->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
          AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
          0, 0, &format, nullptr), "initialize shared output", log);
    check(audio->SetEventHandle(ready.handle), "set output event", log);
    UINT32 bufferSize = 0;
    check(audio->GetBufferSize(&bufferSize), "get output buffer size", log);
    if (bufferSize == 0)
        throw std::runtime_error("empty output buffer");
    ComPtr<IAudioRenderClient> output;
    check(audio->GetService(IID_PPV_ARGS(output.GetAddressOf())), "get render client", log);

    UINT32 sent = 0;
    const auto submit = [&](UINT32 count) {
        BYTE *memory = nullptr;
        check(output->GetBuffer(count, &memory), "get output buffer", log);
        auto *samples = reinterpret_cast<short *>(memory);
        for (UINT32 index = 0; index < count; ++index) {
            const auto value = syntheticSample(sent + index);
            samples[2 * index] = value;
            samples[2 * index + 1] = value;
        }
        check(output->ReleaseBuffer(count, 0), "release output buffer", log);
        sent += count;
    };
    submit((std::min)(bufferSize, UINT32(frames)));
    check(audio->Start(), "start shared output", log);
    const Stream stream{audio.Get()};
    log << "WASAPI_RENDER_STARTED pid=" << GetCurrentProcessId() << '\n' << std::flush;
    const auto deadline = GetTickCount64() + 17000;
    for (;;) {
        if (GetTickCount64() >= deadline)
            throw std::runtime_error("render drain deadline expired");
        const auto result = WaitForSingleObject(ready.handle, 250);
        if (result != WAIT_OBJECT_0 && result != WAIT_TIMEOUT)
            throw std::runtime_error("wait for output buffer failed");
        UINT32 padding = 0;
        check(audio->GetCurrentPadding(&padding), "get output padding", log);
        if (sent == frames && padding == 0)
            break;
        if (padding > bufferSize)
            throw std::runtime_error("invalid output padding");
        const UINT32 count = (std::min)(bufferSize - padding, frames - sent);
        if (count)
            submit(count);
    }
    // Bound the tail to let the loopback client consume its final packet.
    Sleep(200);
    log << "WASAPI_RENDER_DRAINED frames=" << sent << '\n' << std::flush;
}
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
    if (!arguments || *arguments)
        return 2;
    constexpr std::wstring_view expected = L"synthetic-process-loopback-reference";
    wchar_t guard[64]{};
    if (GetEnvironmentVariableW(L"NICONEON_AUDIO_QA_GUARD", guard, 64) != expected.size() ||
        std::wstring_view(guard) != expected)
        return 2;
    std::ofstream log("reference-render.log", std::ios::out);
    if (!log)
        return 2;
    try {
        render(log);
        return 0;
    } catch (const std::exception &error) {
        log << "failure=" << error.what() << '\n';
        return 1;
    }
}

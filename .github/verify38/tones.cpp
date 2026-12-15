// Hosted-runner experiment. Include only the locally generated demo player.
// Examine peak amplitudes in memory. Do not save, relay, or log sample data.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <wrl.h>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <string>
using namespace Microsoft::WRL;

class Activation final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IActivateAudioInterfaceCompletionHandler, FtmBase> {
public:
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HRESULT result = E_PENDING;
    ComPtr<IAudioClient> client;
    ~Activation() { CloseHandle(ready); }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override {
        ComPtr<IUnknown> object;
        HRESULT activation;
        result = op->GetActivateResult(&activation, &object);
        if (SUCCEEDED(result)) result = activation;
        if (SUCCEEDED(result)) result = object.As(&client);
        SetEvent(ready);
        return S_OK;
    }
};
#define CHECK(call) do { HRESULT r_ = (call); if (FAILED(r_)) { std::printf("Loopback stage %d: 0x%08lx\n",__LINE__, r_); return r_; } } while (0)

HRESULT sample(DWORD pid) {
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT options{};
    options.vt = VT_BLOB;
    options.blob.cbSize = sizeof(params);
    options.blob.pBlobData = reinterpret_cast<BYTE*>(&params);
    auto done = Make<Activation>();
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    CHECK(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient),
        &options, done.Get(), &operation));
    if (WaitForSingleObject(done->ready, 4000) != WAIT_OBJECT_0) return E_ABORT;
    CHECK(done->result);
    auto client = done->client;
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    CHECK(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK |
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 200000, 0, &format, nullptr));
    ComPtr<IAudioCaptureClient> reader;
    CHECK(client->GetService(IID_PPV_ARGS(&reader)));
    CHECK(client->Start());
    ULONGLONG started = GetTickCount64();
    int peak = 0, pulses = 0;
    long last = -300;
    UINT32 total = 0;
    std::printf("Target PID %lu process loopback started\n", pid);
    while (GetTickCount64() - started < 3500) {
        UINT32 frames;
        CHECK(reader->GetNextPacketSize(&frames));
        while (frames > 0) {
            DWORD flags;
            BYTE* bytes;
            CHECK(reader->GetBuffer(&bytes, &frames, &flags, nullptr, nullptr));
            total += frames;
            if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) == 0) {
                auto block = reinterpret_cast<short*>(bytes);
                int p = 0;
                for (UINT32 i=0; i<frames*2; ++i) p=std::max(p,std::abs(int(block[i])));
                peak = std::max(peak,p);
                long now = long(GetTickCount64() - started);
                if (p>32 && now-last>200) {
                    ++pulses; last=now;
                    std::printf("Tone %d at %ld ms\n", pulses, now);
                }
            }
            CHECK(reader->ReleaseBuffer(frames));
            CHECK(reader->GetNextPacketSize(&frames));
        }
        Sleep(5);
    }
    CHECK(client->Stop());
    std::printf("PID %lu, 3.5 s, process samples %u frames, peak %d/32768, pulses %d\n",pid,total,peak,pulses);
    return pulses >= 3 ? S_OK : S_FALSE;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 || !GetEnvironmentVariableW(L"GITHUB_ACTIONS", nullptr, 0)) return 1;
    const DWORD pid = wcstoul(argv[1], nullptr, 10);
    HANDLE app = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    wchar_t path[32768];
    DWORD n=32768;
    if (!app || !QueryFullProcessImageNameW(app, 0, path, &n) || _wcsicmp(path,argv[2]) ||
        std::wstring(path).find(L"\\NiconeonMyGo.exe") == std::wstring::npos) return 1;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    HRESULT result = sample(pid);
    CoUninitialize();
    CloseHandle(app);
    return result == S_OK ? 0 : (result == S_FALSE ? 2 : 3);
}

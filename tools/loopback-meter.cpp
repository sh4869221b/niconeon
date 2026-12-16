// This probe only accepts the freshly launched test package on a hosted VM.
// It returns peak and sample counts. No input devices, audio storage or network.
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <wrl.h>
#include <cstdio>
#include <cstdlib>
#include <algorithm>

using namespace Microsoft::WRL;
class Activation final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IActivateAudioInterfaceCompletionHandler, FtmBase> {
public:
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ComPtr<IAudioClient> client;
    HRESULT result = E_PENDING;
    ~Activation() { if (done) CloseHandle(done); }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override {
        ComPtr<IUnknown> object;
        HRESULT hr = op->GetActivateResult(&result, &object);
        if (FAILED(hr)) result = hr;
        if (SUCCEEDED(result)) result = object.As(&client);
        SetEvent(done);
        return S_OK;
    }
};
#define CHECK(expr) do { HRESULT hr = (expr); if (FAILED(hr)) { fprintf(stderr, "%s failed 0x%08lX\n", #expr, (unsigned long) hr); return 2; } } while (0)
int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || !GetEnvironmentVariableW(L"GITHUB_ACTIONS", nullptr, 0)) return 1;
    DWORD pid = wcstoul(argv[1], nullptr, 10);
    int milliseconds = _wtoi(argv[2]);
    if (!pid || milliseconds < 200 || milliseconds > 5000) return 1;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    wchar_t path[2048];
    DWORD capacity = _countof(path);
    if (!process || !QueryFullProcessImageNameW(process, 0, path, &capacity) || _wcsicmp(argv[3], path) ||
        !wcsrchr(path, L'\\') || _wcsicmp(wcsrchr(path, L'\\') + 1, L"NiconeonMyGo.exe")) return 1;
    CloseHandle(process);

    CHECK(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT prop{};
    prop.vt = VT_BLOB;
    prop.blob.cbSize = sizeof(params);
    prop.blob.pBlobData = reinterpret_cast<BYTE*>(&params);
    ComPtr<IActivateAudioInterfaceAsyncOperation> pending;
    auto activated = Make<Activation>();
    CHECK(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient),
                                    &prop, activated.Get(), &pending));
    if (WaitForSingleObject(activated->done, 4000) != WAIT_OBJECT_0) return 3;
    CHECK(activated->result);
    auto client = activated->client;
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    CHECK(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                             200000, 0, &format, nullptr));
    auto ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(client->SetEventHandle(ready));
    ComPtr<IAudioCaptureClient> output;
    CHECK(client->GetService(IID_PPV_ARGS(&output)));
    CHECK(client->Start());
    int peak = 0, nonzero = 0, frames = 0, packets = 0;
    ULONGLONG deadline = GetTickCount64() + milliseconds;
    while (GetTickCount64() < deadline) {
        if (WaitForSingleObject(ready, 80) != WAIT_OBJECT_0) continue;
        UINT32 count;
        CHECK(output->GetNextPacketSize(&count));
        while (count) {
            BYTE* pcm; DWORD flags;
            CHECK(output->GetBuffer(&pcm, &count, &flags, nullptr, nullptr));
            if (pcm && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                auto samples = reinterpret_cast<short*>(pcm);
                for (UINT32 i = 0; i < count * 2; ++i) {
                    int value = abs(static_cast<int>(samples[i]));
                    peak = std::max(peak, value);
                    if (value > 8) ++nonzero;
                }
            }
            ++packets;
            frames += count;
            CHECK(output->ReleaseBuffer(count));
            CHECK(output->GetNextPacketSize(&count));
        }
    }
    CHECK(client->Stop());
    CloseHandle(ready);
    printf("{\"frames\":%d,\"packets\":%d,\"nonzero\":%d,\"peak\":%d}\n", frames, packets, nonzero, peak);
    return 0;
}

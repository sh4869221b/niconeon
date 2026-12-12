// Run the exact post-capture decoder on synthetic files only. No audio device.
#ifdef _WIN32
#include <windows.h>
#else
#include <chrono>
using BYTE = unsigned char;
using ULONGLONG = unsigned long long;
static ULONGLONG GetTickCount64() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
#endif
#include "../process-loopback-app-sequence/numbered_signal.hpp"
#include "../process-loopback-reference/coded_pcm.hpp"
#include <iostream>

int main(int argc, char **) {
    if (argc != 1 || !std::filesystem::create_directory("digital"))
        return 2;
    try {
        for (std::string name :
             {"clean", "fault", "low", "low-fault", "too-quiet", "splice", "blank", "extra", "swap"}) {
            const bool fault = name == "fault" || name == "low-fault";
            auto pcm = coded::readPcm(fault ? "coded-fault.avi" : "coded-clean.avi");
            if (name == "low" || name == "low-fault" || name == "too-quiet") {
                const int gain = name == "too-quiet" ? 100 : 199;
                for (auto &value : pcm)
                    value = static_cast<std::int16_t>(std::lround(value * gain / 1000.0));
                pcm.insert(pcm.begin(), 317 * 2, 0);
            } else if (name == "splice") {
                pcm.erase(pcm.begin() + 6000 * 96, pcm.begin() + 6020 * 96);
            } else if (name == "blank") {
                std::fill_n(pcm.begin() + 5360 * 96, 63 * 96, 0);
            } else if (name == "extra") {
                std::copy_n(pcm.begin() + 400 * 96, 63 * 96, pcm.begin() + 6300 * 96);
            } else if (name == "swap") {
                for (size_t i = 0; i < pcm.size(); i += 2)
                    std::swap(pcm[i], pcm[i + 1]);
            }
            const auto frames = static_cast<unsigned>(pcm.size() / 2);
            NumberedSignal signal(frames);
            const auto path = std::filesystem::path("digital") / name;
            if (!signal.add(reinterpret_cast<const BYTE *>(pcm.data()), frames, false) ||
                !std::filesystem::create_directory(path))
                return 2;
            signal.write(path, fault);
        }
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

// Offline digital control. Uses only the two fixed stimuli next to this SDK executable.
#include <windows.h>

#include "../process-loopback-reference/coded_pcm.hpp"
#include "numbered_signal.hpp"
#include <iostream>

int wmain(int argc, wchar_t **) {
    if (argc != 1)
        return 2;
    try {
        namespace fs = std::filesystem;
        wchar_t self[32768]{};
        const DWORD n = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
        if (!n || n >= std::size(self))
            throw std::runtime_error("offline QA path unavailable");
        const auto kit = fs::path(self).parent_path();
        for (bool fault : {false, true}) {
            const auto root = fs::current_path() / (fault ? "fault" : "clean");
            if (!fs::create_directory(root))
                throw std::runtime_error("digital control needs a fresh result directory");
            const auto pcm = coded::readPcm(kit / (fault ? "coded-fault.avi" : "coded-clean.avi"));
            constexpr unsigned frames = 576000;
            NumberedSignal decoder(frames);
            if (pcm.size() != frames * 2 || !decoder.add(reinterpret_cast<const BYTE *>(pcm.data()), frames, false))
                throw std::runtime_error("digital control input size mismatch");
            decoder.write(root, fault);
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

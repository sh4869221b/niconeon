// Windows SDK self-test for pinned direct handles, without a playback session or endpoints.
#include "../process-loopback-reference/job_trace.hpp"
#include <iostream>
#include <string_view>

int wmain(int argc, wchar_t **argv) {
    if (argc == 2 && std::wstring_view(argv[1]) == L"--idle-fixture") {
        Sleep(700);
        return 0;
    }
    if (argc != 1)
        return 2;
    wchar_t self[32768]{};
    const auto n = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    if (!n || n >= std::size(self))
        return 3;
    const auto root = std::filesystem::current_path();
    for (const bool matching : {false, true}) {
        const auto dir = root / (matching ? "verified" : "mismatch");
        if (!std::filesystem::create_directory(dir))
            return 4;
        const auto job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            return 5;
        {
            const auto expected = matching ? std::filesystem::path(self) : root / "unavailable-image.exe";
            JobTrace trace(job, expected);
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION child{};
            wchar_t command[] = L"fixture --idle-fixture";
            if (!CreateProcessW(self, command, nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                                nullptr, &startup, &child))
                return 6;
            if (!AssignProcessToJobObject(job, child.hProcess)) {
                TerminateProcess(child.hProcess, 1);
                return 7;
            }
            if (ResumeThread(child.hThread) == DWORD(-1) || WaitForSingleObject(child.hProcess, 3000) != WAIT_OBJECT_0)
                return 8;
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
            if (!JobTrace::finalAccounting(job, accounting))
                return 9;
            const bool verified =
                trace.write(dir, child.hProcess, accounting.TotalProcesses, accounting.ActiveProcesses, true);
            if (matching && accounting.TotalProcesses == 2) {
                const auto denied = root / "direct-only";
                if (!std::filesystem::create_directory(denied) ||
                    trace.write(denied, child.hProcess, accounting.TotalProcesses, accounting.ActiveProcesses, false))
                    return 11;
                std::cout << "verified console rejected by direct-only mode\n";
            }
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
            if (verified != matching)
                return 10;
            std::cout << "direct image match = " << matching << ", members = " << accounting.TotalProcesses << ", qualified = " << verified << '\n';
        }
        CloseHandle(job);
    }
    return 0;
}

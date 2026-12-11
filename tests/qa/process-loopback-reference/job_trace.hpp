// Diagnostic observer for the private test Job. It never enumerates the system.
#pragma once

#include <windows.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

class JobTrace {
  public:
    explicit JobTrace(HANDLE job) : m_job(job), m_port(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1)) {
        if (!m_port)
            throw std::runtime_error("create private job completion port");
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT association{this, m_port};
        if (!SetInformationJobObject(m_job, JobObjectAssociateCompletionPortInformation, &association, sizeof(association))) {
            CloseHandle(m_port);
            throw std::runtime_error("associate private job completion port");
        }
        try {
            m_observer = std::jthread([this](std::stop_token stop) { observe(stop); });
        } catch (...) {
            CloseHandle(m_port);
            throw;
        }
    }
    ~JobTrace() {
        stop();
        for (auto &notice : m_notices) {
            if (notice.process)
                CloseHandle(notice.process);
        }
        CloseHandle(m_port);
    }

    void write(const std::filesystem::path &root, DWORD directPid, DWORD totalProcesses, DWORD activeProcesses) {
        stop();
        std::ofstream ledger(root / "job-events.csv");
        ledger << "event,pid,received_qpc,creation_filetime,verified_parent_pid,image,identity\n";
        std::size_t added = 0;
        std::size_t verified = 0;
        for (std::size_t index = 0; index < m_count; ++index) {
            const auto &notice = m_notices[index];
            if (notice.kind == JOB_OBJECT_MSG_NEW_PROCESS) {
                ++added;
                if (notice.process && notice.created)
                    ++verified;
            }
            ledger << notice.kind << ',' << notice.pid << ',' << notice.qpc << ',' << notice.created << ',';
            if (notice.pid == directPid && notice.kind == JOB_OBJECT_MSG_NEW_PROCESS) {
                ledger << GetCurrentProcessId();
            } else if (notice.process && notice.created) {
                for (const auto &parent : m_notices) {
                    if (parent.process && parent.created && parent.pid == notice.parent && parent.created <= notice.created) {
                        ledger << parent.pid;
                        break;
                    }
                }
            }
            ledger << ',' << notice.image.data() << ',' << notice.identity << '\n';
        }
        ledger.close();
        std::ofstream counts(root / "job-events-summary.json");
        counts << "{\"direct_pid\":" << directPid << ",\"total_processes\":" << totalProcesses
               << ",\"active_when_sampled\":" << activeProcesses << ",\"observed_add_notices\":" << added
               << ",\"verified_add_identities\":" << verified << ",\"overflow\":" << m_overflow
               << ",\"observer_error\":" << m_error << "}\n";
        counts.close();
        if (!ledger || !counts)
            throw std::runtime_error("write private job diagnostics");
    }

  private:
    struct Notice {
        DWORD kind = 0;
        DWORD pid = 0;
        LONGLONG qpc = 0;
        HANDLE process = nullptr;
        std::uint64_t created = 0;
        ULONG_PTR parent = 0;
        std::array<char, 128> image{};
        const char *identity = "event_only";
    };

    void stop() {
        if (m_observer.joinable()) {
            m_observer.request_stop();
            m_observer.join();
        }
    }

    void identify(Notice &notice) {
        const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, notice.pid);
        if (!handle) {
            notice.identity = "unavailable_at_observation";
            return;
        }
        BOOL member = FALSE;
        if (!IsProcessInJob(handle, m_job, &member) || !member) {
            CloseHandle(handle);
            notice.identity = "membership_unverified";
            return;
        }
        notice.process = handle;
        notice.identity = "job_handle_verified";
        FILETIME creation{}, exit{}, kernel{}, user{};
        if (GetProcessTimes(handle, &creation, &exit, &kernel, &user))
            notice.created = (std::uint64_t(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
        wchar_t path[32768]{};
        DWORD length = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(handle, 0, path, &length)) {
            DWORD first = 0;
            for (DWORD i = 0; i < length; ++i) {
                if (path[i] == L'\\' || path[i] == L'/')
                    first = i + 1;
            }
            auto last = DWORD{};
            for (DWORD i = first; i < length && last + 1 < notice.image.size(); ++i) {
                const wchar_t ch = path[i];
                const bool safe = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                                  (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'_' || ch == L'-';
                notice.image[last++] = safe ? static_cast<char>(ch) : '_';
            }
        }

        // Optional Windows diagnostic. The returned parent PID is only
        // emitted if it matches another pinned Job identity at report time.
        struct BasicInformation {
            LONG exitStatus;
            void *peb;
            ULONG_PTR affinity;
            LONG priority;
            ULONG_PTR pid;
            ULONG_PTR parent;
        } info{};
        using Query = LONG (NTAPI *)(HANDLE, ULONG, void *, ULONG, ULONG *);
        const auto ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto query = reinterpret_cast<Query>(ntdll ? GetProcAddress(ntdll, "NtQueryInformationProcess") : nullptr);
        if (query && query(handle, 0, &info, sizeof(info), nullptr) == 0 && info.pid == notice.pid)
            notice.parent = info.parent;
    }

    void observe(std::stop_token stop) {
        for (;;) {
            DWORD kind = 0;
            ULONG_PTR key = 0;
            OVERLAPPED *data = nullptr;
            if (!GetQueuedCompletionStatus(m_port, &kind, &key, &data, 50)) {
                const auto error = GetLastError();
                if (error != WAIT_TIMEOUT) {
                    m_error = error;
                    return;
                }
                if (stop.stop_requested())
                    return;
                continue;
            }
            if (key != reinterpret_cast<ULONG_PTR>(this) ||
                (kind != JOB_OBJECT_MSG_NEW_PROCESS && kind != JOB_OBJECT_MSG_EXIT_PROCESS &&
                 kind != JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS && kind != JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO))
                continue;
            if (m_count == m_notices.size()) {
                m_overflow = 1;
                return;
            }
            auto &notice = m_notices[m_count++];
            notice.kind = kind;
            notice.pid = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(data));
            LARGE_INTEGER now{};
            if (QueryPerformanceCounter(&now))
                notice.qpc = now.QuadPart;
            if (kind == JOB_OBJECT_MSG_NEW_PROCESS && notice.pid)
                identify(notice);
        }
    }

    HANDLE m_job;
    HANDLE m_port;
    std::array<Notice, 64> m_notices{};
    std::size_t m_count = 0;
    unsigned m_overflow = 0;
    DWORD m_error = 0;
    std::jthread m_observer;
};

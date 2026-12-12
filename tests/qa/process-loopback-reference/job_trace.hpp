// Diagnostic observer for the private test Job. It never enumerates the system.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <windows.h>

class JobTrace {
  public:
    JobTrace(HANDLE job, const std::filesystem::path &directImage)
        : m_direct(directImage.native()), m_console(consoleImage()), m_job(job),
          m_port(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1)) {
        if (!m_port)
            throw std::runtime_error("create private job completion port");
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT association{this, m_port};
        if (!SetInformationJobObject(m_job, JobObjectAssociateCompletionPortInformation, &association,
                                     sizeof(association))) {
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

    // The console may exit just after the direct process. Recheck only after
    // capture has stopped. A live member at the bound still blocks qualification.
    static bool finalAccounting(HANDLE job, JOBOBJECT_BASIC_ACCOUNTING_INFORMATION &info) {
        const auto deadline = GetTickCount64() + 250;
        for (;;) {
            if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr))
                return false;
            if (!info.ActiveProcesses || GetTickCount64() >= deadline)
                return true;
            Sleep(5);
        }
    }

    // The CreateProcess handle and the two file handles remain open across the entire trial.
    // Job messages can be missing or stale. Never qualify by name or exit counts alone.
    bool write(const std::filesystem::path &root, HANDLE direct, DWORD totalProcesses, DWORD activeProcesses,
               bool allowConsole) {
        stop();
        const DWORD directPid = GetProcessId(direct);
        const DWORD owner = GetCurrentProcessId();
        const auto launched = times(direct);
        const auto observer = times(GetCurrentProcess());
        bool valid = !m_error && !m_overflow && activeProcesses == 0 && directPid && observer.created &&
                     launched.created >= observer.created && launched.exited >= launched.created &&
                     (totalProcesses == 1 || (allowConsole && totalProcesses == 2));
        std::ofstream ledger(root / "job-events.csv");
        ledger << "event,pid,received_qpc,creation_filetime,verified_parent_pid,image,identity,"
                  "exit_filetime,parent_creation_filetime,expected_path_and_file_id\n";
        unsigned added = 0, verified = 0, exits = 0, drained = 0;
        DWORD primary = 0, helper = 0;
        for (std::size_t index = 0; index < m_count; ++index) {
            const auto &n = m_notices[index];
            const auto t = n.process ? times(n.process) : Lifetime{};
            const bool app = n.pid == directPid;
            const auto parentBirth = app ? observer.created : launched.created;
            const bool parentOk = n.parent == (app ? owner : directPid) && n.created >= parentBirth &&
                                  (app || n.created <= launched.exited);
            ledger << n.kind << ',' << n.pid << ',' << n.qpc << ',' << n.created << ',';
            if (parentOk)
                ledger << n.parent;
            ledger << ',' << n.image.data() << ',' << n.identity << ',' << t.exited << ','
                   << (parentOk ? parentBirth : 0) << ',' << n.fileMatch << '\n';
            valid &= n.qpc > 0;
            if (n.kind == JOB_OBJECT_MSG_NEW_PROCESS) {
                ++added;
                DWORD &seen = app ? primary : helper;
                const bool confirmed =
                    n.process && n.pid && !seen && n.created && t.created == n.created && t.exited >= n.created &&
                    parentOk && GetProcessId(n.process) == n.pid &&
                    (app ? n.fileMatch == 1 && n.created == launched.created && t.exited == launched.exited
                         : n.fileMatch == 2 && allowConsole && n.pid != owner);
                if (confirmed)
                    ++verified;
                seen = n.pid;
                unsigned matchingExits = 0;
                for (std::size_t k = index + 1; k < m_count; ++k)
                    if (m_notices[k].kind == JOB_OBJECT_MSG_EXIT_PROCESS && m_notices[k].pid == n.pid)
                        ++matchingExits;
                valid &= confirmed && matchingExits == 1;
            } else if (n.kind == JOB_OBJECT_MSG_EXIT_PROCESS) {
                ++exits;
            } else if (n.kind == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) {
                ++drained;
            } else {
                valid = false;
            }
        }
        valid &= primary && added == verified && verified == totalProcesses && exits == added && drained == 1;
        ledger.close();
        std::ofstream counts(root / "job-events-summary.json");
        counts << "{\"direct_pid\":" << directPid << ",\"total_processes\":" << totalProcesses
               << ",\"observer_pid\":" << owner << ",\"observer_creation_filetime\":" << observer.created
               << ",\"direct_creation_filetime\":" << launched.created
               << ",\"direct_exit_filetime\":" << launched.exited << ",\"active_when_sampled\":" << activeProcesses
               << ",\"observed_add_notices\":" << added << ",\"verified_add_identities\":" << verified
               << ",\"overflow\":" << m_overflow << ",\"observer_error\":" << m_error
               << ",\"verified_process_tree\":" << (valid ? "true" : "false") << "}\n";
        counts.close();
        if (!ledger || !counts)
            throw std::runtime_error("write private job diagnostics");
        return valid;
    }

  private:
    struct Lifetime {
        std::uint64_t created = 0, exited = 0;
    };

    static Lifetime times(HANDLE handle) {
        FILETIME creation{}, exit{}, kernel{}, user{};
        if (!GetProcessTimes(handle, &creation, &exit, &kernel, &user))
            return {};
        return {(std::uint64_t(creation.dwHighDateTime) << 32) | creation.dwLowDateTime,
                (std::uint64_t(exit.dwHighDateTime) << 32) | exit.dwLowDateTime};
    }

    static std::wstring consoleImage() {
        wchar_t path[32768]{};
        const UINT length = GetSystemDirectoryW(path, static_cast<UINT>(std::size(path)));
        return length && length < std::size(path) ? std::wstring(path) + L"\\conhost.exe" : std::wstring{};
    }

    class PinnedImage {
      public:
        explicit PinnedImage(const std::wstring &image) : path(image), handle(open(image.c_str())) {}
        PinnedImage(const PinnedImage &) = delete;
        ~PinnedImage() {
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        }
        bool matches(const wchar_t *image) const {
            if (handle == INVALID_HANDLE_VALUE || CompareStringOrdinal(path.c_str(), -1, image, -1, TRUE) != CSTR_EQUAL)
                return false;
            const auto reported = open(image);
            if (reported == INVALID_HANDLE_VALUE)
                return false;
            FILE_ID_INFO expected{}, actual{};
            const bool same = GetFileInformationByHandleEx(handle, FileIdInfo, &expected, sizeof(expected)) &&
                              GetFileInformationByHandleEx(reported, FileIdInfo, &actual, sizeof(actual)) &&
                              expected.VolumeSerialNumber == actual.VolumeSerialNumber &&
                              !std::memcmp(&expected.FileId, &actual.FileId, sizeof(expected.FileId));
            CloseHandle(reported);
            return same;
        }

      private:
        static HANDLE open(const wchar_t *path) {
            return CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        }
        std::wstring path;
        HANDLE handle;
    };
    PinnedImage m_direct;
    PinnedImage m_console;

    struct Notice {
        DWORD kind = 0;
        DWORD pid = 0;
        LONGLONG qpc = 0;
        HANDLE process = nullptr;
        std::uint64_t created = 0;
        ULONG_PTR parent = 0;
        unsigned fileMatch = 0;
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
            notice.fileMatch = m_direct.matches(path) ? 1 : m_console.matches(path) ? 2 : 0;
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

        // Required for qualification. The returned parent PID is only
        // emitted if it matches another pinned Job identity at report time.
        struct BasicInformation {
            LONG exitStatus;
            void *peb;
            ULONG_PTR affinity;
            LONG priority;
            ULONG_PTR pid;
            ULONG_PTR parent;
        } info{};
        using Query = LONG(NTAPI *)(HANDLE, ULONG, void *, ULONG, ULONG *);
        const auto ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto query =
            reinterpret_cast<Query>(ntdll ? GetProcAddress(ntdll, "NtQueryInformationProcess") : nullptr);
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

#include "ProcessTree.h"

#include "Log.h"

#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#else
#include <cerrno>
#include <charconv>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace nukleus
{
namespace
{
using namespace std::chrono_literals;
constexpr auto PollInterval = 20ms;
// SIGTERM's grace period before the whole group is killed (Linux).
constexpr auto TerminateGrace = 3s;
// A process that survives SIGKILL for this long is stuck in the kernel; stop waiting for it.
constexpr auto GiveUp = 30s;

#ifdef __linux__
// True when a process of the group is alive. kill(-pgid, 0) also succeeds while the group only holds zombies,
// which stay until their parent reaps them; a parent that never does (a container's PID 1) would keep the group
// "running" forever, so every process of the group is looked at: only a state other than Z counts.
bool groupHasLiveProcess(std::int64_t group)
{
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc", error)) {
        const auto name = entry.path().filename().string();
        if (name.find_first_not_of("0123456789") != std::string::npos) continue;
        std::ifstream file(entry.path() / "stat");
        std::string line;
        if (!std::getline(file, line)) continue;
        // "pid (comm) state ppid pgrp ...": the name may hold spaces and parentheses, so start after the last ')'.
        const auto close = line.rfind(')');
        if (close == std::string::npos) continue;
        std::istringstream fields(line.substr(close + 1));
        std::string state;
        std::int64_t parent = 0;
        std::int64_t processGroup = 0;
        if (!(fields >> state >> parent >> processGroup) || state == "Z" || state == "X") continue;
        if (processGroup == group) return true;
    }
    return false;
}
#endif
} // namespace

ProcessTree::~ProcessTree()
{
#ifdef _WIN32
    if (m_job) {
        TerminateJobObject(static_cast<HANDLE>(m_job), 1);
        CloseHandle(static_cast<HANDLE>(m_job));
    }
#else
    if (!isRunning()) return;
    ::kill(-static_cast<pid_t>(m_group), SIGKILL);
    // The caller may remove the files these processes were writing.
    const auto deadline = std::chrono::steady_clock::now() + TerminateGrace;
    while (isRunning() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(PollInterval);
#endif
}

bool ProcessTree::attach(const ChildProcess &process, std::string *error)
{
    const auto fail = [error](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    const auto processId = process.id();
    if (processId <= 0) return fail("The process has no identifier");
#ifdef _WIN32
    const auto failWithCode = [&fail](std::string_view action, DWORD code) {
        return fail(std::string(action) + " (error " + std::to_string(code) + ")");
    };
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return failWithCode("Could not create a job object", GetLastError());
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        const DWORD code = GetLastError();
        CloseHandle(job);
        return failWithCode("Could not configure a job object", code);
    }
    HANDLE handle = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(processId));
    if (!handle) {
        const DWORD code = GetLastError();
        CloseHandle(job);
        return failWithCode("Could not open the process", code);
    }
    const bool assigned = AssignProcessToJobObject(job, handle);
    const DWORD assignError = assigned ? 0 : GetLastError();
    CloseHandle(handle);
    if (!assigned) {
        CloseHandle(job);
        return failWithCode("Could not assign the process to a job object", assignError);
    }
    m_job = job;
    // The process was created suspended: it has one thread, which is resumed now that the job holds it.
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return failWithCode("Could not list the process's threads", GetLastError());
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    bool resumed = false;
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != static_cast<DWORD>(processId)) continue;
        HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
        if (!thread) continue;
        if (ResumeThread(thread) != static_cast<DWORD>(-1)) resumed = true;
        CloseHandle(thread);
    }
    CloseHandle(snapshot);
    return resumed || fail("Could not resume the process");
#else
    // The child leads a group of its own: its group is its identifier.
    m_group = processId;
    return true;
#endif
}

bool ProcessTree::isRunning() const
{
#ifdef _WIN32
    if (!m_job) return false;
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION information{};
    return !QueryInformationJobObject(static_cast<HANDLE>(m_job), JobObjectBasicAccountingInformation, &information,
                                      sizeof(information), nullptr)
        || information.ActiveProcesses > 0;
#else
    if (m_group <= 0) return false;
    const bool exists = ::kill(-static_cast<pid_t>(m_group), 0) == 0 || errno == EPERM;
#ifdef __linux__
    return exists && groupHasLiveProcess(m_group);
#else
    return exists;
#endif
#endif
}

void ProcessTree::stop(std::function<void()> ended)
{
    if (m_stopping) return;
    m_stopping = true;
    m_ended = std::move(ended);
    m_stopTime = std::chrono::steady_clock::now();
    terminate(false);
    m_poll.start(0ms, [this] { poll(); });
}

void ProcessTree::terminate([[maybe_unused]] bool force)
{
#ifdef _WIN32
    if (m_job) TerminateJobObject(static_cast<HANDLE>(m_job), 1);
#else
    // An empty group is left alone: its number may be another group's by now.
    if (isRunning()) ::kill(-static_cast<pid_t>(m_group), force ? SIGKILL : SIGTERM);
#endif
}

void ProcessTree::poll()
{
    const auto elapsed = std::chrono::steady_clock::now() - m_stopTime;
    const bool running = isRunning();
    if (running && elapsed < GiveUp) {
        if (!m_forced && elapsed >= TerminateGrace) {
            m_forced = true;
            terminate(true);
        }
        m_poll.start(PollInterval, [this] { poll(); });
        return;
    }
    if (running) logWarning("[Nukleus] A process of a stopped tool run did not end after 30 s.");
#ifndef _WIN32
    m_group = 0;
#endif
    if (m_ended) std::exchange(m_ended, {})();
}
} // namespace nukleus

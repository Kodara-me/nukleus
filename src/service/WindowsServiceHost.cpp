#include "ServiceHost.h"

#include "Files.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace nukleus
{
namespace
{
constexpr DWORD StartWaitHintMs = 30000;
constexpr DWORD StopWaitHintMs = 20000; // The time the SCM is told a stop can take.
} // namespace

class ServiceHost::Impl
{
public:
    Impl(std::string_view serviceName, std::function<void()> stopFunction)
        : m_name(files::fromUtf8(serviceName).wstring()), m_stop(std::move(stopFunction))
    {
        current = this;
        m_finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        // The dispatcher blocks until the service ends, so it runs on its own thread, and the event loop keeps the
        // main thread. Outside the SCM it fails at once, which tells a console start.
        m_dispatcher = std::thread([this] {
            SERVICE_TABLE_ENTRYW table[] = {{m_name.data(), &Impl::serviceMain}, {nullptr, nullptr}};
            if (!StartServiceCtrlDispatcherW(table)) decide(false);
        });
        std::unique_lock lock(m_mutex);
        m_decision.wait(lock, [this] { return m_decided; });
    }

    ~Impl()
    {
        if (m_service && !m_ended) report(SERVICE_STOPPED, NO_ERROR, 0, 0); // Never left running or pending.
        finish();
        if (m_finished) CloseHandle(m_finished);
        current = nullptr;
    }

    bool isService() const { return m_service; }

    // Sets the state the SCM sees. Pending states accept no control and carry a checkpoint and a wait hint.
    void report(DWORD state, DWORD exitCode, DWORD specificExitCode, DWORD waitHintMs)
    {
        if (!m_service || !m_handle) return;
        std::lock_guard lock(m_statusMutex);
        const bool pending = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING;
        SERVICE_STATUS status{};
        status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
        status.dwCurrentState = state;
        status.dwWin32ExitCode = exitCode;
        status.dwServiceSpecificExitCode = specificExitCode;
        status.dwControlsAccepted = state == SERVICE_RUNNING ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN) : 0;
        status.dwCheckPoint = pending ? ++m_checkpoint : 0;
        status.dwWaitHint = pending ? waitHintMs : 0;
        m_status = status;
        SetServiceStatus(m_handle, &status);
    }

    void finish()
    {
        m_ended = true;
        if (m_finished) SetEvent(m_finished);
        if (m_dispatcher.joinable()) m_dispatcher.join();
    }

private:
    void decide(bool isServiceStart)
    {
        std::lock_guard lock(m_mutex);
        m_service = isServiceStart;
        m_decided = true;
        m_decision.notify_all();
    }

    static void WINAPI serviceMain(DWORD, LPWSTR *)
    {
        Impl *self = current;
        if (!self) return;
        self->m_handle = RegisterServiceCtrlHandlerExW(self->m_name.c_str(), &Impl::control, self);
        if (!self->m_handle) { self->decide(false); return; }
        self->decide(true);
        self->report(SERVICE_START_PENDING, NO_ERROR, 0, StartWaitHintMs);
        // The service ends when the main thread reports Stopped; returning earlier would end the process.
        WaitForSingleObject(self->m_finished, INFINITE);
    }

    static DWORD WINAPI control(DWORD code, DWORD, LPVOID, LPVOID context)
    {
        auto *self = static_cast<Impl *>(context);
        switch (code) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            self->report(SERVICE_STOP_PENDING, NO_ERROR, 0, StopWaitHintMs);
            // The listeners and the running job belong to the main thread: it stops them when its loop ends.
            self->m_stop();
            return NO_ERROR;
        case SERVICE_CONTROL_INTERROGATE: {
            std::lock_guard lock(self->m_statusMutex);
            if (self->m_handle) SetServiceStatus(self->m_handle, &self->m_status);
            return NO_ERROR;
        }
        default: return ERROR_CALL_NOT_IMPLEMENTED;
        }
    }

    static inline Impl *current = nullptr;

    std::wstring m_name;
    std::function<void()> m_stop;
    std::thread m_dispatcher;
    std::mutex m_mutex;
    std::condition_variable m_decision;
    bool m_decided = false;
    bool m_service = false;
    bool m_ended = false;
    HANDLE m_finished = nullptr;
    SERVICE_STATUS_HANDLE m_handle = nullptr;
    std::mutex m_statusMutex;
    SERVICE_STATUS m_status{};
    DWORD m_checkpoint = 0;
};

ServiceHost::ServiceHost(std::string_view serviceName, std::function<void()> stop)
    : m_impl(std::make_unique<Impl>(serviceName, std::move(stop)))
{
}

ServiceHost::~ServiceHost() = default;

bool ServiceHost::isService() const { return m_impl->isService(); }

void ServiceHost::startPending() { m_impl->report(SERVICE_START_PENDING, NO_ERROR, 0, StartWaitHintMs); }

void ServiceHost::running() { m_impl->report(SERVICE_RUNNING, NO_ERROR, 0, 0); }

int ServiceHost::failed(int exitCode)
{
    m_impl->report(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR, static_cast<DWORD>(exitCode), 0);
    m_impl->finish();
    return exitCode;
}

void ServiceHost::stopped()
{
    m_impl->report(SERVICE_STOPPED, NO_ERROR, 0, 0);
    m_impl->finish();
}
} // namespace nukleus

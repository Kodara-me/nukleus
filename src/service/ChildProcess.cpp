#include "ChildProcess.h"

#include <boost/asio/buffer.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/readable_pipe.hpp>
#include <boost/process/v2/environment.hpp>
#include <boost/process/v2/process.hpp>
#include <boost/process/v2/start_dir.hpp>
#include <boost/process/v2/stdio.hpp>

#include <array>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#endif

namespace nukleus
{
namespace asio = boost::asio;
namespace process = boost::process::v2;

namespace
{
struct LaunchSettings
{
    bool suspended = false;

#ifdef _WIN32
    template<typename Launcher>
    boost::system::error_code on_setup(Launcher &launcher, const boost::filesystem::path &, const std::wstring &)
    {
        if (suspended) launcher.creation_flags |= CREATE_SUSPENDED;
        return {};
    }
#else
    template<typename Launcher>
    boost::system::error_code on_exec_setup(Launcher &, const boost::filesystem::path &, const char *const *)
    {
        ::setpgid(0, 0);
        ::signal(SIGPIPE, SIG_DFL);
#ifdef __linux__
        // A crashed service must not leave a tool holding GPU memory.
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
        return {};
    }
#endif
};

std::vector<process::environment::key_value_pair> childEnvironment(const std::map<std::string, std::string> &added)
{
    std::vector<process::environment::key_value_pair> result;
    for (const auto &entry : process::environment::current())
        if (!added.contains(entry.key().string())) result.emplace_back(entry);
    for (const auto &[key, value] : added) result.emplace_back(key, value);
    return result;
}
} // namespace

struct ChildProcess::State : std::enable_shared_from_this<ChildProcess::State>
{
    struct Channel
    {
        explicit Channel(asio::io_context &context) : pipe(context) {}
        asio::readable_pipe pipe;
        std::array<char, 65536> buffer;
        bool open = true;
    };

    explicit State(asio::io_context &context) : child(context), output(context), error(context) {}

    process::process child;
    Channel output;
    Channel error;
    OutputHandler onOutput;
    ExitHandler onExit;
    ProcessExit result;
    bool exited = false;

    void deliver(const Channel &channel, std::size_t size) const
    {
        if (size > 0 && onOutput) onOutput({channel.buffer.data(), size}, &channel == &error);
    }

    void readFrom(Channel &channel)
    {
        channel.pipe.async_read_some(asio::buffer(channel.buffer),
            [self = shared_from_this(), &channel](boost::system::error_code code, std::size_t size) {
                self->deliver(channel, size);
                if (!code && !self->exited) { self->readFrom(channel); return; }
                if (self->exited) self->drain(channel);
                channel.open = false;
                self->finishWhenDrained();
            });
    }

    // Reads what the process left, without waiting for a grandchild that may still hold the pipe.
    void drain(Channel &channel)
    {
#ifdef _WIN32
        DWORD available = 0;
        boost::system::error_code code;
        while (::PeekNamedPipe(channel.pipe.native_handle(), nullptr, 0, nullptr, &available, nullptr) && available > 0) {
            const auto size = channel.pipe.read_some(asio::buffer(channel.buffer), code);
            deliver(channel, size);
            if (code) break;
        }
#else
        const int descriptor = channel.pipe.native_handle();
        ::fcntl(descriptor, F_SETFL, ::fcntl(descriptor, F_GETFL) | O_NONBLOCK);
        for (;;) {
            const auto size = ::read(descriptor, channel.buffer.data(), channel.buffer.size());
            if (size < 0 && errno == EINTR) continue;
            if (size <= 0) break;
            deliver(channel, static_cast<std::size_t>(size));
        }
#endif
    }

    void waitForExit()
    {
        child.async_wait([self = shared_from_this()](boost::system::error_code, int) {
            self->exited = true;
            const auto status = self->child.native_exit_code();
#ifdef _WIN32
            self->result = {static_cast<int>(status), false};
#else
            const bool signaled = WIFSIGNALED(status);
            self->result = {signaled ? WTERMSIG(status) : WEXITSTATUS(status), signaled};
#endif
            // The pending reads complete, then empty their pipe.
            boost::system::error_code ignored;
            if (self->output.open) self->output.pipe.cancel(ignored);
            if (self->error.open) self->error.pipe.cancel(ignored);
            self->finishWhenDrained();
        });
    }

    void finishWhenDrained()
    {
        if (!exited || output.open || error.open || !onExit) return;
        // The handler may start another process or destroy this one.
        const auto handler = std::exchange(onExit, {});
        onOutput = {};
        handler(result);
    }
};

ChildProcess::~ChildProcess()
{
    if (!m_state) return;
    m_state->onOutput = {};
    m_state->onExit = {};
    if (!isRunning()) return;
    kill();
    // The caller may remove the files the process was writing.
    waitForExit(std::chrono::seconds(3));
}

bool ChildProcess::start(const ProcessCommand &command, OutputHandler output, ExitHandler exit, bool suspended)
{
    m_state = std::make_shared<State>(m_context);
    m_state->onOutput = std::move(output);
    m_state->onExit = std::move(exit);
    boost::system::error_code error;
    const boost::filesystem::path executable(command.executable.native());
    const auto environment = childEnvironment(command.environment);
    process::process_stdio streams{nullptr, m_state->output.pipe, m_state->error.pipe};
    process::default_process_launcher launcher;
    if (command.workingDirectory.empty())
        m_state->child = launcher(m_context, error, executable, command.arguments, std::move(streams),
                                  process::process_environment(environment), LaunchSettings{suspended});
    else
        m_state->child = launcher(m_context, error, executable, command.arguments, std::move(streams),
                                  process::process_environment(environment), LaunchSettings{suspended},
                                  process::process_start_dir(boost::filesystem::path(command.workingDirectory.native())));
    if (error) {
        m_state->result.startError = error.message();
        m_state->output.open = false;
        m_state->error.open = false;
        m_state->exited = true;
        asio::post(m_context, [state = m_state] { state->finishWhenDrained(); });
        return false;
    }
#ifndef _WIN32
    // Also done by the child before it runs the tool; whichever comes first counts.
    ::setpgid(m_state->child.id(), m_state->child.id());
#endif
    m_state->readFrom(m_state->output);
    m_state->readFrom(m_state->error);
    m_state->waitForExit();
    return true;
}

bool ChildProcess::isRunning() const { return m_state && !m_state->exited; }

std::int64_t ChildProcess::id() const { return isRunning() ? static_cast<std::int64_t>(m_state->child.id()) : 0; }

void ChildProcess::terminate()
{
#ifdef _WIN32
    kill();
#else
    if (isRunning()) ::kill(-m_state->child.id(), SIGTERM);
#endif
}

void ChildProcess::kill()
{
    if (!isRunning()) return;
#ifdef _WIN32
    ::TerminateProcess(m_state->child.native_handle(), 1);
#else
    ::kill(-m_state->child.id(), SIGKILL);
#endif
}

bool ChildProcess::waitForExit(std::chrono::milliseconds timeout) const
{
    if (!isRunning()) return true;
#ifdef _WIN32
    return ::WaitForSingleObject(m_state->child.native_handle(), static_cast<DWORD>(timeout.count())) == WAIT_OBJECT_0;
#else
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        // The process is left for the event loop to collect.
        siginfo_t information{};
        const int status = ::waitid(P_PID, static_cast<id_t>(m_state->child.id()), &information, WEXITED | WNOWAIT | WNOHANG);
        if ((status == 0 && information.si_pid != 0) || (status != 0 && errno == ECHILD)) return true;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
#endif
}

std::optional<ProcessOutput> runAndWait(const ProcessCommand &command, std::chrono::milliseconds timeout)
{
    asio::io_context context;
    ProcessOutput output;
    bool finished = false;
    {
        ChildProcess child(context);
        child.start(command,
            [&output](std::string_view bytes, bool standardError) {
                (standardError ? output.standardError : output.standardOutput).append(bytes);
            },
            [&](const ProcessExit &exit) {
                output.exit = exit;
                finished = true;
            });
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!finished && context.run_one_until(deadline) > 0) {}
    }
    if (!finished) {
        // Collects the killed process.
        context.restart();
        context.run_for(std::chrono::seconds(3));
        return std::nullopt;
    }
    return output;
}

std::string quotedCommandLine(const files::Path &executable, const std::vector<std::string> &arguments)
{
    std::string result;
    const auto append = [&result](std::string_view argument) {
        if (!result.empty()) result += ' ';
        result += '\'';
        for (const char c : argument) {
            if (c == '\'') result += "'\\''";
            else result += c;
        }
        result += '\'';
    };
    append(files::toUtf8(executable));
    for (const auto &argument : arguments) append(argument);
    return result;
}
} // namespace nukleus

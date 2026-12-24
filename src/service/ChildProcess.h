#pragma once

#include "Files.h"

#include <boost/asio/io_context.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus
{
struct ProcessCommand
{
    files::Path executable;
    std::vector<std::string> arguments;
    files::Path workingDirectory = {};                 // The service's own when empty.
    std::map<std::string, std::string> environment = {}; // Added to the service's own.
};

struct ProcessExit
{
    int code = -1; // The signal's number when a signal ended the process.
    bool crashed = false;
    std::string startError = {}; // Set when the process could not start.
    bool succeeded() const { return code == 0 && !crashed && startError.empty(); }
};

// One run of an external tool, without a shell and with an empty standard input. Handlers run from the event
// loop, never from inside start(). The tool leads a process group of its own on Linux, where the stop requests
// reach the whole group; on Windows it starts suspended when a ProcessTree must take it first.
class ChildProcess
{
public:
    using OutputHandler = std::function<void(std::string_view bytes, bool standardError)>;
    using ExitHandler = std::function<void(const ProcessExit &)>;

    explicit ChildProcess(boost::asio::io_context &context) : m_context(context) {}
    // Kills a process that still runs and waits for its end. No handler is called afterwards.
    ~ChildProcess();
    ChildProcess(const ChildProcess &) = delete;
    ChildProcess &operator=(const ChildProcess &) = delete;

    // The exit is reported once, after the output the process left. Returns false when the process did not
    // start; its exit is then reported with a startError.
    bool start(const ProcessCommand &command, OutputHandler output, ExitHandler exit, bool suspended = false);
    bool isRunning() const;
    std::int64_t id() const;
    // Asks the tool to stop. Windows has no such request for a console program: the process is ended.
    void terminate();
    void kill();
    // Blocks until the process ends; its exit is still reported from the event loop.
    bool waitForExit(std::chrono::milliseconds timeout) const;

private:
    struct State;

    boost::asio::io_context &m_context;
    std::shared_ptr<State> m_state;
};

struct ProcessOutput
{
    ProcessExit exit;
    std::string standardOutput;
    std::string standardError;
};

// Runs a short command and waits for it. Nothing when it did not end in time; it is then killed.
std::optional<ProcessOutput> runAndWait(const ProcessCommand &command, std::chrono::milliseconds timeout);

// The command as POSIX shell text, for diagnosis only: nothing is ever run through a shell.
std::string quotedCommandLine(const files::Path &executable, const std::vector<std::string> &arguments);
} // namespace nukleus

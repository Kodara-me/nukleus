#pragma once

#include "ChildProcess.h"
#include "Timer.h"

#include <nukleus/protocol/ModelOptions.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace nukleus
{
struct LlamaCompletionResult
{
    ProcessExit exit;
    std::string output;
    std::string standardError; // Its trailing 4096 bytes.
    bool timedOut = false;
    bool outputExceeded = false; // More than 1 MiB.
};

// Runs llama-completion, one reply at a time.
class LlamaCompletionRunner
{
public:
    using FinishedHandler = std::function<void(const LlamaCompletionResult &)>;

    // The executable is a path, or a name looked up on PATH at each start.
    LlamaCompletionRunner(boost::asio::io_context &context, std::string executable, std::chrono::milliseconds timeout,
                          FinishedHandler finished);

    bool isAvailable() const;
    // The result is reported from the event loop, a failed start included.
    void run(const StringList &arguments);
    // Kills the running process; its result follows.
    void cancel() { if (m_process) m_process->kill(); }

private:
    void readOutput(std::string_view bytes, bool standardError);
    void finish(const ProcessExit &exit);

    boost::asio::io_context &m_context;
    std::string m_executable;
    std::chrono::milliseconds m_timeout;
    FinishedHandler m_finished;
    std::unique_ptr<ChildProcess> m_process; // Set while a run is in progress.
    Timer m_timer;
    LlamaCompletionResult m_result;
};
} // namespace nukleus

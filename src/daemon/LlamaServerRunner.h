#pragma once

#include "ChildProcess.h"
#include "LoopbackHttp.h"
#include "Timer.h"

#include <nukleus/protocol/Json.h>
#include <nukleus/protocol/ModelOptions.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace nukleus
{
// Launch settings of a llama-server process; a request with different settings restarts it.
struct LlamaServerLaunch
{
    std::string modelPath;
    int contextLength = 0;
    StringList arguments; // Model layers, KV cache, attention, chat template and reasoning arguments.
    bool operator==(const LlamaServerLaunch &) const = default;
};

struct LlamaServerReply
{
    bool succeeded = false;
    std::string content; // Raw assistant content; the daemon cleans it.
    std::string finishReason;
    int promptTokens = -1;
    int completionTokens = -1;
    bool coldStart = false; // The request loaded the model.
    std::string errorCode;
    std::string message;
};

// Owns one loopback llama-server child, keeps its model loaded between chat requests and unloads it on demand or
// after an idle period.
class LlamaServerRunner
{
public:
    using FinishedHandler = std::function<void(const LlamaServerReply &)>;

    // The executable is a path, or a name looked up on PATH at each start.
    LlamaServerRunner(boost::asio::io_context &context, std::string executable, std::chrono::milliseconds idle,
                      FinishedHandler finished);
    ~LlamaServerRunner();
    LlamaServerRunner(const LlamaServerRunner &) = delete;
    LlamaServerRunner &operator=(const LlamaServerRunner &) = delete;

    bool isAvailable() const;
    bool isRunning() const { return m_process && m_process->isRunning(); }
    // Starts or reuses the server, waits until it is healthy and posts one chat completion. An empty body only
    // loads the model and reports success once it is ready.
    void run(const LlamaServerLaunch &launch, const Json &body, std::chrono::milliseconds timeout);
    // Abandons the active request and kills the server; the finished handler receives chat-canceled.
    void cancel();
    // Unloads the model synchronously; used before other GPU work and after the idle period.
    void stop();

private:
    void startProcess();
    void scheduleHealthPoll();
    void pollHealth();
    void sendRequest();
    void serve();
    void handleReply(const LoopbackReply &reply);
    void handleExit(const ProcessExit &exit);
    void killProcess();
    void fail(std::string code, std::string message);
    void finish(LlamaServerReply reply);
    void abortRequests();
    std::string diagnostics() const;

    boost::asio::io_context &m_context;
    std::string m_executable;
    std::chrono::milliseconds m_idle;
    FinishedHandler m_finished;
    std::unique_ptr<files::TemporaryDirectory> m_keyDirectory;
    std::unique_ptr<ChildProcess> m_process;
    std::unique_ptr<LoopbackHttp> m_health;
    std::unique_ptr<LoopbackHttp> m_request;
    Timer m_healthTimer;
    Timer m_idleTimer;
    Timer m_timeout;
    LlamaServerLaunch m_launch;
    Json m_body;
    std::string m_apiKey;
    std::string m_log;
    std::uint16_t m_port = 0;
    bool m_active = false;
    bool m_ready = false;
    bool m_coldStart = false;
    int m_startAttempts = 0;
};
} // namespace nukleus

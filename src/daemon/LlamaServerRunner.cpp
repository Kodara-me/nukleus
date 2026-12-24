#include "LlamaServerRunner.h"

#include <nukleus/protocol/Text.h>

#include <boost/asio/ip/tcp.hpp>

#include <utility>

namespace nukleus
{
namespace
{
using namespace std::chrono_literals;
constexpr auto HealthPollInterval = 250ms;
constexpr std::size_t LogTailBytes = 4096;

std::uint16_t freeLoopbackPort()
{
    using boost::asio::ip::tcp;
    boost::asio::io_context context;
    tcp::acceptor probe(context);
    boost::system::error_code error;
    if (probe.open(tcp::v4(), error)) return 0;
    if (probe.bind({boost::asio::ip::address_v4::loopback(), 0}, error)) return 0;
    const auto endpoint = probe.local_endpoint(error);
    return error ? 0 : endpoint.port();
}
} // namespace

LlamaServerRunner::LlamaServerRunner(boost::asio::io_context &context, std::string executable, std::chrono::milliseconds idle,
                                     FinishedHandler finished)
    : m_context(context), m_executable(std::move(executable)), m_idle(idle), m_finished(std::move(finished)),
      m_healthTimer(context), m_idleTimer(context), m_timeout(context)
{
}

LlamaServerRunner::~LlamaServerRunner()
{
    m_active = false;
    stop();
}

bool LlamaServerRunner::isAvailable() const { return !files::findExecutable(m_executable).empty(); }

void LlamaServerRunner::run(const LlamaServerLaunch &launch, const Json &body, std::chrono::milliseconds timeout)
{
    m_idleTimer.stop();
    const bool reuse = isRunning() && m_ready && m_launch == launch;
    // Unload a different model before the request becomes active, so its exit is not reported as a failure.
    if (!reuse) stop();
    m_active = true;
    m_body = body;
    m_coldStart = !reuse;
    m_timeout.start(timeout, [this] {
        if (!m_active) return;
        killProcess();
        fail("chat-timeout", "The text chat did not finish in time");
    });
    if (reuse) { serve(); return; }
    m_launch = launch;
    m_startAttempts = 0;
    startProcess();
}

void LlamaServerRunner::cancel()
{
    if (!m_active) return;
    killProcess();
    fail("chat-canceled", "The text chat was canceled");
}

void LlamaServerRunner::killProcess()
{
    abortRequests();
    m_ready = false; // A dying server is never reused.
    if (m_process) m_process->kill();
}

void LlamaServerRunner::stop()
{
    m_idleTimer.stop();
    m_healthTimer.stop();
    abortRequests();
    if (isRunning()) {
        m_process->terminate();
        if (!m_process->waitForExit(5s)) {
            m_process->kill();
            m_process->waitForExit(1s);
        }
    }
    m_process.reset();
    m_ready = false;
}

void LlamaServerRunner::startProcess()
{
    ++m_startAttempts;
    m_port = freeLoopbackPort();
    // The key stays out of the command line, which other local users can read.
    m_keyDirectory = std::make_unique<files::TemporaryDirectory>();
    m_apiKey = files::randomHex(64);
    const auto keyFile = m_keyDirectory->file("api-key");
    if (m_port == 0 || m_apiKey.empty() || !m_keyDirectory->isValid() || !files::write(keyFile, m_apiKey)) {
        fail("chat-failed", "Could not prepare llama-server");
        return;
    }
    StringList arguments{"--model", m_launch.modelPath, "--ctx-size", std::to_string(m_launch.contextLength)};
    arguments.insert(arguments.end(), m_launch.arguments.begin(), m_launch.arguments.end());
    for (const auto &argument : {std::string("--host"), std::string("127.0.0.1"), std::string("--port"), std::to_string(m_port),
                                 std::string("--api-key-file"), files::toUtf8(keyFile), std::string("--no-webui"),
                                 std::string("--parallel"), std::string("1"), std::string("--jinja")})
        arguments.push_back(argument);
    m_log.clear();
    m_ready = false;
    const auto resolved = files::findExecutable(m_executable);
    m_process = std::make_unique<ChildProcess>(m_context);
    m_process->start({resolved.empty() ? files::fromUtf8(m_executable) : resolved, arguments},
        [this](std::string_view bytes, bool) { m_log = text::tail(m_log.append(bytes), LogTailBytes); },
        [this](const ProcessExit &exit) { handleExit(exit); });
    scheduleHealthPoll();
}

void LlamaServerRunner::scheduleHealthPoll()
{
    m_healthTimer.start(HealthPollInterval, [this] { pollHealth(); });
}

void LlamaServerRunner::pollHealth()
{
    if (!isRunning()) return; // Its exit is about to be reported.
    m_health = std::make_unique<LoopbackHttp>(m_context, LoopbackHttp::Request{m_port, "/health", m_apiKey},
        [this](const LoopbackReply &reply) {
            m_health.reset();
            if (!m_active || m_ready) return;
            // 503 while the model loads; connection errors until the listener is up.
            if (reply.status != 200) { scheduleHealthPoll(); return; }
            m_ready = true;
            serve();
        });
}

void LlamaServerRunner::serve()
{
    if (m_body.empty()) {
        LlamaServerReply loaded;
        loaded.succeeded = true;
        finish(std::move(loaded));
    } else {
        sendRequest();
    }
}

void LlamaServerRunner::sendRequest()
{
    m_request = std::make_unique<LoopbackHttp>(m_context,
        LoopbackHttp::Request{m_port, "/v1/chat/completions", m_apiKey, json::dump(m_body)},
        [this](const LoopbackReply &reply) {
            m_request.reset();
            if (m_active) handleReply(reply);
        });
}

void LlamaServerRunner::handleReply(const LoopbackReply &reply)
{
    if (reply.tooLarge) { fail("chat-output-too-large", "The text chat reply exceeded 1 MiB"); return; }
    if (reply.status == 0) {
        // It dropped the request, most often because it is crashing: the next chat needs a new one.
        killProcess();
        fail("chat-failed", "llama-server request failed: " + reply.error + diagnostics());
        return;
    }
    const Json object = json::parse(reply.body).value_or(Json());
    const Json &error = json::member(object, "error");
    const Json &choices = json::array(json::member(object, "choices"));
    if (reply.status == 200 && !choices.empty()) {
        const Json &choice = choices.front();
        const Json &usage = json::member(object, "usage");
        LlamaServerReply result;
        result.succeeded = true;
        result.content = json::toString(json::member(json::member(choice, "message"), "content"));
        result.finishReason = json::toString(json::member(choice, "finish_reason"));
        result.promptTokens = json::toInt(json::member(usage, "prompt_tokens"), -1);
        result.completionTokens = json::toInt(json::member(usage, "completion_tokens"), -1);
        finish(std::move(result));
    } else if (reply.status == 400 && json::toString(json::member(error, "type")) == "exceed_context_size_error") {
        fail("chat-context-exceeded",
             "The conversation needs " + std::to_string(json::toInt(json::member(error, "n_prompt_tokens")))
                 + " tokens but the context holds " + std::to_string(json::toInt(json::member(error, "n_ctx"))));
    } else {
        const auto detail = json::toString(json::member(error, "message"), std::string_view(reply.body).substr(0, LogTailBytes));
        fail("chat-failed", "llama-server returned HTTP " + std::to_string(reply.status) + ": " + detail);
    }
}

void LlamaServerRunner::handleExit(const ProcessExit &exit)
{
    const bool wasReady = m_ready;
    m_process.reset();
    m_ready = false;
    m_healthTimer.stop();
    m_idleTimer.stop();
    if (!m_active) return;
    if (!exit.startError.empty()) { fail("chat-failed", "Could not start llama-server: " + exit.startError); return; }
    abortRequests();
    // Another process may take the probed port before llama-server binds it; try a fresh one once.
    if (!wasReady && m_startAttempts < 2 && m_log.find("bind") != std::string::npos) {
        startProcess();
        return;
    }
    const auto reason = exit.crashed ? std::string("crashed") : "exit code " + std::to_string(exit.code);
    fail("chat-failed", "llama-server stopped (" + reason + ")" + diagnostics());
}

void LlamaServerRunner::abortRequests()
{
    m_request.reset();
    m_health.reset();
}

std::string LlamaServerRunner::diagnostics() const
{
    const auto log = text::trimmed(m_log);
    return log.empty() ? std::string() : "\n" + log;
}

void LlamaServerRunner::fail(std::string code, std::string message)
{
    LlamaServerReply reply;
    reply.errorCode = std::move(code);
    reply.message = std::move(message);
    finish(std::move(reply));
}

void LlamaServerRunner::finish(LlamaServerReply reply)
{
    if (!m_active) return;
    m_active = false;
    m_timeout.stop();
    m_healthTimer.stop();
    reply.coldStart = m_coldStart;
    if (isRunning() && m_ready) m_idleTimer.start(m_idle, [this] { stop(); });
    m_finished(reply);
}
} // namespace nukleus

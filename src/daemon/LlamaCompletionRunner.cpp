#include "LlamaCompletionRunner.h"

#include <nukleus/protocol/Text.h>

#include <utility>

namespace nukleus
{
namespace
{
constexpr std::size_t MaximumOutputBytes = 1024 * 1024;
constexpr std::size_t ErrorTailBytes = 4096;
} // namespace

LlamaCompletionRunner::LlamaCompletionRunner(boost::asio::io_context &context, std::string executable,
                                             std::chrono::milliseconds timeout, FinishedHandler finished)
    : m_context(context), m_executable(std::move(executable)), m_timeout(timeout), m_finished(std::move(finished)), m_timer(context)
{
}

bool LlamaCompletionRunner::isAvailable() const { return !files::findExecutable(m_executable).empty(); }

void LlamaCompletionRunner::run(const StringList &arguments)
{
    m_result = {};
    m_timer.start(m_timeout, [this] {
        m_result.timedOut = true;
        cancel();
    });
    const auto resolved = files::findExecutable(m_executable);
    m_process = std::make_unique<ChildProcess>(m_context);
    m_process->start({resolved.empty() ? files::fromUtf8(m_executable) : resolved, arguments},
        [this](std::string_view bytes, bool standardError) { readOutput(bytes, standardError); },
        [this](const ProcessExit &exit) { finish(exit); });
}

void LlamaCompletionRunner::readOutput(std::string_view bytes, bool standardError)
{
    if (standardError) {
        m_result.standardError = text::tail(m_result.standardError.append(bytes), ErrorTailBytes);
    } else if (m_result.output.size() + bytes.size() > MaximumOutputBytes) {
        m_result.outputExceeded = true;
        cancel();
    } else {
        m_result.output += bytes;
    }
}

void LlamaCompletionRunner::finish(const ProcessExit &exit)
{
    m_timer.stop();
    m_process.reset();
    m_result.exit = exit;
    m_result.standardError += exit.startError;
    // The handler may start the next run.
    const auto result = std::exchange(m_result, {});
    m_finished(result);
}
} // namespace nukleus

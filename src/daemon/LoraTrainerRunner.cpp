#include "LoraTrainerRunner.h"

#include "Log.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>
#include <utility>

namespace nukleus
{
namespace
{
constexpr std::size_t ErrorTailBytes = 16384;
constexpr auto VersionTimeout = std::chrono::seconds(15);
// Percentages of a training job: the stages before it take 0-4, the steps 5-95, and saving and completion the
// rest.
constexpr int FirstStepPercentage = 5;
constexpr int StepPercentageSpan = 90;
} // namespace

LoraTrainerRunner::LoraTrainerRunner(boost::asio::io_context &context, files::Path trainerDirectory, Events events)
    : m_context(context), m_directory(std::move(trainerDirectory)), m_events(std::move(events))
{
}

files::Path LoraTrainerRunner::pythonPath() const
{
#ifdef _WIN32
    return m_directory / "venv/Scripts/python.exe";
#else
    return m_directory / "venv/bin/python";
#endif
}

bool LoraTrainerRunner::isReady() const
{
    if (m_directory.empty() || !files::isFile(scriptPath()) || !files::isFile(pythonPath())) return false;
    const auto version = runAndWait({pythonPath(), {"--version"}}, VersionTimeout);
    return version && version->exit.succeeded();
}

StringList LoraTrainerRunner::scriptArguments(const StringList &arguments) const
{
    StringList all{files::toUtf8(scriptPath())};
    all.insert(all.end(), arguments.begin(), arguments.end());
    return all;
}

std::string LoraTrainerRunner::commandLine(const StringList &arguments) const
{
    return quotedCommandLine(pythonPath(), scriptArguments(arguments));
}

bool LoraTrainerRunner::run(const StringList &arguments, const files::Path &workingDirectory,
                            const std::map<std::string, std::string> &environment, int totalSteps)
{
    if (m_process) return false;
    m_command = commandLine(arguments);
    m_totalSteps = std::max(totalSteps, 1);
    m_lastStep = -1;
    m_canceled = false;
    m_attachFailed = false;
    m_processDone = false;
    m_treeEnded = false;
    m_exit = {};
    m_outputLines.clear();
    m_errorLines.clear();
    m_standardError.clear();
    logInfo("[Nukleus][lora-trainer] Starting LoRA training");
    logInfo("[Nukleus][lora-trainer] Working directory: " + files::toUtf8(workingDirectory));
    logInfo("[Nukleus][lora-trainer] Command:\n" + m_command);

    m_process = std::make_unique<ChildProcess>(m_context);
    m_tree = std::make_unique<ProcessTree>(m_context);
    const bool started = m_process->start({pythonPath(), scriptArguments(arguments), workingDirectory, environment},
        [this](std::string_view bytes, bool standardError) { readOutput(bytes, standardError); },
        [this](const ProcessExit &exit) { processFinished(exit); }, true);
    if (std::string error; started && !m_tree->attach(*m_process, &error)) {
        m_attachFailed = true;
        m_standardError += error + '\n';
        logWarning("[Nukleus][lora-trainer] " + error);
        m_process->kill();
    }
    return true;
}

void LoraTrainerRunner::cancel()
{
    if (!m_process || m_canceled) return;
    m_canceled = true;
    m_tree->stop([this] {
        m_treeEnded = true;
        finish();
    });
}

void LoraTrainerRunner::processFinished(const ProcessExit &exit)
{
    // The last, unterminated line of each stream.
    if (const auto rest = m_outputLines.takeRest(); !rest.empty()) processLine(rest, false);
    if (const auto rest = m_errorLines.takeRest(); !rest.empty()) processLine(rest, true);
    if (!exit.startError.empty()) m_standardError += exit.startError + '\n';
    m_exit = exit;
    m_processDone = true;
    // The trainer's children are stopped at every end of a run, not only on cancellation: none may still hold the
    // GPU when the next job starts. Does nothing when a cancellation is already stopping them.
    m_tree->stop([this] {
        m_treeEnded = true;
        finish();
    });
    finish();
}

void LoraTrainerRunner::finish()
{
    if (!m_processDone || !m_treeEnded) return;
    LoraTrainerResult result;
    result.canceled = m_canceled;
    result.exitCode = m_exit.code;
    result.succeeded = m_exit.succeeded() && !m_canceled && !m_attachFailed;
    result.command = std::move(m_command);
    result.standardError = std::move(m_standardError);
    logInfo("[Nukleus][lora-trainer] Finished (exit code " + std::to_string(result.exitCode)
            + (result.canceled ? ", canceled)" : ")"));
    m_tree.reset();
    m_process.reset();
    // The handler may start the next run.
    m_events.finished(result);
}

void LoraTrainerRunner::readOutput(std::string_view bytes, bool standardError)
{
    (standardError ? m_errorLines : m_outputLines).append(bytes,
        [this, standardError](const std::string &line) { processLine(line, standardError); },
        // A progress bar is redrawn in place and ends with no terminator until it completes: read it now.
        [this](const std::string &partial) { if (const auto step = findTrainingStep(partial)) reportStep(*step); });
}

void LoraTrainerRunner::processLine(const std::string &line, bool standardError)
{
    if (const auto step = findTrainingStep(line)) { reportStep(*step); return; }
    logInfo("[lora-trainer][" + std::string(standardError ? "stderr" : "stdout") + "] " + line);
    if (standardError) m_standardError = text::tail(m_standardError + line + '\n', ErrorTailBytes);
}

void LoraTrainerRunner::reportStep(int step)
{
    // A step is reported once, and only when it moves forward.
    step = std::clamp(step, 0, m_totalSteps);
    if (step <= m_lastStep) return;
    m_lastStep = step;
    const auto percentage = FirstStepPercentage + static_cast<int>(static_cast<std::int64_t>(step) * StepPercentageSpan / m_totalSteps);
    m_events.progress({ProgressStage::Training, step, m_totalSteps, percentage,
                       "Training step " + std::to_string(step) + " / " + std::to_string(m_totalSteps)});
}
} // namespace nukleus

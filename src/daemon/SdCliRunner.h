#pragma once

#include "ChildProcess.h"
#include "GenerationRequest.h"
#include "SdCliProgressParser.h"
#include "Timer.h"
#include "ToolOutput.h"

#include <nukleus/protocol/ModelOptions.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace nukleus
{
// What sd-cli's --help text says about the options image.animate validates against it.
struct SdCliHelp
{
    HelpChoices choices; // sd-cli flag -> accepted names ("one of [...]", examples, presets).
    std::optional<int> defaultFps;
    std::optional<int> defaultSteps;
};

struct SdCliResult
{
    bool succeeded = false;
    int exitCode = -1;
    StringList arguments;
    std::string standardOutput;
    std::string standardError;
};

// Runs sd-cli, one job at a time. Events are called from the event loop, never from inside a run function, except
// for the first progress of a run.
class SdCliRunner
{
public:
    struct Events
    {
        std::function<void(const Progress &)> progress;
        std::function<void(std::string_view stream, const std::string &line)> output;
        std::function<void(const SdCliResult &)> finished;
    };

    SdCliRunner(boost::asio::io_context &context, files::Path executable, Events events);

    const files::Path &executable() const { return m_executable; }
    std::string commandLine(const StringList &arguments) const { return quotedCommandLine(m_executable, arguments); }
    // Parses the names listed for animationHelpChoiceFlags() and the --fps and --steps defaults.
    static SdCliHelp parseHelp(std::string_view help);

    // Each returns false when a run is in progress.
    bool runGeneration(const GenerationRequest &request);
    // Runs sd-cli -M vid_gen with complete arguments; progress counts both sampling passes up to totalSteps, or up
    // to the total read from sd-cli's counters when it is unknown. With postProcessed, its success reports no
    // saving or completion progress: the post-processing step does.
    bool runVideo(const StringList &arguments, std::optional<int> totalSteps, bool twoPasses, bool postProcessed);
    // Reports neither progress nor output.
    bool runUpscale(const StringList &arguments);
    void cancel();

private:
    bool start(const StringList &arguments, const std::optional<Progress> &preparing);
    void reportStart(); // Once per run.
    void readOutput(std::string_view bytes, bool standardError);
    void processLine(const std::string &line, bool standardError);
    void report(const std::optional<Progress> &progress) const;
    void finish(const ProcessExit &exit);

    boost::asio::io_context &m_context;
    files::Path m_executable;
    Events m_events;
    std::unique_ptr<ChildProcess> m_process; // Set while a run is in progress.
    Timer m_killTimer;
    SdCliProgressParser m_parser;
    SdCliResult m_result;
    LineReader m_outputLines;
    LineReader m_errorLines;
    bool m_quiet = false;
    bool m_startReported = false;
    bool m_memoryFailure = false;
    std::chrono::steady_clock::time_point m_started;
};

// sd-cli's arguments for an image job.
StringList generationArguments(const GenerationRequest &request);
} // namespace nukleus

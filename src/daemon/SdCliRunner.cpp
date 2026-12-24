#include "SdCliRunner.h"

#include "Log.h"

#include <nukleus/protocol/Text.h>

#include <boost/asio/post.hpp>

#include <charconv>
#include <cstdio>
#include <utility>

namespace nukleus
{
namespace
{
constexpr auto TerminateGrace = std::chrono::seconds(3);

// Text with every run of white space as one space.
std::string simplified(std::string_view value)
{
    std::string result;
    for (const char c : value) {
        const bool space = c == ' ' || (c >= '\t' && c <= '\r');
        if (!space) result += c;
        else if (!result.empty() && result.back() != ' ') result += ' ';
    }
    if (result.ends_with(' ')) result.pop_back();
    return result;
}

// An option's description: its own line and the indented continuation lines that follow it.
std::string helpDescription(const StringList &lines, std::string_view flag)
{
    for (std::size_t i = 0; i < lines.size(); ++i) {
        auto line = simplified(lines[i]) + " ";
        // "-s, --seed <int>"
        const bool shortForm = line.size() > 4 && line[0] == '-' && line[1] != '-' && line.compare(2, 2, ", ") == 0;
        if (!std::string_view(line).substr(shortForm ? 4 : 0).starts_with(std::string(flag) + " ")) continue;
        for (auto next = i + 1; next < lines.size(); ++next) {
            const auto continuation = simplified(lines[next]);
            if (continuation.empty() || continuation.starts_with('-')) break;
            line += continuation + " ";
        }
        return simplified(line);
    }
    return {};
}

// What stands between two marks; up to the end of the text when the second is empty.
std::optional<std::string> between(std::string_view text, std::string_view start, std::string_view end)
{
    const auto position = text.find(start);
    if (position == std::string_view::npos) return std::nullopt;
    const auto rest = text.substr(position + start.size());
    const auto stop = end.empty() ? rest.size() : rest.find(end);
    return stop == std::string_view::npos ? std::nullopt : std::optional<std::string>(rest.substr(0, stop));
}

std::optional<int> numberDefault(std::string_view description)
{
    const auto text = between(description, "(default: ", ")");
    int value = 0;
    if (!text) return std::nullopt;
    const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), value);
    return error == std::errc() && end == text->data() + text->size() ? std::optional(value) : std::nullopt;
}
} // namespace

SdCliHelp SdCliRunner::parseHelp(std::string_view help)
{
    const auto lines = text::split(help, '\n');
    SdCliHelp result;
    for (const auto &flag : animationHelpChoiceFlags()) {
        const auto description = helpDescription(lines, flag);
        auto list = between(description, "one of [", "]");
        if (!list) list = between(description, "examples: ", ")");
        if (!list) list = between(description, "preset: ", "");
        if (!list) continue;
        auto &names = result.choices[flag];
        for (auto name : text::split(*list, ',')) {
            name = text::trimmed(name);
            while (name.ends_with('.')) name.pop_back();
            if (!name.empty()) names.push_back(name);
        }
    }
    result.defaultFps = numberDefault(helpDescription(lines, "--fps"));
    result.defaultSteps = numberDefault(helpDescription(lines, "--steps"));
    return result;
}

StringList generationArguments(const GenerationRequest &request)
{
    // Each LoRA of the request is a tag at the end of the prompt, unless its weight is 0; the directory only
    // follows a tag, so a job without LoRAs is unchanged.
    std::string prompt = request.prompt;
    bool loraTag = false;
    for (const auto &[name, weight] : request.loras) {
        if (weight == 0) continue;
        prompt += " <lora:" + name + ":" + text::number(weight, 15) + ">";
        loraTag = true;
    }
    StringList arguments{request.diffusionModel ? "--diffusion-model" : "--model", request.modelPath,
                         "--prompt", prompt,
                         "--negative-prompt", request.negativePrompt,
                         "--width", std::to_string(request.width),
                         "--height", std::to_string(request.height),
                         "--steps", std::to_string(request.steps),
                         "--cfg-scale", text::number(request.cfgScale, 17),
                         "--seed", std::to_string(request.seed),
                         "--output", request.outputPath,
                         "--offload-to-cpu", "--diffusion-fa", "--vae-conv-direct"};
    const auto add = [&arguments](std::initializer_list<std::string> values) { arguments.insert(arguments.end(), values); };
    if (!request.sampler.empty()) add({"--sampling-method", request.sampler});
    if (!request.scheduler.empty()) add({"--scheduler", request.scheduler});
    if (!request.vaePath.empty()) add({"--vae", request.vaePath});
    if (!request.llmPath.empty()) add({"--llm", request.llmPath});
    if (!request.llmVisionPath.empty()) add({"--llm_vision", request.llmVisionPath});
    for (const auto &path : request.referenceImagePaths) add({"-r", path});
    if (!request.referenceImagePaths.empty()) add({"--flow-shift", "3", "--model-args", "qwen_image_zero_cond_t=true"});
    if (!request.baseImagePath.empty()) {
        add({"--init-img", request.baseImagePath, "--strength", text::number(request.baseImageStrength, 17)});
        if (!request.maskImagePath.empty()) add({"--mask", request.maskImagePath});
    }
    if (!request.controlNetPath.empty() && !request.controlImagePath.empty())
        add({"--control-net", request.controlNetPath, "--control-image", request.controlImagePath,
             "--control-strength", text::number(request.controlStrength)});
    if (loraTag) add({"--lora-model-dir", request.loraDirectory});
    if (request.clipSkip > 0) add({"--clip-skip", std::to_string(request.clipSkip)});
    return arguments;
}

SdCliRunner::SdCliRunner(boost::asio::io_context &context, files::Path executable, Events events)
    : m_context(context), m_executable(std::move(executable)), m_events(std::move(events)), m_killTimer(context)
{
}

bool SdCliRunner::runGeneration(const GenerationRequest &request)
{
    if (m_process) return false;
    logInfo("[Nukleus][sd-cli] Starting image generation");
    return start(generationArguments(request), m_parser.begin(request.steps));
}

bool SdCliRunner::runVideo(const StringList &arguments, std::optional<int> totalSteps, bool twoPasses, bool postProcessed)
{
    if (m_process) return false;
    logInfo("[Nukleus][sd-cli] Starting image-to-video generation");
    return start(arguments, m_parser.beginVideo(totalSteps, twoPasses, postProcessed));
}

bool SdCliRunner::runUpscale(const StringList &arguments) { return !m_process && start(arguments, std::nullopt); }

bool SdCliRunner::start(const StringList &arguments, const std::optional<Progress> &preparing)
{
    m_quiet = !preparing;
    m_memoryFailure = false;
    m_result = {};
    m_result.arguments = arguments;
    m_outputLines.clear();
    m_errorLines.clear();
    m_started = std::chrono::steady_clock::now();
    report(preparing);
    logInfo("[Nukleus][sd-cli] Command:\n" + commandLine(arguments));
    m_process = std::make_unique<ChildProcess>(m_context);
    const bool started = m_process->start({m_executable, arguments},
        [this](std::string_view bytes, bool standardError) { readOutput(bytes, standardError); },
        [this](const ProcessExit &exit) { finish(exit); });
    // Once the queue has been told of this job, and before any output: a fast tool's first line may already be waiting.
    m_startReported = !started || m_quiet;
    boost::asio::post(m_context, [this, running = m_process.get()] {
        if (m_process.get() == running) reportStart();
    });
    return true;
}

void SdCliRunner::cancel()
{
    if (!m_process) return;
    m_process->terminate();
    m_killTimer.start(TerminateGrace, [this] { if (m_process) m_process->kill(); });
}

void SdCliRunner::report(const std::optional<Progress> &progress) const
{
    if (progress) m_events.progress(*progress);
}

void SdCliRunner::reportStart()
{
    if (!std::exchange(m_startReported, true)) report(m_parser.starting());
}

void SdCliRunner::readOutput(std::string_view bytes, bool standardError)
{
    if (m_quiet) return;
    reportStart();
    (standardError ? m_result.standardError : m_result.standardOutput).append(bytes);
    (standardError ? m_errorLines : m_outputLines).append(bytes,
        [this, standardError](const std::string &line) { processLine(line, standardError); },
        // The progress bar's current counter has no terminator until the next redraw; read it now instead of one
        // step late. Its full line is still logged when it ends.
        [this](const std::string &partial) { report(m_parser.processPartialLine(partial)); });
}

void SdCliRunner::processLine(const std::string &line, bool standardError)
{
    const std::string_view stream = standardError ? "stderr" : "stdout";
    logInfo("[sd-cli][" + std::string(stream) + "] " + line);
    m_events.output(stream, line);
    const bool fatal = text::containsIgnoringCase(line, "[ERROR") || text::containsIgnoringCase(line, "fatal");
    if (!m_memoryFailure && fatal
        && (text::containsIgnoringCase(line, "ErrorOutOfDeviceMemory") || text::containsIgnoringCase(line, "ErrorOutOfHostMemory"))) {
        m_memoryFailure = true;
        m_result.standardError += "\nBackend memory allocation failed: " + line;
        // The queue and the temporary files are released once the process has ended.
        m_process->kill();
    }
    report(m_parser.processLine(line));
}

void SdCliRunner::finish(const ProcessExit &exit)
{
    m_killTimer.stop();
    reportStart();
    if (const auto rest = m_outputLines.takeRest(); !rest.empty()) processLine(rest, false);
    if (const auto rest = m_errorLines.takeRest(); !rest.empty()) processLine(rest, true);
    m_result.succeeded = exit.succeeded() && !m_memoryFailure;
    m_result.exitCode = exit.code;
    m_result.standardError += exit.startError;
    if (!m_quiet) report(m_result.succeeded ? m_parser.complete() : m_parser.failed());
    char elapsed[32];
    std::snprintf(elapsed, sizeof(elapsed), "%.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - m_started).count());
    logInfo("[Nukleus][sd-cli] Finished with exit code " + std::to_string(exit.code) + " after " + elapsed);
    m_process.reset();
    // The handler may start the next run.
    const auto result = std::exchange(m_result, {});
    m_events.finished(result);
}
} // namespace nukleus

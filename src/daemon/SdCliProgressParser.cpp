#include "SdCliProgressParser.h"

#include "ToolOutput.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>

namespace nukleus
{
namespace
{
using Stage = ProgressStage;

std::string stepText(std::string_view label, int step, int total)
{
    return std::string(label) + " " + std::to_string(step) + " / " + std::to_string(total);
}

// Sampling takes 15 to 90 percent of a job.
int samplingPercentage(int completed, int total) { return 15 + (completed * 75 + total / 2) / total; }

bool mentions(std::string_view line, std::string_view part) { return text::containsIgnoringCase(line, part); }
} // namespace

Progress SdCliProgressParser::begin(int samplingSteps)
{
    *this = {};
    m_samplingSteps = samplingSteps;
    return {.statusText = "Preparing generation…"};
}

Progress SdCliProgressParser::beginVideo(std::optional<int> totalSteps, bool twoPasses, bool postProcessed)
{
    begin(totalSteps.value_or(0));
    m_video = true;
    m_postProcessed = postProcessed;
    m_expectedTotalSteps = totalSteps && *totalSteps > 0 ? totalSteps : std::nullopt;
    m_twoPasses = twoPasses;
    return {.statusText = "Preparing animation…"};
}

std::optional<Progress> SdCliProgressParser::starting()
{
    return update(Stage::Starting, 2, m_video ? "Starting animation…" : "Starting image generation…");
}

int SdCliProgressParser::videoTotalSteps(int passSteps) const
{
    // sd-cli may adjust the step count (custom sigmas), so the counters raise the expected total when needed.
    // Without an expected total, the second pass is estimated as long as the first until it starts.
    const int remainingPass = !m_expectedTotalSteps && m_twoPasses && m_passIndex == 0 ? passSteps : 0;
    return std::max(m_expectedTotalSteps.value_or(0), m_completedPassSteps + passSteps + remainingPass);
}

void SdCliProgressParser::finishVideoPass()
{
    m_completedPassSteps += m_passSteps;
    m_passSteps = 0;
    ++m_passIndex;
}

std::optional<Progress> SdCliProgressParser::processVideoLine(std::string_view line)
{
    if (mentions(line, "loading model from") || mentions(line, "loading high noise model from")
        || mentions(line, "loading diffusion model from") || mentions(line, "loading high noise diffusion model from"))
        return update(Stage::LoadingModel, 5, "Loading animation model…");
    // Printed once the conditions are ready, just before the first sampling step.
    if (!m_samplingStarted && findVideoFrames(line)) {
        m_samplingStarted = true;
        if (!m_expectedTotalSteps) return update(Stage::Sampling, 15, "Sampling video…");
        return update(Stage::Sampling, 15, stepText("Sampling video", 1, *m_expectedTotalSteps), 1, *m_expectedTotalSteps);
    }
    if (m_samplingStarted && !m_samplingDone && line.find("sampling(high noise) completed") != std::string_view::npos) {
        finishVideoPass();
        return std::nullopt;
    }
    if (m_samplingStarted && !m_samplingDone && line.find("sampling completed") != std::string_view::npos) {
        m_samplingDone = true;
        finishVideoPass();
        const int total = videoTotalSteps(0);
        if (total <= 0) return update(Stage::Sampling, 90, "Sampling video…");
        return update(Stage::Sampling, 90, stepText("Sampling video", total, total), total, total);
    }
    if (line.find("generating latent video completed") != std::string_view::npos)
        return update(Stage::Decoding, 94, "Decoding video…");
    // A post-processed video is saved once the post-processing step has written it.
    if (line.find("save result video") != std::string_view::npos)
        return m_postProcessed ? std::nullopt : update(Stage::Saving, 99, "Saving video…");
    return videoSamplingProgress(findStepCounter(line));
}

std::optional<Progress> SdCliProgressParser::videoSamplingProgress(const Counter &counter)
{
    // Counters before sampling (loading) or after it (VAE tiling) are not sampling steps.
    if (!m_samplingStarted || m_samplingDone || !counter) return std::nullopt;
    const auto [completedSteps, passSteps] = *counter;
    if (passSteps <= 0 || completedSteps > passSteps) return std::nullopt;
    m_passSteps = passSteps;
    const int total = videoTotalSteps(passSteps);
    const int completed = m_completedPassSteps + completedSteps;
    // As for images, the step being sampled is shown and the percentage follows completed steps.
    const int running = std::min(completed + 1, total);
    return update(Stage::Sampling, samplingPercentage(completed, total), stepText("Sampling video", running, total), running, total);
}

std::optional<Progress> SdCliProgressParser::processLine(std::string_view line)
{
    if (m_video) return processVideoLine(line);
    if (mentions(line, "loading model from")) return update(Stage::LoadingModel, 5, "Loading image generation model…");
    // Printed just before the first step, once sampling has started: step 1 is running.
    if (m_samplingStarted && m_samplingSteps > 0 && mentions(line, "sampling using"))
        return update(Stage::Sampling, 15, stepText("Sampling", 1, m_samplingSteps), 1, m_samplingSteps);
    if (mentions(line, "generate_image") || mentions(line, "sampling using"))
        return update(Stage::Starting, 10, "Starting image generation…");
    if (mentions(line, "generating image:")) {
        m_samplingStarted = true;
        return update(Stage::Sampling, 15, "Sampling image…");
    }
    if (mentions(line, "sampling completed"))
        return update(Stage::Sampling, 90, stepText("Sampling", m_samplingSteps, m_samplingSteps), m_samplingSteps, m_samplingSteps);
    // Not any "decoding": sd-cli also prints "using VAE for encoding / decoding" while loading, which must not
    // jump to the decoding stage before sampling.
    if (mentionsLatentDecoding(line) || mentions(line, "decode_first_stage"))
        return update(Stage::Decoding, 94, "Decoding image…");
    if (mentions(line, "save result image")) return update(Stage::Saving, 99, "Saving image…");
    return samplingProgress(findStepCounter(line));
}

std::optional<Progress> SdCliProgressParser::processPartialLine(std::string_view text)
{
    // sd-cli redraws its bar as "\r  |===>   | 19/20 - 1.23s/it" and only ends the line after the last step, so a
    // counter is complete before its terminator arrives.
    const auto counter = findCompleteStepCounter(text);
    return m_video ? videoSamplingProgress(counter) : samplingProgress(counter);
}

std::optional<Progress> SdCliProgressParser::samplingProgress(const Counter &counter)
{
    if (!m_samplingStarted || m_samplingSteps <= 0 || !counter) return std::nullopt;
    const auto [completed, total] = *counter;
    if (completed > total || total != m_samplingSteps) return std::nullopt;
    // sd-cli counts completed steps; clients show the step being sampled, so the last step reads N / N while it
    // runs. The percentage follows completed steps.
    const int running = std::min(completed + 1, total);
    return update(Stage::Sampling, samplingPercentage(completed, total), stepText("Sampling", running, total), running, total);
}

std::optional<Progress> SdCliProgressParser::complete()
{
    if (m_postProcessed) return std::nullopt;
    return update(Stage::Complete, 100, m_video ? "Animation complete" : "Generation complete");
}

std::optional<Progress> SdCliProgressParser::failed()
{
    return update(Stage::Failed, m_percentage, m_video ? "Animation failed" : "Generation failed");
}

std::optional<Progress> SdCliProgressParser::update(ProgressStage stage, int percentage, std::string statusText,
                                                    std::optional<int> currentStep, std::optional<int> totalSteps)
{
    if (stage != Stage::Failed && percentage < m_percentage) return std::nullopt;
    percentage = std::max(percentage, m_percentage);
    // A counter read early from a partial line arrives again when its line ends.
    if (stage == m_stage && percentage == m_percentage && (!currentStep || currentStep == m_currentStep)) return std::nullopt;
    // The running step only moves forward.
    if (currentStep && m_currentStep && stage == m_stage && *currentStep < *m_currentStep) return std::nullopt;
    if (currentStep) m_currentStep = currentStep;
    m_stage = stage;
    m_percentage = percentage;
    return Progress{stage, currentStep, totalSteps, percentage, std::move(statusText)};
}
} // namespace nukleus

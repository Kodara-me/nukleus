#pragma once

#include <nukleus/protocol/Progress.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace nukleus
{
class SdCliProgressParser
{
public:
    Progress begin(int samplingSteps);
    // Video mode (sd-cli -M vid_gen): sampling runs a high-noise pass then a low-noise pass, each with its own
    // "n/N" counter; the running step counts both. Without an expected total, the counters give it, and a
    // second pass (twoPasses) is assumed as long as the first until its own counter arrives.
    // With postProcessed, the video is not final when sd-cli saves it: its saving and completion are left
    // to the post-processing step.
    Progress beginVideo(std::optional<int> totalSteps, bool twoPasses = true, bool postProcessed = false);
    std::optional<Progress> starting();
    std::optional<Progress> processLine(std::string_view line);
    // Reads a complete step counter from output whose line has not ended yet.
    std::optional<Progress> processPartialLine(std::string_view text);
    std::optional<Progress> complete();
    std::optional<Progress> failed();

private:
    using Counter = std::optional<std::pair<int, int>>; // Completed steps and total.

    std::optional<Progress> samplingProgress(const Counter &counter);
    std::optional<Progress> processVideoLine(std::string_view line);
    std::optional<Progress> videoSamplingProgress(const Counter &counter);
    void finishVideoPass();
    int videoTotalSteps(int passSteps) const;
    std::optional<Progress> update(ProgressStage stage, int percentage, std::string statusText,
                                   std::optional<int> currentStep = {}, std::optional<int> totalSteps = {});

    int m_samplingSteps = 0;
    int m_percentage = 0;
    ProgressStage m_stage = ProgressStage::Preparing;
    bool m_samplingStarted = false;
    std::optional<int> m_currentStep;
    bool m_video = false;
    std::optional<int> m_expectedTotalSteps;
    int m_completedPassSteps = 0; // Steps of the sampling passes already finished.
    int m_passSteps = 0;          // The running pass's step count, from its counter.
    int m_passIndex = 0;
    bool m_twoPasses = true;
    bool m_samplingDone = false; // Later counters belong to VAE tiling, not sampling.
    bool m_postProcessed = false;
};
} // namespace nukleus

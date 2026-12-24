#pragma once

#include <nukleus/protocol/Json.h>

#include <optional>
#include <string>
#include <string_view>

namespace nukleus
{
constexpr int ProtocolVersion = 3;
constexpr unsigned short DefaultPort = 9384;

enum class ProgressStage
{
    Preparing,
    EnhancingPrompt,
    Starting,
    LoadingModel,
    Sampling,
    Training,
    Decoding,
    Saving,
    Complete,
    Failed
};

struct Progress
{
    ProgressStage stage = ProgressStage::Preparing;
    std::optional<int> currentStep = {};
    std::optional<int> totalSteps = {};
    int percentage = 0;
    std::string statusText = {};
    bool operator==(const Progress &) const = default;
};

std::string_view stageName(ProgressStage stage);
// An unknown name reads as Failed.
ProgressStage stageFromName(std::string_view name);
Json progressToJson(const Progress &progress);
Progress progressFromJson(const Json &object);
} // namespace nukleus

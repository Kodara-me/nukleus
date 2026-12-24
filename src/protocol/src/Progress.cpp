#include <nukleus/protocol/Progress.h>

#include <array>
#include <utility>

namespace nukleus
{
namespace
{
constexpr std::array<std::pair<ProgressStage, std::string_view>, 10> Stages{{
    {ProgressStage::Preparing, "preparing"},
    {ProgressStage::EnhancingPrompt, "enhancing-prompt"},
    {ProgressStage::Starting, "starting"},
    {ProgressStage::LoadingModel, "loading-model"},
    {ProgressStage::Sampling, "sampling"},
    {ProgressStage::Training, "training"},
    {ProgressStage::Decoding, "decoding"},
    {ProgressStage::Saving, "saving"},
    {ProgressStage::Complete, "complete"},
    {ProgressStage::Failed, "failed"},
}};
} // namespace

std::string_view stageName(ProgressStage stage)
{
    for (const auto &[value, name] : Stages)
        if (value == stage) return name;
    return "failed";
}

ProgressStage stageFromName(std::string_view name)
{
    for (const auto &[value, stage] : Stages)
        if (stage == name) return value;
    return ProgressStage::Failed;
}

Json progressToJson(const Progress &progress)
{
    Json result{{"stage", stageName(progress.stage)}, {"percentage", progress.percentage}, {"statusText", progress.statusText}};
    if (progress.currentStep) result["currentStep"] = *progress.currentStep;
    if (progress.totalSteps) result["totalSteps"] = *progress.totalSteps;
    return result;
}

Progress progressFromJson(const Json &object)
{
    Progress result;
    result.stage = stageFromName(json::toString(json::member(object, "stage")));
    result.percentage = json::toInt(json::member(object, "percentage"));
    result.statusText = json::toString(json::member(object, "statusText"));
    if (json::has(object, "currentStep")) result.currentStep = json::toInt(json::member(object, "currentStep"));
    if (json::has(object, "totalSteps")) result.totalSteps = json::toInt(json::member(object, "totalSteps"));
    return result;
}
} // namespace nukleus

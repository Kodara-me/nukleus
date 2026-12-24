#pragma once

#include "NukleusDaemon.h"

#include <algorithm>

namespace nukleus
{
// An image.animate job's sd-cli run, resolved at submission; the uploads and output complete its arguments.
struct NukleusDaemon::AnimationPlan
{
    StringList arguments;
    StringList files; // Model files the job reads, protected from deletion while it is pending.
    std::optional<int> totalSteps;
    bool twoPasses = false;  // A high-noise pass runs before the low-noise one.
    std::string container;   // What the client asked for, and the returned file's.
    std::string sdContainer; // What sd-cli writes: the same, except AVI for mp4, which ffmpeg encodes.
    int frames = 0;
    int fps = 0;
    std::optional<int> compressionQuality; // Also the quality of ffmpeg's encode.
    bool pingPong = false;                 // ffmpeg turns sd-cli's video into a forward-then-backward loop.
    int resultFrames = 0;                  // Frames of the video ffmpeg writes, while it post-processes sd-cli's.
    bool looped = false;                   // ffmpeg is making the ping-pong loop, not only encoding.

    // ffmpeg writes the returned file, so sd-cli's saving and completion are not the job's.
    bool postProcessed() const { return pingPong || container == "mp4"; }
};

// A lora.train job's folder on disk (paths::training()), removed with its last holder.
struct NukleusDaemon::TrainingFolder
{
    explicit TrainingFolder(files::Path folder) : path(std::move(folder)) {}
    ~TrainingFolder() { remove(); }
    TrainingFolder(const TrainingFolder &) = delete;
    TrainingFolder &operator=(const TrainingFolder &) = delete;
    void remove() const { files::removeTree(path); }

    files::Path path;
};

// A lora.train job, resolved at submission; the uploads and the trainer's output complete it.
struct NukleusDaemon::TrainingPlan
{
    std::string outputName;
    StringList captions;
    StringList imageFiles; // Uploaded images, as file names under the folder's dataset directory.
    Json settings;         // Every setting of the request, defaults and the chosen seed included.
    std::shared_ptr<const TrainingFolder> folder;

    files::Path output() const { return folder->path / "output" / files::fromUtf8(outputName + ".safetensors"); }
};

// A job, from its submission to its last message.
struct NukleusDaemon::Job
{
    // A routed generation's submitted prompts, returned without preset prefixes.
    struct RoutedPrompts
    {
        std::string prompt;
        std::string negativePrompt;
    };

    std::string id;
    Operation operation = Operation::Generate;
    ClientPtr client;
    Json options = Json::object();
    std::optional<RoutedPrompts> routedPrompts;
    std::string modelPath;
    std::string vaePath;
    std::string llmPath;
    std::string llmVisionPath;
    std::string controlNetPath;
    std::vector<std::pair<std::string, double>> loras; // Installed LoRA file and weight, in request order.
    bool diffusionModel = false;
    int expectedInputs = 0;
    std::vector<std::string> inputs; // Uploaded images, until they are all there.
    files::TemporaryDirectory directory;
    StringList inputPaths;
    std::string outputPath;
    std::optional<AnimationPlan> animation;
    std::optional<TrainingPlan> training;
    bool canceled = false; // The submitting client left while the job ran.

    const Json &option(std::string_view key) const { return json::member(options, key); }
    std::string text(std::string_view key) const { return json::toString(option(key)); }
    bool flag(std::string_view key) const { return json::toBool(option(key)); }
    std::string file(std::string_view name) const { return files::toUtf8(directory.file(name)); }
    bool readsFile(const std::string &path) const
    {
        return modelPath == path || vaePath == path || llmPath == path || llmVisionPath == path || controlNetPath == path
            || std::ranges::any_of(loras, [&path](const auto &lora) { return lora.first == path; })
            || (animation && std::ranges::find(animation->files, path) != animation->files.end());
    }
};
} // namespace nukleus

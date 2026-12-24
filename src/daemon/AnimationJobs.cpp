#include "DaemonJob.h"
#include "NukleusDaemon.h"
#include "RequestRules.h"

#include <nukleus/protocol/Text.h>

#include <cmath>
#include <fstream>
#include <utility>

// image.animate: sd-cli's video mode, then ffmpeg for ping-pong loops and MP4.
namespace nukleus
{
namespace
{
using Stage = ProgressStage;
constexpr auto HelpTimeout = std::chrono::seconds(10);
constexpr int DefaultFps = 24;

Progress progressAt(Stage stage, int percentage, std::string text)
{
    return {.stage = stage, .percentage = percentage, .statusText = std::move(text)};
}

// The container a video file's signature names: webm (EBML header), avi (RIFF…AVI ), webp (RIFF…WEBP) or unknown.
std::string videoContainerOf(const files::Path &path)
{
    char bytes[12] = {};
    std::ifstream file(path, std::ios::binary);
    file.read(bytes, sizeof(bytes));
    const std::string_view header(bytes, static_cast<std::size_t>(file.gcount()));
    if (header.starts_with("\x1a\x45\xdf\xa3")) return "webm";
    if (header.starts_with("RIFF") && header.ends_with("AVI ")) return "avi";
    if (header.starts_with("RIFF") && header.ends_with("WEBP")) return "webp";
    return "unknown";
}

std::string_view videoMimeType(std::string_view container)
{
    if (container == "webp") return "image/webp";
    if (container == "avi") return "video/x-msvideo";
    return container == "mp4" ? "video/mp4" : "video/webm";
}

// What sd-cli receives for one option of the table; nothing when the option is not set or is the service's own.
StringList optionArguments(const AnimationOption &option, const Json &value)
{
    if (option.flag.empty() || value.is_null()) return {};
    switch (option.kind) {
    case AnimationOptionKind::Flag: return json::toBool(value) ? StringList{option.flag} : StringList();
    case AnimationOptionKind::Integer: return {option.flag, std::to_string(json::toInt(value))};
    case AnimationOptionKind::IntegerList: {
        StringList numbers;
        for (const auto &number : json::array(value)) numbers.push_back(std::to_string(json::toInt(number)));
        return {option.flag, "[" + text::join(numbers, ",") + "]"};
    }
    default: return {option.flag, value.is_number() ? text::number(json::toDouble(value), 15) : json::toString(value)};
    }
}
} // namespace

std::optional<SdCliHelp> NukleusDaemon::sdCliHelp() const
{
    if (m_sdCliHelp || !m_sdRunner) return m_sdCliHelp;
    const auto help = runAndWait({m_sdRunner->executable(), {"--help"}}, HelpTimeout);
    if (!help) return std::nullopt;
    auto parsed = SdCliRunner::parseHelp(help->standardOutput + "\n" + help->standardError);
    // A help text without listed names is not kept, so a later request can retry; its defaults (steps, fps) are
    // still returned, and callers needing names check that they are present.
    if (!parsed.choices.empty()) m_sdCliHelp = parsed;
    return parsed;
}

bool NukleusDaemon::validAnimationNames(const Json &parameters, std::string *error) const
{
    const bool listedNames = std::ranges::any_of(animationOptions(), [&parameters](const AnimationOption &option) {
        return !option.choicesFlag.empty() && json::has(parameters, option.key);
    });
    // Without sd-cli, the names were only checked for safe characters; jobs check them again before running.
    if (!listedNames || !m_sdRunner) return true;
    const auto help = sdCliHelp();
    if (!help || help->choices.empty()) {
        if (error) *error = "Could not read the names accepted by sd-cli";
        return false;
    }
    auto names = parameters; // A model's defaults also hold its companion IDs.
    names.erase("vaeModelId");
    names.erase("textEncoderModelId");
    return validateAnimationParameters(names, error, &help->choices);
}

void NukleusDaemon::submitAnimation(const JobPtr &job, const Json &message)
{
    if (const auto refusal = prepareAnimation(*job, message)) sendJobError(*job, refusal->code, refusal->message);
    else requestUpload(job, "start", 0);
}

NukleusDaemon::Check NukleusDaemon::prepareAnimation(Job &job, const Json &message) const
{
    const auto invalid = [](std::string reason) { return Refusal{"invalid-request", std::move(reason)}; };
    const Json &options = json::member(message, "options");
    const Json &parameters = json::object(json::member(options, "parameters"));
    for (const auto &[key, value] : json::object(options).items())
        if (!contains(animationRequestOptions(), key)) return invalid("Unknown animation option: " + key);
    if (!json::member(options, "modelId").is_string() || text::isBlank(json::toString(json::member(options, "prompt")))
        || !stringOrAbsent(options, "negativePrompt") || !seedOrAbsent(options) || !booleanOrAbsent(options, "hasEndImage")
        || (json::has(options, "parameters") && !json::member(options, "parameters").is_object()))
        return invalid("Invalid animation request");
    // LoRAs are the model's own, applied by the service with their weights.
    if (mentionsLoraTag(json::member(options, "prompt")) || mentionsLoraTag(json::member(options, "negativePrompt")))
        return invalid("Prompts cannot contain LoRA tags; use loraWeights");
    std::string error;
    if (!validateAnimationParameters(parameters, &error)) return invalid(error);
    if (!m_sdRunner) return Refusal{"backend-not-ready", "The requested service backend is unavailable"};
    const auto model = m_models.model(ModelCategory::Animation, json::toString(json::member(options, "modelId")));
    if (!model) return Refusal{"model-unavailable", "The requested model is unavailable"};
    const auto vae = m_models.modelById(model->option("vaeModelId"));
    const auto textEncoder = m_models.modelById(model->option("textEncoderModelId"));
    if (!model->missingFiles.empty() || !vae || !textEncoder)
        return Refusal{"model-files-missing", "The model's files are missing: " + text::join(model->missingFiles, ", ")};
    // Each option comes from the request, else from the model's defaults, else is left to sd-cli (an exception, for
    // image.animate only, to recommendations never being applied to jobs).
    Json effective = model->recommendedOptions;
    Json loraWeights = json::object(json::member(effective, "loraWeights"));
    effective.update(parameters);
    loraWeights.update(json::object(json::member(parameters, "loraWeights")));
    for (const auto *key : {"vaeModelId", "textEncoderModelId", "loraWeights"}) effective.erase(key);
    if (!validAnimationNames(effective, &error)) return Refusal{m_sdCliHelp ? "invalid-request" : "backend-not-ready", error};
    if (json::toBool(json::member(effective, "pingPong")) && !m_ffmpeg.isAvailable())
        return Refusal{"backend-not-ready", "Ping-pong loops need ffmpeg, which is unavailable"};
    if (json::toString(json::member(effective, "container")) == "mp4" && !m_ffmpeg.isAvailable())
        return Refusal{"backend-not-ready", "MP4 output needs ffmpeg, which is unavailable"};
    if (m_uploads.contains(job.client))
        return Refusal{"upload-in-progress", "Finish the pending image upload before submitting another job"};
    if (queueIsFull()) return Refusal{"queue-full", "The service queue is full"};
    job.options = options;
    job.modelPath = model->filePath;
    job.expectedInputs = job.flag("hasEndImage") ? 2 : 1;
    planAnimation(job, *model, effective, loraWeights, vae->filePath, textEncoder->filePath);
    return std::nullopt;
}

void NukleusDaemon::planAnimation(Job &job, const ModelInfo &model, const Json &effective, const Json &loraWeights,
                                  const std::string &vae, const std::string &textEncoder) const
{
    const auto option = [&effective](std::string_view key) -> const Json & { return json::member(effective, key); };
    auto &plan = job.animation.emplace();
    auto &arguments = plan.arguments;
    const auto add = [&arguments](const StringList &values) { arguments.insert(arguments.end(), values.begin(), values.end()); };
    plan.container = json::toString(option("container"), "webm");
    // sd-cli does not write MP4; every build writes AVI (MJPEG), which ffmpeg then encodes.
    plan.sdContainer = plan.container == "mp4" ? "avi" : plan.container;
    if (json::has(effective, "compressionQuality")) plan.compressionQuality = json::toInt(option("compressionQuality"));
    const auto highNoise = model.attachedFile("high-noise");
    add({"-M", "vid_gen", "--diffusion-model", model.filePath});
    if (!highNoise.empty()) add({"--high-noise-diffusion-model", highNoise});
    add({"--vae", vae, "--t5xxl", textEncoder});
    plan.files = {model.filePath, vae, textEncoder};
    if (!highNoise.empty()) plan.files.push_back(highNoise);

    // Each attached LoRA applies to its stage, by file name without extension, unless its weight is 0.
    auto prompt = job.text("prompt");
    std::string loraDirectory;
    const auto addLora = [&](std::string_view role, std::string_view key, const std::string &stage) {
        const auto path = model.attachedFile(role);
        const double weight = json::toDouble(json::member(loraWeights, key), 1.0);
        if (path.empty() || weight == 0) return;
        const auto file = files::fromUtf8(path);
        prompt += " <lora:" + stage + files::baseName(files::toUtf8(file.filename())) + ":" + text::number(weight, 15) + ">";
        loraDirectory = files::toUtf8(file.parent_path());
        plan.files.push_back(path);
    };
    addLora("lora-low-noise", "lowNoise", "");
    // It only applies to the high-noise pass, which exists with a high-noise model.
    if (!highNoise.empty()) addLora("lora-high-noise", "highNoise", "|high_noise|");
    if (!loraDirectory.empty()) add({"--lora-model-dir", loraDirectory});
    add({"-p", prompt});
    if (const auto negative = job.text("negativePrompt"); !negative.empty()) add({"-n", negative});
    add({"-s", std::to_string(json::toInt(job.option("seed"), -1))});
    for (const auto &entry : animationOptions()) add(optionArguments(entry, option(entry.key)));

    // sd-cli samples steps + high-noise steps when both are set, and splits steps between the passes when the
    // high-noise count is automatic; numeric sigmas fix the total. Without a steps option, sd-cli's default applies;
    // a sigma preset leaves the total to its counters.
    plan.twoPasses = !highNoise.empty();
    const auto sigmas = json::toString(option("sigmas"));
    if (const auto fixed = sigmaSteps(sigmas)) {
        plan.totalSteps = fixed;
    } else if (sigmas.empty()) {
        if (json::has(effective, "steps")) plan.totalSteps = json::toInt(option("steps"));
        else if (const auto help = sdCliHelp()) plan.totalSteps = help->defaultSteps;
        if (plan.totalSteps && plan.twoPasses) *plan.totalSteps += std::max(0, json::toInt(option("highNoiseSteps"), -1));
    }
    plan.frames = json::toInt(option("videoFrames"));
    plan.fps = json::toInt(option("fps"));
    plan.pingPong = json::toBool(option("pingPong"));
}

void NukleusDaemon::startAnimation()
{
    auto &job = *m_activeJob;
    const auto &plan = *job.animation;
    job.outputPath = job.file("result." + plan.sdContainer);
    auto arguments = plan.arguments;
    const auto add = [&arguments](const StringList &values) { arguments.insert(arguments.end(), values.begin(), values.end()); };
    add({"-i", job.inputPaths.at(0)});
    if (job.inputPaths.size() > 1) add({"--end-img", job.inputPaths.at(1)});
    add({"-o", job.outputPath});
    if (!m_sdRunner->runVideo(arguments, plan.totalSteps, plan.twoPasses, plan.postProcessed()))
        abandonStart("start-failed", "Could not start animation");
}

bool NukleusDaemon::finishAnimation(const SdCliResult &result)
{
    auto &job = *m_activeJob;
    auto &plan = *job.animation;
    const auto output = files::fromUtf8(job.outputPath);
    const auto command = m_sdRunner->commandLine(result.arguments);
    if (!result.succeeded || !files::isFile(output)) {
        // sd-cli's runner reports its own failures; a missing file after a success is the service's to report.
        if (plan.postProcessed() && result.succeeded) sendProgress(job, progressAt(Stage::Failed, 94, "Animation failed"));
        const auto code = std::to_string(result.exitCode);
        const auto reason = result.succeeded
            ? "Animation failed: sd-cli exited with code " + code + " but wrote no video file"
                + (plan.frames == 1 ? " (a single frame, videoFrames 1, is not a video)" : "")
            : "Animation failed (exit code " + code + ")";
        sendJobError(job, "generation-failed", reason + diagnosis(command, "Backend error", result.standardError));
        return true;
    }
    // A file whose content is not the container sd-cli was asked for would be sent under a wrong mimeType (a sd-cli
    // built without libwebm writes AVI under a .webm name).
    if (const auto actual = videoContainerOf(output); actual != plan.sdContainer) {
        if (plan.postProcessed()) sendProgress(job, progressAt(Stage::Failed, 94, "Animation failed"));
        const auto purpose = plan.container != plan.sdContainer ? " (sd-cli writes it for " + plan.container + " output)" : std::string();
        sendJobError(job, "generation-failed", "Animation failed: the video container is " + actual + ", but " + plan.sdContainer
                                                   + " was expected" + purpose + "\nCommand:\n" + command);
        return true;
    }
    // sd-cli may align the frame count to the model (4n + 1 for Wan); it logs the count it generates.
    auto generated = findVideoFrames(result.standardOutput);
    if (!generated) generated = findVideoFrames(result.standardError);
    const int frames = generated.value_or(plan.frames);
    // Without an fps option, sd-cli uses the default its --help states.
    if (plan.fps <= 0) {
        const auto help = sdCliHelp();
        plan.fps = help ? help->defaultFps.value_or(DefaultFps) : DefaultFps;
    }
    // Two frames already play forward then backward, so they need no loop; a client that left needs no video.
    plan.looped = plan.pingPong && (frames <= 0 || frames > 2);
    if (!job.client->isOpen() || (!plan.looped && plan.container != "mp4")) {
        if (plan.postProcessed()) {
            sendProgress(job, progressAt(Stage::Saving, 99, "Saving video…"));
            sendProgress(job, progressAt(Stage::Complete, 100, "Animation complete"));
        }
        sendAnimationVideo(job, job.outputPath, frames);
        return true;
    }
    // One ffmpeg pass makes the loop and the MP4 together; the loop is 2N - 2 frames (0 when sd-cli's count is
    // unknown).
    plan.resultFrames = !plan.looped ? frames : frames > 0 ? frames * 2 - 2 : 0;
    const auto video = job.file((plan.looped ? "loop." : "result.") + plan.container);
    sendProgress(job, progressAt(Stage::Decoding, 96, plan.looped ? "Creating loop…" : "Encoding video…"));
    if (m_ffmpeg.run(FfmpegRunner::encodeArguments(job.outputPath, video, plan.fps, plan.looped, plan.compressionQuality), video)) return false;
    sendProgress(job, progressAt(Stage::Failed, 96, "Animation failed"));
    sendJobError(job, "generation-failed", "Could not start ffmpeg to encode the video");
    return true;
}

void NukleusDaemon::sendAnimationVideo(const Job &job, const std::string &path, int frames) const
{
    auto bytes = files::read(files::fromUtf8(path));
    if (!bytes || bytes->empty()) { sendJobError(job, "result-read-failed", "Could not read the generated video"); return; }
    send(job.client, {{"type", "result"}, {"jobId", job.id}, {"operation", "image.animate"},
                      {"mimeType", videoMimeType(job.animation->container)}, {"frames", frames}, {"fps", job.animation->fps}});
    job.client->sendBinary(std::move(*bytes));
}

void NukleusDaemon::handleFfmpegFinished(const FfmpegResult &result)
{
    if (!m_activeJob || !m_activeJob->animation) return;
    const auto &job = *m_activeJob;
    if (!result.succeeded || !files::isFile(files::fromUtf8(result.outputPath))) {
        sendProgress(job, progressAt(Stage::Failed, 96, "Animation failed"));
        sendJobError(job, "generation-failed",
                     (job.animation->looped ? "Creating the loop failed (ffmpeg exit code " : "Encoding the video failed (ffmpeg exit code ")
                         + std::to_string(result.exitCode) + ")"
                         + diagnosis(m_ffmpeg.commandLine(result.arguments), "Backend error", result.standardError));
    } else {
        sendProgress(job, progressAt(Stage::Saving, 99, "Saving video…"));
        sendProgress(job, progressAt(Stage::Complete, 100, "Animation complete"));
        sendAnimationVideo(job, result.outputPath, job.animation->resultFrames);
    }
    finishJob();
}
} // namespace nukleus

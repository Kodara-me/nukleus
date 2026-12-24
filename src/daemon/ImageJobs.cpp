#include "DaemonJob.h"
#include "ImageHeader.h"
#include "NukleusDaemon.h"
#include "RequestRules.h"

#include <nukleus/protocol/Text.h>

// image.generate, image.edit and image.upscale, and the uploads of every job that takes images.
namespace nukleus
{
namespace
{
constexpr std::size_t DiagnosticBytes = 4096;

// Fills the step count and CFG scale the request leaves to its preset or quality.
void applyAssignment(Json &options, const ModelAssignment &assignment)
{
    if (!json::has(options, "steps") && assignment.steps) options["steps"] = *assignment.steps;
    if (!json::has(options, "cfgScale") && assignment.cfgScale) options["cfgScale"] = *assignment.cfgScale;
}

// Clients never see the prefixes, only sd-cli does.
void applyPrefixes(Json &options, const std::string &positive, const std::string &negative)
{
    options["prompt"] = composeStyledPrompt(positive, json::toString(json::member(options, "prompt")));
    options["negativePrompt"] = composeStyledPrompt(negative, json::toString(json::member(options, "negativePrompt")));
}

bool supports(const ModelInfo &model, std::string_view capability)
{
    return json::toBool(json::member(model.recommendedOptions, capability), true);
}
} // namespace

NukleusDaemon::Check NukleusDaemon::routeByQuality(Json &options, bool edit, std::optional<EditingQuality> &quality) const
{
    if (!json::has(options, "qualityId")) return std::nullopt;
    // Editing is routed by quality; generation is routed by preset only.
    const auto id = json::toString(json::member(options, "qualityId"));
    if (!edit || id.empty() || json::has(options, "presetId") || !json::toString(json::member(options, "styleId")).empty()
        || !stringOrAbsent(options, "modelId")) return Refusal{"invalid-request", "Invalid editing quality selection"};
    std::string error;
    const auto routing = m_models.routing(&error);
    if (!routing) return Refusal{"model-routing-unavailable", error};
    const auto *found = routing->editingQuality(id);
    if (!found) return Refusal{"model-routing-unavailable", "The editing quality is unavailable"};
    quality = *found;
    const auto &modelId = quality->model.modelId;
    if (modelId.empty()) return Refusal{"model-routing-unavailable", "The editing quality has no assigned model"};
    const auto supplied = json::toString(json::member(options, "modelId"));
    if (!supplied.empty() && supplied != modelId)
        return Refusal{"invalid-request", "The supplied model conflicts with the editing quality assignment"};
    options["modelId"] = modelId;
    return std::nullopt;
}

NukleusDaemon::Check NukleusDaemon::routeByPreset(Json &options, bool generate, std::optional<GenerationPreset> &preset) const
{
    if (!json::has(options, "presetId")) return std::nullopt;
    const auto id = json::toString(json::member(options, "presetId"));
    if (!generate || id.empty() || !json::toString(json::member(options, "styleId")).empty()
        || !stringOrAbsent(options, "styleId") || !stringOrAbsent(options, "modelId"))
        return Refusal{"invalid-request", "Invalid preset selection"};
    std::string error;
    const auto routing = m_models.routing(&error);
    if (!routing) return Refusal{"model-routing-unavailable", error};
    const auto found = std::ranges::find(routing->presets, id, &GenerationPreset::id);
    if (found == routing->presets.end()) return Refusal{"model-routing-unavailable", "The preset is unavailable"};
    preset = *found;
    const auto &modelId = preset->model.modelId;
    if (modelId.empty()) return Refusal{"model-routing-unavailable", "The preset has no assigned model"};
    const auto supplied = json::toString(json::member(options, "modelId"));
    if (!supplied.empty() && supplied != modelId)
        return Refusal{"invalid-request", "The supplied model conflicts with the preset assignment"};
    options["modelId"] = modelId;
    return std::nullopt;
}

NukleusDaemon::Check NukleusDaemon::prepareImage(Job &job) const
{
    const auto invalid = [](std::string reason) { return Refusal{"invalid-request", std::move(reason)}; };
    const bool generate = job.operation == Operation::Generate;
    const bool edit = job.operation == Operation::Edit;
    const bool upscale = job.operation == Operation::Upscale;
    Json &options = job.options;
    if (!m_sdRunner) return Refusal{"backend-not-ready", "The requested service backend is unavailable"};
    std::optional<EditingQuality> quality;
    std::optional<GenerationPreset> preset;
    if (auto refusal = routeByQuality(options, edit, quality)) return refusal;
    if (auto refusal = routeByPreset(options, generate, preset)) return refusal;
    const auto model = m_models.model(upscale ? ModelCategory::Upscaler : ModelCategory::ImageGeneration, job.text("modelId"));
    if (!model) return Refusal{"model-unavailable", "The requested model is unavailable"};
    if ((generate && !supports(*model, "canGenerate")) || (edit && !supports(*model, "canEdit")))
        return Refusal{"model-unavailable", "The model does not support this image operation"};
    const bool references = json::has(options, "inputCount");
    // Reference images reach sd-cli like edit inputs: only models that can edit understand them.
    if (generate && references && !supports(*model, "canEdit")) return invalid("The model cannot use reference images");
    if (upscale && json::has(options, "scale")) return invalid("Upscale is fixed at 2×");
    if (queueIsFull()) return Refusal{"queue-full", "The service queue is full"};
    if (!upscale && !validGenerationOptions(options)) return invalid("Invalid generation options");
    if (json::has(options, "hasMask") && (edit || (job.flag("hasMask") && (!job.flag("hasInput") || references))))
        return invalid("A mask is only supported for image generation from a base image, without reference images");
    if (auto refusal = attachControlNet(job)) return refusal;
    if (auto refusal = attachLoras(job)) return refusal;
    if (!edit && references && (!generate || job.flag("hasInput")))
        return invalid("Reference images are only supported for image editing and generation without a base image");
    if (quality) {
        applyAssignment(options, quality->model);
        applyPrefixes(options, quality->positivePrefix, quality->negativePrefix);
    }
    if (preset) applyAssignment(options, preset->model);
    const auto styleId = job.text("styleId");
    if (!stringOrAbsent(options, "styleId") || (!generate && !styleId.empty()))
        return invalid("Styles are only supported for image generation");
    if (preset) {
        job.routedPrompts = {text::trimmed(job.text("prompt")), text::trimmed(job.text("negativePrompt"))};
        options["prompt"] = job.routedPrompts->prompt;
        options["negativePrompt"] = job.routedPrompts->negativePrompt;
        applyPrefixes(options, preset->positivePrefix, preset->negativePrefix);
    }
    if (!styleId.empty()) {
        const auto style = std::ranges::find(model->styles, styleId, &PromptStyle::id);
        if (style == model->styles.end()) return Refusal{"style-unavailable", "The requested style is unavailable for this model"};
        applyPrefixes(options, style->positivePrefix, style->negativePrefix);
    }
    if (m_uploads.contains(job.client))
        return Refusal{"upload-in-progress", "Finish the pending image upload before submitting another job"};
    const bool controlled = !job.controlNetPath.empty();
    if (controlled) // Source, mask, then the control image.
        job.expectedInputs = (job.flag("hasMask") ? 2 : job.flag("hasInput") ? 1 : 0) + 1;
    else if (edit || upscale || references || job.flag("hasInput"))
        job.expectedInputs = job.flag("hasMask") ? 2 : json::toInt(job.option("inputCount"), 1);
    job.modelPath = model->filePath;
    return upscale ? std::nullopt : attachModelFiles(job, *model);
}

NukleusDaemon::Check NukleusDaemon::attachControlNet(Job &job) const
{
    // A ControlNet is chosen per job among the installed companions of subtype controlnet. An unknown one is a
    // malformed request (invalid-request), not an unavailable model: the client names it itself.
    const auto invalid = [](std::string reason) { return Refusal{"invalid-request", std::move(reason)}; };
    const bool controlled = json::has(job.options, "controlNetModelId");
    if (job.operation == Operation::Edit && (controlled || json::has(job.options, "controlStrength")))
        return invalid("A control image is only supported for image generation");
    if (!controlled)
        return json::has(job.options, "controlStrength") ? Check(invalid("The control strength needs a ControlNet")) : std::nullopt;
    if (json::has(job.options, "inputCount")) return invalid("A control image is not supported with reference images");
    const auto controlNet = m_models.companion(job.text("controlNetModelId"), "controlnet");
    if (!controlNet) return invalid("The ControlNet is not an installed companion of subtype controlnet");
    job.controlNetPath = controlNet->filePath;
    return std::nullopt;
}

NukleusDaemon::Check NukleusDaemon::attachLoras(Job &job) const
{
    // LoRAs are chosen per job among the installed companions of subtype lora; like the ControlNet, an unknown one
    // is a malformed request. They add no upload and combine with source, mask and ControlNet.
    if (!json::has(job.options, "loras")) return std::nullopt;
    if (job.operation == Operation::Edit) return Refusal{"invalid-request", "LoRAs are only supported for image generation"};
    for (const auto &lora : json::array(job.option("loras"))) {
        const auto model = m_models.companion(json::toString(json::member(lora, "modelId")), "lora");
        if (!model) return Refusal{"invalid-request", "The LoRA is not an installed companion of subtype lora"};
        job.loras.emplace_back(model->filePath, json::toDouble(json::member(lora, "weight"), 1.0));
    }
    return std::nullopt;
}

NukleusDaemon::Check NukleusDaemon::attachModelFiles(Job &job, const ModelInfo &model) const
{
    const auto unavailable = [](std::string reason) { return Refusal{"model-unavailable", std::move(reason)}; };
    job.diffusionModel = model.modelType == "diffusion";
    job.vaePath = model.attachedFile("vae");
    job.llmPath = model.attachedFile("llm");
    // Shared models take the place of the files attached to this one.
    if (const auto id = model.option("vaeModelId"); !id.empty()) {
        const auto vae = m_models.companion(id, "vae");
        if (!vae) return unavailable("An assigned VAE or text encoder is unavailable");
        job.vaePath = vae->filePath;
    }
    if (const auto id = model.option("textEncoderModelId"); !id.empty()) {
        const auto encoder = m_models.model(ModelCategory::LlmChat, id);
        if (!encoder || !json::toBool(json::member(encoder->recommendedOptions, "canBeTextEncoder")))
            return unavailable("An assigned VAE or text encoder is unavailable");
        job.llmPath = encoder->filePath;
        if (!encoder->mmprojModelId.empty()) {
            job.llmVisionPath = visionProjector(encoder->mmprojModelId);
            if (job.llmVisionPath.empty()) return unavailable("The text encoder's MMPROJ is unavailable");
        }
    }
    return std::nullopt;
}

NukleusDaemon::Check NukleusDaemon::checkImageUpload(const Job &job, const std::string &bytes) const
{
    const auto invalid = [](std::string reason) { return Refusal{"invalid-image", std::move(reason)}; };
    // llama-server and sd-cli's video mode decode images themselves: only the formats every build reads pass.
    const bool readable = !imageMimeType(bytes).empty();
    if (job.operation == Operation::TextChat && !readable) return invalid("Chat images must be PNG or JPEG");
    if (job.operation == Operation::Animate && !readable) return invalid("Animation images must be PNG or JPEG");
    if (job.operation != Operation::Generate) return std::nullopt;
    const auto size = imageSize(bytes);
    if (job.flag("hasMask") && job.inputs.size() == 1) {
        const auto source = imageSize(job.inputs.front());
        if (!size) return invalid("The mask must be a PNG or JPEG image");
        if (!source) return invalid("The size of the source image could not be read");
        if (source != size) return invalid("The mask must have the same width and height as the source image");
    }
    if (!job.controlNetPath.empty() && static_cast<int>(job.inputs.size()) == job.expectedInputs - 1) {
        if (!size) return invalid("The control image must be a PNG or JPEG image");
        if (size != ImageSize{json::toInt(job.option("width"), 1024), json::toInt(job.option("height"), 1024)})
            return invalid("The control image must have the width and height of the job");
    }
    return std::nullopt;
}

std::string NukleusDaemon::nextUploadRole(const Job &job) const
{
    if (job.operation == Operation::TextChat) return "image";
    if (job.operation == Operation::Animate) return "end";
    if (job.operation == Operation::Generate) {
        if (!job.controlNetPath.empty() && static_cast<int>(job.inputs.size()) == job.expectedInputs - 1) return "control";
        if (job.flag("hasMask")) return "mask";
    }
    return "reference";
}

bool NukleusDaemon::storeUploads(Job &job) const
{
    if (!job.directory.isValid()) return false;
    for (std::size_t i = 0; i < job.inputs.size(); ++i) {
        const auto &bytes = job.inputs[i];
        std::string name = i == 0 ? "input.png" : "input-" + std::to_string(i + 1) + ".png";
        if (job.operation == Operation::Animate)
            name = std::string(i == 0 ? "start" : "end") + (imageMimeType(bytes) == "image/jpeg" ? ".jpg" : ".png");
        if (!files::write(job.directory.file(name), bytes)) return false;
        job.inputPaths.push_back(job.file(name));
    }
    job.inputs = {};
    return true;
}

void NukleusDaemon::startImage()
{
    auto &job = *m_activeJob;
    job.outputPath = job.file("result.png");
    GenerationRequest request;
    request.prompt = job.text("prompt");
    request.negativePrompt = job.text("negativePrompt");
    request.sampler = job.text("sampler");
    request.scheduler = job.text("scheduler");
    request.width = json::toInt(job.option("width"), request.width);
    request.height = json::toInt(job.option("height"), request.height);
    request.steps = json::toInt(job.option("steps"), request.steps);
    request.cfgScale = json::toDouble(job.option("cfgScale"), request.cfgScale);
    request.clipSkip = json::toInt(job.option("clipSkip"), request.clipSkip);
    request.seed = json::toInt(job.option("seed"), request.seed);
    request.baseImageStrength = json::toDouble(job.option("baseImageStrength"), request.baseImageStrength);
    request.outputPath = job.outputPath;
    request.modelPath = job.modelPath;
    request.vaePath = job.vaePath;
    request.llmPath = job.llmPath;
    request.llmVisionPath = job.llmVisionPath;
    request.diffusionModel = job.diffusionModel;
    if (job.operation == Operation::Edit || json::has(job.options, "inputCount")) {
        request.referenceImagePaths = job.inputPaths;
    } else if (job.flag("hasInput")) {
        request.baseImagePath = job.inputPaths.at(0);
        if (job.flag("hasMask")) request.maskImagePath = job.inputPaths.at(1);
    }
    if (!job.controlNetPath.empty()) {
        request.controlNetPath = job.controlNetPath;
        request.controlImagePath = job.inputPaths.back();
        request.controlStrength = json::toDouble(job.option("controlStrength"), request.controlStrength);
    }
    for (const auto &[path, weight] : job.loras) {
        const auto file = files::fromUtf8(path);
        request.loras.emplace_back(files::baseName(files::toUtf8(file.filename())), weight);
        request.loraDirectory = files::toUtf8(file.parent_path());
    }
    if (!m_sdRunner->runGeneration(request)) abandonStart("start-failed", "Could not start generation");
}

void NukleusDaemon::startUpscale()
{
    auto &job = *m_activeJob;
    job.outputPath = job.file("result.png");
    if (!m_sdRunner->runUpscale({"--mode", "upscale", "--init-img", job.inputPaths.at(0), "--upscale-model", job.modelPath,
                                 "--upscale-repeats", "1", "--upscale-tile-size", "128", "--output", job.outputPath}))
        abandonStart("start-failed", "Could not start upscaling");
}

void NukleusDaemon::handleSdCliFinished(const SdCliResult &result)
{
    if (!m_activeJob) return;
    if (m_activeJob->operation != Operation::Animate) sendImage(*m_activeJob, result);
    else if (!finishAnimation(result)) return; // Post-processing goes on; handleFfmpegFinished completes the job.
    finishJob();
}

void NukleusDaemon::sendImage(const Job &job, const SdCliResult &result) const
{
    const bool upscale = job.operation == Operation::Upscale;
    const auto output = files::fromUtf8(job.outputPath);
    if (!result.succeeded || !files::isFile(output)) {
        if (upscale) sendJobError(job, "upscale-failed", "Image upscaling failed");
        else sendJobError(job, "generation-failed", "Image generation failed (exit code " + std::to_string(result.exitCode) + ")"
                              + diagnosis(m_sdRunner->commandLine(result.arguments), "Backend error", result.standardError));
        return;
    }
    auto bytes = files::read(output);
    if (!bytes || bytes->empty()) {
        sendJobError(job, "result-read-failed", upscale ? "Could not read upscaled image" : "Could not read generated image");
        return;
    }
    Json message{{"type", "result"}, {"jobId", job.id}, {"operation", operationName(job.operation)}, {"mimeType", "image/png"}};
    if (job.routedPrompts) {
        message["prompt"] = job.routedPrompts->prompt;
        message["negativePrompt"] = job.routedPrompts->negativePrompt;
    }
    send(job.client, message);
    job.client->sendBinary(std::move(*bytes));
}

std::string NukleusDaemon::diagnosis(const std::string &command, std::string_view errorTitle, const std::string &standardError)
{
    std::string detail = "\nCommand:\n" + command;
    const auto printed = text::tail(text::trimmed(standardError), DiagnosticBytes);
    if (!printed.empty()) detail += "\n" + std::string(errorTitle) + ":\n" + printed;
    return detail;
}
} // namespace nukleus

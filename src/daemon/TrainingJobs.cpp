#include "DaemonJob.h"
#include "ImageHeader.h"
#include "NukleusDaemon.h"
#include "RequestRules.h"
#include "ServicePaths.h"

#include <nukleus/protocol/Text.h>

#include <boost/asio/post.hpp>

#include <utility>

// lora.train: the dataset, the trainer's run, and the installation of what it wrote.
namespace nukleus
{
namespace
{
using Stage = ProgressStage;

Progress progressAt(Stage stage, int percentage, std::string text)
{
    return {.stage = stage, .percentage = percentage, .statusText = std::move(text)};
}

std::string datasetConfiguration(int resolution)
{
    return "[general]\n"
           "shuffle_caption = false\n"
           "caption_extension = \".txt\"\n"
           "keep_tokens = 0\n"
           "\n"
           "[[datasets]]\n"
           "resolution = " + std::to_string(resolution) + "\n"
           "batch_size = 1\n"
           "enable_bucket = true\n"
           "min_bucket_reso = 256\n"
           "max_bucket_reso = 2048\n"
           "bucket_reso_steps = 64\n"
           "\n"
           "  [[datasets.subsets]]\n"
           "  image_dir = \"dataset\"\n"
           "  num_repeats = 1\n"
           "  caption_extension = \".txt\"\n";
}

// "007.png"
std::string imageFileName(std::size_t index, std::string_view extension)
{
    auto number = std::to_string(index);
    if (number.size() < 3) number.insert(0, 3 - number.size(), '0');
    return number + std::string(extension);
}

// Offline, with every cache and home directory inside the service's own data: no library falls back to a home
// directory the service account does not have, and ROCm's kernel caches persist between jobs. Nothing when a
// directory cannot be created.
std::optional<std::map<std::string, std::string>> trainerEnvironment()
{
    std::map<std::string, std::string> environment{
        {"HF_HUB_OFFLINE", "1"}, {"TRANSFORMERS_OFFLINE", "1"}, {"PYTHONDONTWRITEBYTECODE", "1"}, {"PYTHONUNBUFFERED", "1"}};
    const auto cache = paths::trainerCache();
    if (cache.empty()) return std::nullopt;
    for (const auto &[variable, name] : std::initializer_list<std::pair<const char *, const char *>>{
             {"HOME", "home"}, {"HF_HOME", "huggingface"}, {"XDG_CACHE_HOME", "xdg"}, {"TORCHINDUCTOR_CACHE_DIR", "torchinductor"},
             {"TRITON_CACHE_DIR", "triton"}, {"MPLCONFIGDIR", "matplotlib"}, {"MIOPEN_USER_DB_PATH", "miopen/db"},
             {"MIOPEN_CUSTOM_CACHE_DIR", "miopen/cache"}}) {
        const auto directory = cache / name;
        if (!files::makeDirectories(directory)) return std::nullopt;
        environment[variable] = files::toUtf8(directory);
    }
    return environment;
}
} // namespace

void NukleusDaemon::submitTraining(const JobPtr &job, const Json &message)
{
    if (const auto refusal = prepareTraining(*job, message)) sendJobError(*job, refusal->code, refusal->message);
    else requestUpload(job, "training", 0);
}

NukleusDaemon::Check NukleusDaemon::prepareTraining(Job &job, const Json &message) const
{
    const auto invalid = [](std::string reason) { return Refusal{"invalid-request", std::move(reason)}; };
    const Json &options = json::member(message, "options");
    if (!m_loraTrainer) return Refusal{"backend-not-ready", "LoRA training is unavailable: no usable LoRA trainer is configured"};
    for (const auto &[key, value] : json::object(options).items())
        if (!contains({"baseModelId", "outputName", "captions", "settings"}, key)) return invalid("Unknown LoRA training option: " + key);
    const auto baseModelId = json::toString(json::member(options, "baseModelId"));
    if (text::isBlank(baseModelId)) return invalid("A base model is required");
    const auto outputName = json::toString(json::member(options, "outputName"));
    if (!validOutputName(outputName)) return invalid("The output name must be 1 to 64 characters of A-Z, a-z, 0-9, _ and -");
    for (const auto &companion : m_models.models(ModelCategory::Companion))
        if (text::equalsIgnoringCase(files::baseName(companion.fileName), outputName))
            return invalid("The name " + outputName + " is already held by an installed companion");
    if (trainingNameReserved(outputName)) return invalid("The name " + outputName + " is already held by another LoRA training job");
    const Json &captions = json::array(json::member(options, "captions"));
    if (captions.empty() || captions.size() > MaximumTrainingImages)
        return invalid("Captions must be an array of 1 to " + std::to_string(MaximumTrainingImages) + " texts");
    TrainingPlan plan;
    plan.outputName = outputName;
    for (const auto &value : captions) {
        const auto caption = json::toString(value);
        if (text::isBlank(caption) || text::length(caption) > MaximumTrainingCaptionLength)
            return invalid("Every caption must be a text of 1 to " + std::to_string(MaximumTrainingCaptionLength) + " characters");
        plan.captions.push_back(caption);
    }
    const Json &requested = json::member(options, "settings");
    if (json::has(options, "settings") && !requested.is_object()) return invalid("Training settings must be an object");
    const auto settings = trainingSettings(json::object(requested));
    if (!settings) return invalid("Invalid training settings");
    plan.settings = *settings;
    const auto base = m_models.modelById(baseModelId);
    if (!base) return Refusal{"model-unavailable", "The requested model is unavailable"};
    if (!baseModelId.starts_with("image-generation:") || base->modelType != "checkpoint" || files::suffix(base->fileName) != "safetensors")
        return invalid("The base model must be an image-generation checkpoint stored as a .safetensors file");
    if (m_uploads.contains(job.client))
        return Refusal{"upload-in-progress", "Finish the pending image upload before submitting another job"};
    if (queueIsFull()) return Refusal{"queue-full", "The service queue is full"};
    const auto root = paths::training();
    if (!root.empty()) plan.folder = std::make_shared<const TrainingFolder>(root / files::randomHex(32));
    if (!plan.folder || !files::makeDirectories(plan.folder->path / "dataset"))
        return Refusal{"storage-error", "Could not create the training folder"};
    job.modelPath = base->filePath;
    job.expectedInputs = static_cast<int>(plan.captions.size());
    job.training = std::move(plan);
    return std::nullopt;
}

bool NukleusDaemon::trainingNameReserved(const std::string &outputName) const
{
    const auto named = [&outputName](const JobPtr &job) {
        return job && job->training && text::equalsIgnoringCase(job->training->outputName, outputName);
    };
    return named(m_activeJob) || std::ranges::any_of(m_queue, named)
        || std::ranges::any_of(m_uploads, [&named](const auto &upload) { return named(upload.second); });
}

void NukleusDaemon::receiveTrainingImage(const JobPtr &job, const std::string &bytes)
{
    auto &plan = *job->training;
    const auto type = imageMimeType(bytes);
    if (type.empty()) { rejectUpload(*job, "invalid-image", "Training images must be PNG or JPEG"); return; }
    // Written as it arrives, so that a waiting or queued job holds no image in memory.
    const auto name = imageFileName(plan.imageFiles.size(), type == "image/jpeg" ? ".jpg" : ".png");
    if (!files::write(plan.folder->path / "dataset" / name, bytes)) {
        rejectUpload(*job, "storage-error", "Could not save image upload");
        return;
    }
    plan.imageFiles.push_back(name);
    if (plan.imageFiles.size() < plan.captions.size()) {
        requestUpload(job, "training", static_cast<int>(plan.imageFiles.size()));
        return;
    }
    if (queueIsFull()) { rejectUpload(*job, "queue-full", "The service queue is full"); return; }
    m_uploads.erase(job->client);
    enqueue(job);
}

NukleusDaemon::Check NukleusDaemon::writeTrainingFiles(const TrainingPlan &plan) const
{
    const auto &folder = plan.folder->path;
    // The caption of an image is the text of the file beside it with the same name.
    for (std::size_t i = 0; i < plan.imageFiles.size(); ++i)
        if (!files::write(folder / "dataset" / (files::baseName(plan.imageFiles[i]) + ".txt"), plan.captions[i]))
            return Refusal{"start-failed", "Could not write the training captions"};
    const int resolution = json::toInt(json::member(plan.settings, "resolution"));
    if (!files::write(folder / "dataset.toml", datasetConfiguration(resolution)) || !files::makeDirectories(folder / "output"))
        return Refusal{"start-failed", "Could not write the dataset configuration"};
    return std::nullopt;
}

StringList NukleusDaemon::trainingArguments(const TrainingPlan &plan) const
{
    const auto integer = [&plan](std::string_view key) { return std::to_string(json::toInt(json::member(plan.settings, key))); };
    const auto decimal = [&plan](std::string_view key) { return text::number(json::toDouble(json::member(plan.settings, key)), true); };
    StringList arguments{
        "--pretrained_model_name_or_path", m_activeJob->modelPath,
        "--dataset_config", "dataset.toml",
        "--output_dir", "output",
        "--output_name", plan.outputName,
        "--save_model_as", "safetensors",
        "--network_module", "networks.lora",
        "--network_dim", integer("networkDim"),
        "--network_alpha", decimal("networkAlpha"),
        "--learning_rate", decimal("learningRate"),
        "--max_train_steps", integer("maxTrainSteps"),
        "--seed", integer("seed"),
        "--tokenizer_cache_dir", files::toUtf8(m_loraTrainer->directory() / "tokenizers"),
        "--mixed_precision", "bf16",
        "--save_precision", "fp16",
        "--optimizer_type", "AdamW",
        "--gradient_checkpointing",
        "--cache_latents",
        "--sdpa",
        "--max_data_loader_n_workers", "0"};
    if (!json::toBool(json::member(plan.settings, "trainTextEncoder"))) arguments.emplace_back("--network_train_unet_only");
    return arguments;
}

void NukleusDaemon::startTraining()
{
    const auto &job = *m_activeJob;
    const auto &plan = *job.training;
    sendProgress(job, progressAt(Stage::Preparing, 0, "Preparing the training data"));
    if (const auto failure = writeTrainingFiles(plan)) { endTraining(failure->code, failure->message); return; }
    const auto environment = trainerEnvironment();
    if (!environment) { endTraining("start-failed", "Could not create the trainer cache"); return; }
    if (!m_loraTrainer->run(trainingArguments(plan), plan.folder->path, *environment, json::toInt(json::member(plan.settings, "maxTrainSteps")))) {
        endTraining("start-failed", "Could not start LoRA training");
        return;
    }
    sendProgress(job, progressAt(Stage::LoadingModel, 2, "Loading the model"));
}

void NukleusDaemon::endTraining(std::string_view errorCode, std::string_view errorMessage)
{
    // The folder goes before the client hears of the end of the job.
    m_activeJob->training->folder->remove();
    if (!errorCode.empty()) sendJobError(*m_activeJob, errorCode, errorMessage);
    finishJob();
}

void NukleusDaemon::handleTrainerFinished(const LoraTrainerResult &result)
{
    if (!m_activeJob || !m_activeJob->training) return;
    if (m_activeJob->canceled) { endTraining(); return; }
    if (result.succeeded && files::isFile(m_activeJob->training->output())) { installTrainedLora(); return; }
    const auto reason = result.succeeded ? std::string("LoRA training wrote no output file")
                                         : "LoRA training failed (exit code " + std::to_string(result.exitCode) + ")";
    endTraining("generation-failed", reason + diagnosis(result.command, "Trainer error", result.standardError));
}

void NukleusDaemon::installTrainedLora()
{
    const auto &plan = *m_activeJob->training;
    std::string error;
    const auto staging = m_models.prepareTrainedLoraStaging(plan.outputName, &error);
    if (!staging) { endTraining("generation-failed", "Could not install the trained LoRA: " + error); return; }
    sendProgress(*m_activeJob, progressAt(Stage::Saving, 97, "Installing the trained LoRA"));
    // 100–200 MB, to a file system that may differ from the job's: copied off the event loop's thread.
    m_copy = std::thread([this, source = plan.output(), staging = *staging, name = plan.outputName] {
        std::error_code failure;
        const bool copied = std::filesystem::copy_file(source, staging, failure) && !failure;
        boost::asio::post(m_context, [this, name, staging, copied] { finishTrainedLora(name, staging, copied); });
    });
}

void NukleusDaemon::finishTrainedLora(const std::string &outputName, const files::Path &staging, bool copied)
{
    m_copy.join();
    const auto &job = *m_activeJob;
    std::string error = "Could not copy the trained LoRA into the companion directory";
    std::optional<ModelInfo> installed;
    if (copied && !job.canceled) {
        // One synchronous call on the event loop's thread: it interleaves with no installation's metadata write.
        installed = m_models.registerTrainedLora(staging, outputName, &error);
        if (!installed) error = "Could not install the trained LoRA: " + error;
    }
    if (!installed) {
        files::remove(staging);
        if (job.canceled) endTraining();
        else endTraining("generation-failed", error);
        return;
    }
    sendProgress(job, progressAt(Stage::Complete, 100, "LoRA training complete"));
    job.training->folder->remove();
    const Json &settings = job.training->settings;
    send(job.client, {{"type", "result"}, {"jobId", job.id}, {"operation", "lora.train"}, {"modelId", installed->id},
                      {"steps", json::member(settings, "maxTrainSteps")}, {"seed", json::member(settings, "seed")},
                      {"durationMs", activeJobMilliseconds()}});
    finishJob();
}
} // namespace nukleus

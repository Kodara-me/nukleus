#include "WebService.h"

#include "Log.h"
#include "ModelList.h"
#include "StaticFiles.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <utility>

namespace nukleus::web
{
enum class ActionKind { TextToImage, ImageToImage, Edit, ImageToVideo };

struct Action
{
    ActionKind kind;
    std::string_view id;
    std::string_view title;
    std::string_view operation;
    std::string_view category;
    std::string_view capability; // The recommended option that says whether a model can run it, true when absent.
};

namespace
{
constexpr auto ModelRefreshTimeout = std::chrono::seconds(5);
constexpr std::size_t MaximumWaitingJobs = 8;
constexpr std::size_t MaximumReferenceImages = 7;
constexpr int DefaultSide = 1024;
constexpr int DefaultSteps = 28;
constexpr double DefaultCfgScale = 7;
constexpr double DefaultStrength = 0.55;
constexpr std::string_view JobsPath = "/api/jobs/";

// In the order the interface shows them.
constexpr std::array<Action, 4> Actions{{
    {ActionKind::TextToImage, "text-to-image", "Text to image", "image.generate", "image-generation", "canGenerate"},
    {ActionKind::ImageToImage, "image-to-image", "Image to image", "image.generate", "image-generation", "canGenerate"},
    {ActionKind::Edit, "edit", "Edit", "image.edit", "image-generation", "canEdit"},
    {ActionKind::ImageToVideo, "image-to-video", "Image to video", "image.animate", "animation", {}},
}};

// A form field that holds images.
struct ImageField
{
    std::string_view name;
    std::string_view role;
    bool required;
    std::size_t maximum;
};

std::vector<ImageField> imageFields(ActionKind kind)
{
    switch (kind) {
    case ActionKind::TextToImage: return {};
    case ActionKind::ImageToImage: return {{"image", "source image", true, 1}};
    case ActionKind::Edit: return {{"source", "source image", true, 1}, {"reference", "reference image", false, MaximumReferenceImages}};
    case ActionKind::ImageToVideo: return {{"startImage", "start image", true, 1}, {"endImage", "end image", false, 1}};
    }
    return {};
}

HttpServerOptions serverOptions(const WebConfig &config)
{
    HttpServerOptions options;
    options.lanAddress = config.lanAddress;
    options.port = config.port;
    options.hostName = config.hostName;
    options.idleTimeout = config.idleTimeout;
    return options;
}

HttpResponse jsonResponse(const Json &object, int status = 200)
{
    return {status, "application/json", json::dump(object), {{"Cache-Control", "no-store"}}};
}

// A request that cannot be served: the answer is its message.
struct Refusal
{
    int status;
    std::string message;
};

HttpResponse refusalResponse(const Refusal &refusal) { return jsonResponse({{"error", refusal.message}}, refusal.status); }

Json textOrNull(const std::string &text) { return text.empty() ? Json() : Json(text); }
Json countOrNull(int count) { return count < 0 ? Json() : Json(count); }

const Json &recommended(const Json &model, std::string_view option)
{
    return json::member(json::member(model, "recommendedOptions"), option);
}

bool offers(const Action &action, const Json &model)
{
    if (action.capability.empty()) return json::array(json::member(model, "missingFiles")).empty();
    return json::toBool(recommended(model, action.capability), true);
}

Json modelStatus(const Json &model)
{
    Json options = Json::object();
    for (const char *option : {"width", "height", "steps", "cfgScale"})
        if (const auto &value = recommended(model, option); value.is_number()) options[option] = value;
    return {{"id", modelId(model)}, {"name", modelLabel(model)}, {"recommendedOptions", options}};
}

std::string_view extensionFor(std::string_view mimeType)
{
    if (mimeType == "image/png") return "png";
    if (mimeType == "image/jpeg") return "jpg";
    if (mimeType == "image/webp") return "webp";
    if (mimeType == "video/mp4") return "mp4";
    if (mimeType == "video/webm") return "webm";
    return "bin";
}

// The number in a form field, the fallback when it is absent or blank, nothing when it is not a number.
template<typename Number>
std::optional<Number> numberField(const MultipartForm &form, std::string_view name, Number fallback)
{
    const auto field = text::trimmed(form.field(name));
    if (field.empty()) return fallback;
    const std::string_view digits = field.starts_with('+') ? std::string_view(field).substr(1) : std::string_view(field);
    Number value{};
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (error != std::errc() || end != digits.data() + digits.size() || !std::isfinite(double(value))) return std::nullopt;
    return value;
}

// The images of the form, by field. Every one is decoded, so that one that cannot be read refuses the job.
std::vector<std::vector<PreparedImage>> readImages(const Action &action, const MultipartForm &form, const Json &model)
{
    const auto fields = imageFields(action.kind);
    std::vector<std::vector<const MultipartFile *>> files(fields.size());
    std::size_t total = 0;
    for (const auto &file : form.files) {
        if (file.fileName.empty() && file.data.empty()) continue; // A file input left empty.
        const auto field = std::find_if(fields.begin(), fields.end(), [&](const ImageField &candidate) { return candidate.name == file.name; });
        if (field == fields.end()) throw Refusal{400, "This action takes no image named \"" + file.name + "\"."};
        files[static_cast<std::size_t>(field - fields.begin())].push_back(&file);
        total += file.data.size();
    }
    const auto labelOf = [](const MultipartFile &file, const ImageField &field) { return file.fileName.empty() ? std::string(field.role) : file.fileName; };
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (files[i].empty() && fields[i].required) throw Refusal{400, "Choose a " + std::string(fields[i].role) + "."};
        if (files[i].size() > fields[i].maximum) throw Refusal{400, "Too many images for the " + std::string(fields[i].role) + "."};
    }
    for (std::size_t i = 0; i < fields.size(); ++i)
        for (const auto *file : files[i])
            if (file->data.size() > MaximumImageBytes) throw Refusal{413, "The image \"" + labelOf(*file, fields[i]) + "\" is larger than 32 MiB."};
    if (total > MaximumJobImageBytes) throw Refusal{413, "The images of one job are limited to 96 MiB in all."};

    // An image to edit holds at most as many pixels as the size the model recommends.
    const auto budget = action.kind != ActionKind::Edit ? 0
        : std::int64_t(json::toInt(recommended(model, "width"), DefaultSide)) * json::toInt(recommended(model, "height"), DefaultSide);
    std::vector<std::vector<PreparedImage>> images(fields.size());
    for (std::size_t i = 0; i < fields.size(); ++i)
        for (const auto *file : files[i]) {
            std::string error;
            auto image = prepareImage(file->data, labelOf(*file, fields[i]), budget, &error);
            if (!image) throw Refusal{400, error};
            images[i].push_back(std::move(*image));
        }
    return images;
}

Json animationOptions(const MultipartForm &form, bool withEndImage, bool mp4)
{
    const auto prompt = form.field("prompt");
    if (text::isBlank(prompt)) throw Refusal{400, "Enter a prompt."};
    const auto seed = numberField(form, "seed", -1);
    if (!seed) throw Refusal{400, "The seed must be a number."};
    Json options{{"prompt", prompt}, {"seed", *seed}, {"hasEndImage", withEndImage}};
    if (const auto negative = form.field("negativePrompt"); !negative.empty()) options["negativePrompt"] = negative;
    if (mp4) options["parameters"] = {{"container", "mp4"}};
    return options;
}

Json imageOptions(const Action &action, const MultipartForm &form, const Json &model, const std::vector<std::vector<PreparedImage>> &images)
{
    const bool edit = action.kind == ActionKind::Edit;
    const auto prompt = form.field("prompt");
    const auto negative = form.field("negativePrompt");
    const auto steps = numberField(form, "steps", json::toInt(recommended(model, "steps"), DefaultSteps));
    const auto cfgScale = numberField(form, "cfgScale", json::toDouble(recommended(model, "cfgScale"), DefaultCfgScale));
    const auto seed = numberField(form, "seed", -1);
    // An edit has the size of its source as sent.
    const auto width = edit ? images[0][0].size.width : numberField(form, "width", json::toInt(recommended(model, "width"), DefaultSide));
    const auto height = edit ? images[0][0].size.height : numberField(form, "height", json::toInt(recommended(model, "height"), DefaultSide));
    if (!steps || !cfgScale || !seed || !width || !height) throw Refusal{400, "Width, height, steps, CFG scale and seed must be numbers."};
    Json options{{"prompt", prompt}, {"width", *width}, {"height", *height}, {"steps", *steps}, {"cfgScale", *cfgScale},
                 {"seed", *seed}, {"sampler", ""}, {"scheduler", ""}, {"clipSkip", -1}};
    if (edit) {
        if (text::isBlank(prompt)) throw Refusal{400, "Enter an instruction for the edit."};
        options["inputCount"] = images[0].size() + images[1].size();
        if (!negative.empty()) options["negativePrompt"] = negative;
        return options;
    }
    const bool fromImage = action.kind == ActionKind::ImageToImage;
    const auto strength = fromImage ? numberField(form, "strength", DefaultStrength) : DefaultStrength;
    if (!strength || *strength < 0 || *strength > 1) throw Refusal{400, "The source image strength must be a number from 0 to 1."};
    options["negativePrompt"] = negative;
    options["hasInput"] = fromImage;
    options["baseImageStrength"] = *strength;
    return options;
}
} // namespace

WebService::WebService(boost::asio::io_context &context, const WebConfig &config)
    : m_modelTimeout(context),
      m_backend(context, config, {
          [this] { finishModelRefresh(); },
          [this] { finishModelRefresh(); },
          [this](const std::string &id, int position) { jobQueued(id, position); },
          [this](const std::string &id) { jobRunning(id, -1); },
          [this](const std::string &id, int percentage) { jobRunning(id, std::clamp(percentage, 0, 100)); },
          [this](Backend::JobResult result) { jobFinished(std::move(result)); }}),
      m_server(context, serverOptions(config), [this](const HttpRequest &request, const HttpResponder &respond) { handle(request, respond); })
{
}

bool WebService::start(std::string *error)
{
    if (!m_server.listen(error)) return false;
    std::vector<std::string> addresses;
    for (const auto &address : m_server.listenAddresses()) addresses.push_back(address.to_string());
    logInfo("[Nukleus Web] Listening on " + text::join(addresses, ", ") + " port " + std::to_string(m_server.port()) + ".");
    m_backend.start();
    return true;
}

void WebService::handle(const HttpRequest &request, const HttpResponder &respond)
{
    const auto secured = [respond](HttpResponse response) {
        response.headers.insert(response.headers.end(), {
            {"X-Content-Type-Options", "nosniff"}, {"Referrer-Policy", "no-referrer"}, {"X-Frame-Options", "DENY"},
            {"Content-Security-Policy", "default-src 'self'; img-src 'self' blob:; media-src 'self' blob:; frame-ancestors 'none'"}});
        respond(std::move(response));
    };
    if (request.method == "GET" && request.path == "/api/status") withFreshModels([this, secured] { secured(status()); });
    else secured(answer(request));
}

HttpResponse WebService::answer(const HttpRequest &request)
{
    if (request.method == "POST" && request.path == "/api/jobs") {
        try {
            return submitJob(request);
        } catch (const Refusal &refusal) {
            return refusalResponse(refusal);
        }
    }
    if (request.method == "GET" && request.path.starts_with(JobsPath)) {
        std::string_view id = std::string_view(request.path).substr(JobsPath.size());
        const bool wantsResult = id.ends_with("/result");
        if (wantsResult) id.remove_suffix(std::string_view("/result").size());
        const auto *job = m_jobs.find(id);
        if (!job) return refusalResponse({404, "This job is no longer available."});
        return wantsResult ? jobResult(*job) : jobStatus(*job);
    }
    const auto *file = request.method == "GET" ? staticFile(request.path) : nullptr;
    if (!file) return {404, "text/plain; charset=utf-8", "Not found.\n", {}};
    return {200, std::string(file->mimeType), std::string(file->content), {{"Cache-Control", "no-cache"}}};
}

void WebService::withFreshModels(std::function<void()> then)
{
    if (!m_backend.isAvailable()) { then(); return; }
    m_modelWaiters.push_back(std::move(then));
    if (m_modelWaiters.size() > 1) return; // The answer to the request in flight serves this one too.
    m_modelTimeout.start(ModelRefreshTimeout, [this] { finishModelRefresh(); });
    m_backend.requestModels();
}

void WebService::finishModelRefresh()
{
    m_modelTimeout.stop();
    for (const auto &waiter : std::exchange(m_modelWaiters, {})) waiter();
}

Json WebService::actionStatus(const Action &action) const
{
    Json models = Json::array();
    for (const auto &model : m_backend.models(action.category))
        if (offers(action, model)) models.push_back(modelStatus(model));
    const std::string unavailable = !m_backend.supports(std::string(action.operation)) ? "unsupported-operation" : models.empty() ? "no-model" : "";
    if (!unavailable.empty()) models = Json::array();
    return {{"id", action.id}, {"title", action.title}, {"available", unavailable.empty()}, {"unavailable", textOrNull(unavailable)}, {"models", models}};
}

HttpResponse WebService::status() const
{
    Json actions = Json::array();
    if (m_backend.isAvailable())
        for (const auto &action : Actions) actions.push_back(actionStatus(action));
    const char *state = m_backend.isAvailable() ? "available" : m_backend.state() == Backend::State::Connecting ? "connecting" : "unavailable";
    return jsonResponse({{"state", state}, {"reason", textOrNull(m_backend.reason())}, {"actions", actions},
                         {"defaults", {{"width", DefaultSide}, {"height", DefaultSide}, {"steps", DefaultSteps}, {"cfgScale", DefaultCfgScale}, {"seed", -1}}},
                         {"limits", {{"imageBytes", MaximumImageBytes}, {"jobImageBytes", MaximumJobImageBytes}, {"references", MaximumReferenceImages}}}});
}

HttpResponse WebService::submitJob(const HttpRequest &request)
{
    if (!m_backend.isAvailable()) throw Refusal{502, "Nukleus is unavailable."};
    const auto form = parseMultipart(request.header("content-type"), request.body);
    if (!form) throw Refusal{400, "The request is not a valid form."};
    const auto *action = std::find_if(Actions.begin(), Actions.end(), [id = form->field("action")](const Action &candidate) { return candidate.id == id; });
    if (action == Actions.end()) throw Refusal{400, "Unsupported action."};
    if (!m_backend.supports(std::string(action->operation))) throw Refusal{400, "This Nukleus service does not offer this action."};
    if (m_waiting.size() >= MaximumWaitingJobs) throw Refusal{503, "The service is busy. Try again in a moment."};
    const auto &models = m_backend.models(action->category);
    const auto model = std::find_if(models.begin(), models.end(), [&, id = form->field("modelId")](const Json &candidate) {
        return modelId(candidate) == id && offers(*action, candidate);
    });
    if (model == models.end()) throw Refusal{400, "Choose a model that can run this action."};

    auto images = readImages(*action, *form, *model);
    WaitingJob job;
    job.operation = action->operation;
    job.options = action->kind == ActionKind::ImageToVideo ? animationOptions(*form, !images[1].empty(), m_backend.supports("image.animate.mp4"))
                                                           : imageOptions(*action, *form, *model, images);
    job.options["modelId"] = modelId(*model);
    for (auto &field : images)
        for (auto &image : field) job.images.push_back(std::move(image.data));
    const auto id = m_jobs.add().id;
    job.id = id;
    m_waiting.push_back(std::move(job));
    sendNext();
    return jsonResponse({{"id", id}});
}

void WebService::sendNext()
{
    while (m_uploading.empty() && !m_waiting.empty()) {
        auto next = std::move(m_waiting.front());
        m_waiting.pop_front();
        auto *job = m_jobs.find(next.id);
        if (!job) continue; // Too old to be kept: nobody can see its result.
        if (!m_backend.isAvailable()) {
            job->state = WebJob::State::Failed;
            job->error = "Nukleus is unavailable.";
            continue;
        }
        job->backendId = m_backend.submit(next.operation, next.options, std::move(next.images));
        m_uploading = job->backendId;
    }
}

void WebService::uploadIsOver(const std::string &backendId)
{
    if (m_uploading != backendId) return;
    m_uploading.clear();
    sendNext();
}

void WebService::jobQueued(const std::string &backendId, int position)
{
    if (auto *job = m_jobs.findByBackendId(backendId); job && !job->isOver()) {
        job->state = WebJob::State::Queued;
        if (position >= 0) job->queuePosition = position;
    }
    uploadIsOver(backendId);
}

void WebService::jobRunning(const std::string &backendId, int percentage)
{
    if (auto *job = m_jobs.findByBackendId(backendId); job && !job->isOver()) {
        job->state = WebJob::State::Running;
        job->queuePosition = -1;
        job->progress = percentage >= 0 ? percentage : std::max(job->progress, 0);
    }
    uploadIsOver(backendId);
}

void WebService::jobFinished(Backend::JobResult result)
{
    if (auto *job = m_jobs.findByBackendId(result.jobId)) {
        job->state = result.succeeded ? WebJob::State::Finished : WebJob::State::Failed;
        job->queuePosition = -1;
        if (result.succeeded) {
            job->progress = 100;
            job->result = std::move(result.data);
            job->mimeType = result.mimeType;
        } else {
            job->error = result.error.empty() ? "The job failed." : result.error;
        }
    }
    uploadIsOver(result.jobId);
}

HttpResponse WebService::jobStatus(const WebJob &job) const
{
    static constexpr std::array<const char *, 4> States{"queued", "running", "finished", "failed"};
    Json status{{"id", job.id}, {"state", States[static_cast<std::size_t>(job.state)]}, {"queuePosition", countOrNull(job.queuePosition)},
                {"progress", countOrNull(job.progress)}, {"error", textOrNull(job.error)}};
    if (job.state == WebJob::State::Finished) status["mimeType"] = job.mimeType;
    return jsonResponse(status);
}

HttpResponse WebService::jobResult(const WebJob &job) const
{
    if (job.state != WebJob::State::Finished) return refusalResponse({409, "This job has no result."});
    const auto name = "nukleus-" + job.id.substr(0, 8) + "." + std::string(extensionFor(job.mimeType));
    return {200, job.mimeType, job.result, {{"Cache-Control", "no-store"}, {"Content-Disposition", "attachment; filename=\"" + name + "\""}}};
}
} // namespace nukleus::web

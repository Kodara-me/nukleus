#include "DaemonJob.h"
#include "NukleusDaemon.h"

#include <utility>

// The models.* and model-routing.* messages.
namespace nukleus
{
namespace
{
Json modelToJson(const ModelInfo &model)
{
    const auto category = ModelCatalog::categoryOf(model.id);
    Json object{{"id", model.id}, {"name", model.name}, {"fileName", model.fileName}, {"bytes", model.fileSize},
                {"displayName", model.displayName}, {"companionFiles", model.companionFiles}, {"modelType", model.modelType}};
    if (category != ModelCategory::Upscaler && category != ModelCategory::Companion) object["explicitContent"] = model.explicitContent;
    if (category == ModelCategory::Animation) object["missingFiles"] = model.missingFiles;
    if (!model.recommendedOptions.empty()) object["recommendedOptions"] = model.recommendedOptions;
    if (!model.companionFileName.empty()) {
        object["companionFileName"] = model.companionFileName;
        object["companionRole"] = model.companionRole;
    }
    return object;
}

// The member as an optional value; nothing when it is absent.
std::optional<std::string> optionalString(const Json &message, std::string_view key)
{
    return json::has(message, key) ? std::optional(json::toString(json::member(message, key))) : std::nullopt;
}

std::optional<bool> optionalBool(const Json &message, std::string_view key)
{
    return json::has(message, key) ? std::optional(json::toBool(json::member(message, key))) : std::nullopt;
}

bool wrongType(const Json &message, std::string_view key, bool (Json::*isType)() const noexcept)
{
    return json::has(message, key) && !(json::member(message, key).*isType)();
}
} // namespace

ModelCatalog::Events NukleusDaemon::catalogEvents()
{
    const auto takeClient = [this](const std::string &installId) {
        const auto entry = m_installClients.extract(installId);
        return entry ? entry.mapped() : ClientPtr();
    };
    return {
        [this](const ModelInstallProgress &progress) {
            const auto owner = m_installClients.find(progress.installId);
            if (owner == m_installClients.end()) return;
            Json event{{"type", "models.install.progress"}, {"installId", progress.installId}, {"state", "downloading"},
                       {"bytesDownloaded", progress.bytesDownloaded}, {"fileRole", progress.fileRole}};
            if (progress.totalBytes) event["totalBytes"] = *progress.totalBytes;
            send(owner->second, event);
        },
        [takeClient](const std::string &installId, const ModelInfo &model) {
            auto object = modelToJson(model);
            object["mmprojModelId"] = model.mmprojModelId;
            send(takeClient(installId), {{"type", "models.install.completed"}, {"installId", installId}, {"model", std::move(object)}});
        },
        [takeClient](const std::string &installId) {
            send(takeClient(installId), {{"type", "models.install.canceled"}, {"installId", installId}});
        },
        [takeClient](const std::string &installId, const std::string &error) {
            sendError(takeClient(installId), "model-install-failed", error, {{"installId", installId}});
        }};
}

void NukleusDaemon::listModels(const ClientPtr &client) const
{
    Json categories = Json::array();
    for (const auto category : ModelCatalog::categories()) {
        Json models = Json::array();
        for (const auto &model : m_models.models(category)) {
            auto object = modelToJson(model);
            if (category == ModelCategory::LlmChat) object["mmprojModelId"] = model.mmprojModelId;
            if (category == ModelCategory::ImageGeneration) object["styles"] = promptStylesToJson(model.styles);
            models.push_back(std::move(object));
        }
        categories.push_back({{"category", ModelCatalog::categoryName(category)}, {"models", std::move(models)}});
    }
    send(client, {{"type", "models.list.result"}, {"categories", std::move(categories)}});
}

NukleusDaemon::Check NukleusDaemon::prepareInstall(const ClientPtr &client, const Json &message, ModelInstallRequest &request) const
{
    const auto invalid = [](std::string reason) { return Refusal{"invalid-model-install", std::move(reason)}; };
    const auto category = ModelCatalog::categoryFromName(json::toString(json::member(message, "category")));
    request.installId = json::toString(json::member(message, "installId"));
    if (request.installId.empty() || !category) return invalid("A valid installation ID and model category are required");
    if (m_installClients.contains(request.installId)) return invalid("The installation ID is already in use");
    if (wrongType(message, "displayName", &Json::is_string)) return invalid("Display name must be a string");
    if (wrongType(message, "companionUrls", &Json::is_object) || wrongType(message, "modelType", &Json::is_string)
        || wrongType(message, "id", &Json::is_string)) return invalid("Invalid companion URLs or model type");
    if (wrongType(message, "explicitContent", &Json::is_boolean)) return invalid("Explicit content must be a boolean");
    if (wrongType(message, "mmprojModelId", &Json::is_string)) return invalid("MMPROJ model ID must be a string");
    request.category = *category;
    request.allowLocalFiles = client->isLoopback();
    request.url = json::toString(json::member(message, "url"));
    request.companionUrl = optionalString(message, "companionUrl");
    request.existingModelId = json::toString(json::member(message, "id"));
    const std::string_view defaultType = !request.existingModelId.empty() ? "" : *category == ModelCategory::Animation ? "diffusion" : "checkpoint";
    request.modelType = json::toString(json::member(message, "modelType"), defaultType);
    request.displayName = optionalString(message, "displayName");
    request.explicitContent = optionalBool(message, "explicitContent");
    request.mmprojModelId = optionalString(message, "mmprojModelId");
    request.companionUrls = json::object(json::member(message, "companionUrls"));
    if (!request.existingModelId.empty())
        if (const auto model = m_models.model(*category, request.existingModelId); model && modelInUse(model->filePath))
            return Refusal{"model-in-use", "Cannot attach files while this model is in use"};
    if (m_models.isInstalling()) return Refusal{"model-install-busy", "Another model installation is in progress"};
    if (wrongType(message, "recommendedOptions", &Json::is_object)) return invalid("Recommended options must be an object");
    if (json::has(message, "recommendedOptions")) request.recommendedOptions = json::member(message, "recommendedOptions");
    if (std::string error; *category == ModelCategory::Animation && request.recommendedOptions
        && !validAnimationNames(*request.recommendedOptions, &error)) return invalid(error);
    return std::nullopt;
}

void NukleusDaemon::installModel(const ClientPtr &client, const Json &message)
{
    ModelInstallRequest request;
    if (const auto refusal = prepareInstall(client, message, request)) {
        sendError(client, refusal->code, refusal->message, {{"installId", request.installId}});
        return;
    }
    std::string error;
    if (!m_models.install(request, &error)) {
        sendError(client, "invalid-model-install", error, {{"installId", request.installId}});
        return;
    }
    // The catalogue reports nothing before this function returns.
    m_installClients[request.installId] = client;
    send(client, {{"type", "models.install.accepted"}, {"installId", request.installId}});
}

void NukleusDaemon::configureModel(const ClientPtr &client, const Json &message)
{
    const auto id = json::toString(json::member(message, "id"));
    const Json &options = json::member(message, "recommendedOptions");
    std::string error;
    if (wrongType(message, "displayName", &Json::is_string)) error = "Display name must be a string";
    else if (wrongType(message, "explicitContent", &Json::is_boolean)) error = "Explicit content must be a boolean";
    else if (wrongType(message, "mmprojModelId", &Json::is_string)) error = "MMPROJ model ID must be a string";
    else if (id.starts_with("animation:") && !validAnimationNames(json::object(options), &error)) {}
    else if (!options.is_object()) error = "Recommended options must be an object";
    else if (m_models.configure(id, options, &error, optionalBool(message, "explicitContent"), optionalString(message, "displayName"),
                                optionalString(message, "mmprojModelId"))) {
        const auto model = m_models.modelById(id);
        auto object = model ? modelToJson(*model) : Json::object();
        if (model) {
            object["mmprojModelId"] = model->mmprojModelId;
            object["recommendedOptions"] = model->recommendedOptions;
        }
        send(client, {{"type", "models.configure.completed"}, {"id", id}, {"model", std::move(object)}});
        broadcast({{"type", "models.changed"}, {"id", id}}, client);
        return;
    }
    sendError(client, "invalid-model-configure", error, {{"id", id}});
}

void NukleusDaemon::configureModelStyles(const ClientPtr &client, const Json &message)
{
    const auto id = json::toString(json::member(message, "id"));
    std::string error;
    const auto styles = promptStylesFromJson(json::member(message, "styles"), &error);
    if (!styles || !m_models.configureStyles(id, *styles, &error)) {
        sendError(client, "invalid-model-styles", error, {{"id", id}});
        return;
    }
    send(client, {{"type", "models.styles.configure.completed"}, {"id", id}, {"styles", promptStylesToJson(*styles)}});
    broadcast({{"type", "models.styles.changed"}, {"id", id}});
}

void NukleusDaemon::modelRouting(const ClientPtr &client, const Json &message)
{
    const auto operation = json::toString(json::member(message, "type"));
    const bool configure = operation == "model-routing.configure";
    std::string error;
    auto routing = m_models.routing(&error);
    if (routing && configure) {
        routing = modelRoutingFromJson(json::object(json::member(message, "routing")), &error);
        if (routing) routing = m_models.configureRouting(*routing, &error) ? m_models.routing(&error) : std::nullopt;
    }
    if (!routing) { sendError(client, "model-routing-invalid", error, {{"operation", operation}}); return; }
    send(client, {{"type", operation + ".completed"}, {"routing", modelRoutingToJson(*routing)}});
    if (configure) broadcast({{"type", "model-routing.changed"}});
}

void NukleusDaemon::cancelInstall(const ClientPtr &client, const Json &message)
{
    const auto id = json::toString(json::member(message, "installId"));
    const auto owner = m_installClients.find(id);
    if (owner != m_installClients.end() && owner->second == client) m_models.cancel(id);
    else sendError(client, "invalid-model-cancel", "This installation is not owned by this connection", {{"installId", id}});
}

void NukleusDaemon::deleteModel(const ClientPtr &client, const Json &message)
{
    const auto id = json::toString(json::member(message, "id"));
    const Json context{{"id", id}};
    const auto model = m_models.modelById(id);
    std::string error;
    if (!model) sendError(client, "invalid-model-delete", "The requested model is not installed", context);
    else if (modelInUse(model->filePath)) sendError(client, "model-in-use", "The model is currently used by queued or active work", context);
    else if (!m_models.remove(id, &error)) sendError(client, "model-delete-failed", error, context);
    else send(client, {{"type", "models.delete.completed"}, {"id", id}});
}

void NukleusDaemon::deleteCompanion(const ClientPtr &client, const Json &message)
{
    const auto id = json::toString(json::member(message, "id"));
    const auto role = json::toString(json::member(message, "role"));
    const Json context{{"id", id}, {"role", role}};
    const auto model = m_models.modelById(id);
    std::string error;
    if (model && modelInUse(model->filePath)) sendError(client, "model-in-use", "The model is currently used by queued or active work", context);
    else if (!m_models.removeCompanion(id, role, &error)) sendError(client, "model-companion-delete-failed", error, context);
    else send(client, {{"type", "models.companion.delete.completed"}, {"id", id}, {"role", role}});
}

bool NukleusDaemon::modelInUse(const std::string &path) const
{
    const auto reads = [&path](const JobPtr &job) { return job && job->readsFile(path); };
    return reads(m_activeJob) || std::ranges::any_of(m_queue, reads)
        || std::ranges::any_of(m_uploads, [&reads](const auto &upload) { return reads(upload.second); });
}
} // namespace nukleus

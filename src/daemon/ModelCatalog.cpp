#include "ModelCatalog.h"

#include "Log.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>

namespace nukleus
{
namespace fs = std::filesystem;

namespace
{
constexpr int MaximumRedirects = 8;
constexpr std::string_view TrainedLoraStagingSuffix = ".training.part";
constexpr std::string_view RoutingFileName = "model-routing.json";

bool fail(std::string *error, std::string message)
{
    if (error) *error = std::move(message);
    return false;
}

bool contains(const StringList &list, std::string_view value) { return std::ranges::find(list, value) != list.end(); }

bool isSafeFileName(std::string_view name)
{
#ifdef _WIN32
    constexpr std::string_view Forbidden("/\\:\0", 4);
#else
    constexpr std::string_view Forbidden("/\0", 2);
#endif
    return !name.empty() && name != "." && name != ".." && name.find_first_of(Forbidden) == std::string_view::npos;
}

const StringList &extensionsFor(ModelCategory category)
{
    static const StringList any{"safetensors", "ckpt", "gguf"};
    static const StringList animation{"safetensors", "gguf"};
    static const StringList gguf{"gguf"};
    switch (category) {
    case ModelCategory::Companion:
    case ModelCategory::ImageGeneration: return any;
    case ModelCategory::Animation: return animation;
    case ModelCategory::Upscaler:
    case ModelCategory::LlmChat: break;
    }
    return gguf;
}

bool acceptsFileName(ModelCategory category, std::string_view name)
{
    return isSafeFileName(name) && contains(extensionsFor(category), files::suffix(name));
}

// Roles of the files attached to one model of the category (companionUrls / companionFiles).
const StringList &attachmentRoles(ModelCategory category)
{
    static const StringList image{"vae", "clip-l", "clip-g", "llm", "mmproj"};
    static const StringList animation{"high-noise", "lora-low-noise", "lora-high-noise"};
    static const StringList llm{"mmproj"};
    static const StringList none;
    switch (category) {
    case ModelCategory::ImageGeneration: return image;
    case ModelCategory::Animation: return animation;
    case ModelCategory::LlmChat: return llm;
    case ModelCategory::Upscaler:
    case ModelCategory::Companion: break;
    }
    return none;
}

// The role of the single companion earlier versions attached (companionUrl / companionFileName).
std::string legacyCompanionRole(ModelCategory category)
{
    if (category == ModelCategory::LlmChat) return "mmproj";
    return category == ModelCategory::ImageGeneration ? "vae" : "";
}

// Both LoRA stages share one directory, so that a single --lora-model-dir serves them.
std::string attachmentDirectory(const std::string &role) { return role.starts_with("lora-") ? "lora" : role; }

bool hasNoClassification(ModelCategory category)
{
    return category == ModelCategory::Upscaler || category == ModelCategory::Companion;
}

// The reason a companion file cannot have that subtype, or an empty text.
std::string subtypeFormatError(const std::string &fileName, const std::string &subtype)
{
    const auto suffix = files::suffix(fileName);
    if (subtype == "mmproj" && suffix != "gguf") return "MMPROJ companions require GGUF files";
    if (suffix == "gguf" || suffix == "safetensors") return {};
    if (subtype == "t5xxl") return "T5-XXL companions require GGUF or safetensors files";
    if (subtype == "controlnet") return "ControlNet companions require GGUF or safetensors files";
    if (subtype == "lora") return "LoRA companions require GGUF or safetensors files";
    return {};
}

// sd-cli resolves <lora:name:weight> to a file in the companion directory by base name. Keep that unambiguous: a
// LoRA base name cannot break the tag syntax, and no other companion shares a base name (ignoring case) with a
// LoRA. The file itself is left out of the comparison. Returns the reason of a refusal, or an empty text.
std::string loraNameError(const std::string &fileName, const std::string &subtype, const std::vector<ModelInfo> &companions,
                          std::string_view self)
{
    const auto name = files::baseName(fileName);
    const bool isLora = subtype == "lora";
    if (isLora && name.find_first_of("<>:|") != std::string::npos)
        return "LoRA companion file names cannot contain <, >, : or |";
    for (const auto &other : companions)
        if (other.fileName != self && text::equalsIgnoringCase(files::baseName(other.fileName), name)
            && (isLora || other.option("subtype") == "lora"))
            return "A LoRA companion cannot share its file name, ignoring case and extension, with another companion";
    return {};
}

// A Hugging Face page address names the file it shows.
Url normalizedModelUrl(Url url)
{
    const bool huggingFace = url.host == "huggingface.co" || url.host == "www.huggingface.co";
    auto parts = text::split(url.path, '/');
    std::erase(parts, std::string());
    if (huggingFace && parts.size() >= 5 && parts[2] == "blob") {
        parts[2] = "resolve";
        url.path = "/" + text::join(parts, "/");
    }
    return url;
}

bool acceptsUrl(const Url &url)
{
    return url.scheme == "https" && !url.host.empty() && url.userInfo.empty() && !url.fragment && isSafeFileName(url.fileName());
}

bool acceptsSource(const Url &url, bool allowLocalFiles)
{
    if (url.isLocalFile())
        return allowLocalFiles && url.host.empty() && url.userInfo.empty() && !url.query && !url.fragment
            && files::isReadableFile(url.localPath());
    const bool loopback = url.scheme == "http" && url.host == "127.0.0.1" && url.userInfo.empty() && !url.fragment && url.port > 0;
    return (allowLocalFiles && loopback) || acceptsUrl(url);
}

bool acceptsRedirect(const Url &url)
{
    return url.scheme == "https" && !url.host.empty() && url.userInfo.empty() && !url.fragment;
}

// Keeps each exclusive LLM role on at most one entry: the one being saved wins.
void releaseExclusiveLlmRoles(Json &metadata, const std::string &fileName, const Json &options)
{
    for (const auto &role : exclusiveLlmRoles()) {
        if (!json::toBool(json::member(options, role))) continue;
        for (auto &[name, entry] : metadata.items())
            if (name != fileName && json::toBool(json::member(json::member(entry, "recommendedOptions"), role)))
                entry["recommendedOptions"][role] = false;
    }
}

StringList entryNames(const files::Path &directory)
{
    StringList names;
    std::error_code error;
    for (auto entry = fs::directory_iterator(directory, error); !error && entry != fs::directory_iterator(); entry.increment(error))
        names.push_back(files::toUtf8(entry->path().filename()));
    std::ranges::sort(names);
    return names;
}
} // namespace

std::string ModelInfo::attachedFile(std::string_view role) const
{
    const auto relative = json::toString(json::member(companionFiles, role));
    return relative.empty() ? std::string() : files::toUtf8(files::fromUtf8(filePath).parent_path() / files::fromUtf8(relative));
}

struct ModelCatalog::Install
{
    struct File
    {
        std::string role;
        Url url;
        std::string relativeName;
        files::Path path;
        bool published = false;

        files::Path part() const
        {
            auto result = path;
            result += ".part";
            return result;
        }
    };

    ModelInstallRequest request;
    std::string fileName;
    files::Path path;
    std::vector<File> files;
    std::size_t index = 0;
    Json companionFiles = Json::object();
    std::string legacyCompanion;
    std::unique_ptr<Download> download;
    int redirects = 0;
};

ModelCatalog::ModelCatalog(boost::asio::io_context &context, files::Path modelsPath, files::Path catalogPath, Events events)
    : m_context(context), m_modelsPath(files::absolute(modelsPath)),
      m_catalogPath(catalogPath.empty() ? files::Path() : files::absolute(catalogPath)), m_events(std::move(events)),
      m_installStart(context)
{
}

ModelCatalog::~ModelCatalog()
{
    if (m_install) abandonInstall();
}

const std::array<ModelCategory, 5> &ModelCatalog::categories()
{
    static constexpr std::array all{ModelCategory::ImageGeneration, ModelCategory::Upscaler, ModelCategory::LlmChat,
                                    ModelCategory::Companion, ModelCategory::Animation};
    return all;
}

std::string_view ModelCatalog::categoryName(ModelCategory category)
{
    switch (category) {
    case ModelCategory::ImageGeneration: return "image-generation";
    case ModelCategory::Upscaler: return "upscaler";
    case ModelCategory::LlmChat: return "llm-chat";
    case ModelCategory::Companion: return "companion";
    case ModelCategory::Animation: return "animation";
    }
    return {};
}

std::optional<ModelCategory> ModelCatalog::categoryFromName(std::string_view name)
{
    for (const auto category : categories())
        if (name == categoryName(category)) return category;
    return std::nullopt;
}

std::optional<ModelCategory> ModelCatalog::categoryOf(std::string_view id)
{
    const auto separator = id.find(':');
    if (separator == std::string_view::npos || separator + 1 == id.size()) return std::nullopt;
    return categoryFromName(id.substr(0, separator));
}

std::vector<ModelInfo> ModelCatalog::models(ModelCategory category) const
{
    const auto folder = directory(category);
    const Json metadata = readMetadata(category).value_or(Json::object());
    const bool animation = category == ModelCategory::Animation;
    const bool image = category == ModelCategory::ImageGeneration;
    StringList primaries;
    for (const auto &name : entryNames(folder))
        if (!name.starts_with('.') && files::isReadableFile(folder / files::fromUtf8(name))) primaries.push_back(name);
    std::vector<ModelInfo> companions;
    if (animation) {
        // An animation model stays listed when its primary file is gone, so that it is reported missing.
        for (const auto &[name, entry] : metadata.items())
            if (entry.is_object() && acceptsFileName(category, name) && !files::isFile(folder / files::fromUtf8(name)))
                primaries.push_back(name);
        companions = models(ModelCategory::Companion);
    }
    const auto &roles = attachmentRoles(category);
    const auto legacyRole = legacyCompanionRole(category);
    std::vector<ModelInfo> result;
    for (const auto &fileName : primaries) {
        if (!acceptsFileName(category, fileName)) continue;
        const auto path = folder / files::fromUtf8(fileName);
        // Earlier versions stored the name of the companion alone.
        const Json &stored = json::member(metadata, fileName);
        const Json &entry = json::object(stored);
        ModelInfo model;
        if (animation && !files::isFile(path)) model.missingFiles.emplace_back("primary");
        model.companionFileName = json::toString(stored.is_string() ? stored : json::member(entry, "companionFileName"));
        if (!model.companionFileName.empty()) {
            const auto companion = companionPath(category, fileName, model.companionFileName);
            if (companion.empty() || !files::isFile(companion)) continue;
            model.companionRole = legacyRole;
        }
        if (json::has(entry, "companionFiles") && !json::member(entry, "companionFiles").is_object()) continue;
        model.companionFiles = json::object(json::member(entry, "companionFiles"));
        if (!model.companionFileName.empty()) model.companionFiles[legacyRole] = model.companionFileName;
        bool valid = true;
        for (const auto &[role, name] : model.companionFiles.items()) {
            const auto attached = companionPath(category, fileName, json::toString(name));
            if (!contains(roles, role) || attached.empty()) { valid = false; break; }
            if (files::isReadableFile(attached)) continue;
            if (!animation) { valid = false; break; }
        }
        if (animation && valid)
            for (const auto &role : roles)
                if (json::has(model.companionFiles, role)
                    && !files::isReadableFile(companionPath(category, fileName, json::toString(model.companionFiles[role]))))
                    model.missingFiles.push_back(role);
        model.modelType = json::toString(json::member(entry, "modelType"), animation ? "diffusion" : "checkpoint");
        if (!valid || (model.modelType != "checkpoint" && model.modelType != "diffusion")) continue;
        if (category != ModelCategory::Upscaler) model.recommendedOptions = json::object(json::member(entry, "recommendedOptions"));
        if (animation) {
            const auto installed = [&companions](const std::string &id, std::string_view subtype) {
                return std::ranges::any_of(companions, [&](const ModelInfo &companion) {
                    return companion.id == id && companion.option("subtype") == subtype;
                });
            };
            if (!installed(model.option("vaeModelId"), "vae")) model.missingFiles.emplace_back("vae");
            if (!installed(model.option("textEncoderModelId"), "t5xxl")) model.missingFiles.emplace_back("text-encoder");
        }
        if (image)
            model.styles = json::has(entry, "styles")
                ? promptStylesFromJson(json::member(entry, "styles")).value_or(std::vector<PromptStyle>())
                : starterPromptStyles();
        std::error_code sizeError;
        const auto size = fs::file_size(path, sizeError);
        model.fileSize = sizeError ? 0 : static_cast<std::int64_t>(size);
        model.id = std::string(categoryName(category)) + ":" + fileName;
        model.fileName = fileName;
        model.filePath = files::toUtf8(path);
        model.displayName = text::trimmed(json::toString(json::member(entry, "displayName")));
        model.name = model.displayName.empty() ? fileName : model.displayName;
        model.explicitContent = !hasNoClassification(category) && json::toBool(json::member(entry, "explicitContent"));
        model.mmprojModelId = json::toString(json::member(entry, "mmprojModelId"));
        result.push_back(std::move(model));
    }
    std::ranges::stable_sort(result, {}, [](const ModelInfo &model) { return text::folded(model.fileName); });
    return result;
}

std::optional<ModelInfo> ModelCatalog::model(ModelCategory category, std::string_view id) const
{
    if (categoryOf(id) != category) return std::nullopt;
    auto installed = models(category);
    const auto found = std::ranges::find(installed, id, &ModelInfo::id);
    return found == installed.end() ? std::nullopt : std::optional(std::move(*found));
}

std::optional<ModelInfo> ModelCatalog::modelById(std::string_view id) const
{
    const auto category = categoryOf(id);
    return category ? model(*category, id) : std::nullopt;
}

std::optional<ModelInfo> ModelCatalog::companion(std::string_view id, std::string_view subtype) const
{
    auto found = model(ModelCategory::Companion, id);
    return found && found->option("subtype") == subtype ? std::move(found) : std::nullopt;
}

bool ModelCatalog::isLlmProjector(std::string_view id) const
{
    return std::ranges::any_of(models(ModelCategory::LlmChat), [id](const ModelInfo &llm) { return llm.mmprojModelId == id; });
}

bool ModelCatalog::remove(const std::string &id, std::string *error)
{
    if (!protectRouting(id, nullptr, error)) return false;
    if (!sharedUses(id).empty()) return fail(error, "This model is assigned to an image-generation or animation model");
    if (id.starts_with("companion:") && !readMetadata(ModelCategory::LlmChat))
        return fail(error, "Could not read LLM companion assignments");
    if (m_install && m_install->request.mmprojModelId == id)
        return fail(error, "This companion is being assigned to an installed model");
    if (isLlmProjector(id)) return fail(error, "This companion is assigned to an LLM model");
    const auto info = modelById(id);
    if (!info) return fail(error, "The requested model is not installed");
    const auto path = files::fromUtf8(info->filePath);
    if (m_install && m_install->path == path) return fail(error, "Companion files are currently being installed for this model");
    const auto category = *categoryOf(id);
    auto metadata = readMetadata(category);
    if (!metadata) return fail(error, "Could not read model metadata");
    const Json previous = *metadata;
    metadata->erase(info->fileName);
    if (!writeMetadata(category, *metadata)) return fail(error, "Could not update model metadata");
    if (files::exists(path) && !files::remove(path)) {
        writeMetadata(category, previous);
        return fail(error, "Could not remove the model");
    }
    for (const auto &name : info->companionFiles) files::remove(companionPath(category, info->fileName, json::toString(name)));
    return true;
}

bool ModelCatalog::removeCompanion(const std::string &id, const std::string &role, std::string *error)
{
    const auto info = modelById(id);
    if (!info || !json::has(info->companionFiles, role)) return fail(error, "The requested companion is not installed");
    if (m_install && m_install->path == files::fromUtf8(info->filePath))
        return fail(error, "Companion files are currently being installed for this model");
    const auto category = *categoryOf(id);
    auto metadata = readMetadata(category);
    if (!metadata) return fail(error, "Could not read model metadata");
    const Json previous = *metadata;
    const auto name = json::toString(json::member(info->companionFiles, role));
    const auto path = companionPath(category, info->fileName, name);
    if (path.empty()) return fail(error, "Invalid companion path");
    auto remaining = info->companionFiles;
    remaining.erase(role);
    Json entry = json::object(json::member(*metadata, info->fileName));
    entry["companionFiles"] = remaining;
    if (role == info->companionRole) entry.erase("companionFileName");
    (*metadata)[info->fileName] = std::move(entry);
    if (!writeMetadata(category, *metadata)) return fail(error, "Could not update model metadata");
    const bool shared = std::ranges::any_of(remaining, [&name](const Json &value) { return json::toString(value) == name; });
    if (!shared && files::exists(path) && !files::remove(path))
        return fail(error, writeMetadata(category, previous) ? "Could not remove the companion file"
                                                             : "Could not remove companion or restore model metadata");
    return true;
}

bool ModelCatalog::install(const ModelInstallRequest &request, std::string *error)
{
    const auto category = request.category;
    const bool attaching = !request.existingModelId.empty();
    const bool image = category == ModelCategory::ImageGeneration;
    const bool animation = category == ModelCategory::Animation;
    if (isInstalling()) return fail(error, "Another model installation is in progress");
    if (request.installId.empty()) return fail(error, "An installation ID is required");
    if (request.displayName ? text::isBlank(*request.displayName) || text::length(*request.displayName) > 256 : !attaching)
        return fail(error, "A display name of 1–256 characters is required");
    if (!validateMmproj(category, request.mmprojModelId, error)) return false;
    if (request.recommendedOptions && !validateSharedReferences(category, *request.recommendedOptions, error)) return false;
    if (attaching && request.recommendedOptions && !protectRouting(request.existingModelId, &*request.recommendedOptions, error))
        return false;
    if (hasNoClassification(category) && request.explicitContent.value_or(false))
        return fail(error, "This category has no explicit-content setting");
    if (category == ModelCategory::LlmChat && request.companionUrl)
        return fail(error, "Select an installed MMPROJ companion instead of a URL");
    const bool keepsType = request.modelType.empty() && attaching;
    if (request.modelType != "checkpoint" && request.modelType != "diffusion" && !keepsType)
        return fail(error, "Invalid model type");
    if (animation && request.modelType != "diffusion" && !keepsType)
        return fail(error, "Animation models are diffusion models");
    if (!image && !animation && ((request.modelType != "checkpoint" && !keepsType) || !request.companionUrls.empty()))
        return fail(error, "CLIP/VAE files and diffusion models require an image model category");
    if (animation && !attaching && !request.recommendedOptions)
        return fail(error, "Animation models require a VAE and a T5-XXL text encoder companion");
    if (request.recommendedOptions && !validateModelOptions(categoryName(category), *request.recommendedOptions, error)) return false;
    const auto metadata = readMetadata(category);
    if (!metadata) return fail(error, "Could not read model metadata");

    auto install = std::make_unique<Install>();
    install->request = request;
    if (attaching) {
        if (categoryOf(request.existingModelId) != category)
            return fail(error, "Attach companions using the model's original category");
        const auto existing = model(category, request.existingModelId);
        if (!existing) return fail(error, "The requested model is not installed");
        install->fileName = existing->fileName;
        install->path = files::fromUtf8(existing->filePath);
        install->companionFiles = existing->companionFiles;
        install->legacyCompanion = existing->companionFileName;
        if (keepsType) install->request.modelType = existing->modelType;
    } else if (!addPrimaryFile(*install, *metadata, error)) {
        return false;
    }
    if (!addAttachedFiles(*install, error)) return false;
    m_install = std::move(install);
    // The caller hears of the acceptance before any event.
    m_installStart.start(std::chrono::milliseconds(0), [this] { startNextFile(); });
    return true;
}

bool ModelCatalog::addPrimaryFile(Install &install, const Json &metadata, std::string *error) const
{
    const auto &request = install.request;
    const auto category = request.category;
    const auto parsed = Url::parse(request.url);
    const auto url = parsed ? normalizedModelUrl(*parsed) : Url();
    if (!parsed || !acceptsSource(url, request.allowLocalFiles))
        return fail(error, "Choose a readable local model file or an HTTPS model URL");
    const auto original = url.fileName();
    install.fileName = original;
    const auto subtype = json::toString(json::member(request.recommendedOptions.value_or(defaultModelOptions("companion")), "subtype"));
    if (category == ModelCategory::Companion)
        if (auto reason = subtypeFormatError(original, subtype); !reason.empty()) return fail(error, std::move(reason));
    if (!acceptsFileName(category, original)) return fail(error, "The URL filename is not supported for this model category");
    const auto folder = directory(category);
    const auto taken = [&](const std::string &name) {
        const auto path = folder / files::fromUtf8(name);
        return files::exists(path) || files::exists(folder / files::fromUtf8(name + ".part")) || metadata.contains(name);
    };
    for (int number = 2; taken(install.fileName); ++number)
        install.fileName = files::baseName(original) + "-" + std::to_string(number) + original.substr(original.rfind('.'));
    // Checked on the name the file is installed under, after any numeric suffix.
    if (category == ModelCategory::Companion)
        if (auto reason = loraNameError(install.fileName, subtype, models(ModelCategory::Companion), {}); !reason.empty())
            return fail(error, std::move(reason));
    install.path = folder / files::fromUtf8(install.fileName);
    install.files.push_back({"primary", url, install.fileName, install.path});
    return true;
}

bool ModelCatalog::addAttachedFiles(Install &install, std::string *error) const
{
    const auto &request = install.request;
    const auto category = request.category;
    const bool animation = category == ModelCategory::Animation;
    static const StringList animationExtensions{"safetensors", "gguf"};
    static const StringList imageExtensions{"safetensors", "ckpt", "gguf"};
    static const StringList projectorExtensions{"gguf"};
    const auto legacyRole = legacyCompanionRole(category);
    Json urls = request.companionUrls;
    if (request.companionUrl) {
        if (legacyRole.empty() || json::has(urls, legacyRole)) return fail(error, "Invalid or duplicate companion role");
        urls[legacyRole] = *request.companionUrl;
    }
    for (const auto &[role, source] : urls.items()) {
        if (!contains(attachmentRoles(category), role) || !source.is_string()) return fail(error, "Invalid companion role or URL");
        if (json::has(install.companionFiles, role)) {
            // An animation model may receive again a file reported missing; installed files are never replaced.
            const auto current = companionPath(category, install.fileName, json::toString(install.companionFiles[role]));
            if (!animation || current.empty() || files::exists(current))
                return fail(error, "A file for this companion role is already installed");
        }
        const auto parsed = Url::parse(json::toString(source));
        const auto url = parsed ? normalizedModelUrl(*parsed) : Url();
        if (!parsed || !acceptsSource(url, request.allowLocalFiles))
            return fail(error, "Choose a readable local companion file or an HTTPS URL");
        const auto name = url.fileName();
        const auto &extensions = animation ? animationExtensions : role == "mmproj" ? projectorExtensions : imageExtensions;
        if (!isSafeFileName(name) || !contains(extensions, files::suffix(name)))
            return fail(error, "The companion filename is not supported");
        const bool legacy = request.companionUrl && role == legacyRole;
        const auto relative = "companions/" + install.fileName + "/" + (legacy ? "" : attachmentDirectory(role) + "/") + name;
        const auto path = companionPath(category, install.fileName, relative);
        const bool staged = std::ranges::any_of(install.files, [&path](const auto &file) { return file.path == path; });
        if (path.empty() || files::exists(path) || staged)
            return fail(error, "The companion file is already installed for this model");
        install.companionFiles[role] = relative;
        if (legacy) install.legacyCompanion = relative;
        install.files.push_back({legacy ? "companion" : role, url, relative, path});
    }
    return true;
}

void ModelCatalog::startNextFile()
{
    std::string error;
    if (!ensureDirectory(m_install->request.category, &error)) { failInstall(error); return; }
    if (m_install->index >= m_install->files.size()) { completeInstall(); return; }
    const auto &file = m_install->files[m_install->index];
    if (!files::makeDirectories(file.path.parent_path()) || files::exists(file.path)) {
        failInstall("Could not prepare storage without overwriting an installed file");
        return;
    }
    m_install->redirects = 0;
    startDownload(file.url);
}

void ModelCatalog::startDownload(const Url &url)
{
    const auto part = m_install->files[m_install->index].part();
    const auto progress = [this](std::int64_t received, std::optional<std::int64_t> total) { reportProgress(received, total); };
    const auto finished = [this](const DownloadResult &result) { finishDownload(result); };
    m_install->download.reset();
    m_install->download = url.isLocalFile()
        ? std::make_unique<Download>(m_context, url.localPath(), part, progress, finished)
        : std::make_unique<Download>(m_context, url.encoded(), part, progress, finished);
    reportProgress(0, std::nullopt);
}

void ModelCatalog::finishDownload(const DownloadResult &result)
{
    m_install->download.reset();
    if (!result.redirectUrl.empty()) {
        const auto target = Url::parse(result.redirectUrl);
        if (++m_install->redirects > MaximumRedirects || !target || !acceptsRedirect(*target)) {
            failInstall("Model download redirected to an untrusted host");
            return;
        }
        startDownload(*target);
        return;
    }
    if (result.storageFailed) { failInstall("Could not save the model download"); return; }
    if (!result.succeeded) {
        const auto &file = m_install->files[m_install->index];
        const auto role = file.role == "primary" ? "model"
            : file.role == "companion" ? legacyCompanionRole(m_install->request.category) : file.role;
        const auto reason = result.httpStatus > 0 ? "HTTP " + std::to_string(result.httpStatus) + ": " + result.error : result.error;
        const auto error = "Could not download " + role + " " + files::toUtf8(file.path.filename()) + ": " + reason;
        logWarning("[Nukleus] " + error);
        failInstall(error);
        return;
    }
    ++m_install->index;
    startNextFile();
}

void ModelCatalog::completeInstall()
{
    const auto &request = m_install->request;
    const auto category = request.category;
    std::string error;
    // What the installation refers to may have changed while it ran.
    if (!validateMmproj(category, request.mmprojModelId, &error)
        || (request.recommendedOptions && !validateSharedReferences(category, *request.recommendedOptions, &error))
        || (!request.existingModelId.empty() && request.recommendedOptions
            && !protectRouting(request.existingModelId, &*request.recommendedOptions, &error))) {
        failInstall(error);
        return;
    }
    auto metadata = readMetadata(category);
    if (!metadata) { failInstall("Could not read model metadata"); return; }
    if (!request.existingModelId.empty() && !files::isFile(m_install->path)) {
        failInstall("The requested model is no longer installed");
        return;
    }
    for (auto &file : m_install->files) {
        bool alreadyExists = false;
        if (!files::hardLinkNoReplace(file.part(), file.path, &alreadyExists)) {
            failInstall(alreadyExists ? "A model file is already installed" : "Could not install a model file");
            return;
        }
        file.published = true;
    }
    Json entry = json::object(json::member(*metadata, m_install->fileName));
    if (!m_install->legacyCompanion.empty()) entry["companionFileName"] = m_install->legacyCompanion;
    entry["companionFiles"] = m_install->companionFiles;
    entry["modelType"] = request.modelType;
    if (request.recommendedOptions) entry["recommendedOptions"] = *request.recommendedOptions;
    else if (category == ModelCategory::Companion) entry["recommendedOptions"] = defaultModelOptions("companion");
    if (request.explicitContent && !hasNoClassification(category)) entry["explicitContent"] = *request.explicitContent;
    if (request.displayName) entry["displayName"] = text::trimmed(*request.displayName);
    if (request.mmprojModelId) entry["mmprojModelId"] = *request.mmprojModelId;
    (*metadata)[m_install->fileName] = std::move(entry);
    if (category == ModelCategory::LlmChat && request.recommendedOptions)
        releaseExclusiveLlmRoles(*metadata, m_install->fileName, *request.recommendedOptions);
    if (!writeMetadata(category, *metadata)) { failInstall("Could not save model metadata"); return; }
    const auto finished = std::move(m_install);
    for (const auto &file : finished->files) files::remove(file.part());
    const auto installed = model(category, std::string(categoryName(category)) + ":" + finished->fileName);
    if (installed) m_events.finished(finished->request.installId, *installed);
    else m_events.failed(finished->request.installId, "Could not read the installed model");
}

void ModelCatalog::abandonInstall()
{
    m_installStart.stop();
    const auto abandoned = std::move(m_install);
    abandoned->download.reset(); // Closes the partial file, which some systems cannot remove while it is open.
    for (const auto &file : abandoned->files) {
        files::remove(file.part());
        if (file.published) files::remove(file.path);
        if (file.role == "primary") continue;
        // The directories made for the file, as long as nothing else uses them.
        for (auto parent = file.path.parent_path(); parent != directory(abandoned->request.category); parent = parent.parent_path())
            if (std::error_code error; !fs::is_empty(parent, error) || error || !files::remove(parent)) break;
    }
}

void ModelCatalog::failInstall(const std::string &error)
{
    const auto installId = m_install->request.installId;
    abandonInstall();
    m_events.failed(installId, error);
}

void ModelCatalog::cancel(const std::string &installId)
{
    if (!m_install || m_install->request.installId != installId) return;
    const auto canceled = installId;
    abandonInstall();
    m_events.canceled(canceled);
}

void ModelCatalog::reportProgress(std::int64_t received, std::optional<std::int64_t> total) const
{
    if (m_install && m_install->index < m_install->files.size())
        m_events.progress({m_install->request.installId, received, total, m_install->files[m_install->index].role});
}

std::optional<files::Path> ModelCatalog::prepareTrainedLoraStaging(const std::string &outputName, std::string *error) const
{
    const auto fileName = outputName + ".safetensors";
    if (!isSafeFileName(fileName)) { fail(error, "The LoRA name is not a file name"); return std::nullopt; }
    if (!ensureDirectory(ModelCategory::Companion, error)) return std::nullopt;
    return directory(ModelCategory::Companion) / files::fromUtf8(fileName + std::string(TrainedLoraStagingSuffix));
}

std::optional<ModelInfo> ModelCatalog::registerTrainedLora(const files::Path &staged, const std::string &outputName, std::string *error)
{
    const auto refuse = [error](std::string message) -> std::optional<ModelInfo> {
        fail(error, std::move(message));
        return std::nullopt;
    };
    const auto fileName = outputName + ".safetensors";
    if (!isSafeFileName(fileName)) return refuse("The LoRA name is not a file name");
    if (!files::isFile(staged)) return refuse("The trained file is not staged");
    const auto folder = directory(ModelCategory::Companion);
    const auto path = folder / files::fromUtf8(fileName);
    const auto metadata = readMetadata(ModelCategory::Companion);
    if (!metadata) return refuse("Could not read model metadata");
    // An installed companion holds the name, whatever its extension.
    const auto held = "The name " + outputName + " is now held by an installed companion";
    if (!loraNameError(fileName, "lora", models(ModelCategory::Companion), {}).empty() || files::exists(path)
        || metadata->contains(fileName)) return refuse(held);
    // A file being downloaded holds its name too: the installation will publish it under that name.
    const auto downloading = "The name " + outputName + " is now held by a file being downloaded";
    const auto sameName = [&outputName](std::string_view name) {
        return text::equalsIgnoringCase(files::baseName(name), outputName);
    };
    for (const auto &name : entryNames(folder))
        if (name.ends_with(".part") && !name.ends_with(TrainedLoraStagingSuffix) && sameName(files::baseName(name)))
            return refuse(downloading);
    if (m_install)
        for (const auto &file : m_install->files)
            if (file.path.parent_path() == folder && sameName(files::toUtf8(file.path.filename()))) return refuse(downloading);
    bool alreadyExists = false;
    if (!files::hardLinkNoReplace(staged, path, &alreadyExists))
        return refuse(alreadyExists ? held : "Could not install the trained file");
    Json updated = *metadata;
    updated[fileName] = {{"companionFiles", Json::object()}, {"modelType", "checkpoint"},
                         {"recommendedOptions", {{"subtype", "lora"}}}, {"displayName", outputName}};
    if (!writeMetadata(ModelCategory::Companion, updated)) {
        files::remove(path);
        return refuse("Could not save model metadata");
    }
    files::remove(staged);
    auto installed = model(ModelCategory::Companion, "companion:" + fileName);
    if (!installed) {
        files::remove(path);
        writeMetadata(ModelCategory::Companion, *metadata);
        return refuse("Could not read the installed model");
    }
    return installed;
}

void ModelCatalog::removeTrainedLoraLeftovers() const
{
    const auto folder = directory(ModelCategory::Companion);
    for (const auto &name : entryNames(folder))
        if (name.ends_with(TrainedLoraStagingSuffix) && !files::remove(folder / files::fromUtf8(name)))
            logWarning("[Nukleus] Could not remove the half-copied trained file " + name
                       + "; a training of the same name will fail to install.");
}

bool ModelCatalog::configure(const std::string &id, const Json &options, std::string *error, std::optional<bool> explicitContent,
                             const std::optional<std::string> &displayName, const std::optional<std::string> &mmprojModelId)
{
    if (!protectRouting(id, &options, error)) return false;
    const auto info = modelById(id);
    if (!info) return fail(error, "The requested model is not installed");
    const auto category = *categoryOf(id);
    if (!validateModelOptions(categoryName(category), options, error)) return false;
    if (!validateSharedReferences(category, options, error)) return false;
    const auto uses = sharedUses(id);
    const bool unknownUses = contains(uses, "unknown");
    const auto subtype = json::toString(json::member(options, "subtype"));
    const bool companion = category == ModelCategory::Companion;
    const bool keepsSubtype = !companion
        || ((!contains(uses, "vae") || subtype == "vae") && (!contains(uses, "t5xxl") || subtype == "t5xxl")
            && (!unknownUses || subtype == info->option("subtype")));
    const bool keepsEncoder = category != ModelCategory::LlmChat || (!contains(uses, "llm") && !unknownUses)
        || json::toBool(json::member(options, "canBeTextEncoder"));
    if (!keepsSubtype || !keepsEncoder)
        return fail(error, "This model is assigned to an image-generation or animation model");
    if (companion) {
        if (auto reason = subtypeFormatError(info->fileName, subtype); !reason.empty()) return fail(error, std::move(reason));
        if (auto reason = loraNameError(info->fileName, subtype, models(category), info->fileName); !reason.empty())
            return fail(error, std::move(reason));
    }
    const auto name = text::trimmed(displayName.value_or(info->displayName));
    if (name.empty() || text::length(name) > 256) return fail(error, "A display name of 1–256 characters is required");
    if (!validateMmproj(category, mmprojModelId, error)) return false;
    if (hasNoClassification(category) && explicitContent.value_or(false))
        return fail(error, "This category has no explicit-content setting");
    if (companion && subtype != "mmproj") {
        if (!readMetadata(ModelCategory::LlmChat) || (m_install && m_install->request.mmprojModelId == id))
            return fail(error, "Could not safely change an assigned MMPROJ companion");
        if (isLlmProjector(id)) return fail(error, "This companion is assigned to an LLM model");
    }
    auto metadata = readMetadata(category);
    if (!metadata) return fail(error, "Could not read model metadata");
    Json entry = json::object(json::member(*metadata, info->fileName));
    if (!info->companionFileName.empty()) entry["companionFileName"] = info->companionFileName;
    entry["recommendedOptions"] = options;
    if (explicitContent && !hasNoClassification(category)) entry["explicitContent"] = *explicitContent;
    entry["displayName"] = name;
    if (mmprojModelId) entry["mmprojModelId"] = *mmprojModelId;
    (*metadata)[info->fileName] = std::move(entry);
    if (category == ModelCategory::LlmChat) releaseExclusiveLlmRoles(*metadata, info->fileName, options);
    return writeMetadata(category, *metadata) || fail(error, "Could not save model metadata");
}

bool ModelCatalog::configureStyles(const std::string &id, const std::vector<PromptStyle> &styles, std::string *error)
{
    const auto info = model(ModelCategory::ImageGeneration, id);
    if (!info) return fail(error, "Styles require an installed image-generation model");
    if (!validatePromptStyles(styles, error)) return false;
    auto metadata = readMetadata(ModelCategory::ImageGeneration);
    if (!metadata) return fail(error, "Could not read model metadata");
    Json entry = json::object(json::member(*metadata, info->fileName));
    if (!info->companionFileName.empty()) entry["companionFileName"] = info->companionFileName;
    entry["styles"] = promptStylesToJson(styles);
    (*metadata)[info->fileName] = std::move(entry);
    return writeMetadata(ModelCategory::ImageGeneration, *metadata) || fail(error, "Could not save model metadata");
}

bool ModelCatalog::validateMmproj(ModelCategory category, const std::optional<std::string> &id, std::string *error) const
{
    if (!id) return true;
    if (category != ModelCategory::LlmChat) return fail(error, "Only LLM models may select an MMPROJ companion");
    return id->empty() || companion(*id, "mmproj") || fail(error, "Select an installed MMPROJ companion");
}

bool ModelCatalog::validateSharedReferences(ModelCategory category, const Json &options, std::string *error) const
{
    const auto vae = json::toString(json::member(options, "vaeModelId"));
    const auto encoder = json::toString(json::member(options, "textEncoderModelId"));
    if (category == ModelCategory::Animation)
        return (companion(vae, "vae") && companion(encoder, "t5xxl"))
            || fail(error, "Select an installed VAE companion and an installed T5-XXL text encoder companion");
    if (category != ModelCategory::ImageGeneration) return true;
    const auto isEncoder = [this](const std::string &id) {
        const auto llm = model(ModelCategory::LlmChat, id);
        return llm && json::toBool(json::member(llm->recommendedOptions, "canBeTextEncoder"));
    };
    return ((vae.empty() || companion(vae, "vae")) && (encoder.empty() || isEncoder(encoder)))
        || fail(error, "Select an installed VAE or an eligible LLM text encoder");
}

// How image-generation and animation models, installed or being installed, use a shared model: "vae", "llm" (image
// text encoder) or "t5xxl" (animation text encoder); "unknown" when a catalogue cannot be read.
StringList ModelCatalog::sharedUses(std::string_view id) const
{
    StringList uses;
    if (!id.starts_with("companion:") && !id.starts_with("llm-chat:")) return uses;
    const auto add = [&uses, id](ModelCategory category, const Json &options) {
        if (json::toString(json::member(options, "vaeModelId")) == id) uses.emplace_back("vae");
        if (json::toString(json::member(options, "textEncoderModelId")) == id)
            uses.emplace_back(category == ModelCategory::Animation ? "t5xxl" : "llm");
    };
    for (const auto category : {ModelCategory::ImageGeneration, ModelCategory::Animation}) {
        if (!readMetadata(category)) { uses.emplace_back("unknown"); continue; }
        if (m_install && m_install->request.category == category && m_install->request.recommendedOptions)
            add(category, *m_install->request.recommendedOptions);
        for (const auto &model : models(category)) add(category, model.recommendedOptions);
    }
    return uses;
}

std::optional<ModelRouting> ModelCatalog::routing(std::string *error) const
{
    if (!files::exists(routingPath())) return starterModelRouting();
    const auto bytes = files::read(routingPath());
    if (!bytes) { fail(error, "Could not read model routing configuration"); return std::nullopt; }
    const auto document = json::parse(*bytes);
    if (!document || !document->is_object()) { fail(error, "Malformed model routing configuration"); return std::nullopt; }
    auto value = modelRoutingFromJson(*document, error);
    if (value) initializeRoutingOptions(*value);
    return value;
}

void ModelCatalog::initializeRoutingOptions(ModelRouting &routing) const
{
    const auto defaults = defaultModelOptions("image-generation");
    const auto initialize = [&](ModelAssignment &assignment) {
        if (assignment.modelId.empty() || (assignment.steps && assignment.cfgScale)) return;
        const auto info = model(ModelCategory::ImageGeneration, assignment.modelId);
        const Json options = info ? info->recommendedOptions : Json::object();
        if (!assignment.steps) assignment.steps = json::toInt(json::member(options, "steps"), json::toInt(defaults["steps"]));
        if (!assignment.cfgScale)
            assignment.cfgScale = json::toDouble(json::member(options, "cfgScale"), json::toDouble(defaults["cfgScale"]));
    };
    for (auto &preset : routing.presets) initialize(preset.model);
    for (auto &quality : routing.editingQualities) initialize(quality.model);
}

bool ModelCatalog::validateRoutingReferences(const ModelRouting &routing, std::string *error) const
{
    const auto validate = [&](const ModelAssignment &assignment, const std::string &name, const std::string &capability) {
        if (assignment.modelId.empty()) return true;
        const auto info = model(ModelCategory::ImageGeneration, assignment.modelId);
        return (info && json::toBool(json::member(info->recommendedOptions, capability), true))
            || fail(error, name + " must select an installed model supporting " + capability + ", or Unassigned");
    };
    return std::ranges::all_of(routing.presets, [&](const auto &preset) { return validate(preset.model, preset.name, "canGenerate"); })
        && std::ranges::all_of(routing.editingQualities, [&](const auto &quality) {
               return validate(quality.model, "Editing quality " + quality.name, "canEdit");
           });
}

bool ModelCatalog::configureRouting(const ModelRouting &value, std::string *error)
{
    // A document that cannot be read is never overwritten.
    if (!routing(error) || !validateModelRouting(value, error) || !validateRoutingReferences(value, error)) return false;
    if (!files::makeDirectories(routingPath().parent_path()))
        return fail(error, "Could not create the model configuration directory");
    auto saved = value;
    initializeRoutingOptions(saved);
    if (!validateModelRouting(saved, error)) return false;
    return files::writeAtomically(routingPath(), json::dumpIndented(modelRoutingToJson(saved)))
        || fail(error, "Could not save model routing configuration");
}

bool ModelCatalog::protectRouting(std::string_view id, const Json *options, std::string *error) const
{
    if (!id.starts_with("image-generation:")) return true;
    const auto value = routing(error);
    if (!value) return false;
    const auto permitted = [&](const ModelAssignment &assignment, std::string_view capability) {
        return assignment.modelId != id || (options && json::toBool(json::member(*options, capability), true))
            || fail(error, "This model is assigned to a preset or to an editing quality; clear its assignment first");
    };
    return std::ranges::all_of(value->presets, [&](const auto &preset) { return permitted(preset.model, "canGenerate"); })
        && std::ranges::all_of(value->editingQualities, [&](const auto &quality) { return permitted(quality.model, "canEdit"); });
}

files::Path ModelCatalog::directory(ModelCategory category) const
{
    switch (category) {
    case ModelCategory::ImageGeneration: return m_catalogPath.empty() ? m_modelsPath : m_modelsPath / "generation";
    case ModelCategory::Upscaler: return m_modelsPath / "upscale";
    case ModelCategory::LlmChat: return m_modelsPath / "llm";
    case ModelCategory::Companion: return m_modelsPath / "companion";
    case ModelCategory::Animation: return m_modelsPath / "animation";
    }
    return {};
}

files::Path ModelCatalog::metadataPath(ModelCategory category) const
{
    if (m_catalogPath.empty()) return directory(category) / "metadata.json";
    auto name = directory(category).filename();
    name += ".json";
    return m_catalogPath / name;
}

files::Path ModelCatalog::routingPath() const { return (m_catalogPath.empty() ? m_modelsPath : m_catalogPath) / RoutingFileName; }

files::Path ModelCatalog::companionPath(ModelCategory category, const std::string &primary, const std::string &relative) const
{
    static const StringList directories{"vae", "clip-l", "clip-g", "llm", "mmproj", "lora", "high-noise"};
    const auto prefix = "companions/" + primary + "/";
    if (!isSafeFileName(primary) || !relative.starts_with(prefix)) return {};
    const auto parts = text::split(std::string_view(relative).substr(prefix.size()), '/');
    if (parts.size() > 2 || !std::ranges::all_of(parts, isSafeFileName)) return {};
    if (parts.size() == 2 && !contains(directories, parts.front())) return {};
    return directory(category) / files::fromUtf8(relative);
}

std::optional<Json> ModelCatalog::readMetadata(ModelCategory category) const
{
    const auto path = metadataPath(category);
    if (!files::exists(path)) return Json::object();
    const auto bytes = files::read(path);
    auto document = bytes ? json::parse(*bytes) : std::nullopt;
    return document && document->is_object() ? std::move(document) : std::nullopt;
}

bool ModelCatalog::writeMetadata(ModelCategory category, const Json &metadata) const
{
    return (m_catalogPath.empty() || files::makeDirectories(m_catalogPath))
        && files::writeAtomically(metadataPath(category), json::dump(metadata));
}

bool ModelCatalog::ensureStorage(std::string *error) const
{
    return std::ranges::all_of(categories(), [&](ModelCategory category) { return ensureDirectory(category, error); })
        && (files::makeDirectories(routingPath().parent_path())
            || fail(error, "Could not create the model configuration directory"));
}

bool ModelCatalog::ensureDirectory(ModelCategory category, std::string *error) const
{
    return files::makeDirectories(directory(category)) || fail(error, "Could not create the model directory");
}
} // namespace nukleus

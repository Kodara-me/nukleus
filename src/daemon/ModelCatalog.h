#pragma once

#include "Download.h"
#include "Files.h"
#include "Timer.h"
#include "Url.h"

#include <nukleus/protocol/ModelOptions.h>
#include <nukleus/protocol/ModelRouting.h>
#include <nukleus/protocol/PromptStyle.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus
{
enum class ModelCategory
{
    ImageGeneration,
    Upscaler,
    LlmChat,
    Companion,
    Animation,
};

struct ModelInfo
{
    std::string id;
    std::string name;
    std::string fileName;
    std::int64_t fileSize = 0;
    std::string filePath;
    std::string companionFileName;
    std::string companionRole;
    Json recommendedOptions = Json::object();
    Json companionFiles = Json::object();
    std::string modelType = "checkpoint";
    bool explicitContent = false;
    std::vector<PromptStyle> styles;
    std::string displayName;
    std::string mmprojModelId;
    // Animation models: required and attached roles whose file or shared companion is absent.
    StringList missingFiles;

    std::string option(std::string_view key) const { return json::toString(json::member(recommendedOptions, key)); }
    // The path of the file attached to this model under a role; empty when there is none.
    std::string attachedFile(std::string_view role) const;
};

struct ModelInstallRequest
{
    std::string installId;
    ModelCategory category = ModelCategory::ImageGeneration;
    std::string url;
    std::optional<std::string> companionUrl;
    std::optional<Json> recommendedOptions;
    Json companionUrls = Json::object();
    std::string existingModelId;
    std::string modelType = "checkpoint"; // Empty keeps the type of the existing model.
    std::optional<bool> explicitContent;
    // Also accepts file:// URLs and HTTP sources on 127.0.0.1.
    bool allowLocalFiles = false;
    std::optional<std::string> displayName;
    std::optional<std::string> mmprojModelId;
};

struct ModelInstallProgress
{
    std::string installId;
    std::int64_t bytesDownloaded = 0;
    std::optional<std::int64_t> totalBytes;
    std::string fileRole;
};

// The installed weights and their catalogue on disk, read at every call, and the single running installation.
// Functions that can fail return false or nothing and explain why in error, which may be null.
class ModelCatalog
{
public:
    struct Events
    {
        std::function<void(const ModelInstallProgress &)> progress;
        std::function<void(const std::string &installId, const ModelInfo &)> finished;
        std::function<void(const std::string &installId)> canceled;
        std::function<void(const std::string &installId, const std::string &error)> failed;
    };

    // With an empty catalogPath, each category keeps its metadata.json beside its weights. Otherwise the split
    // layout: weights under modelsPath/<category>/, catalogue JSON files in catalogPath.
    ModelCatalog(boost::asio::io_context &context, files::Path modelsPath, files::Path catalogPath, Events events);
    ~ModelCatalog();

    static const std::array<ModelCategory, 5> &categories();
    static std::string_view categoryName(ModelCategory category);
    static std::optional<ModelCategory> categoryFromName(std::string_view name);
    // The category an opaque model ID names.
    static std::optional<ModelCategory> categoryOf(std::string_view id);

    bool ensureStorage(std::string *error) const;
    std::vector<ModelInfo> models(ModelCategory category) const;
    std::optional<ModelInfo> model(ModelCategory category, std::string_view id) const;
    std::optional<ModelInfo> modelById(std::string_view id) const;
    // An installed companion of that subtype, or nothing.
    std::optional<ModelInfo> companion(std::string_view id, std::string_view subtype) const;

    bool install(const ModelInstallRequest &request, std::string *error);
    void cancel(const std::string &installId);
    bool isInstalling() const { return m_install != nullptr; }
    bool remove(const std::string &id, std::string *error);
    bool removeCompanion(const std::string &id, const std::string &role, std::string *error);
    bool configure(const std::string &id, const Json &options, std::string *error, std::optional<bool> explicitContent = {},
                   const std::optional<std::string> &displayName = {}, const std::optional<std::string> &mmprojModelId = {});
    bool configureStyles(const std::string &id, const std::vector<PromptStyle> &styles, std::string *error);
    std::optional<ModelRouting> routing(std::string *error) const;
    bool configureRouting(const ModelRouting &routing, std::string *error);

    // Trained LoRAs (lora.train): the file is first copied to the staging path in the companion directory, then
    // registered by one synchronous call that never waits for, and is never blocked by, an installation.
    // Creates the companion directory when it is missing.
    std::optional<files::Path> prepareTrainedLoraStaging(const std::string &outputName, std::string *error) const;
    // Installs the staged file as the companion <outputName>.safetensors of subtype lora, under exactly that
    // name: fails, with no numeric suffix, when an installed companion or a file being downloaded holds its base
    // name (ignoring case). On success the staged file is gone; on failure the catalogue is unchanged and the
    // staged file is left for the caller to remove.
    std::optional<ModelInfo> registerTrainedLora(const files::Path &staged, const std::string &outputName, std::string *error);
    // Removes the staged files a crashed service left in the companion directory.
    void removeTrainedLoraLeftovers() const;

private:
    struct Install;

    bool validateMmproj(ModelCategory category, const std::optional<std::string> &id, std::string *error) const;
    bool validateSharedReferences(ModelCategory category, const Json &options, std::string *error) const;
    StringList sharedUses(std::string_view id) const;
    // True when an installed LLM uses this companion as its MMPROJ.
    bool isLlmProjector(std::string_view id) const;
    bool validateRoutingReferences(const ModelRouting &routing, std::string *error) const;
    void initializeRoutingOptions(ModelRouting &routing) const;
    bool protectRouting(std::string_view id, const Json *options, std::string *error) const;

    files::Path directory(ModelCategory category) const;
    files::Path metadataPath(ModelCategory category) const;
    files::Path routingPath() const;
    // Empty when the relative name is not one the service itself would write.
    files::Path companionPath(ModelCategory category, const std::string &primary, const std::string &relative) const;
    std::optional<Json> readMetadata(ModelCategory category) const;
    bool writeMetadata(ModelCategory category, const Json &metadata) const;
    bool ensureDirectory(ModelCategory category, std::string *error) const;

    bool addPrimaryFile(Install &install, const Json &metadata, std::string *error) const;
    bool addAttachedFiles(Install &install, std::string *error) const;
    void startNextFile();
    void startDownload(const Url &url);
    void finishDownload(const DownloadResult &result);
    void completeInstall();
    void failInstall(const std::string &error);
    void abandonInstall();
    void reportProgress(std::int64_t received, std::optional<std::int64_t> total) const;

    boost::asio::io_context &m_context;
    files::Path m_modelsPath;
    files::Path m_catalogPath;
    Events m_events;
    std::unique_ptr<Install> m_install;
    Timer m_installStart;
};
} // namespace nukleus

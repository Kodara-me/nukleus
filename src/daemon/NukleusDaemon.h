#pragma once

#include "FfmpegRunner.h"
#include "LlamaCompletionRunner.h"
#include "LlamaServerRunner.h"
#include "LoraTrainerRunner.h"
#include "ModelCatalog.h"
#include "SdCliRunner.h"
#include "WebSocketServer.h"

#include <nukleus/protocol/ModelRouting.h>
#include <nukleus/protocol/Progress.h>

#include <boost/asio/ip/address.hpp>

#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace nukleus
{
// NUKLEUS_LLAMA_SERVER_IDLE_SECONDS overrides the ten-minute idle period before llama-server unloads.
std::chrono::milliseconds defaultLlamaServerIdle();

struct DaemonConfiguration
{
    boost::asio::ip::address listenAddress = boost::asio::ip::address_v4::loopback();
    std::uint16_t port = DefaultPort;
    std::string token;
    std::uint64_t maximumImageBytes = 64ULL * 1024 * 1024;
    files::Path modelsPath;
    // With modelsPath, selects the split layout: catalogue JSON files here, weights under modelsPath/<category>/.
    files::Path catalogPath;
    // sd-cli is looked up on PATH unless NUKLEUS_SD_CLI names it; an empty value falls back to PATH.
    std::string sdCli = environmentValue("NUKLEUS_SD_CLI", "sd-cli");
    std::string llamaCompletion = environmentValue("NUKLEUS_LLAMA_COMPLETION", "llama-completion");
    std::string llamaServer = environmentValue("NUKLEUS_LLAMA_SERVER", "llama-server");
    std::chrono::milliseconds llamaServerIdle = defaultLlamaServerIdle();
    // Bounds each prompt.enhance and text.chat turn, model loading included.
    std::chrono::milliseconds replyTimeout = std::chrono::minutes(10);
    // Optional post-processing tool of video jobs (ping-pong loops); its features are offered only when it runs.
    std::string ffmpeg = environmentValue("NUKLEUS_FFMPEG", "ffmpeg");
    // The kohya-ss/sd-scripts directory that trains LoRAs (lora.train): it holds sdxl_train_network.py and the
    // Python environment in venv. The operation is offered only when it runs; there is no default.
    std::string loraTrainer = environmentValue("NUKLEUS_LORA_TRAINER");
};

// The service: its clients, its models and one queue of jobs, of which a single one runs at a time. Everything
// happens on the event loop's thread. Destroy it once the event loop has stopped.
//
// Its functions are spread over NukleusDaemon.cpp (connections, queue), ModelRequests.cpp, ImageJobs.cpp,
// ChatJobs.cpp, AnimationJobs.cpp and TrainingJobs.cpp.
class NukleusDaemon
{
public:
    NukleusDaemon(boost::asio::io_context &context, DaemonConfiguration configuration);
    ~NukleusDaemon();
    NukleusDaemon(const NukleusDaemon &) = delete;
    NukleusDaemon &operator=(const NukleusDaemon &) = delete;

    bool start(std::string *error);

private:
    enum class Operation { Generate, Upscale, Edit, PromptEnhance, TextChat, TextChatLoad, TextChatUnload, Animate, TrainLora };
    // Why a request is refused, as its client reads it.
    struct Refusal
    {
        std::string code;
        std::string message;
    };
    using Check = std::optional<Refusal>; // Nothing when the request passes.
    struct AnimationPlan;
    struct TrainingFolder;
    struct TrainingPlan;
    struct Job;
    using JobPtr = std::shared_ptr<Job>;

    static std::string_view operationName(Operation operation);
    static std::optional<Operation> operationFromName(std::string_view name);

    void initializeBackend();
    // Clients.
    void receiveText(const ClientPtr &client, const std::string &bytes);
    void receiveBinary(const ClientPtr &client, std::string bytes);
    void disconnected(const ClientPtr &client);
    void authenticate(const ClientPtr &client, const Json &message);
    bool isAuthenticated(const ClientPtr &client) const;
    void sendCapabilities(const ClientPtr &client) const;
    static void send(const ClientPtr &client, const Json &message);
    // context names what the error is about: a jobId, an installId, a model id...
    static void sendError(const ClientPtr &client, std::string_view code, std::string_view message, Json context = Json::object());
    static void sendJobError(const Job &job, std::string_view code, std::string_view message);
    static void sendProgress(const Job &job, const Progress &progress);
    // Sends to every authenticated client but one.
    void broadcast(const Json &message, const ClientPtr &except = {}) const;

    // Models (ModelRequests.cpp).
    ModelCatalog::Events catalogEvents();
    void listModels(const ClientPtr &client) const;
    void installModel(const ClientPtr &client, const Json &message);
    Check prepareInstall(const ClientPtr &client, const Json &message, ModelInstallRequest &request) const;
    void configureModel(const ClientPtr &client, const Json &message);
    void configureModelStyles(const ClientPtr &client, const Json &message);
    void modelRouting(const ClientPtr &client, const Json &message);
    void cancelInstall(const ClientPtr &client, const Json &message);
    void deleteModel(const ClientPtr &client, const Json &message);
    void deleteCompanion(const ClientPtr &client, const Json &message);
    bool modelInUse(const std::string &path) const;

    // The queue.
    void submit(const ClientPtr &client, const Json &message);
    void requestUpload(const JobPtr &job, std::string_view role, std::optional<int> index = {});
    void rejectUpload(const Job &job, std::string_view code, std::string_view message);
    bool queueIsFull() const;
    void enqueue(const JobPtr &job);
    void startNextJob();
    void runActiveJob();
    // Ends the active job after its last message, and starts the next one.
    void finishJob();
    // The same for a job that could not start: the queue positions follow the start of the next one.
    void abandonStart(std::string_view code, std::string_view message);
    void cancelJobsOf(const ClientPtr &client);
    void broadcastQueuePositions() const;
    bool knowsJob(std::string_view id) const;
    std::int64_t activeJobMilliseconds() const;

    // Images (ImageJobs.cpp).
    Check prepareImage(Job &job) const;
    Check routeByQuality(Json &options, bool edit, std::optional<EditingQuality> &quality) const;
    Check routeByPreset(Json &options, bool generate, std::optional<GenerationPreset> &preset) const;
    Check attachControlNet(Job &job) const;
    Check attachLoras(Job &job) const;
    Check attachModelFiles(Job &job, const ModelInfo &model) const;
    Check checkImageUpload(const Job &job, const std::string &bytes) const;
    std::string nextUploadRole(const Job &job) const;
    bool storeUploads(Job &job) const;
    void startImage();
    void startUpscale();
    void handleSdCliFinished(const SdCliResult &result);
    void sendImage(const Job &job, const SdCliResult &result) const;
    // The end of an error message: the command and what the tool printed.
    static std::string diagnosis(const std::string &command, std::string_view errorTitle, const std::string &standardError);

    // Text (ChatJobs.cpp).
    void submitPromptEnhancement(const JobPtr &job, const Json &message);
    Check preparePromptEnhancement(Job &job, const Json &message) const;
    void submitTextChat(const JobPtr &job, const Json &message);
    Check prepareTextChat(Job &job, const Json &message) const;
    void submitTextChatUnload(const JobPtr &job, const Json &message);
    void startPromptEnhancement();
    void startTextChat();
    bool startCompletion(const std::string &input, const StringList &extraArguments = {});
    void handleCompletionFinished(const LlamaCompletionResult &result);
    void handleServerFinished(const LlamaServerReply &reply);
    void sendChatResult(const std::string &text, Json result) const;
    StringList chatEngines() const;
    StringList builtInChatTemplates(const std::string &executable) const;
    // The MMPROJ companion's file for an LLM's assignment, or empty without a usable one.
    std::string visionProjector(const std::string &mmprojModelId) const;
    static bool usesLlamaServer(const Job &job);

    // Video (AnimationJobs.cpp).
    void submitAnimation(const JobPtr &job, const Json &message);
    Check prepareAnimation(Job &job, const Json &message) const;
    void planAnimation(Job &job, const ModelInfo &model, const Json &effective, const Json &loraWeights, const std::string &vae,
                       const std::string &textEncoder) const;
    void startAnimation();
    // Returns sd-cli's video, or starts its post-processing and returns false while it runs.
    bool finishAnimation(const SdCliResult &result);
    void sendAnimationVideo(const Job &job, const std::string &path, int frames) const;
    void handleFfmpegFinished(const FfmpegResult &result);
    // sd-cli's --help, read once; nothing when it cannot be read.
    std::optional<SdCliHelp> sdCliHelp() const;
    // Checks the names of animation options listed by sd-cli's --help (samplers, schedulers, ...).
    bool validAnimationNames(const Json &parameters, std::string *error) const;

    // LoRA training (TrainingJobs.cpp).
    void submitTraining(const JobPtr &job, const Json &message);
    Check prepareTraining(Job &job, const Json &message) const;
    bool trainingNameReserved(const std::string &outputName) const;
    void receiveTrainingImage(const JobPtr &job, const std::string &bytes);
    void startTraining();
    Check writeTrainingFiles(const TrainingPlan &plan) const;
    StringList trainingArguments(const TrainingPlan &plan) const;
    void handleTrainerFinished(const LoraTrainerResult &result);
    void installTrainedLora();
    void finishTrainedLora(const std::string &outputName, const files::Path &staging, bool copied);
    // Removes the job's folder and, with a code, sends the failure; then starts the next job.
    void endTraining(std::string_view errorCode = {}, std::string_view errorMessage = {});

    boost::asio::io_context &m_context;
    DaemonConfiguration m_configuration;
    std::vector<ClientPtr> m_clients; // The authenticated ones.
    std::map<ClientPtr, JobPtr> m_uploads; // Jobs waiting for their images.
    std::map<std::string, ClientPtr, std::less<>> m_installClients;
    std::deque<JobPtr> m_queue;
    JobPtr m_activeJob;
    std::chrono::steady_clock::time_point m_activeJobStart;
    ModelCatalog m_models;
    LlamaServerRunner m_llamaServer;
    LlamaCompletionRunner m_llamaCompletion;
    FfmpegRunner m_ffmpeg;
    std::unique_ptr<SdCliRunner> m_sdRunner;        // Set only when sd-cli was found.
    std::unique_ptr<LoraTrainerRunner> m_loraTrainer; // Set only when the trainer is ready.
    std::thread m_copy; // Copies a trained file into the companion directory.
    mutable std::map<std::string, StringList, std::less<>> m_chatTemplates; // Built-in names per llama.cpp executable.
    mutable std::optional<SdCliHelp> m_sdCliHelp;
    std::shared_ptr<const ClientEvents> m_clientEvents;
    std::vector<std::unique_ptr<WebSocketServer>> m_servers;
};
} // namespace nukleus

#include "NukleusDaemon.h"

#include "DaemonJob.h"
#include "Log.h"
#include "ServicePaths.h"

#include <boost/asio/post.hpp>

#include <array>
#include <charconv>
#include <utility>

namespace nukleus
{
namespace
{
constexpr std::size_t MaximumQueuedJobs = 8;
// What a message may hold besides the largest image.
constexpr std::uint64_t MessageMarginBytes = 4096;
} // namespace

std::chrono::milliseconds defaultLlamaServerIdle()
{
    const auto value = environmentValue("NUKLEUS_LLAMA_SERVER_IDLE_SECONDS");
    int seconds = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), seconds);
    const bool valid = error == std::errc() && end == value.data() + value.size() && seconds > 0;
    return valid ? std::chrono::seconds(seconds) : std::chrono::minutes(10);
}

NukleusDaemon::NukleusDaemon(boost::asio::io_context &context, DaemonConfiguration configuration)
    : m_context(context), m_configuration(std::move(configuration)),
      m_models(context, m_configuration.modelsPath.empty() ? paths::models() : m_configuration.modelsPath,
               m_configuration.catalogPath, catalogEvents()),
      // Results are posted, so that one reported while a job is being started or canceled never re-enters the queue
      // logic.
      m_llamaServer(context, m_configuration.llamaServer, m_configuration.llamaServerIdle, [this](const LlamaServerReply &reply) {
          boost::asio::post(m_context, [this, reply] { handleServerFinished(reply); });
      }),
      m_llamaCompletion(context, m_configuration.llamaCompletion, m_configuration.replyTimeout,
                        [this](const LlamaCompletionResult &result) { handleCompletionFinished(result); }),
      m_ffmpeg(context, m_configuration.ffmpeg, [this](const FfmpegResult &result) { handleFfmpegFinished(result); })
{
}

NukleusDaemon::~NukleusDaemon()
{
    m_servers.clear();
    m_clientEvents.reset();
    // The running tools end before the job's files are removed.
    m_sdRunner.reset();
    m_loraTrainer.reset();
    if (m_copy.joinable()) m_copy.join();
}

bool NukleusDaemon::start(std::string *error)
{
    const auto fail = [error](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    const auto &address = m_configuration.listenAddress;
    if (!address.is_loopback()) {
        if (!address.is_v4() || address.is_unspecified()) return fail("The LAN listen address must be an IPv4 address");
        if (m_configuration.token.empty()) return fail("A token is required when listening on the LAN");
    }
    if (m_configuration.modelsPath.empty()) {
        if (!m_configuration.catalogPath.empty()) return fail("A catalogue directory requires a models directory");
        if (!paths::ensureModelDirectories(error)) return false;
    }
    if (!m_configuration.catalogPath.empty() && !m_models.ensureStorage(error)) return false;
    // A training job's folder and a half-copied trained file do not survive a restart. Done before the service
    // listens, so that no installation can start in between.
    if (std::string leftovers; !paths::emptyTraining(&leftovers)) logWarning("[Nukleus] Training leftovers remain: " + leftovers);
    m_models.removeTrainedLoraLeftovers();
    m_clientEvents = std::make_shared<const ClientEvents>(ClientEvents{
        [this](const ClientPtr &client, const std::string &bytes) { receiveText(client, bytes); },
        [this](const ClientPtr &client, std::string bytes) { receiveBinary(client, std::move(bytes)); },
        [this](const ClientPtr &client) { disconnected(client); }});
    std::vector<boost::asio::ip::address> addresses{boost::asio::ip::address_v4::loopback()};
    if (!address.is_loopback()) addresses.push_back(address);
    for (const auto &bound : addresses) {
        auto server = std::make_unique<WebSocketServer>(m_context, m_configuration.maximumImageBytes + MessageMarginBytes, m_clientEvents);
        if (!server->listen(bound, m_configuration.port, error)) {
            m_servers.clear();
            return false;
        }
        m_servers.push_back(std::move(server));
    }
    initializeBackend();
    return true;
}

void NukleusDaemon::initializeBackend()
{
    const auto sdCli = files::findExecutable(m_configuration.sdCli.empty() ? "sd-cli" : m_configuration.sdCli);
    if (sdCli.empty()) {
        logError("[Nukleus] sd-cli was not found on the service PATH.");
    } else {
        m_sdRunner = std::make_unique<SdCliRunner>(m_context, sdCli, SdCliRunner::Events{
            [this](const Progress &progress) { if (m_activeJob) sendProgress(*m_activeJob, progress); },
            [this](std::string_view stream, const std::string &line) {
                if (m_activeJob) send(m_activeJob->client, {{"type", "output"}, {"jobId", m_activeJob->id}, {"stream", stream}, {"text", line}});
            },
            [this](const SdCliResult &result) { handleSdCliFinished(result); }});
    }
    // The trainer is checked once, here: restart the service after installing or changing it. Importing PyTorch is
    // not part of the check; a broken GPU stack is reported by the job.
    if (m_configuration.loraTrainer.empty()) return;
    auto trainer = std::make_unique<LoraTrainerRunner>(m_context, files::absolute(files::fromUtf8(m_configuration.loraTrainer)),
        LoraTrainerRunner::Events{
            [this](const Progress &progress) { if (m_activeJob) sendProgress(*m_activeJob, progress); },
            [this](const LoraTrainerResult &result) { handleTrainerFinished(result); }});
    if (trainer->isReady()) m_loraTrainer = std::move(trainer);
    else logWarning("[Nukleus] NUKLEUS_LORA_TRAINER (" + m_configuration.loraTrainer
                    + ") holds no sdxl_train_network.py with a working venv Python: lora.train is unavailable.");
}

std::string_view NukleusDaemon::operationName(Operation operation)
{
    switch (operation) {
    case Operation::Generate: return "image.generate";
    case Operation::Upscale: return "image.upscale";
    case Operation::Edit: return "image.edit";
    case Operation::PromptEnhance: return "prompt.enhance";
    case Operation::TextChat: return "text.chat";
    case Operation::TextChatLoad: return "text.chat.load";
    case Operation::TextChatUnload: return "text.chat.unload";
    case Operation::Animate: return "image.animate";
    case Operation::TrainLora: return "lora.train";
    }
    return {};
}

std::optional<NukleusDaemon::Operation> NukleusDaemon::operationFromName(std::string_view name)
{
    for (const auto operation : {Operation::Generate, Operation::Upscale, Operation::Edit, Operation::PromptEnhance, Operation::TextChat,
                                 Operation::TextChatLoad, Operation::TextChatUnload, Operation::Animate, Operation::TrainLora})
        if (operationName(operation) == name) return operation;
    return std::nullopt;
}

void NukleusDaemon::receiveText(const ClientPtr &client, const std::string &bytes)
{
    const auto message = json::parse(bytes);
    if (!message || !message->is_object()) { sendError(client, "invalid-message", "Expected a JSON object"); return; }
    if (!isAuthenticated(client)) { authenticate(client, *message); return; }
    const auto type = json::toString(json::member(*message, "type"));
    if (type == "submit") submit(client, *message);
    else if (type == "capabilities") sendCapabilities(client);
    else if (type == "models.list") listModels(client);
    else if (type == "models.install") installModel(client, *message);
    else if (type == "models.configure") configureModel(client, *message);
    else if (type == "models.styles.configure") configureModelStyles(client, *message);
    else if (type == "model-routing.get" || type == "model-routing.configure") modelRouting(client, *message);
    else if (type == "models.install.cancel") cancelInstall(client, *message);
    else if (type == "models.companion.delete") deleteCompanion(client, *message);
    else if (type == "models.delete") deleteModel(client, *message);
    else sendError(client, "unsupported-message", "Unsupported message");
}

bool NukleusDaemon::isAuthenticated(const ClientPtr &client) const { return std::ranges::find(m_clients, client) != m_clients.end(); }

void NukleusDaemon::authenticate(const ClientPtr &client, const Json &message)
{
    const auto token = json::toString(json::member(message, "token"));
    const bool trusted = client->isLoopback() || (!m_configuration.token.empty() && token == m_configuration.token);
    if (json::toString(json::member(message, "type")) != "authenticate"
        || json::toInt(json::member(message, "version")) != ProtocolVersion || !trusted) {
        logWarning("[Nukleus] Rejected authentication from " + client->address() + ".");
        sendError(client, "authentication-failed", "Authentication failed");
        client->close();
        return;
    }
    m_clients.push_back(client);
    logInfo("[Nukleus] Authenticated client from " + client->address() + ".");
    send(client, {{"type", "authenticated"}});
    sendCapabilities(client);
}

void NukleusDaemon::disconnected(const ClientPtr &client)
{
    cancelJobsOf(client);
    StringList installs;
    for (const auto &[installId, owner] : m_installClients)
        if (owner == client) installs.push_back(installId);
    for (const auto &installId : installs) m_models.cancel(installId);
    std::erase(m_clients, client);
    m_uploads.erase(client);
}

void NukleusDaemon::sendCapabilities(const ClientPtr &client) const
{
    const auto engines = chatEngines();
    StringList operations{"model-routing"};
    if (m_sdRunner) {
        for (const auto *name : {"image.generate", "image.generate.mask", "image.generate.control", "image.generate.lora",
                                 "image.upscale", "image.edit", "image.animate"}) operations.emplace_back(name);
        if (m_ffmpeg.isAvailable())
            for (const auto *name : {"image.animate.pingPong", "image.animate.mp4"}) operations.emplace_back(name);
    }
    if (m_loraTrainer) operations.emplace_back("lora.train");
    if (!engines.empty())
        for (const auto *name : {"prompt.enhance", "text.chat"}) operations.emplace_back(name);
    if (std::ranges::find(engines, "server") != engines.end())
        for (const auto *name : {"text.chat.load", "text.chat.unload", "text.chat.images"}) operations.emplace_back(name);
    const bool ready = m_sdRunner || !engines.empty() || m_loraTrainer;
    send(client, {{"type", "capabilities"}, {"state", ready ? "ready" : "unavailable"}, {"operations", operations},
                  {"textChatEngines", engines}});
}

void NukleusDaemon::send(const ClientPtr &client, const Json &message)
{
    if (client && client->isOpen()) client->sendText(json::dump(message));
}

void NukleusDaemon::sendError(const ClientPtr &client, std::string_view code, std::string_view message, Json context)
{
    context["type"] = "error";
    context["code"] = code;
    context["message"] = message;
    send(client, context);
}

void NukleusDaemon::sendJobError(const Job &job, std::string_view code, std::string_view message)
{
    sendError(job.client, code, message, job.id.empty() ? Json::object() : Json{{"jobId", job.id}});
}

void NukleusDaemon::sendProgress(const Job &job, const Progress &progress)
{
    send(job.client, {{"type", "progress"}, {"jobId", job.id}, {"progress", progressToJson(progress)}});
}

void NukleusDaemon::broadcast(const Json &message, const ClientPtr &except) const
{
    for (const auto &client : m_clients)
        if (client != except) send(client, message);
}

void NukleusDaemon::submit(const ClientPtr &client, const Json &message)
{
    const auto operation = operationFromName(json::toString(json::member(message, "operation")));
    auto job = std::make_shared<Job>();
    job->id = json::toString(json::member(message, "jobId"));
    job->client = client;
    if (!operation || job->id.empty() || knowsJob(job->id)) { sendJobError(*job, "invalid-request", "Invalid job request"); return; }
    job->operation = *operation;
    switch (*operation) {
    case Operation::Animate: submitAnimation(job, message); return;
    case Operation::TrainLora: submitTraining(job, message); return;
    case Operation::PromptEnhance: submitPromptEnhancement(job, message); return;
    case Operation::TextChat:
    case Operation::TextChatLoad: submitTextChat(job, message); return;
    case Operation::TextChatUnload: submitTextChatUnload(job, message); return;
    case Operation::Generate:
    case Operation::Edit:
    case Operation::Upscale: break;
    }
    job->options = json::object(json::member(message, "options"));
    if (const auto refusal = prepareImage(*job)) { sendJobError(*job, refusal->code, refusal->message); return; }
    if (job->expectedInputs == 0) { enqueue(job); return; }
    if (!job->controlNetPath.empty() && !job->flag("hasInput")) requestUpload(job, "control", 0);
    else requestUpload(job, *operation == Operation::Generate && json::has(job->options, "inputCount") ? "reference" : "source");
}

void NukleusDaemon::requestUpload(const JobPtr &job, std::string_view role, std::optional<int> index)
{
    m_uploads[job->client] = job;
    Json request{{"type", "upload-required"}, {"jobId", job->id}, {"inputRole", role}};
    if (index) request["inputIndex"] = *index;
    send(job->client, request);
}

void NukleusDaemon::rejectUpload(const Job &job, std::string_view code, std::string_view message)
{
    sendJobError(job, code, message);
    m_uploads.erase(job.client);
}

void NukleusDaemon::receiveBinary(const ClientPtr &client, std::string bytes)
{
    const auto pending = m_uploads.find(client);
    if (pending == m_uploads.end()) { sendError(client, "unexpected-upload", "No image upload is pending"); return; }
    const JobPtr job = pending->second;
    if (bytes.empty() || bytes.size() > m_configuration.maximumImageBytes) {
        rejectUpload(*job, "invalid-image", "The image upload is empty or too large");
        return;
    }
    if (job->operation == Operation::TrainLora) { receiveTrainingImage(job, bytes); return; }
    if (const auto refusal = checkImageUpload(*job, bytes)) { rejectUpload(*job, refusal->code, refusal->message); return; }
    job->inputs.push_back(std::move(bytes));
    const auto received = static_cast<int>(job->inputs.size());
    if (received < job->expectedInputs) { requestUpload(job, nextUploadRole(*job), received); return; }
    if (queueIsFull()) { rejectUpload(*job, "queue-full", "The service queue is full"); return; }
    if (!storeUploads(*job)) { rejectUpload(*job, "storage-error", "Could not save image upload"); return; }
    m_uploads.erase(client);
    enqueue(job);
}

bool NukleusDaemon::queueIsFull() const { return m_queue.size() >= MaximumQueuedJobs; }

void NukleusDaemon::enqueue(const JobPtr &job)
{
    m_queue.push_back(job);
    send(job->client, {{"type", "queued"}, {"jobId", job->id}});
    broadcastQueuePositions();
    startNextJob();
}

void NukleusDaemon::startNextJob()
{
    if (m_activeJob || m_queue.empty()) return;
    m_activeJob = m_queue.front();
    m_queue.pop_front();
    send(m_activeJob->client, {{"type", "running"}, {"jobId", m_activeJob->id}});
    runActiveJob();
    broadcastQueuePositions();
}

void NukleusDaemon::runActiveJob()
{
    m_activeJobStart = std::chrono::steady_clock::now();
    const bool chatModelLoaded = m_llamaServer.isRunning();
    // A loaded chat model would compete with any other GPU work for memory.
    if (!usesLlamaServer(*m_activeJob)) m_llamaServer.stop();
    switch (m_activeJob->operation) {
    case Operation::TextChatUnload:
        send(m_activeJob->client, {{"type", "result"}, {"jobId", m_activeJob->id}, {"operation", "text.chat.unload"},
                                   {"unloaded", chatModelLoaded}, {"durationMs", activeJobMilliseconds()}});
        finishJob();
        return;
    case Operation::TrainLora: startTraining(); return;
    case Operation::PromptEnhance: startPromptEnhancement(); return;
    case Operation::TextChat:
    case Operation::TextChatLoad: startTextChat(); return;
    case Operation::Animate: startAnimation(); return;
    case Operation::Generate:
    case Operation::Edit: startImage(); return;
    case Operation::Upscale: startUpscale(); return;
    }
}

void NukleusDaemon::finishJob()
{
    m_activeJob.reset();
    broadcastQueuePositions();
    startNextJob();
}

void NukleusDaemon::abandonStart(std::string_view code, std::string_view message)
{
    sendJobError(*m_activeJob, code, message);
    m_activeJob.reset();
    startNextJob();
}

void NukleusDaemon::cancelJobsOf(const ClientPtr &client)
{
    std::erase_if(m_queue, [&client](const JobPtr &job) { return job->client == client; });
    if (m_activeJob && m_activeJob->client == client) {
        m_activeJob->canceled = true;
        // The end of the tool, once it has stopped, ends the job.
        if (m_activeJob->operation == Operation::TrainLora) { if (m_loraTrainer) m_loraTrainer->cancel(); }
        else if (usesLlamaServer(*m_activeJob)) m_llamaServer.cancel();
        else if (m_activeJob->operation == Operation::Animate && m_ffmpeg.isRunning()) m_ffmpeg.cancel();
        else if (m_activeJob->operation == Operation::PromptEnhance || m_activeJob->operation == Operation::TextChat) m_llamaCompletion.cancel();
        else if (m_sdRunner) m_sdRunner->cancel();
    }
    broadcastQueuePositions();
}

void NukleusDaemon::broadcastQueuePositions() const
{
    int position = 0;
    for (const auto &job : m_queue) send(job->client, {{"type", "queue-position"}, {"jobId", job->id}, {"position", ++position}});
}

bool NukleusDaemon::knowsJob(std::string_view id) const
{
    const auto named = [id](const JobPtr &job) { return job && job->id == id; };
    return named(m_activeJob) || std::ranges::any_of(m_queue, named)
        || std::ranges::any_of(m_uploads, [&named](const auto &upload) { return named(upload.second); });
}

std::int64_t NukleusDaemon::activeJobMilliseconds() const
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_activeJobStart).count();
}
} // namespace nukleus

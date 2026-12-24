#include "DaemonJob.h"
#include "LlamaRequests.h"
#include "NukleusDaemon.h"
#include "RequestRules.h"

#include <nukleus/protocol/Text.h>

// prompt.enhance, text.chat, text.chat.load and text.chat.unload.
namespace nukleus
{
namespace
{
constexpr auto HelpTimeout = std::chrono::seconds(10);
constexpr std::string_view EndMarker = "[end of text]";
constexpr const char *DefaultEnhancement =
    "Enhance the image-generation prompt that follows these instructions. Return only the enhanced prompt, without explanations, "
    "headings, quotation marks or reasoning.";
constexpr const char *EmptyPromptRequest = "Generate a new description according to the instructions above.";

StringList joined(StringList first, const StringList &second)
{
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

Json llmOptions(const ModelInfo &model)
{
    return model.recommendedOptions.empty() ? defaultModelOptions("llm-chat") : model.recommendedOptions;
}

bool isGguf(const ModelInfo &model) { return files::suffix(model.fileName) == "gguf"; }

// Options of text.chat that keep a default of the service's own when the request leaves them out.
const Json &chatDefaults()
{
    // DRY and XTC are llama.cpp's: disabled until a multiplier or probability is set.
    static const Json defaults{{"penalizeRepeats", true}, {"stop", Json::array()}, {"engine", "server"}, {"gpuLayers", "all"},
        {"kvCacheLocation", "gpu"}, {"kvCacheType", "f16"}, {"flashAttention", "auto"}, {"topK", 20}, {"minP", 0},
        {"repeatPenalty", 1.1}, {"seed", -1}, {"reasoning", "off"}, {"dryMultiplier", 0}, {"dryBase", 1.75},
        {"dryAllowedLength", 2}, {"dryPenaltyLastN", 64}, {"xtcProbability", 0}, {"xtcThreshold", 0.1}};
    return defaults;
}
} // namespace

StringList NukleusDaemon::chatEngines() const
{
    StringList engines;
    if (m_llamaServer.isAvailable()) engines.emplace_back("server");
    if (m_llamaCompletion.isAvailable()) engines.emplace_back("completion");
    return engines;
}

StringList NukleusDaemon::builtInChatTemplates(const std::string &executable) const
{
    if (const auto known = m_chatTemplates.find(executable); known != m_chatTemplates.end()) return known->second;
    const auto help = runAndWait({files::findExecutable(executable), {"--help"}}, HelpTimeout);
    if (!help) return {};
    auto names = parseBuiltInChatTemplates(help->standardOutput + "\n" + help->standardError);
    // An unreadable list is not kept, so a later request can retry.
    if (!names.empty()) m_chatTemplates.emplace(executable, names);
    return names;
}

std::string NukleusDaemon::visionProjector(const std::string &mmprojModelId) const
{
    const auto projector = m_models.companion(mmprojModelId, "mmproj");
    return projector ? projector->filePath : std::string();
}

bool NukleusDaemon::usesLlamaServer(const Job &job)
{
    return job.operation == Operation::TextChatLoad
        || ((job.operation == Operation::TextChat || job.operation == Operation::PromptEnhance) && job.text("engine") == "server");
}

void NukleusDaemon::submitPromptEnhancement(const JobPtr &job, const Json &message)
{
    if (const auto refusal = preparePromptEnhancement(*job, message)) sendJobError(*job, refusal->code, refusal->message);
    else enqueue(job);
}

NukleusDaemon::Check NukleusDaemon::preparePromptEnhancement(Job &job, const Json &message) const
{
    const auto invalid = [](std::string reason) { return Refusal{"invalid-request", std::move(reason)}; };
    const Json &request = json::member(message, "options");
    const Json &prompt = json::member(request, "prompt");
    if (!json::member(request, "modelId").is_string() || !prompt.is_string() || json::toString(prompt).size() > MaximumPromptBytes
        || (json::has(request, "parameters") && !json::member(request, "parameters").is_object()))
        return invalid("Prompt enhancement requires a model and a prompt of at most 64 KiB");
    if (!hasOnly(request, {"modelId", "prompt", "parameters"})) return invalid("Unsupported prompt enhancement field");
    const auto model = m_models.model(ModelCategory::LlmChat, json::toString(json::member(request, "modelId")));
    if (!model) return Refusal{"model-unavailable", "The requested LLM model is unavailable"};
    auto parameters = llmOptions(*model);
    const Json &overrides = json::object(json::member(request, "parameters"));
    for (const auto &[key, value] : overrides.items()) {
        if (key == "systemPrompt") { if (!value.is_string()) return invalid("System prompt must be a string"); }
        else if (key == "penalizeRepeats") { if (!value.is_boolean()) return invalid("penalizeRepeats must be a boolean"); }
        else if (!json::has(parameters, key)) return invalid("Unsupported LLM parameter");
        else parameters[key] = value;
    }
    const auto instructions = json::toString(json::member(overrides, "systemPrompt"));
    if (!validateModelOptions("llm-chat", parameters) || instructions.size() > MaximumPromptBytes) return invalid("Invalid LLM parameters");
    if (!isGguf(*model)) return Refusal{"llm-format-unsupported", "llama.cpp requires a compatible GGUF model"};
    if (chatEngines().empty()) return Refusal{"backend-not-ready", "llama.cpp is unavailable"};
    if (m_uploads.contains(job.client) || queueIsFull()) return Refusal{"queue-full", "An upload is pending or the service queue is full"};
    job.modelPath = model->filePath;
    job.options = std::move(parameters);
    job.options["systemPrompt"] = instructions;
    // Rewrites that must reuse the input's words (translation, faithful improvement) turn it off.
    job.options["penalizeRepeats"] = json::toBool(json::member(overrides, "penalizeRepeats"), true);
    job.options["prompt"] = prompt;
    // llama-server keeps the model loaded between jobs; llama-completion reloads it every time.
    const bool server = m_llamaServer.isAvailable();
    job.options["engine"] = server ? "server" : "completion";
    // Loaded like text.chat's, so a vision LLM is shared between enhancements and chats.
    if (server) job.llmVisionPath = visionProjector(model->mmprojModelId);
    return std::nullopt;
}

void NukleusDaemon::startPromptEnhancement()
{
    const auto &job = *m_activeJob;
    const auto instructions = text::isBlank(job.text("systemPrompt")) ? DefaultEnhancement : job.text("systemPrompt");
    const auto input = withInstructions(instructions, text::isBlank(job.text("prompt")) ? EmptyPromptRequest : job.text("prompt"));
    if (!usesLlamaServer(job)) {
        if (!startCompletion(input)) abandonStart("storage-error", "Could not prepare prompt enhancement");
        return;
    }
    // text.chat's default load settings, so a chat client using them shares the loaded model; other settings or
    // another model restart the server.
    Json launch = job.options;
    for (const auto *key : {"gpuLayers", "kvCacheLocation", "kvCacheType", "flashAttention"}) launch[key] = chatDefaults()[key];
    auto arguments = joined(chatLaunchArguments(launch), visionArguments(job.llmVisionPath));
    arguments = joined(std::move(arguments), {"--reasoning", json::toString(job.option("reasoning"), "off")});
    m_llamaServer.run({job.modelPath, json::toInt(job.option("contextLength")), std::move(arguments)},
                      enhancementBody(job.options, input), m_configuration.replyTimeout);
}

void NukleusDaemon::submitTextChat(const JobPtr &job, const Json &message)
{
    if (const auto refusal = prepareTextChat(*job, message)) sendJobError(*job, refusal->code, refusal->message);
    // The images arrive as binary uploads, like an edit's, before the chat is queued.
    else if (job->expectedInputs > 0) requestUpload(job, "image", 0);
    else enqueue(job);
}

NukleusDaemon::Check NukleusDaemon::prepareTextChat(Job &job, const Json &message) const
{
    const auto invalid = [](std::string reason) { return Refusal{"invalid-request", std::move(reason)}; };
    // text.chat.load takes the same model and parameters as text.chat, without messages, so a client can preload
    // exactly what its chat requests will use; only the load settings matter to it.
    const bool load = job.operation == Operation::TextChatLoad;
    const Json &request = json::member(message, "options");
    const Json &overrides = json::object(json::member(request, "parameters"));
    const auto engine = json::toString(json::member(overrides, "engine"), "server");
    const StringList known = load ? StringList{"modelId", "parameters"} : StringList{"modelId", "parameters", "messages", "imageCount"};
    if (!request.is_object() || !hasOnly(request, known) || !json::member(request, "modelId").is_string()
        || (!load && !validChatMessages(json::member(request, "messages")))
        || !numberOrAbsent(request, "imageCount", 1, MaximumChatImages, true)
        || (load && engine != "server")
        || (json::has(request, "parameters") && !json::member(request, "parameters").is_object()) || !validChatOverrides(overrides))
        return invalid(load ? "Invalid text chat load request" : "Invalid text chat request");
    const auto model = m_models.model(ModelCategory::LlmChat, json::toString(json::member(request, "modelId")));
    if (!model) return Refusal{"model-unavailable", "The requested LLM model is unavailable"};
    auto options = llmOptions(*model);
    for (const auto *key : {"temperature", "topP", "contextLength", "maxTokens"})
        if (json::has(overrides, key)) options[key] = overrides[key];
    if (!validateModelOptions("llm-chat", options)) return invalid("Invalid LLM parameters");
    if (!isGguf(*model)) return Refusal{"llm-format-unsupported", "llama.cpp requires a compatible GGUF model"};
    if (!contains(chatEngines(), engine)) return Refusal{"backend-not-ready", "The " + engine + " text chat engine is unavailable"};
    if (const Json &name = json::member(overrides, "chatTemplate"); name.is_string()
        && !contains(builtInChatTemplates(engine == "server" ? m_configuration.llamaServer : m_configuration.llamaCompletion), json::toString(name)))
        return invalid("Unknown llama.cpp built-in chat template");
    // llama-server loads a vision LLM with its projector for every request, so chats with and without images share
    // the loaded model; llama-completion runs text only.
    if (engine == "server") job.llmVisionPath = visionProjector(model->mmprojModelId);
    job.expectedInputs = json::toInt(json::member(request, "imageCount"));
    if (job.expectedInputs > 0 && engine != "server") return invalid("Chat images require the server text chat engine");
    if (job.expectedInputs > 0 && job.llmVisionPath.empty())
        return Refusal{"vision-unavailable", "This LLM has no MMPROJ vision projector"};
    if (m_uploads.contains(job.client) || queueIsFull()) return Refusal{"queue-full", "An upload is pending or the service queue is full"};
    job.modelPath = model->filePath;
    for (const auto &[key, value] : chatDefaults().items()) options[key] = json::has(overrides, key) ? overrides[key] : value;
    for (const auto *key : {"jsonSchema", "chatTemplate"})
        if (json::has(overrides, key)) options[key] = overrides[key];
    if (!load) options["messages"] = json::member(request, "messages");
    job.options = std::move(options);
    return std::nullopt;
}

void NukleusDaemon::submitTextChatUnload(const JobPtr &job, const Json &message)
{
    const Json &options = json::member(message, "options");
    if (json::has(message, "options") && (!options.is_object() || !options.empty()))
        sendJobError(*job, "invalid-request", "text.chat.unload takes no options");
    else if (m_uploads.contains(job->client) || queueIsFull())
        sendJobError(*job, "queue-full", "An upload is pending or the service queue is full");
    // Queued like any job, so it never interrupts a chat in progress; running it unloads the model.
    else enqueue(job);
}

void NukleusDaemon::startTextChat()
{
    const auto &job = *m_activeJob;
    auto arguments = chatLaunchArguments(job.options);
    if (usesLlamaServer(job)) {
        // Reasoning is a launch setting of llama-server; llama-completion receives it with its other arguments.
        arguments = joined(joined(std::move(arguments), visionArguments(job.llmVisionPath)), {"--reasoning", job.text("reasoning")});
        std::vector<std::string> images;
        for (const auto &path : job.inputPaths) {
            auto bytes = files::read(files::fromUtf8(path));
            if (!bytes) { abandonStart("storage-error", "Could not read a chat image"); return; }
            images.push_back(std::move(*bytes));
        }
        // An empty body only loads the model.
        m_llamaServer.run({job.modelPath, json::toInt(job.option("contextLength")), std::move(arguments)},
                          job.operation == Operation::TextChatLoad ? Json::object() : chatCompletionBody(job.options, images),
                          m_configuration.replyTimeout);
        return;
    }
    bool prepared = true;
    if (const Json &schema = job.option("jsonSchema"); schema.is_object()) {
        prepared = files::write(job.directory.file("schema.json"), json::dump(schema));
        arguments = joined(std::move(arguments), {"--json-schema-file", job.file("schema.json")});
    }
    if (!prepared || !startCompletion(chatTranscript(job.option("messages")), arguments))
        abandonStart("storage-error", "Could not prepare text chat");
}

bool NukleusDaemon::startCompletion(const std::string &input, const StringList &extraArguments)
{
    const auto &job = *m_activeJob;
    if (!job.directory.isValid() || !files::write(job.directory.file("prompt.txt"), input)) return false;
    m_llamaCompletion.run(joined(completionArguments(job.modelPath, job.file("prompt.txt"), job.options), extraArguments));
    return true;
}

void NukleusDaemon::handleCompletionFinished(const LlamaCompletionResult &result)
{
    if (!m_activeJob) return;
    const auto &job = *m_activeJob;
    const bool chat = job.operation == Operation::TextChat;
    auto reply = text::trimmed(result.output);
    if (reply.ends_with(EndMarker)) reply.resize(reply.size() - EndMarker.size());
    reply = chat ? cleanChatReply(reply, job.option("stop")) : text::trimmed(reply);
    if (!result.exit.succeeded() || result.timedOut || result.outputExceeded || reply.empty()) {
        const std::string reason = result.timedOut ? "timeout" : result.outputExceeded ? "output-too-large"
            : reply.empty() && result.exit.succeeded() ? "empty-result" : "failed";
        auto detail = (chat ? "Text chat failed (exit code " : "Prompt enhancement failed (exit code ") + std::to_string(result.exit.code) + ")";
        if (const auto printed = text::trimmed(result.standardError); !printed.empty()) detail += "\n" + printed;
        sendJobError(job, (chat ? "chat-" : "prompt-enhancement-") + reason, detail);
    } else if (chat) {
        // llama-completion loads the model for every turn.
        sendChatResult(reply, {{"engine", "completion"}, {"coldStart", true}});
    } else {
        send(job.client, {{"type", "result"}, {"jobId", job.id}, {"operation", "prompt.enhance"}, {"prompt", reply}});
    }
    finishJob();
}

void NukleusDaemon::handleServerFinished(const LlamaServerReply &reply)
{
    if (!m_activeJob || !usesLlamaServer(*m_activeJob)) return;
    const auto &job = *m_activeJob;
    // The runner reports chat-* codes; prompt.enhance keeps its own, whatever the engine.
    const bool enhancement = job.operation == Operation::PromptEnhance;
    const std::string prefix = enhancement ? "prompt-enhancement-" : "chat-";
    const auto text = cleanChatReply(reply.content, enhancement ? Json() : job.option("stop"));
    if (!reply.succeeded)
        sendJobError(job, reply.errorCode.starts_with("chat-") ? prefix + reply.errorCode.substr(5) : reply.errorCode, reply.message);
    else if (job.operation == Operation::TextChatLoad)
        send(job.client, {{"type", "result"}, {"jobId", job.id}, {"operation", "text.chat.load"}, {"coldStart", reply.coldStart},
                          {"durationMs", activeJobMilliseconds()}});
    else if (text.empty()) sendJobError(job, prefix + "empty-result", "The model returned an empty reply");
    else if (enhancement) send(job.client, {{"type", "result"}, {"jobId", job.id}, {"operation", "prompt.enhance"}, {"prompt", text}});
    else sendChatResult(text, {{"engine", "server"}, {"finishReason", reply.finishReason},
                               {"usage", {{"promptTokens", reply.promptTokens}, {"completionTokens", reply.completionTokens}}},
                               {"coldStart", reply.coldStart}});
    finishJob();
}

void NukleusDaemon::sendChatResult(const std::string &text, Json result) const
{
    const auto &job = *m_activeJob;
    if (job.option("jsonSchema").is_object()) {
        auto structured = json::parse(text);
        if (!structured) {
            const bool cut = json::toString(json::member(result, "finishReason")) == "length";
            sendJobError(job, "chat-invalid-json", cut ? "The reply reached maxTokens before its JSON was complete" : "The reply is not valid JSON");
            return;
        }
        result["json"] = std::move(*structured);
    }
    result["type"] = "result";
    result["jobId"] = job.id;
    result["operation"] = "text.chat";
    result["text"] = text;
    result["durationMs"] = activeJobMilliseconds();
    send(job.client, result);
}
} // namespace nukleus

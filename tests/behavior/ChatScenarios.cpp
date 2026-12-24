#include "Scene.h"

using namespace nukleus;
using namespace nukleus::test;

namespace
{
const Json Hello{{{"role", "system"}, {"content", "Be kind."}}, {{"role", "user"}, {"content", "Hi"}}};
const Json Chat{{"modelId", "llm-chat:chat.gguf"}, {"messages", Hello}};
const Json Plain{{"modelId", "llm-chat:plain.gguf"}, {"messages", Hello}};
const Json Enhancement{{"modelId", "llm-chat:chat.gguf"}, {"prompt", "a cat"}};

Json with(Json object, const Json &changes)
{
    object.update(changes);
    return object;
}

Json parameters(const Json &base, const Json &values) { return with(base, {{"parameters", values}}); }

void writeModels(TestDaemon &daemon)
{
    for (const auto *path : {"model.gguf", "llm/chat.gguf", "llm/plain.gguf", "llm/tensor.safetensors", "companion/mm.gguf"}) daemon.addModel(path);
    daemon.describe("llm", {{"chat.gguf", {{"mmprojModelId", "companion:mm.gguf"}, {"recommendedOptions", {{"temperature", 0.6}, {"topP", 0.9}, {"contextLength", 8192}, {"maxTokens", 512}}}}}});
    daemon.describe("companion", {{"mm.gguf", {{"recommendedOptions", {{"subtype", "mmproj"}}}}}});
}

const std::vector<std::pair<std::string, Json>> &parameterChanges()
{
    static const std::vector<std::pair<std::string, Json>> changes{
        {"temperature", 0}, {"temperature", 2.5}, {"topP", 0}, {"topP", 0.333}, {"contextLength", 1024}, {"contextLength", 100}, {"maxTokens", 0}, {"maxTokens", 64}, {"penalizeRepeats", false}, {"penalizeRepeats", 1},
        {"stop", {"User:", "\n"}}, {"stop", {""}}, {"stop", 3}, {"stop", {"a", "b", "c", "d", "e"}}, {"stop", Json::array()}, {"topK", 0}, {"topK", 40}, {"topK", 1001}, {"topK", 1.5}, {"minP", 0.05}, {"minP", 2}, {"repeatPenalty", 1}, {"repeatPenalty", 1.35}, {"repeatPenalty", 3},
        {"seed", 7}, {"seed", -2}, {"gpuLayers", "auto"}, {"gpuLayers", 12}, {"gpuLayers", 1000}, {"gpuLayers", "some"}, {"kvCacheLocation", "ram"}, {"kvCacheLocation", "disk"}, {"kvCacheType", "q8_0"}, {"kvCacheType", "f32"}, {"flashAttention", "on"},
        {"flashAttention", "off"}, {"flashAttention", true}, {"reasoning", "on"}, {"reasoning", "maybe"}, {"dryMultiplier", 0.8}, {"dryMultiplier", 11}, {"dryBase", 2}, {"dryBase", 0.5}, {"dryAllowedLength", 4}, {"dryAllowedLength", 101}, {"dryPenaltyLastN", -1}, {"dryPenaltyLastN", -2},
        {"xtcProbability", 0.5}, {"xtcProbability", 2}, {"xtcThreshold", 0.2}, {"xtcThreshold", -1}, {"chatTemplate", "zephyr"}, {"chatTemplate", "unknown"}, {"chatTemplate", 3}, {"engine", "other"}, {"extra", 1},
        {"jsonSchema", {{"type", "object"}}}, {"jsonSchema", 3}, {"jsonSchema", {{"type", std::string(70000, 'x')}}}};
    return changes;
}

const std::vector<std::pair<std::string, Json>> &requestChanges()
{
    const auto messages = [](const Json &value) { return std::pair<std::string, Json>("messages", value); };
    const auto one = [&messages](const Json &role, const Json &content) { return messages({{{"role", role}, {"content", content}}}); };
    static const std::vector<std::pair<std::string, Json>> changes{
        messages(Json::array()), messages(nullptr), messages("x"), one("user", ""), one("user", "  "), one("user", 3), one("system", "x"), one("assistant", "x"), one("tool", "x"), one("user", "Ünï"), messages({3}),
        messages({{{"role", "user"}, {"content", "a"}, {"name", "b"}}}), messages({{{"role", "user"}, {"content", "a"}}, {{"role", "assistant"}, {"content", ""}}, {{"role", "user"}, {"content", "b"}}}),
        messages({{{"role", "user"}, {"content", "a"}}, {{"role", "system"}, {"content", "x"}}, {{"role", "user"}, {"content", "b"}}}), one("user", std::string(1100000, 'x')),
        {"modelId", "llm-chat:tensor.safetensors"}, {"modelId", "llm-chat:none.gguf"}, {"modelId", 3}, {"modelId", "image-generation:model.gguf"}, {"parameters", 3}, {"parameters", nullptr}, {"other", 1}, {"imageCount", 0}, {"imageCount", 9}, {"imageCount", 1.5}};
    return changes;
}

void waitUntilHung(Scene &scene)
{
    eventually([&] { return !scene.daemon.records("llama-server.requests").empty(); });
}

void serverRequests(Scene &scene)
{
    Json requests = scene.daemon.records("llama-server.requests");
    // The launch names a port and a key file of its own.
    Json launches = Json::array();
    for (auto launch : scene.daemon.records("llama-server.launches")) {
        for (std::size_t i = 0; i + 1 < launch.size(); ++i)
            if (launch[i] == "--port") launch[i + 1] = "<port>";
        launches.push_back(std::move(launch));
    }
    scene.note("llama-server launches", launches);
    scene.note("llama-server requests", requests);
    files::remove(scene.daemon.tools() / "llama-server.requests");
    files::remove(scene.daemon.tools() / "llama-server.launches");
}
} // namespace

SCENARIO(chat_through_the_server, "llama-server")
{
    writeModels(scene.daemon);
    scene.start();
    scene.job("text.chat", "first", Chat);
    scene.job("text.chat", "second", Chat);
    scene.job("text.chat", "plain", Plain);
    serverRequests(scene);
    int number = 0;
    for (const auto &[key, value] : parameterChanges()) {
        // The names of a refused value are what matters; a schema that long is not worth keeping.
        const auto options = parameters(Plain, {{key, value}});
        const auto id = "p" + std::to_string(++number);
        if (json::dump(options).size() > 10000) continue;
        scene.job("text.chat", id, options);
    }
    serverRequests(scene);
    scene.variations("text.chat", Plain, requestChanges(), {pngHeader(8, 8)});
    scene.job("text.chat", "schema-stop", parameters(Plain, {{"jsonSchema", {{"type", "object"}}}, {"stop", {"x"}}}));
    scene.job("text.chat", "completion", parameters(Plain, {{"engine", "completion"}}));
    serverRequests(scene);
    scene.job("text.chat", "images", with(Chat, {{"imageCount", 2}}), {pngHeader(8, 8), jpegHeader(8, 8)});
    scene.job("text.chat", "images-type", with(Chat, {{"imageCount", 1}}), {"GIF89a"});
    scene.job("text.chat", "images-projector", with(Plain, {{"imageCount", 1}}), {pngHeader(8, 8)});
    scene.job("text.chat", "after-images", Chat);
    serverRequests(scene);
}

SCENARIO(chat_models_are_loaded_and_unloaded, "llama-server", "sd-cli")
{
    writeModels(scene.daemon);
    scene.start();
    scene.job("text.chat.unload", "nothing", Json::object());
    scene.job("text.chat.load", "load", {{"modelId", "llm-chat:plain.gguf"}});
    scene.job("text.chat.load", "load-again", {{"modelId", "llm-chat:plain.gguf"}});
    scene.job("text.chat", "chat", Plain);
    scene.job("text.chat.load", "load-settings", parameters({{"modelId", "llm-chat:plain.gguf"}}, {{"contextLength", 2048}, {"temperature", 1}}));
    scene.job("text.chat.load", "load-messages", Plain);
    scene.job("text.chat.load", "load-images", {{"modelId", "llm-chat:plain.gguf"}, {"imageCount", 1}});
    scene.job("text.chat.load", "load-engine", parameters({{"modelId", "llm-chat:plain.gguf"}}, {{"engine", "completion"}}));
    scene.job("text.chat.unload", "unload-options", {{"modelId", "x"}});
    scene.job("text.chat.unload", "unload", Json::object());
    scene.job("text.chat.unload", "unload-again", Json::object());
    scene.job("text.chat.load", "load-before-image", {{"modelId", "llm-chat:plain.gguf"}});
    const auto server = scene.daemon.toolProcess("llama-server");
    scene.job("image.generate", "image", {{"modelId", "image-generation:model.gguf"}, {"prompt", "a"}});
    scene.require("the model left the memory", !processExists(server));
    scene.job("text.chat.unload", "unload-after-image", Json::object());
    scene.job("prompt.enhance", "enhance", {{"modelId", "llm-chat:plain.gguf"}, {"prompt", "a cat"}});
    scene.job("text.chat", "shares-the-model", Plain);
    serverRequests(scene);
    const auto last = scene.daemon.toolProcess("llama-server");
    scene.require("stopped", scene.daemon.stop());
    scene.require("the server is gone", eventually([&] { return !processExists(last); }));
    scene.temporaryFiles();
}

SCENARIO(chat_server_failures, "llama-server")
{
    writeModels(scene.daemon);
    scene.start();
    for (const auto *failure : {"load-fail", "bind-fail", "slow-load", "crash", "context", "truncated", "huge", "refuse", "empty"}) {
        scene.daemon.mark(failure);
        scene.job("text.chat", failure, Plain);
        scene.job("text.chat", std::string(failure) + "-schema", parameters(Plain, {{"jsonSchema", {{"type", "object"}}}}));
        scene.job("prompt.enhance", std::string(failure) + "-enhance", {{"modelId", "llm-chat:plain.gguf"}, {"prompt", "a"}});
        scene.job("text.chat.load", std::string(failure) + "-load", {{"modelId", "llm-chat:plain.gguf"}});
        scene.daemon.unmark(failure);
    }
    files::remove(scene.daemon.tools() / "llama-server.requests");
    // A client that leaves stops its chat, not the service.
    scene.daemon.mark("hang");
    auto leaving = scene.other();
    leaving->send({{"type", "submit"}, {"operation", "text.chat"}, {"jobId", "leaving"}, {"options", Plain}});
    leaving->waitFor("running");
    waitUntilHung(scene);
    auto staying = scene.other();
    staying->send({{"type", "submit"}, {"operation", "text.chat"}, {"jobId", "next"}, {"options", Plain}});
    staying->waitFor("queued");
    leaving->drop();
    // Time for the daemon to stop the engine before the next one starts without the marker.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    scene.daemon.unmark("hang");
    // 0.6.0 could send this chat to the engine it had just stopped.
    scene.require("the next chat is answered", json::toString(json::member(staying->waitForEnd("next"), "type")) == "result");
}

SCENARIO(chat_through_completion, "llama-completion")
{
    writeModels(scene.daemon);
    scene.daemon.plan("llama-completion", {{"print", {"<think>hm</think>  Hello\n", "User: next [end of text]\n"}}});
    files::write(scene.daemon.tools() / "llama-completion.help", "--chat-template JINJA_TEMPLATE\n    list of built-in templates:\n    chatml, zephyr\n    (env: X)\n");
    scene.start();
    const Json engine{{"engine", "completion"}};
    scene.job("text.chat", "server", Plain);
    scene.job("text.chat", "first", parameters(Plain, engine));
    int number = 0;
    for (const auto &[key, value] : parameterChanges())
        if (json::dump(value).size() < 10000 && key != "engine") scene.job("text.chat", "p" + std::to_string(++number), parameters(Plain, with(engine, {{key, value}})));
    scene.job("text.chat", "conversation", parameters(with(Chat, {{"messages", {{{"role", "system"}, {"content", "S"}}, {{"role", "user"}, {"content", "a"}}, {{"role", "assistant"}, {"content", "b"}}, {{"role", "user"}, {"content", "c"}}}}}), engine));
    scene.job("text.chat", "images", parameters(with(Chat, {{"imageCount", 1}}), engine));
    scene.job("text.chat.load", "load", {{"modelId", "llm-chat:plain.gguf"}});
    scene.job("text.chat.unload", "unload", Json::object());
    scene.toolRuns("llama-completion");
    for (const auto &plan : std::vector<Json>{{{"exit", 2}, {"error", {"no memory\n"}}}, {{"print", Json::array()}}, {{"print", {" [end of text]"}}}, {{"print", {"{\"a\": 1.0}"}}}, {{"print", {std::string(1200000, 'x')}}}, {{"print", {"<think>never ends"}}}}) {
        scene.daemon.plan("llama-completion", plan);
        scene.job("text.chat", "plan", parameters(Plain, engine));
        scene.job("text.chat", "plan-schema", parameters(Plain, with(engine, {{"jsonSchema", {{"type", "object"}}}})));
        scene.job("prompt.enhance", "plan-enhance", Enhancement);
    }
    scene.toolRuns("llama-completion");
    scene.temporaryFiles();
}

SCENARIO(prompts_are_enhanced, "llama-server", "llama-completion")
{
    writeModels(scene.daemon);
    scene.start();
    scene.job("prompt.enhance", "first", Enhancement);
    scene.job("prompt.enhance", "empty", with(Enhancement, {{"prompt", " "}}));
    scene.job("prompt.enhance", "instructions", parameters(Enhancement, {{"systemPrompt", "Translate."}, {"penalizeRepeats", false}, {"temperature", 0.1}, {"maxTokens", 100}}));
    scene.variations("prompt.enhance", Enhancement, {{"prompt", 3}, {"prompt", nullptr}, {"prompt", std::string(65537, 'x')}, {"modelId", "llm-chat:tensor.safetensors"}, {"modelId", "llm-chat:none"}, {"modelId", 3}, {"extra", 1}, {"parameters", 3},
        {"parameters", {{"systemPrompt", 3}}}, {"parameters", {{"penalizeRepeats", 3}}}, {"parameters", {{"topK", 3}}}, {"parameters", {{"temperature", 9}}}, {"parameters", {{"defaultPromptEnhancer", true}}}, {"parameters", {{"systemPrompt", std::string(65537, 'x')}}}});
    serverRequests(scene);
    TestDaemon completion({"llama-completion"});
    writeModels(completion);
    completion.plan("llama-completion", {{"print", {" A <b>cat</b>\n\nUser: x [end of text]\n"}}});
    completion.start();
    auto client = completion.connect();
    for (const auto &options : {Enhancement, with(Enhancement, {{"prompt", ""}}), parameters(Enhancement, {{"systemPrompt", "Translate."}, {"penalizeRepeats", false}})}) {
        client->send({{"type", "submit"}, {"operation", "prompt.enhance"}, {"jobId", "e"}, {"options", options}});
        client->waitForEnd("e");
    }
    scene.note("through llama-completion", client->messages());
    scene.note("its runs", completion.normalized(completion.records("llama-completion.calls")));
}

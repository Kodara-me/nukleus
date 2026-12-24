#include "Scene.h"

using namespace nukleus;
using namespace nukleus::test;

namespace
{
const Json ImageOptions{{"width", 1024}, {"height", 1024}, {"steps", 28}, {"cfgScale", 7}, {"sampler", ""}, {"scheduler", ""}};
const Json LlmOptions{{"temperature", 0.8}, {"topP", 0.95}, {"contextLength", 4096}, {"maxTokens", 1024}};

Json with(Json object, const Json &changes)
{
    object.update(changes);
    return object;
}

Json installation(const std::string &id, const std::string &category, const std::string &url, const Json &more = Json::object())
{
    return with({{"type", "models.install"}, {"installId", id}, {"category", category}, {"url", url}, {"displayName", "Model " + id}}, more);
}

void install(Scene &scene, const Json &message)
{
    scene.client().send(message);
    const auto reply = scene.client().waitFor("the end of the installation", [](const Json &received) {
        const auto type = json::toString(json::member(received, "type"));
        return type == "models.install.completed" || type == "models.install.canceled" || type == "error";
    });
    static_cast<void>(reply);
    // Writes down what came.
    scene.ask({{"type", "unknown"}}, "error");
}

void list(Scene &scene) { scene.ask({{"type", "models.list"}}, "models.list.result"); }

void configure(Scene &scene, const std::string &id, const Json &options, const Json &more = Json::object())
{
    scene.ask(with({{"type", "models.configure"}, {"id", id}, {"recommendedOptions", options}}, more), "models.configure.completed");
}

void remove(Scene &scene, const std::string &id) { scene.ask({{"type", "models.delete"}, {"id", id}}, "models.delete.completed"); }

void removeCompanion(Scene &scene, const std::string &id, const std::string &role)
{
    scene.ask({{"type", "models.companion.delete"}, {"id", id}, {"role", role}}, "models.companion.delete.completed");
}

// Files of every category with entries of several versions of the catalogue.
void writeCatalogue(TestDaemon &daemon)
{
    for (const auto *path : {"plain.gguf", "named.safetensors", "old.gguf", "tiny.ckpt", "ignored.txt", "z.sft", "Ünïcode é.gguf", ".hidden.gguf", "half.gguf.part",
                             "companions/named.safetensors/vae.safetensors", "companions/named.safetensors/llm.gguf",
                             "llm/chat.gguf", "llm/tensor.safetensors", "upscale/up.pth", "upscale/other.gguf", "upscale/up.safetensors",
                             "companion/vae.safetensors", "companion/mm.gguf", "companion/style.safetensors", "companion/bare.gguf",
                             "animation/wan.gguf", "animation/companions/wan.gguf/high.gguf", "controlnet/x.gguf"})
        daemon.addModel(path);
    daemon.describe("", {{"named.safetensors", {{"displayName", "  Named  "}, {"explicitContent", true}, {"modelType", "diffusion"},
                                               {"companionFiles", {{"vae", "companions/named.safetensors/vae.safetensors"},
                                                                   {"llm", "companions/named.safetensors/llm.gguf"},
                                                                   {"clip_l", "companions/named.safetensors/gone.gguf"}}},
                                               {"recommendedOptions", with(ImageOptions, {{"steps", 12}, {"cfgScale", 1.5}, {"canEdit", false}})},
                                               {"styles", {{{"id", "s1"}, {"name", "Ink"}, {"positivePrefix", "ink, "}, {"negativePrefix", ""}}}}}},
                         {"old.gguf", {{"companionFileName", "companions/old.gguf/vae.safetensors"}, {"recommendedOptions", {{"steps", 99}}}}},
                         {"gone.gguf", {{"displayName", "Gone"}}},
                         {"plain.gguf", "not an object"}});
    daemon.describe("llm", {{"chat.gguf", {{"displayName", "Chat"}, {"mmprojModelId", "companion:mm.gguf"},
                                           {"recommendedOptions", with(LlmOptions, {{"defaultPromptEnhancer", true}})}}}});
    daemon.describe("companion", {{"vae.safetensors", {{"displayName", "VAE"}, {"recommendedOptions", {{"subtype", "vae"}}}}},
                                  {"mm.gguf", {{"recommendedOptions", {{"subtype", "mmproj"}}}}},
                                  {"style.safetensors", {{"recommendedOptions", {{"subtype", "lora"}}}, {"explicitContent", true}}}});
    daemon.describe("animation", {{"wan.gguf", {{"companionFiles", {{"high-noise", "companions/wan.gguf/high.gguf"}}},
                                                {"recommendedOptions", {{"vaeModelId", "companion:vae.safetensors"},
                                                                        {"textEncoderModelId", "companion:none.gguf"}, {"steps", 6}}}}}});
}
} // namespace

SCENARIO(models_are_listed, "sd-cli")
{
    list((scene.start(), scene));
    writeCatalogue(scene.daemon);
    list(scene);
    scene.daemon.addModel("metadata.json", "broken");
    scene.daemon.addModel("llm/metadata.json", "[]");
    list(scene);
    configure(scene, "llm-chat:chat.gguf", LlmOptions, {{"displayName", "X"}});
    configure(scene, "image-generation:plain.gguf", ImageOptions, {{"displayName", "X"}});
    scene.storage();
}

SCENARIO(models_are_configured, "sd-cli")
{
    writeCatalogue(scene.daemon);
    scene.start();
    auto other = scene.other();
    const std::string image = "image-generation:plain.gguf";
    const std::string named = "image-generation:named.safetensors";
    configure(scene, image, ImageOptions);
    configure(scene, image, ImageOptions, {{"displayName", " Plain "}, {"explicitContent", true}});
    configure(scene, image, ImageOptions);
    for (const auto &[key, value] : std::vector<std::pair<std::string, Json>>{
             {"width", 512}, {"width", 1000}, {"width", 2304}, {"width", "512"}, {"height", 512}, {"steps", 0}, {"steps", 200}, {"steps", 201}, {"steps", 2.5},
             {"cfgScale", 0}, {"cfgScale", 7.25}, {"cfgScale", 100.5}, {"sampler", "euler"}, {"sampler", "nope"}, {"sampler", nullptr}, {"scheduler", "karras"},
             {"scheduler", 3}, {"clipSkip", 2}, {"clipSkip", 0}, {"clipSkip", 13}, {"canEdit", "yes"}, {"canEdit", false}, {"canGenerate", false},
             {"promptFormat", "tags"}, {"promptFormat", "x"}, {"vaeModelId", "companion:vae.safetensors"}, {"vaeModelId", "companion:mm.gguf"},
             {"vaeModelId", "companion:none"}, {"textEncoderModelId", "llm-chat:chat.gguf"}, {"textEncoderModelId", 3}, {"extra", 1}})
        configure(scene, image, with(ImageOptions, {{key, value}}), {{"displayName", "Plain"}});
    configure(scene, image, with(ImageOptions, {{"canEdit", false}, {"canGenerate", false}}));
    configure(scene, image, with(ImageOptions, {{"width", 512}, {"height", 512}}));
    configure(scene, image, Json::object());
    configure(scene, image, nullptr);
    configure(scene, image, ImageOptions, {{"displayName", 3}});
    configure(scene, image, ImageOptions, {{"displayName", "  "}});
    configure(scene, image, ImageOptions, {{"displayName", std::string(300, 'x')}});
    configure(scene, image, ImageOptions, {{"explicitContent", "yes"}});
    configure(scene, image, ImageOptions, {{"mmprojModelId", "companion:mm.gguf"}});
    configure(scene, image, ImageOptions, {{"mmprojModelId", 3}});
    configure(scene, "image-generation:none.gguf", ImageOptions, {{"displayName", "x"}});
    configure(scene, "nonsense", ImageOptions, {{"displayName", "x"}});
    configure(scene, "", ImageOptions);
    configure(scene, "image-generation:../plain.gguf", ImageOptions, {{"displayName", "x"}});
    configure(scene, named, with(ImageOptions, {{"vaeModelId", "companion:vae.safetensors"}}));
    for (const auto &[key, value] : std::vector<std::pair<std::string, Json>>{
             {"temperature", 2}, {"temperature", 2.1}, {"topP", 0}, {"topP", 1}, {"contextLength", 255}, {"contextLength", 131072}, {"maxTokens", 0},
             {"maxTokens", 5000}, {"canBeTextEncoder", true}, {"defaultPromptEnhancer", true}, {"defaultPromptTranslator", true}, {"defaultImageDescriber", true},
             {"defaultImageDescriber", 1}, {"other", 1}})
        configure(scene, "llm-chat:chat.gguf", with(LlmOptions, {{key, value}}), {{"displayName", "Chat"}});
    configure(scene, "llm-chat:tensor.safetensors", with(LlmOptions, {{"defaultPromptEnhancer", true}}), {{"displayName", "Tensor"}});
    configure(scene, "llm-chat:chat.gguf", LlmOptions, {{"mmprojModelId", ""}});
    configure(scene, "llm-chat:chat.gguf", LlmOptions, {{"mmprojModelId", "companion:vae.safetensors"}});
    configure(scene, "llm-chat:chat.gguf", LlmOptions, {{"mmprojModelId", "companion:mm.gguf"}});
    configure(scene, "upscaler:up.pth", Json::object(), {{"displayName", "Up"}});
    configure(scene, "upscaler:up.pth", {{"steps", 1}}, {{"displayName", "Up"}});
    for (const auto *subtype : {"vae", "mmproj", "t5xxl", "controlnet", "lora", "other"})
        for (const auto *id : {"companion:vae.safetensors", "companion:mm.gguf", "companion:bare.gguf"})
            configure(scene, id, {{"subtype", subtype}}, {{"displayName", "Companion"}});
    configure(scene, "animation:wan.gguf", {{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:bare.gguf"}, {"fps", 16}}, {{"displayName", "Wan"}});
    configure(scene, "animation:wan.gguf", {{"vaeModelId", "companion:vae.safetensors"}}, {{"displayName", "Wan"}});
    configure(scene, "animation:wan.gguf", {{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:bare.gguf"}, {"fps", 0}}, {{"displayName", "Wan"}});
    configure(scene, "animation:wan.gguf", {{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:bare.gguf"}, {"sampler", "euler"}}, {{"displayName", "Wan"}});
    scene.observe("the other client", *other);
    list(scene);
    scene.storage();
}

SCENARIO(styles_and_routing, "sd-cli")
{
    writeCatalogue(scene.daemon);
    scene.start();
    auto other = scene.other();
    const auto styles = [&scene](const std::string &id, const Json &value) {
        scene.ask({{"type", "models.styles.configure"}, {"id", id}, {"styles", value}}, "models.styles.configure.completed");
    };
    const Json style{{"id", "ink"}, {"name", "Ink"}, {"positivePrefix", "ink"}, {"negativePrefix", "photo"}};
    styles("image-generation:plain.gguf", {style});
    styles("image-generation:plain.gguf", {style, style});
    styles("image-generation:plain.gguf", {style, with(style, {{"id", "two"}})});
    styles("image-generation:plain.gguf", {style, with(style, {{"id", "two"}, {"name", "Two"}, {"positivePrefix", "{prompt}, x"}})});
    for (const auto &[key, value] : std::vector<std::pair<std::string, Json>>{{"id", ""}, {"id", 3}, {"name", " "}, {"name", std::string(500, 'n')}, {"positivePrefix", 1},
                                                                             {"positivePrefix", std::string(70000, 'p')}, {"extra", 1}, {"negativePrefix", nullptr}})
        styles("image-generation:plain.gguf", {with(style, {{key, value}})});
    styles("image-generation:plain.gguf", nullptr);
    styles("image-generation:plain.gguf", {3});
    styles("image-generation:plain.gguf", Json::array());
    styles("llm-chat:chat.gguf", {style});
    styles("image-generation:none.gguf", {style});

    const auto route = [&scene](const Json &routing) {
        return scene.ask({{"type", "model-routing.configure"}, {"routing", routing}}, "model-routing.configure.completed");
    };
    auto routing = scene.ask({{"type", "model-routing.get"}}, "model-routing.get.completed")["routing"];
    const auto starter = routing;
    route(routing);
    for (auto &preset : routing["presets"]) preset["modelId"] = "image-generation:plain.gguf";
    for (auto &quality : routing["editingQualities"]) quality["modelId"] = "image-generation:plain.gguf";
    routing["presets"][0]["positivePrefix"] = "photo, ";
    routing = json::object(json::member(route(routing), "routing"));
    configure(scene, "image-generation:plain.gguf", with(ImageOptions, {{"canEdit", false}}), {{"displayName", "Plain"}});
    remove(scene, "image-generation:plain.gguf");
    for (const auto &[key, value] : std::vector<std::pair<std::string, Json>>{
             {"modelId", "image-generation:named.safetensors"}, {"modelId", "image-generation:none.gguf"}, {"modelId", "llm-chat:chat.gguf"}, {"modelId", ""}, {"modelId", 4},
             {"name", " "}, {"name", 5}, {"nameFr", ""}, {"id", ""}, {"id", "illustration"}, {"steps", 0}, {"steps", 12}, {"cfgScale", 101}, {"cfgScale", 2.5},
             {"identityViews", 0}, {"identityViews", 2}, {"identityViews", 9}, {"negativePrefix", 3}, {"extra", 1}, {"sampler", "euler"}}) {
        auto changed = routing;
        changed["presets"][0][key] = value;
        route(changed);
        changed = routing;
        changed["editingQualities"][0][key] = value;
        route(changed);
    }
    for (const auto &[key, value] : std::vector<std::pair<std::string, Json>>{{"presets", Json::array()}, {"editingQualities", Json::array()}, {"version", 5}, {"version", 7},
                                                                             {"version", "6"}, {"presets", nullptr}, {"presets", {1}}, {"defaultEditingQualityId", "none"}, {"extra", 2}}) {
        auto changed = routing;
        changed[key] = value;
        route(changed);
    }
    route(Json::object());
    route(starter);
    scene.observe("the other client", *other);
    scene.storage();
    // Documents of earlier versions, as they were stored.
    const auto tiers = [](const std::string &prefix) {
        Json list = Json::array();
        int i = 0;
        for (const auto *level : {"low", "medium", "high"}) {
            list.push_back({{"id", prefix + "-" + level}, {"name", level}, {"nameFr", level}, {"modelId", "image-generation:" + prefix + level}, {"permanent", i == 1},
                            {"steps", 4 + i}, {"cfgScale", 1.25 + i}});
            ++i;
        }
        return list;
    };
    for (int version = 0; version <= 7; ++version) {
        Json stored{{"version", version},
                    {"presets", {{{"id", "photorealism"}, {"name", "Photorealism"}, {"nameFr", "Photoréalisme"}, {"positivePrefix", "a"}, {"negativePrefix", "b"},
                                  {"qualities", tiers("photo")}, {"promptFlow", Json::array()}, {"modelId", "image-generation:x.gguf"}, {"steps", 3}, {"cfgScale", 1}},
                                 {{"id", "illustration"}, {"name", "Illustration"}, {"nameFr", "Illustration"}, {"positivePrefix", ""}, {"negativePrefix", ""},
                                  {"qualities", tiers("drawn")}, {"promptFlow", Json::array()}, {"modelId", ""}}}},
                    {"editingQualities", tiers("edit")}};
        scene.daemon.addModel("model-routing.json", json::dump(stored));
        scene.ask({{"type", "model-routing.get"}}, "model-routing.get.completed");
    }
    scene.daemon.addModel("model-routing.json", "broken");
    scene.ask({{"type", "model-routing.get"}}, "model-routing.get.completed");
    route(starter);
    scene.storage();
}

SCENARIO(models_are_installed, "sd-cli")
{
    HttpFixture web;
    scene.start();
    install(scene, installation("vae", "companion", web.url("vae.safetensors"), {{"recommendedOptions", {{"subtype", "vae"}}}}));
    install(scene, installation("t5", "companion", web.url("t5.gguf"), {{"recommendedOptions", {{"subtype", "t5xxl"}}}}));
    install(scene, installation("mm", "companion", web.url("mm.gguf"), {{"recommendedOptions", {{"subtype", "mmproj"}}}}));
    install(scene, installation("lora", "companion", web.url("style.safetensors"), {{"recommendedOptions", {{"subtype", "lora"}}}}));
    install(scene, installation("lora2", "companion", web.url("Style.gguf"), {{"recommendedOptions", {{"subtype", "lora"}}}}));
    install(scene, installation("cn", "companion", web.url("canny.pth"), {{"recommendedOptions", {{"subtype", "controlnet"}}}}));
    install(scene, installation("none", "companion", web.url("sub.safetensors")));
    install(scene, installation("a", "image-generation", web.url("model.gguf?utm_source=x#frag")));
    install(scene, installation("a2", "image-generation", web.url("model.gguf")));
    install(scene, installation("b", "image-generation", web.url("two%20words.safetensors"), {{"modelType", "diffusion"}, {"explicitContent", true},
        {"recommendedOptions", ImageOptions}, {"companionUrls", {{"vae", web.url("v.safetensors")}, {"llm", web.url("l.gguf")}}}}));
    install(scene, installation("c", "image-generation", web.url("c.gguf"), {{"companionUrl", web.url("cv.safetensors")}}));
    install(scene, installation("d", "llm-chat", web.url("chat.gguf"), {{"mmprojModelId", "companion:mm.gguf"}, {"recommendedOptions", LlmOptions}}));
    install(scene, installation("e", "upscaler", web.url("up.pth")));
    install(scene, installation("f", "animation", web.url("wan.gguf"), {{"recommendedOptions", {{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:t5.gguf"}, {"steps", 6}}},
        {"companionUrls", {{"high-noise", web.url("high.gguf")}, {"lora-low-noise", web.url("low.safetensors")}, {"lora-high-noise", web.url("hi.safetensors")}}}}));
    scene.storage();
    list(scene);
    // Files added to an installed model.
    install(scene, installation("g", "image-generation", "", {{"id", "image-generation:model.gguf"}, {"companionUrls", {{"vae", web.url("late.safetensors")}}}}));
    install(scene, installation("h", "image-generation", "", {{"id", "image-generation:model.gguf"}, {"companionUrls", {{"vae", web.url("late.safetensors")}}}}));
    install(scene, installation("i", "image-generation", "", {{"id", "image-generation:model.gguf"}, {"companionUrls", {{"llm", web.url("missing.gguf")}}}}));
    install(scene, installation("j", "image-generation", "", {{"id", "image-generation:none.gguf"}, {"companionUrls", {{"llm", web.url("x.gguf")}}}}));
    install(scene, installation("k", "image-generation", "", {{"id", "image-generation:model.gguf"}}));
    removeCompanion(scene, "image-generation:model.gguf", "vae");
    removeCompanion(scene, "image-generation:model.gguf", "vae");
    removeCompanion(scene, "image-generation:none.gguf", "vae");
    removeCompanion(scene, "animation:wan.gguf", "lora-low-noise");
    removeCompanion(scene, "animation:wan.gguf", "high-noise");
    install(scene, installation("l", "animation", "", {{"id", "animation:wan.gguf"}, {"companionUrls", {{"high-noise", web.url("high2.gguf")}}}}));
    scene.storage();
    for (const auto *id : {"companion:vae.safetensors", "companion:mm.gguf", "companion:style.safetensors", "image-generation:two words.safetensors", "animation:wan.gguf",
                           "companion:vae.safetensors", "llm-chat:chat.gguf", "companion:mm.gguf", "upscaler:up.pth", "nothing", "image-generation:none.gguf", ""})
        remove(scene, id);
    scene.storage();
}

SCENARIO(refused_installations_change_nothing, "sd-cli")
{
    HttpFixture web;
    scene.daemon.addModel("kept.gguf");
    scene.daemon.addModel("companion/vae.safetensors");
    scene.daemon.describe("companion", {{"vae.safetensors", {{"recommendedOptions", {{"subtype", "vae"}}}}}});
    scene.start();
    const auto url = web.url("new.gguf");
    for (const auto &more : std::vector<Json>{
             {{"url", ""}}, {{"url", "ftp://x/y.gguf"}}, {{"url", "relative.gguf"}}, {{"url", web.url("notes.txt")}}, {{"url", web.url("")}}, {{"url", web.url("missing.gguf")}},
             {{"url", "http://127.0.0.1:1/x.gguf"}}, {{"url", web.url("moved.gguf")}}, {{"url", 3}}, {{"url", "file:///nonexistent/x.gguf"}}, {{"url", web.url("..%2Fx.gguf")}},
             {{"category", "video"}}, {{"category", "text-encoder"}}, {{"category", nullptr}}, {{"installId", ""}}, {{"installId", 3}}, {{"displayName", ""}}, {{"displayName", 5}}, {{"displayName", nullptr}},
             {{"modelType", "lora"}}, {{"modelType", 3}}, {{"explicitContent", 1}}, {{"mmprojModelId", 4}}, {{"mmprojModelId", "companion:none"}}, {{"companionUrls", 3}},
             {{"companionUrls", {{"unknown", web.url("a.gguf")}}}}, {{"companionUrls", {{"vae", ""}}}}, {{"companionUrls", {{"vae", web.url("missing.safetensors")}}}}, {{"companionUrls", {{"vae", web.url("a.txt")}}}},
             {{"companionUrls", {{"vae", web.url("same.gguf")}, {"llm", web.url("same.gguf")}}}}, {{"companionUrls", {{"high-noise", web.url("a.gguf")}}}}, {{"companionUrl", 3}}, {{"companionUrl", "x"}}, {{"recommendedOptions", 3}}, {{"recommendedOptions", Json::object()}}, {{"recommendedOptions", with(ImageOptions, {{"steps", 0}})}},
             {{"id", 3}}, {{"id", "image-generation:kept.gguf"}}, {{"id", "nonsense"}}, {{"url", web.url("kept.gguf")}}, {{"url", web.url("KEPT.gguf")}},
             {{"category", "llm-chat"}, {"companionUrls", {{"vae", web.url("v.safetensors")}}}}, {{"category", "llm-chat"}, {"recommendedOptions", with(LlmOptions, {{"defaultPromptEnhancer", true}, {"defaultImageDescriber", true}})}, {"url", web.url("missing.gguf")}},
             {{"category", "upscaler"}, {"explicitContent", true}}, {{"category", "companion"}, {"recommendedOptions", {{"subtype", "x"}}}}, {{"category", "companion"}, {"recommendedOptions", {{"subtype", "lora"}}}, {"url", web.url("a,b.safetensors")}},
             {{"category", "animation"}}, {{"category", "animation"}, {"recommendedOptions", {{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:none"}}}},
             {{"category", "animation"}, {"modelType", "checkpoint"}}})
        install(scene, installation("x", "image-generation", url, more));
    scene.storage();
    // One installation at a time, which only its own client cancels.
    scene.ask(installation("slow", "image-generation", web.url("slow.gguf")), "models.install.accepted");
    scene.ask(installation("slow", "image-generation", url), "models.install.accepted");
    scene.ask(installation("next", "image-generation", url), "models.install.accepted");
    auto other = scene.other();
    other->send({{"type", "models.install.cancel"}, {"installId", "slow"}});
    other->waitFor("error");
    scene.observe("another client cannot cancel it", *other);
    scene.ask({{"type", "models.install.cancel"}, {"installId", "none"}}, "models.install.canceled");
    scene.ask({{"type", "models.install.cancel"}, {"installId", "slow"}}, "models.install.canceled");
    scene.client().send(installation("half", "image-generation", url, {{"companionUrls", {{"vae", web.url("slow.safetensors")}}}}));
    scene.client().waitFor("the companion's download", [](const Json &message) { return json::member(message, "fileRole") == Json("vae"); });
    remove(scene, "image-generation:new.gguf");
    scene.ask({{"type", "models.install.cancel"}, {"installId", "half"}}, "models.install.canceled");
    other->send(installation("theirs", "image-generation", web.url("slow.gguf")));
    other->waitFor("models.install.accepted");
    other->drop();
    scene.note("free again", eventually([&] {
        scene.client().send(installation("mine", "image-generation", web.url("late.gguf")));
        const auto reply = scene.client().waitFor("an answer", [](const Json &m) { const auto t = json::toString(json::member(m, "type")); return t == "error" || t == "models.install.accepted"; });
        return json::toString(json::member(reply, "type")) == "models.install.accepted";
    }));
    scene.client().waitFor("models.install.completed");
    scene.storage();
}

SCENARIO(local_files_are_copied, "sd-cli")
{
    scene.start();
    const auto source = scene.daemon.root() / "source";
    files::makeDirectories(source);
    for (const auto *name : {"local model.gguf", "vae.safetensors", "bad.txt", "empty.gguf"}) files::write(source / name, *name == 'e' ? "" : "local weights");
    std::error_code error;
    std::filesystem::create_symlink(source / "local model.gguf", source / "link.gguf", error);
    files::makeDirectories(source / "directory.gguf");
    const auto path = [&](const char *name) { return files::toUtf8(source / name); };
    const auto url = [&](const std::string &name) { return "file://" + files::toUtf8(source) + "/" + name; };
    install(scene, installation("url", "image-generation", url("local%20model.gguf"), {{"companionUrls", {{"vae", url("vae.safetensors")}}}}));
    install(scene, installation("again", "image-generation", url("local%20model.gguf")));
    install(scene, installation("path", "llm-chat", path("local model.gguf")));
    for (const auto *name : {"bad.txt", "empty.gguf", "link.gguf", "directory.gguf", "none.gguf"}) install(scene, installation(name, "upscaler", url(name)));
    scene.note("sources", {files::read(source / "local model.gguf").value_or(""), files::read(source / "vae.safetensors").value_or("")});
    scene.storage();
}

SCENARIO(split_storage, "sd-cli")
{
    HttpFixture web;
    const auto weights = scene.daemon.root() / "weights";
    const auto config = scene.daemon.root() / "config";
    scene.daemon.arguments = {"--models-dir", files::toUtf8(weights), "--config-dir=" + files::toUtf8(config)};
    scene.start();
    const auto tree = [&] {
        Json found = Json::object();
        std::error_code error;
        for (const auto &root : {weights, config})
            for (const auto &entry : std::filesystem::recursive_directory_iterator(root, error)) {
                const auto bytes = entry.is_regular_file() ? files::read(entry.path()).value_or("") : "directory";
                found[files::toUtf8(entry.path().lexically_relative(scene.daemon.root()))] = json::parse(bytes).value_or(bytes);
            }
        scene.note("files", found);
    };
    tree();
    install(scene, installation("vae", "companion", web.url("vae.safetensors"), {{"recommendedOptions", {{"subtype", "vae"}}}}));
    install(scene, installation("a", "image-generation", web.url("a.gguf"), {{"companionUrls", {{"vae", web.url("v.safetensors")}}}}));
    install(scene, installation("c", "llm-chat", web.url("c.gguf")));
    install(scene, installation("u", "upscaler", web.url("u.pth")));
    tree();
    list(scene);
    configure(scene, "image-generation:a.gguf", with(ImageOptions, {{"vaeModelId", "companion:vae.safetensors"}}));
    auto routing = scene.ask({{"type", "model-routing.get"}}, "model-routing.get.completed")["routing"];
    scene.ask({{"type", "model-routing.configure"}, {"routing", routing}}, "model-routing.configure.completed");
    remove(scene, "companion:vae.safetensors");
    removeCompanion(scene, "image-generation:a.gguf", "vae");
    scene.start();
    list(scene);
    remove(scene, "image-generation:a.gguf");
    tree();
}

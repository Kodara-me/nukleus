#include "Scene.h"

using namespace nukleus;
using namespace nukleus::test;

namespace
{
const std::string Png("\x89PNG\r\n\x1a\npixels", 14);
const std::string Jpeg("\xff\xd8\xff\xe0pixels", 10);

Json training(const std::string &name, const Json &settings = {{"seed", 42}})
{
    return {{"baseModelId", "image-generation:wai.safetensors"}, {"outputName", name}, {"captions", {"first é", "second"}}, {"settings", settings}};
}

void prepare(TestDaemon &daemon)
{
    for (const auto *path : {"wai.safetensors", "diffusion.safetensors", "model.gguf", "llm/chat.gguf", "companion/style.v2.gguf"}) daemon.addModel(path);
    daemon.describe("", {{"diffusion.safetensors", {{"modelType", "diffusion"}}}});
    daemon.describe("companion", {{"style.v2.gguf", {{"recommendedOptions", {{"subtype", "lora"}}}}}});
}

void control(TestDaemon &daemon, const std::string &lines) { files::write(daemon.trainer() / "control.txt", lines); }

// What the trainer was given.
void record(Scene &scene, const std::string &name)
{
    auto run = json::parse(files::read(scene.daemon.trainer() / ("record-" + name + ".json")).value_or("{}")).value();
    run.erase("pid");
    scene.note("training run of " + name, run);
}

void folders(Scene &scene)
{
    std::error_code error;
    scene.note("training folders", std::filesystem::is_empty(scene.daemon.root() / "data/nukleus/training", error));
}
} // namespace

SCENARIO(training_checks_the_request, "trainer")
{
    prepare(scene.daemon);
    scene.start();
    const auto base = training("mine");
    Json many = Json::array();
    for (int i = 0; i < 65; ++i) many.push_back("x");
    scene.variations("lora.train", base, {{"baseModelId", ""}, {"baseModelId", 3}, {"baseModelId", "image-generation:none"}, {"baseModelId", "image-generation:diffusion.safetensors"}, {"baseModelId", "image-generation:model.gguf"}, {"baseModelId", "llm-chat:chat.gguf"},
        {"outputName", ""}, {"outputName", "a b"}, {"outputName", "é"}, {"outputName", "../x"}, {"outputName", std::string(65, 'a')}, {"outputName", 3}, {"outputName", "STYLE"}, {"outputName", "style"}, {"captions", Json::array()}, {"captions", "x"}, {"captions", {" "}}, {"captions", {3}}, {"captions", many},
        {"captions", {std::string(1001, 'x')}}, {"captions", {std::string("\xc3\xa9") + std::string(998, 'x')}}, {"settings", 3}, {"settings", nullptr}, {"extra", 1}});
    for (const auto &settings : std::vector<Json>{{{"networkDim", 0}}, {{"networkDim", 129}}, {{"networkDim", 8.5}}, {{"networkAlpha", 0}}, {{"networkAlpha", 129}}, {{"maxTrainSteps", 0}}, {{"maxTrainSteps", 20001}}, {{"learningRate", 0}}, {{"learningRate", 0.02}}, {{"resolution", 1000}}, {{"resolution", 448}},
             {{"seed", -2}}, {{"trainTextEncoder", 1}}, {{"other", 1}}})
        scene.job("lora.train", "settings " + json::dump(settings), training("mine", settings));
    scene.job("lora.train", "gif", base, {"GIF89a"});
    scene.job("lora.train", "second-gif", base, {Png, "GIF89a"});
    scene.job("lora.train", "empty", base, {Png, ""});
    folders(scene);
}

SCENARIO(training_runs_and_installs, "trainer")
{
    prepare(scene.daemon);
    scene.start();
    scene.job("lora.train", "one", training("mine", {{"seed", 42}, {"maxTrainSteps", 2}}), {Png, Jpeg});
    record(scene, "mine");
    folders(scene);
    scene.job("lora.train", "again", training("MINE"), {Png, Jpeg});
    scene.job("lora.train", "two", training("other", {{"seed", 7}, {"networkDim", 32}, {"networkAlpha", 1.5}, {"learningRate", 0.00005}, {"resolution", 768}, {"maxTrainSteps", 10}, {"trainTextEncoder", true}}), {Jpeg, Png});
    record(scene, "other");
    scene.ask({{"type", "models.list"}}, "models.list.result");
    scene.storage();
    scene.ask({{"type", "models.delete"}, {"id", "companion:mine.safetensors"}}, "models.delete.completed");
    scene.job("lora.train", "three", training("mine", {{"seed", 1}, {"maxTrainSteps", 2}}), {Png, Jpeg});
}

SCENARIO(training_failures, "trainer")
{
    prepare(scene.daemon);
    scene.start();
    int number = 0;
    for (const auto *lines : {"exit=3\nerror=CUDA out of memory\n", "output=no\n", "output=directory\n", "exit=1\noutput=yes\n", "progress=\nexit=2\n"}) {
        control(scene.daemon, lines);
        scene.job("lora.train", "failure-" + std::to_string(++number), training("mine", {{"seed", 1}, {"maxTrainSteps", 2}}), {Png, Jpeg});
        folders(scene);
    }
    control(scene.daemon, "");
    // A file under the name of the LoRA, unknown to the catalogue, appears during the job.
    control(scene.daemon, "hold=start\n");
    scene.submit("lora.train", "taken", training("taken", {{"seed", 1}, {"maxTrainSteps", 2}}), "running", {Png, Jpeg});
    eventually([&] { return files::exists(scene.daemon.trainer() / "started-taken"); });
    scene.daemon.addModel("companion/Taken.gguf", "installed meanwhile");
    files::write(scene.daemon.trainer() / "release-taken", "");
    scene.end("taken");
    scene.storage();
}

SCENARIO(training_queue_and_cancellation, "trainer", "llama-server")
{
    prepare(scene.daemon);
    scene.start();
    scene.job("text.chat.load", "load", {{"modelId", "llm-chat:chat.gguf"}});
    const auto server = scene.daemon.toolProcess("llama-server");
    control(scene.daemon, "hold=yes\nchild=yes\n");
    auto leaving = scene.other();
    leaving->send({{"type", "submit"}, {"operation", "lora.train"}, {"jobId", "leaving"}, {"options", training("left")}});
    for (int i = 0; i < 2; ++i) { leaving->waitFor("upload-required"); leaving->sendBinary(Png); }
    leaving->waitFor("running");
    eventually([&] { return files::exists(scene.daemon.trainer() / "started-left"); });
    scene.require("the chat model left the memory", !processExists(server));
    scene.job("lora.train", "same-name", training("LEFT"));
    scene.ask({{"type", "models.delete"}, {"id", "image-generation:wai.safetensors"}}, "models.delete.completed");
    scene.submit("lora.train", "queued", training("queued", {{"seed", 1}, {"maxTrainSteps", 2}}), "queued", {Png, Jpeg});
    scene.job("lora.train", "same-queued-name", training("queued"));
    const auto child = files::read(scene.daemon.trainer() / "child-left.pid").value_or("");
    scene.require("a child runs", processExists(child));
    files::write(scene.daemon.trainer() / "control-queued.txt", "");
    leaving->drop();
    scene.end("queued");
    scene.require("the child is gone", eventually([&] { return !processExists(child); }));
    folders(scene);
    scene.submit("lora.train", "stopped", training("stopped"), "running", {Png, Jpeg});
    eventually([&] { return files::exists(scene.daemon.trainer() / "started-stopped"); });
    const auto last = files::read(scene.daemon.trainer() / "child-stopped.pid").value_or("");
    scene.require("stopped", scene.daemon.stop());
    scene.require("its child is gone", eventually([&] { return !processExists(last); }));
    scene.storage();
}

#include "Scene.h"

#include <boost/asio/ip/udp.hpp>

#include <algorithm>

using namespace nukleus;
using namespace nukleus::test;

namespace
{
const Json Image{{"modelId", "image-generation:model.gguf"}, {"prompt", "a cat"}, {"steps", 4}};

// What an unauthenticated connection receives for one message, and whether it is then closed.
Json firstReply(TestDaemon &daemon, const std::string &text)
{
    TestClient client(daemon.port());
    client.sendText(text);
    Json result{{"sent", text}, {"received", Json::array()}};
    result["received"].push_back(client.waitFor("an answer", [](const Json &) { return true; }));
    eventually([&] { return client.isClosed(); }, std::chrono::milliseconds(300));
    result["closed"] = client.isClosed();
    return result;
}
// This machine's address on its network, or nothing without one. Choosing a route sends nothing.
std::optional<boost::asio::ip::address> networkAddress()
{
    boost::asio::io_context context;
    boost::asio::ip::udp::socket socket(context);
    boost::system::error_code error;
    socket.connect({boost::asio::ip::make_address("192.0.2.1"), 9}, error);
    if (error) return std::nullopt;
    const auto address = socket.local_endpoint(error).address();
    return error || address.is_loopback() ? std::nullopt : std::optional(address);
}
} // namespace

SCENARIO(network_clients_need_the_token)
{
    const auto address = networkAddress();
    if (!address) return; // Nothing to check on a machine without a network.
    files::write(scene.daemon.root() / "token", " secret \n");
    scene.daemon.arguments = {"--listen", address->to_string(), "--token-file", files::toUtf8(scene.daemon.root() / "token")};
    scene.daemon.start();
    const auto answer = [&](const boost::asio::ip::address &through, const Json &token) {
        TestClient client(scene.daemon.port(), through);
        Json message{{"type", "authenticate"}, {"version", 3}};
        if (!token.is_null()) message["token"] = token;
        client.send(message);
        return json::toString(json::member(client.waitFor("an answer", [](const Json &) { return true; }), "type"));
    };
    scene.require("the token opens the service", answer(*address, "secret") == "authenticated");
    for (const auto &wrong : {Json(), Json(""), Json("other"), Json(3)}) scene.require("the network needs the token", answer(*address, wrong) == "error");
    scene.require("this machine needs none", answer(boost::asio::ip::address_v4::loopback(), nullptr) == "authenticated");
}

SCENARIO(handshake, "sd-cli")
{
    scene.start();
    for (const auto *text : {"{\"type\":\"authenticate\",\"version\":3}", "{\"type\":\"authenticate\",\"version\":3,\"token\":\"wrong\"}",
                             "{\"type\":\"authenticate\",\"version\":2}", "{\"type\":\"authenticate\",\"version\":\"3\"}",
                             "{\"type\":\"authenticate\",\"version\":3.0}", "{\"type\":\"authenticate\"}", "{\"type\":\"capabilities\"}",
                             "not json", "[]", "3", "", "{\"type\":", "{}"})
        scene.note("first message", firstReply(scene.daemon, text));
    auto &client = scene.client();
    for (const auto *text : {"not json", "[1]", "{}", "{\"type\":\"unknown\"}", "{\"type\":3}", "{\"type\":\"authenticate\",\"version\":3}",
                             "{\"type\":\"submit\"}", "{\"type\":\"submit\",\"operation\":\"image.generate\"}",
                             "{\"type\":\"submit\",\"operation\":\"image.generate\",\"jobId\":\"\"}",
                             "{\"type\":\"submit\",\"operation\":\"image.generate\",\"jobId\":7}",
                             "{\"type\":\"submit\",\"operation\":\"image.describe\",\"jobId\":\"a\"}",
                             "{\"type\":\"submit\",\"operation\":\"image.generate\",\"jobId\":\"a\"}",
                             "{\"type\":\"submit\",\"operation\":\"image.generate\",\"jobId\":\"a\",\"options\":[]}"}) {
        client.sendText(text);
        client.waitFor("error");
        scene.note("sent", text);
    }
    client.sendBinary("bytes");
    client.waitFor("error");
    scene.ask({{"type", "models.list"}}, "models.list.result");
}

SCENARIO(capabilities_follow_the_tools)
{
    const std::vector<std::vector<std::string>> sets{{}, {"ffmpeg"}, {"sd-cli"}, {"sd-cli", "ffmpeg"}, {"llama-server"}, {"llama-completion"},
                                                     {"llama-server", "llama-completion"}, {"trainer"},
                                                     {"sd-cli", "ffmpeg", "llama-server", "llama-completion", "trainer"}};
    for (const auto &tools : sets) {
        TestDaemon daemon(tools);
        daemon.start();
        scene.note(json::dump(tools), daemon.connect()->messages());
    }
    TestDaemon broken({"ffmpeg", "sd-cli", "trainer"});
    broken.plan("ffmpeg", {{"versionExit", 127}});
    files::write(broken.trainer() / "control.txt", "versionExit=1\n");
    broken.start();
    scene.note("broken tools", broken.connect()->messages());
    TestDaemon noScript({"trainer"});
    files::remove(noScript.trainer() / "sdxl_train_network.py");
    noScript.start();
    scene.note("trainer without its script", noScript.connect()->messages());
}

SCENARIO(refuses_to_start)
{
    const std::vector<std::vector<std::string>> lines{
        {"--port", "0"}, {"--port", "65536"}, {"--port", "x"}, {"--port", "-1"}, {"--port", ""}, {"--listen", "nowhere"}, {"--listen", ""}, {"--listen", "0.0.0.0"},
        {"--listen", "::"}, {"--listen", "192.0.2.1"}, {"--token-file", "/nonexistent/token"}, {"--models-dir", "/tmp/x"},
        {"--config-dir", "/tmp/x"}, {"--unknown"}, {"--port"}, {"--port=x"}, {"-p", "3"}, {"--token-file"}};
    for (const auto &line : lines) {
        TestDaemon daemon({});
        daemon.arguments = line;
        scene.note(json::dump(line), daemon.runToFailure());
    }
    TestDaemon lan({});
    files::write(lan.root() / "token", "secret\n");
    lan.arguments = {"--listen", "192.0.2.1", "--token-file", files::toUtf8(lan.root() / "token")};
    scene.note("an address that is not this machine's", lan.runToFailure());
    TestDaemon twice({});
    twice.start();
    TestDaemon second({});
    second.arguments = {"--port=" + std::to_string(twice.port())};
    scene.note("a port that is taken", second.runToFailure());
    TestDaemon blocked({});
    blocked.arguments = {"--models-dir", files::toUtf8(blocked.root() / "file/models"), "--config-dir", files::toUtf8(blocked.root() / "config")};
    files::write(blocked.root() / "file", "");
    scene.note("directories that cannot be created", blocked.runToFailure());
}

SCENARIO(queue_orders_jobs, "sd-cli")
{
    scene.daemon.addModel("model.gguf");
    scene.start();
    scene.daemon.plan("sd-cli", {{"hold", true}});
    scene.submit("image.generate", "first", Image);
    for (int i = 1; i <= 8; ++i) scene.submit("image.generate", "queued-" + std::to_string(i), Image, "queued");
    scene.job("image.generate", "too-many", Image);
    scene.job("image.generate", "first", Image);
    scene.job("image.generate", "queued-3", Image);
    auto other = scene.other();
    other->send({{"type", "submit"}, {"operation", "image.generate"}, {"jobId", "theirs"}, {"options", Image}});
    other->waitFor("error");
    scene.observe("another client meets the full queue", *other);
    scene.ask({{"type", "models.delete"}, {"id", "image-generation:model.gguf"}}, "models.delete.completed");
    scene.daemon.mark("sd-cli.release");
    scene.end("queued-8");
}

SCENARIO(queue_forgets_a_client_that_leaves, "sd-cli")
{
    scene.daemon.addModel("model.gguf");
    scene.start();
    scene.daemon.plan("sd-cli", {{"hold", true}, {"child", true}});
    auto leaving = scene.other();
    leaving->send({{"type", "submit"}, {"operation", "image.generate"}, {"jobId", "leaving"}, {"options", Image}});
    leaving->waitFor("running");
    leaving->send({{"type", "submit"}, {"operation", "image.generate"}, {"jobId", "leaving-too"}, {"options", Image}});
    leaving->waitFor("queued");
    scene.submit("image.generate", "staying", Image, "queued");
    eventually([&] { return files::exists(scene.daemon.tools() / "sd-cli.child"); });
    const auto tool = scene.daemon.toolProcess("sd-cli");
    const auto child = files::read(scene.daemon.tools() / "sd-cli.child").value_or("");
    scene.daemon.plan("sd-cli", Json::object());
    leaving->drop();
    scene.end("staying");
    scene.require("the tool is gone", eventually([&] { return !processExists(tool); }));
    scene.require("its child is gone", eventually([&] { return !processExists(child); }));
    scene.temporaryFiles();
}

SCENARIO(stopping_ends_the_running_job, "sd-cli")
{
    scene.daemon.addModel("model.gguf");
    for (const bool stubborn : {false, true}) {
        scene.start();
        scene.daemon.plan("sd-cli", {{"hold", true}, {"stubborn", stubborn}});
        files::remove(scene.daemon.tools() / "sd-cli.calls");
        scene.submit("image.generate", "running", Image);
        eventually([&] { return !scene.daemon.records("sd-cli.calls").empty(); });
        const auto tool = scene.daemon.toolProcess("sd-cli");
        scene.require("stopped", scene.daemon.stop());
        scene.require("the tool is gone", eventually([&] { return !processExists(tool); }));
        scene.temporaryFiles();
    }
}

SCENARIO(moves_the_storage_of_old_versions)
{
    const auto play = [&scene](const std::string &title, const std::function<void(const files::Path &)> &prepare) {
        TestDaemon daemon({});
        const auto data = daemon.root() / "data";
        files::removeTree(data);
        prepare(data);
        Json seen;
        try {
            daemon.start();
            seen["models"] = daemon.connect()->messages().size();
        } catch (const std::exception &) {
            seen["started"] = false;
        }
        std::vector<std::string> found;
        std::error_code error;
        for (const auto &entry : std::filesystem::recursive_directory_iterator(data, error)) found.push_back(files::toUtf8(entry.path().lexically_relative(data)));
        std::ranges::sort(found);
        seen["files"] = found;
        scene.note(title, seen);
    };
    const auto write = [](const files::Path &path) {
        files::makeDirectories(path.parent_path());
        files::write(path, "weights");
    };
    play("nothing", [](const files::Path &) {});
    for (const auto *old : {"kira-service/models/a.gguf", "kira-canvas/models/a.gguf", "kira-canvas/other/a.gguf"})
        play(old, [&](const files::Path &data) { write(data / old); });
    for (const auto *old : {"kira-service/models/a.gguf", "kira-canvas/models/a.gguf"})
        play(std::string(old) + " beside the current one", [&](const files::Path &data) {
            write(data / old);
            write(data / "nukleus/models/b.gguf");
        });
}

SCENARIO(training_leftovers_go_at_startup, "trainer")
{
    const auto training = scene.daemon.root() / "data/nukleus/training/old/dataset";
    files::makeDirectories(training);
    files::write(training / "000.png", "x");
    scene.daemon.addModel("companion/half.safetensors.training.part");
    scene.daemon.addModel("companion/.half.training.part");
    scene.daemon.addModel("companion/kept.safetensors");
    scene.start();
    scene.note("training folder", files::exists(scene.daemon.root() / "data/nukleus/training/old"));
    scene.storage();
}

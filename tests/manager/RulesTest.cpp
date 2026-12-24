#include "Check.h"
#include "Files.h"

#include <nukleus/protocol/ModelOptions.h>
#include <nukleus/protocol/ModelRouting.h>

#include "manager-client.h"
#include "manager-json.h"
#include "manager-rules.h"
#include "manager-settings.h"

#include <libsoup/soup.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>

// The manager has its own copy of the protocol, in C. These tests hold it to the service's, and to the messages
// recorded from version 0.6.0.
using namespace nukleus;

namespace
{
using ObjectPointer = std::unique_ptr<JsonObject, decltype(&json_object_unref)>;

ObjectPointer toObject(const Json &value) { return {manager_json_parse(value.dump().c_str(), -1), json_object_unref}; }

template<typename T>
std::unique_ptr<T, decltype(&g_object_unref)> owned(T *object) { return {object, g_object_unref}; }

std::string takeText(char *text)
{
    std::string copy = text ? text : "";
    g_free(text);
    return copy;
}

const std::vector<Json> &sampleValues()
{
    static const std::vector<Json> values{
        nullptr, true, false, -2000, -11, -1, 0, 1, 2, 10, 16, 17, 64, 72, 100, 101, 120, 200, 201, 255, 256, 1024, 1025, 4096, 4112, 1e30,
        -0.5, 0.5, 1.0, 1.5, 16.0, 99.9, "", " ", "a b", "a/b", "a\"b", "euler", "euler_a", "webm", "mp4", "mkv", "cpu", "cuda", "on", "off", "auto",
        "wan", "dbcache", "dynamic", "0", "1", "0,1,1", "0,1,", "2,1", "32", "32x32", "32x", "x32", "1.5x2", "1.", "k=v", "k=", "=v", "k=v,l=w:x",
        "k=v,", "1.0,0.5,-0.1", "1.0,,2", "cuda:0,cpu", "é", std::string(256, 'a'), std::string(257, 'a'), Json::array(), {1, 2, 3}, {1, 256},
        {1.5}, {"1"}, std::vector<int>(64, 1), std::vector<int>(65, 1), Json::object(), {{"lowNoise", 1}}, {{"lowNoise", 11}},
        {{"highNoise", -0.5}, {"lowNoise", 0.8}}, {{"other", 1}}, {{"lowNoise", "1"}}};
    return values;
}
} // namespace

TEST(animation_options_are_those_of_the_service)
{
    CHECK_EQUAL(std::size_t(manager_animation_option_count), animationOptions().size());
    for (const auto &option : animationOptions()) {
        const auto *mine = manager_animation_option_find(option.key.c_str());
        CHECK(mine);
        if (!mine) continue;
        CHECK_EQUAL(std::string(mine->group), option.group);
        CHECK_EQUAL(std::string(mine->flag ? mine->flag : ""), option.flag);
        for (const auto &value : sampleValues()) {
            const auto holder = toObject({{"value", value}});
            const bool accepted = manager_animation_option_accepts(mine, json_object_get_member(holder.get(), "value"));
            CHECK_EQUAL(option.key + " " + value.dump() + (accepted ? " yes" : " no"),
                        option.key + " " + value.dump() + (validateAnimationParameters({{option.key, value}}) ? " yes" : " no"));
        }
    }
}

TEST(animation_values_keep_their_text)
{
    const std::vector<std::tuple<std::string, std::string, Json>> cases{
        {"width", "832", 832}, {"cfgScale", "3.5", 3.5}, {"cfgScale", "3,5", "3,5"}, {"skipLayers", "7,8,9", {7, 8, 9}},
        {"skipLayers", "7,x", "7,x"}, {"maxVram", "12", 12}, {"maxVram", "auto", "auto"}, {"sampler", "euler", "euler"},
        {"sigmas", "1.0,0.5", "1.0,0.5"}, {"scmMask", "1", "1"}, {"width", "nan", "nan"}, {"width", "0x10", "0x10"}};
    for (const auto &[key, text, expected] : cases) {
        const auto *option = manager_animation_option_find(key.c_str());
        auto *node = manager_animation_option_read(option, text.c_str());
        const auto holder = ObjectPointer(json_object_new(), json_object_unref);
        json_object_set_member(holder.get(), "value", node);
        CHECK_EQUAL(Json::parse(takeText(manager_json_print(holder.get())))["value"].dump(), expected.dump());
        if (expected.is_number() || expected.is_array()) CHECK_EQUAL(takeText(manager_animation_option_write(option, node)), text);
    }
}

TEST(default_options_are_those_of_the_service)
{
    for (const auto *category : {"image-generation", "llm-chat", "animation", "companion", "upscaler"}) {
        const auto mine = ObjectPointer(manager_default_options(category), json_object_unref);
        CHECK_EQUAL(Json::parse(takeText(manager_json_print(mine.get()))).dump(), defaultModelOptions(category).dump());
        char *problem = nullptr;
        const bool complete = std::string(category) != "animation";
        CHECK_EQUAL(manager_validate_options(category, mine.get(), &problem) != FALSE, complete);
        CHECK_EQUAL(takeText(problem).empty(), complete);
    }
    StringList samplers, schedulers;
    for (auto *name = manager_samplers; *name; ++name) samplers.emplace_back(*name);
    for (auto *name = manager_schedulers; *name; ++name) schedulers.emplace_back(*name);
    CHECK(samplers == modelSamplers());
    CHECK(schedulers == modelSchedulers());
}

TEST(what_the_form_refuses_the_service_refuses)
{
    const std::vector<std::pair<std::string, Json>> changes{
        {"image-generation", {{"canEdit", false}, {"canGenerate", false}}}, {"image-generation", {{"canEdit", false}}},
        {"llm-chat", {{"contextLength", 512}}}, {"llm-chat", {{"contextLength", 1024}}},
        {"animation", {{"vaeModelId", "companion:v"}}}, {"animation", {{"vaeModelId", "companion:v"}, {"textEncoderModelId", "companion:t"}}},
        {"animation", {{"vaeModelId", "companion:v"}, {"textEncoderModelId", "companion:t"}, {"fps", 500}}}};
    for (const auto &[category, change] : changes) {
        auto options = defaultModelOptions(category);
        options.update(change);
        char *problem = nullptr;
        CHECK_EQUAL(category + change.dump() + (manager_validate_options(category.c_str(), toObject(options).get(), &problem) ? "yes" : "no"),
                    category + change.dump() + (validateModelOptions(category, options) ? "yes" : "no"));
        g_free(problem);
    }
}

TEST(presets_are_checked_like_the_service_does)
{
    const auto accepts = [](const Json &routing) {
        char *problem = nullptr;
        const bool valid = manager_validate_routing(toObject(routing).get(), &problem);
        CHECK_EQUAL(takeText(problem).empty(), valid);
        return valid;
    };
    const auto starter = modelRoutingToJson(starterModelRouting());
    CHECK(accepts(starter));
    for (const Json &change : {Json{{"name", " "}}, Json{{"nameFr", std::string(257, 'a')}}, Json{{"positivePrefix", std::string(65537, 'a')}},
                               Json{{"name", std::string(256, 'a')}}, Json{{"negativePrefix", std::string(65536, 'a')}}}) {
        auto routing = starter;
        routing["presets"][0].update(change);
        CHECK_EQUAL(accepts(routing), modelRoutingFromJson(routing).has_value());
    }
    auto routing = starter;
    routing["presets"] = Json::array();
    CHECK(!accepts(routing));
    for (int i = 0; i < 17; ++i) {
        auto preset = starter["presets"][0];
        preset["id"] = "p" + std::to_string(i);
        routing["presets"].push_back(preset);
        CHECK_EQUAL(accepts(routing), modelRoutingFromJson(routing).has_value());
    }
}

TEST(sources_and_hosts_are_checked)
{
    files::TemporaryDirectory directory;
    const auto file = directory.path() / "a model é.gguf";
    files::write(file, "weights");
    const auto uri = takeText(g_filename_to_uri(file.string().c_str(), nullptr, nullptr));
    for (const auto &source : {std::string("https://example.test/a.gguf"), std::string("https://example.test/a.gguf?download=true"), uri})
        CHECK(manager_is_source(source.c_str()));
    for (const auto &source : {std::string("http://example.test/a.gguf"), std::string("https://example.test/"), std::string("https://example.test"),
                               std::string("https://u:p@example.test/a.gguf"), std::string("https://example.test/a.gguf#x"), std::string("a.gguf"),
                               std::string(""), uri + "x", "file://" + directory.path().string(), std::string("ftp://example.test/a")})
        CHECK(!manager_is_source(source.c_str()));
    for (const auto *host : {"localhost", "127.0.0.1", "192.168.1.20"}) CHECK(manager_is_host(host));
    for (const auto *host : {"", "ws://127.0.0.1", "127.0.0.1:9384", "::1", "example.test", "999.1.1.1", "192.168.1"}) CHECK(!manager_is_host(host));
}

TEST(old_settings_are_read_and_only_the_key_is_removed)
{
    files::TemporaryDirectory directory;
    const auto old = directory.path() / "Nukleus/Nukleus Manager.conf";
    const auto older = directory.path() / "Kira Service/Kira Service Manager.conf";
    std::filesystem::create_directories(old.parent_path().string());
    std::filesystem::create_directories(older.parent_path().string());
    const std::string geometry = "[MainWindow]\nGeometry=@ByteArray(\\x1\\xd9\\0)\n\n";
    files::write(old, geometry + "[Service]\nHost=192.168.1.20\nToken=\"a;b\\\"c\\\\d\\xe9,=\"\n");
    files::write(older, "[Service]\nHost=192.168.1.20\nToken=older\n");
    {
        const auto settings = owned(manager_settings_new(directory.path().string().c_str()));
        CHECK_EQUAL(std::string(manager_settings_get_host(settings.get())), "192.168.1.20");
        CHECK_EQUAL(std::string(manager_settings_get_old_key(settings.get())), "a;b\"c\\dé,=");
        CHECK(!manager_settings_get_key_saved(settings.get()));
        manager_settings_set_connection(settings.get(), "192.168.1.20", TRUE);
        manager_settings_forget_old_key(settings.get());
        manager_settings_set_window(settings.get(), 800, 600, TRUE);
    }
    CHECK_EQUAL(files::read(old).value(), geometry + "[Service]\nHost=192.168.1.20\n");
    CHECK_EQUAL(files::read(older).value(), "[Service]\nHost=192.168.1.20\n");
    const auto settings = owned(manager_settings_new(directory.path().string().c_str()));
    int width = 0, height = 0;
    gboolean maximized = FALSE;
    manager_settings_get_window(settings.get(), &width, &height, &maximized);
    CHECK(width == 800 && height == 600 && maximized);
    CHECK(manager_settings_get_key_saved(settings.get()));
    CHECK(!manager_settings_get_old_key(settings.get()));
}

// Every message the service of version 0.6.0 sent in the recorded scenarios, through a WebSocket.
TEST(messages_of_the_previous_version_are_understood)
{
    std::vector<Json> messages;
    for (const auto &entry : std::filesystem::directory_iterator(NUKLEUS_PROTOCOL_RECORDS))
        for (const auto &step : Json::parse(files::read(entry.path().string()).value()))
            for (const auto &message : step.value("received", Json::array()))
                if (message.is_object() && message.contains("type")) messages.push_back(message);
    CHECK(messages.size() > 200);

    struct Replay
    {
        std::vector<Json> *messages;
        SoupWebsocketConnection *socket = nullptr;
    } replay{&messages};
    const auto server = owned(soup_server_new(nullptr, nullptr));
    CHECK(soup_server_listen_local(server.get(), 0, SOUP_SERVER_LISTEN_IPV4_ONLY, nullptr));
    soup_server_add_websocket_handler(
        server.get(), "/", nullptr, nullptr,
        +[](SoupServer *, SoupServerMessage *, const char *, SoupWebsocketConnection *socket, gpointer data) {
            static_cast<Replay *>(data)->socket = SOUP_WEBSOCKET_CONNECTION(g_object_ref(socket));
        },
        &replay, nullptr);
    auto *uris = soup_server_get_uris(server.get());
    const auto port = static_cast<guint16>(g_uri_get_port(static_cast<GUri *>(uris->data)));
    g_slist_free_full(uris, reinterpret_cast<GDestroyNotify>(g_uri_unref));

    const auto client = owned(manager_client_new());
    int lists = 0;
    g_signal_connect(client.get(), "models-changed", G_CALLBACK(+[](ManagerClient *, int *count) { ++*count; }), &lists);
    manager_client_set_port(client.get(), port, 60000);
    manager_client_connect(client.get());
    const auto iterateUntil = [](const auto &done) {
        for (const auto end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC; !done() && g_get_monotonic_time() < end;)
            if (!g_main_context_iteration(nullptr, FALSE)) g_usleep(1000);
        return done();
    };
    CHECK(iterateUntil([&] { return replay.socket != nullptr; }));
    soup_websocket_connection_send_text(replay.socket, R"({"type":"authenticated"})");
    CHECK(iterateUntil([&] { return manager_client_is_connected(client.get()); }));

    int expectedLists = 0;
    for (const auto &message : messages) {
        soup_websocket_connection_send_text(replay.socket, message.dump().c_str());
        if (message["type"] != "models.list.result") continue;
        ++expectedLists;
        CHECK(iterateUntil([&] { return lists == expectedLists; }));
        for (const auto &category : message["categories"]) {
            auto *models = manager_client_get_models(client.get(), category["category"].get<std::string>().c_str());
            CHECK(models);
            CHECK_EQUAL(std::size_t(models ? json_array_get_length(models) : 0), category["models"].size());
            for (const auto &model : category["models"]) {
                auto *found = manager_client_find_model(client.get(), model["id"].get<std::string>().c_str());
                CHECK(found && manager_json_objects_equal(found, toObject(model).get()));
            }
        }
    }
    CHECK(expectedLists > 0);
    CHECK(manager_client_is_connected(client.get()));
    g_object_unref(replay.socket);
}

int main() { return nukleus::test::runUnitTests(); }

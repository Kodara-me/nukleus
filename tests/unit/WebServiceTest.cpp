#include "Check.h"
#include "TestDaemon.h"
#include "WebService.h"

#include <boost/asio/connect.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>

#include <future>
#include <png.h>

// The web interface's API (R9): against the real nukleusd with fake tools, or a server that only plays a refusal.
using namespace nukleus;
using namespace nukleus::test;
using namespace nukleus::web;
using boost::asio::ip::tcp;

namespace
{
// Runs what is tested on a thread of its own, as in the program; ask() reads its state from there.
template<typename Tested>
class Running
{
public:
    template<typename... Arguments>
    explicit Running(Arguments &&...arguments) : tested(context, std::forward<Arguments>(arguments)...) {}
    ~Running()
    {
        context.stop();
        if (m_thread.joinable()) m_thread.join();
    }
    void run() { m_thread = std::thread([this] { const auto work = boost::asio::make_work_guard(context); context.run(); }); }
    template<typename Question>
    auto ask(Question question)
    {
        std::promise<decltype(question(tested))> answer;
        boost::asio::post(context, [&] { answer.set_value(question(tested)); });
        return answer.get_future().get();
    }

    boost::asio::io_context context;
    Tested tested;

private:
    std::thread m_thread;
};

struct Reply
{
    int status = 0;
    std::string head;
    std::string body;
};

class Browser
{
public:
    explicit Browser(std::uint16_t port, int receiveBuffer = 0) : m_socket(m_context)
    {
        m_socket.open(tcp::v4());
        if (receiveBuffer) m_socket.set_option(boost::asio::socket_base::receive_buffer_size(receiveBuffer));
        m_socket.connect({boost::asio::ip::address_v4::loopback(), port});
    }
    void write(const std::string &bytes)
    {
        boost::system::error_code refusedEarly;
        boost::asio::write(m_socket, boost::asio::buffer(bytes), refusedEarly);
    }
    // Reads until the server closes.
    Reply read()
    {
        std::string bytes;
        boost::system::error_code end;
        boost::asio::read(m_socket, boost::asio::dynamic_buffer(bytes), end);
        const auto split = bytes.find("\r\n\r\n");
        if (split == std::string::npos) return {};
        return {std::stoi(bytes.substr(9, 3)), bytes.substr(0, split), bytes.substr(split + 4)};
    }

private:
    boost::asio::io_context m_context;
    tcp::socket m_socket;
};

std::string request(const std::string &method, const std::string &path, std::uint16_t port, const std::string &headers = {}, const std::string &body = {})
{
    return method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n" + headers + "\r\n" + body;
}

Reply talk(std::uint16_t port, const std::string &bytes)
{
    Browser browser(port);
    browser.write(bytes);
    return browser.read();
}

Reply get(std::uint16_t port, const std::string &path) { return talk(port, request("GET", path, port)); }
Json jsonAt(std::uint16_t port, const std::string &path) { return json::parse(get(port, path).body).value_or(Json()); }

using Fields = std::vector<std::pair<std::string, std::string>>;

// A form; a field named "image:photo.png" is a file.
Reply postJob(std::uint16_t port, const Fields &fields)
{
    std::string body;
    for (const auto &[name, value] : fields) {
        const auto colon = name.find(':');
        body += "--XB\r\nContent-Disposition: form-data; name=\"" + name.substr(0, colon) + "\"";
        if (colon != std::string::npos) body += "; filename=\"" + name.substr(colon + 1) + "\"";
        body += "\r\n\r\n" + value + "\r\n";
    }
    body += "--XB--\r\n";
    return talk(port, request("POST", "/api/jobs", port, "Content-Type: multipart/form-data; boundary=XB\r\nContent-Length: " + std::to_string(body.size()) + "\r\n", body));
}

std::string errorOf(const Reply &reply) { return json::toString(json::member(json::parse(reply.body).value_or(Json()), "error")); }

// A PNG whose left half is red and right half blue.
std::string picture(int width, int height)
{
    std::vector<std::uint8_t> pixels;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) pixels.insert(pixels.end(), {std::uint8_t(x * 2 < width ? 255 : 0), 0, std::uint8_t(x * 2 < width ? 0 : 255)});
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = static_cast<png_uint_32>(width);
    image.height = static_cast<png_uint_32>(height);
    image.format = PNG_FORMAT_RGB;
    png_alloc_size_t size = PNG_IMAGE_PNG_SIZE_MAX(image);
    std::string encoded(size, '\0');
    png_image_write_to_memory(&image, encoded.data(), &size, 0, pixels.data(), 0, nullptr);
    encoded.resize(size);
    return encoded;
}

WebConfig testConfig(std::uint16_t backendPort)
{
    WebConfig config;
    config.port = 0;
    config.backendPort = backendPort;
    config.reconnectInterval = std::chrono::milliseconds(50);
    return config;
}

// The web service in front of a nukleusd with one image model, one small one and one that only edits.
struct Rig
{
    Rig() : daemon({"sd-cli"})
    {
        daemon.addModel("plain.safetensors");
        daemon.addModel("small.safetensors");
        daemon.addModel("editor.safetensors");
        daemon.describe("", {{"plain.safetensors", {{"displayName", "Plain"}}},
                             {"small.safetensors", {{"recommendedOptions", {{"width", 512}, {"height", 512}, {"steps", 9}}}}},
                             {"editor.safetensors", {{"recommendedOptions", {{"canGenerate", false}}}}}});
        daemon.start();
        web.emplace(testConfig(daemon.port()));
        std::string error;
        CHECK(web->tested.start(&error));
        port = web->tested.server().port();
        web->run();
        CHECK(waitForState("available"));
    }
    bool waitForState(const std::string &state)
    {
        return eventually([&] { return json::toString(json::member(jsonAt(port, "/api/status"), "state")) == state; });
    }
    Json finished(const std::string &id)
    {
        Json job;
        eventually([&] {
            job = jsonAt(port, "/api/jobs/" + id);
            const auto state = json::toString(json::member(job, "state"));
            return state != "queued" && state != "running";
        });
        return job;
    }
    std::string submit(const Fields &fields)
    {
        const auto reply = postJob(port, fields);
        CHECK_EQUAL(reply.status, 200);
        return json::toString(json::member(json::parse(reply.body).value_or(Json()), "id"));
    }

    TestDaemon daemon;
    std::optional<Running<WebService>> web;
    std::uint16_t port = 0;
};

HttpServerOptions serverOptions()
{
    HttpServerOptions options;
    options.hostName = "atlas.home.lan";
    return options;
}

void answerOk(const HttpRequest &, const HttpResponder &respond) { respond({200, "text/plain", "ok", {}}); }

struct ServerRig : Running<HttpServer>
{
    explicit ServerRig(HttpServerOptions options = serverOptions(), HttpHandler handler = answerOk) : Running(std::move(options), std::move(handler))
    {
        std::string error;
        CHECK(tested.listen(&error));
        port = tested.port();
        run();
    }
    bool settles(int connections) { return eventually([&] { return ask([](const HttpServer &server) { return server.openConnections(); }) == connections; }); }
    bool receives(int bodies) { return eventually([&] { return ask([](const HttpServer &server) { return server.bodiesInFlight(); }) == bodies; }); }
    int status(const std::string &bytes) const { return talk(port, bytes).status; }

    std::uint16_t port = 0;
};
} // namespace

TEST(only_private_sources_are_answered)
{
    for (const char *allowed : {"127.0.0.1", "::1", "10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.2", "169.254.3.4", "::ffff:192.168.1.2"})
        CHECK_EQUAL(std::string(allowed) + (isAllowedSource(boost::asio::ip::make_address(allowed)) ? "" : " refused"), allowed);
    for (const char *refused : {"8.8.8.8", "172.15.0.1", "172.32.0.1", "192.169.0.1", "11.0.0.1", "100.64.0.1", "fe80::1", "fd00::1", "2001:db8::1", "::ffff:8.8.8.8"})
        CHECK_EQUAL(std::string(refused) + (isAllowedSource(boost::asio::ip::make_address(refused)) ? " allowed" : ""), refused);
    auto options = serverOptions();
    options.peerForTests = boost::asio::ip::make_address("8.8.8.8");
    ServerRig server(options);
    CHECK_EQUAL(server.status(request("GET", "/", server.port)), 403);
}

TEST(token_is_kept_from_loopback)
{
    for (const char *host : {"127.0.0.1", "localhost", " LOCALHOST ", "::1"}) CHECK_EQUAL(tokenForBackendHost(host, "secret"), "");
    for (const char *host : {"192.168.1.20", "gpu.home.lan"}) CHECK_EQUAL(tokenForBackendHost(host, "secret"), "secret");
}

TEST(host_and_origin_are_checked)
{
    CHECK(acceptedHostValues("Atlas.home.lan", boost::asio::ip::make_address("192.168.1.2"), 80)
          == (std::vector<std::string>{"127.0.0.1:80", "localhost:80", "192.168.1.2:80", "atlas.home.lan:80", "atlas:80", "atlas.local:80"}));
    ServerRig server;
    const auto port = std::to_string(server.port);
    const auto withHost = [&](const std::string &host) { return server.status("GET / HTTP/1.1\r\nHost: " + host + "\r\n\r\n"); };
    CHECK_EQUAL(withHost("ATLAS:" + port), 200);
    CHECK_EQUAL(withHost("evil.test:" + port), 403);
    CHECK_EQUAL(withHost("localhost"), 403);
    CHECK_EQUAL(server.status("GET / HTTP/1.1\r\n\r\n"), 403);
    const auto withOrigin = [&](const std::string &origin) { return server.status(request("POST", "/", server.port, "Origin: " + origin + "\r\nContent-Length: 0\r\n")); };
    CHECK_EQUAL(withOrigin("http://localhost:" + port), 200);
    CHECK_EQUAL(withOrigin("https://localhost:" + port), 403);
    CHECK_EQUAL(withOrigin("http://evil.test"), 403);
    CHECK_EQUAL(withOrigin("null"), 403);
}

TEST(requests_have_limits)
{
    ServerRig server;
    const auto post = [&](const std::string &headers, const std::string &body = {}) { return server.status(request("POST", "/", server.port, headers, body)); };
    CHECK_EQUAL(post("Content-Length: 104857601\r\n"), 413);
    CHECK_EQUAL(post(""), 411);
    CHECK_EQUAL(post("Transfer-Encoding: chunked\r\n", "0\r\n\r\n"), 501);
    CHECK_EQUAL(post("Content-Length: 2\r\n", "abc"), 400);
    CHECK_EQUAL(post("Content-Length: -1\r\n"), 400);
    CHECK_EQUAL(post("Content-Length: 3\r\nContent-Length: 3\r\n", "abc"), 400);
    CHECK_EQUAL(post("Content-Length: 3\r\n", "abc"), 200);
    CHECK_EQUAL(server.status(request("PUT", "/", server.port)), 405);
    CHECK_EQUAL(server.status(request("GET", "/", server.port, "X: " + std::string(17 * 1024, 'a') + "\r\n")), 431);
    CHECK_EQUAL(server.status("GET / HTTP/1.1\r\nX: " + std::string(20 * 1024, 'a')), 431);
    CHECK_EQUAL(server.status(request("GET", "/", server.port, "X: " + std::string(16 * 1024 - 100, 'a') + "\r\n")), 200);
}

TEST(connections_and_bodies_are_counted)
{
    ServerRig server;
    {
        std::vector<std::unique_ptr<Browser>> held;
        for (int i = 0; i < 16; ++i) held.push_back(std::make_unique<Browser>(server.port));
        CHECK(server.settles(16));
        CHECK_EQUAL(server.status(request("GET", "/", server.port)), 503);
        held.pop_back();
        CHECK(server.settles(15));
        CHECK_EQUAL(server.status(request("GET", "/", server.port)), 200);
    }
    CHECK(server.settles(0));
    Browser first(server.port), second(server.port);
    const auto partial = request("POST", "/", server.port, "Content-Length: 1000\r\n");
    first.write(partial + "abc");
    second.write(partial);
    CHECK(server.receives(2));
    CHECK_EQUAL(server.status(partial), 503);
    CHECK_EQUAL(server.status(request("GET", "/", server.port)), 200);
    first.write(std::string(997, 'x'));
    CHECK_EQUAL(first.read().status, 200);
    CHECK(server.receives(1));
}

TEST(silent_clients_are_dropped)
{
    auto options = serverOptions();
    options.idleTimeout = std::chrono::milliseconds(200);
    ServerRig server(options, [](const HttpRequest &, const HttpResponder &respond) { respond({200, "text/plain", std::string(64 * 1024 * 1024, 'x'), {}}); });
    Browser stalled(server.port), deaf(server.port, 4096);
    stalled.write("GET / HTTP/1.1\r\nHost: 127");
    deaf.write(request("GET", "/", server.port));
    CHECK(server.settles(2));
    CHECK(server.settles(0));
}

TEST(forms_are_parsed)
{
    const std::string body = "--XB\r\ncontent-disposition: form-data; NAME=\"a\"\r\n\r\none\r\n--XB\r\nContent-Disposition: form-data; name=\"b\"; "
                             "filename=\"p;name=\\.png\"\r\nContent-Type: image/png\r\n\r\n\r\n--X\r\n--XB--";
    const auto form = parseMultipart("Multipart/Form-Data; Boundary=\"XB\"", body);
    CHECK(form && form->field("a") == "one" && form->field("missing").empty());
    CHECK(form && form->files.size() == 1 && form->files[0].name == "b" && form->files[0].fileName == "p;name=\\.png" && form->files[0].data == "\r\n--X");
    CHECK(!parseMultipart("multipart/form-data", body));
    CHECK(!parseMultipart("text/plain; boundary=XB", body));
    for (std::size_t length = 0; length < body.size(); ++length) CHECK(!parseMultipart("multipart/form-data; boundary=XB", body.substr(0, length)));
}

TEST(images_are_scaled_to_a_budget)
{
    CHECK(scaledSize({4032, 3024}, 1024 * 1024) == (web::ImageSize{1152, 832}));
    CHECK(scaledSize({4000, 100}, 1024 * 1024) == (web::ImageSize{4000, 100}));
    CHECK_EQUAL(scaledSize({8000, 10}, 40000).height, 64);
    std::string error;
    const auto original = picture(300, 200);
    const auto kept = prepareImage(original, "a.png", 0, &error);
    CHECK(kept && kept->data == original && kept->size == (web::ImageSize{300, 200}));
    const auto scaled = prepareImage(original, "a.png", 128 * 128, &error);
    CHECK(scaled && scaled->size == (web::ImageSize{128, 64}));
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    CHECK(png_image_begin_read_from_memory(&image, scaled->data.data(), scaled->data.size()) && image.width == 128 && image.height == 64);
    image.format = PNG_FORMAT_RGB;
    std::vector<std::uint8_t> pixels(PNG_IMAGE_SIZE(image));
    CHECK(png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr));
    CHECK(pixels[0] == 255 && pixels[2] == 0 && pixels[127 * 3] == 0 && pixels[127 * 3 + 2] == 255);
}

TEST(deep_images_keep_their_colors)
{
    const std::vector<std::uint16_t> gray(128 * 128, 0x8080);
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = image.height = 128;
    image.format = PNG_FORMAT_LINEAR_Y;
    image.flags = PNG_IMAGE_FLAG_COLORSPACE_NOT_sRGB;
    png_alloc_size_t size = PNG_IMAGE_PNG_SIZE_MAX(image);
    std::string encoded(size, '\0');
    CHECK(png_image_write_to_memory(&image, encoded.data(), &size, 0, gray.data(), 0, nullptr));
    encoded.resize(size);
    // Without its color chunks, as most programs write a 16-bit file, the values are ordinary sRGB.
    for (const char *chunk : {"gAMA", "cHRM"})
        if (const auto name = encoded.find(chunk); name != std::string::npos) {
            const auto length = static_cast<unsigned char>(encoded[name - 1]);
            encoded.erase(name - 4, 12U + length);
        }
    std::string error;
    const auto scaled = prepareImage(encoded, "deep.png", 64 * 64, &error);
    CHECK(scaled && scaled->size == (web::ImageSize{64, 64}));
    png_image small{};
    small.version = PNG_IMAGE_VERSION;
    CHECK(png_image_begin_read_from_memory(&small, scaled->data.data(), scaled->data.size()));
    small.format = PNG_FORMAT_GRAY;
    std::vector<std::uint8_t> pixels(PNG_IMAGE_SIZE(small));
    CHECK(png_image_finish_read(&small, nullptr, pixels.data(), 0, nullptr));
    CHECK_EQUAL(int(pixels[0]), 0x80);
}

TEST(images_that_cannot_be_decoded_are_named) // R10
{
    const auto errorFor = [](const std::string &data) {
        std::string error;
        return prepareImage(data, "cat.png", 0, &error) ? std::string("accepted") : error;
    };
    const auto whole = picture(64, 64);
    CHECK_EQUAL(errorFor("GIF89a"), "The image \"cat.png\" is not a PNG or JPEG image.");
    for (const auto &broken : {whole.substr(0, whole.size() / 2), whole.substr(0, 20), pngHeader(60000, 60000), jpegHeader(64, 64), std::string("\xff\xd8\xff")})
        CHECK_EQUAL(errorFor(broken), "The image \"cat.png\" cannot be decoded as PNG or JPEG.");
}

TEST(pages_are_served_without_signing_in)
{
    Rig rig;
    for (const char *path : {"/", "/index.html", "/app.css", "/app.js", "/api/status"}) {
        const auto reply = get(rig.port, path);
        CHECK_EQUAL(reply.status, 200);
        CHECK(reply.head.find("Content-Security-Policy: default-src 'self'") != std::string::npos);
    }
    CHECK(get(rig.port, "/").body.find("Nukleus") != std::string::npos);
    for (const char *path : {"/missing", "/ui/app.js", "/api/jobs/x", "/api/jobs/00000000000000000000000000000000/result"}) CHECK_EQUAL(get(rig.port, path).status, 404);
    const auto status = jsonAt(rig.port, "/api/status");
    const auto &actions = status["actions"];
    CHECK_EQUAL(actions.size(), 4U);
    CHECK_EQUAL(actions[0]["models"].size(), 2U);
    CHECK_EQUAL(actions[2]["models"].size(), 3U);
    CHECK(actions[3]["available"] == false && !actions[3]["unavailable"].is_null());
}

TEST(jobs_run_to_their_result)
{
    Rig rig;
    const auto image = picture(640, 480);
    const auto text = rig.submit({{"action", "text-to-image"}, {"modelId", "image-generation:small.safetensors"}, {"prompt", "a cat"}});
    const auto job = rig.finished(text);
    CHECK_EQUAL(job["state"], "finished");
    const auto result = get(rig.port, "/api/jobs/" + text + "/result");
    CHECK_EQUAL(result.status, 200);
    CHECK(!result.body.empty() && result.head.find("Content-Type: image/png") != std::string::npos);
    for (const Fields &fields : {Fields{{"action", "image-to-image"}, {"modelId", "image-generation:plain.safetensors"}, {"prompt", "x"}, {"strength", "0.4"}, {"image:a.png", image}},
                                 Fields{{"action", "edit"}, {"modelId", "image-generation:small.safetensors"}, {"prompt", "x"}, {"source:a.png", image}, {"reference:b.png", image}}})
        CHECK_EQUAL(rig.finished(rig.submit(fields))["error"], Json());
    rig.daemon.plan("sd-cli", {{"exit", 1}, {"error", {"no memory\n"}}});
    const auto failed = rig.finished(rig.submit({{"action", "text-to-image"}, {"modelId", "image-generation:plain.safetensors"}, {"prompt", "a cat"}}));
    CHECK(failed["state"] == "failed" && !failed["error"].is_null());
}

TEST(bad_forms_are_refused)
{
    Rig rig;
    const Fields valid{{"action", "text-to-image"}, {"modelId", "image-generation:plain.safetensors"}, {"prompt", "x"}};
    const auto refusal = [&](Fields more) {
        auto fields = valid;
        fields.insert(fields.end(), more.begin(), more.end());
        const auto reply = postJob(rig.port, fields);
        CHECK(reply.status == 400 || reply.status == 413);
        return errorOf(reply);
    };
    CHECK_EQUAL(refusal({{"action", "chat"}}), "Unsupported action.");
    CHECK_EQUAL(refusal({{"modelId", "image-generation:editor.safetensors"}}), "Choose a model that can run this action.");
    CHECK_EQUAL(refusal({{"width", "nan"}}), "Width, height, steps, CFG scale and seed must be numbers.");
    CHECK_EQUAL(refusal({{"cfgScale", "inf"}}), "Width, height, steps, CFG scale and seed must be numbers.");
    CHECK_EQUAL(refusal({{"action", "image-to-image"}}), "Choose a source image.");
    CHECK_EQUAL(refusal({{"action", "image-to-image"}, {"strength", "2"}, {"image:a", picture(8, 8)}}), "The source image strength must be a number from 0 to 1.");
    CHECK_EQUAL(refusal({{"image:a.png", "x"}}), "This action takes no image named \"image\".");
    CHECK_EQUAL(refusal({{"action", "edit"}, {"source:cat.png", "x"}}), "The image \"cat.png\" is not a PNG or JPEG image.");
    CHECK_EQUAL(refusal({{"action", "edit"}, {"source:big.png", std::string(MaximumImageBytes + 1, 'x')}}), "The image \"big.png\" is larger than 32 MiB.");
}

TEST(losing_nukleus_is_reported_and_repaired)
{
    Rig rig;
    rig.daemon.plan("sd-cli", {{"hold", true}});
    const auto id = rig.submit({{"action", "text-to-image"}, {"modelId", "image-generation:plain.safetensors"}, {"prompt", "x"}});
    CHECK(eventually([&] { return !rig.daemon.toolProcess("sd-cli").empty(); }));
    CHECK(rig.daemon.stop());
    CHECK(rig.waitForState("unavailable"));
    CHECK_EQUAL(jsonAt(rig.port, "/api/status")["reason"], "unreachable");
    CHECK_EQUAL(rig.finished(id)["state"], "failed");
    CHECK_EQUAL(postJob(rig.port, {{"action", "text-to-image"}}).status, 502);
    rig.daemon.start(rig.daemon.port());
    CHECK(rig.waitForState("available"));
}

TEST(refusals_of_nukleus_give_their_reason)
{
    for (const auto &[code, reason] : {std::pair("authentication-failed", "authentication-refused"), std::pair("incompatible-protocol", "incompatible-protocol")}) {
        boost::asio::io_context context;
        const auto events = std::make_shared<ClientEvents>();
        events->text = [code = code](const ClientPtr &client, const std::string &) { client->sendText(json::dump({{"type", "error"}, {"code", code}})); client->close(); };
        events->binary = [](const ClientPtr &, const std::string &) {};
        events->closed = [](const ClientPtr &) {};
        WebSocketServer server(context, 1024, events);
        const auto port = freePort();
        CHECK(server.listen(boost::asio::ip::address_v4::loopback(), port, nullptr));
        WebService service(context, testConfig(port));
        std::string error;
        CHECK(service.start(&error));
        // The reason stays the same through several attempts.
        context.run_for(std::chrono::milliseconds(300));
        CHECK_EQUAL(service.backend().reason(), reason);
    }
}

int main() { return runUnitTests(); }

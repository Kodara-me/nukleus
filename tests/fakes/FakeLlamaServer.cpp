// Stand-in for llama-server, so that tests never start the real one installed on the host. In NUKLEUS_FAKE_DIR it
// records its launches (llama-server.launches, one JSON array per line), its process ID (llama-server.pid) and the
// chat requests (llama-server.requests, one JSON object per line), and behaves differently when marker files exist:
//
//   load-fail    ends at once, as when the model does not fit in memory
//   bind-fail    the first launch ends as when its port was taken
//   slow-load    answers 503 to the health check for 300 ms
//   crash        ends while answering a chat
//   hang         never answers a chat
//   context      refuses a chat longer than its context
//   truncated    returns a reply cut by max_tokens
//   huge         returns more than 1 MiB
//   refuse       answers a chat with an HTTP error that is not JSON
//   empty        returns only reasoning
#include "Files.h"

#include <nukleus/protocol/Json.h>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <list>
#include <thread>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace nukleus;
namespace asio = boost::asio;
namespace http = boost::beast::http;
using asio::ip::tcp;

namespace
{
files::Path directory() { return files::fromUtf8(environmentValue("NUKLEUS_FAKE_DIR")); }
bool marker(const char *name) { return files::exists(directory() / name); }

void append(const char *name, const Json &line)
{
    std::ofstream file(directory() / name, std::ios::binary | std::ios::app);
    file << json::dump(line) << '\n';
}

int processId()
{
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

struct Answer
{
    int status = 200;
    std::string body;
};

Answer chat(const std::string &body)
{
    const auto request = json::parse(body).value_or(Json());
    append("llama-server.requests", request);
    if (marker("crash")) {
        std::fprintf(stderr, "GGML_ASSERT failed\n");
        std::exit(3);
    }
    while (marker("hang")) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (marker("context"))
        return {400, json::dump({{"error", {{"code", 400}, {"message", "the request exceeds the available context size"},
                                            {"type", "exceed_context_size_error"}, {"n_prompt_tokens", 5000}, {"n_ctx", 4096}}}})};
    if (marker("refuse")) return {500, "not JSON"};
    // A JSON schema yields a JSON reply.
    const bool truncated = marker("truncated");
    const std::string content = truncated ? "{\"speech\":\"*smi"
        : marker("huge") ? std::string(2 * 1024 * 1024, 'x')
        : marker("empty") ? "<think>only thoughts"
        : json::has(request, "response_format") ? "{\"speech\":\"*smiles* Hello\"}"
                                                : "<think>x</think> *smiles* Hello\nUser: hi";
    return {200, json::dump({{"choices", {{{"index", 0}, {"finish_reason", truncated ? "length" : "stop"},
                                           {"message", {{"role", "assistant"}, {"content", content}}}}}},
                             {"usage", {{"prompt_tokens", 42}, {"completion_tokens", 7}, {"total_tokens", 49}}}})};
}

void serve(tcp::socket socket, const std::string &apiKey, std::chrono::steady_clock::time_point started)
{
    boost::beast::flat_buffer buffer;
    http::request_parser<http::string_body> parser;
    parser.body_limit(boost::none);
    boost::system::error_code error;
    http::read(socket, buffer, parser, error);
    if (error) return;
    const auto &request = parser.get();
    Answer answer;
    if (request.target() == "/health") {
        const bool loading = marker("slow-load") && std::chrono::steady_clock::now() - started < std::chrono::milliseconds(300);
        answer = {loading ? 503 : 200, json::dump({{"status", loading ? "loading model" : "ok"}})};
    } else if (request[http::field::authorization] != "Bearer " + apiKey) {
        answer = {401, json::dump({{"error", {{"message", "Invalid API Key"}, {"type", "authentication_error"}}}})};
    } else {
        answer = chat(request.body());
    }
    http::response<http::string_body> response(static_cast<http::status>(answer.status), 11, answer.body);
    response.set(http::field::content_type, "application/json");
    response.set(http::field::connection, "close");
    response.prepare_payload();
    http::write(socket, response, error);
    socket.shutdown(tcp::socket::shutdown_both, error);
}
} // namespace

int main(int argc, char *argv[])
{
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    if (arguments == std::vector<std::string>{"--help"}) {
        std::fputs("--chat-template JINJA_TEMPLATE\n    list of built-in templates:\n    chatml, mistral-v7,\n    zephyr\n"
                   "    (env: LLAMA_ARG_CHAT_TEMPLATE)\n", stdout);
        return 0;
    }
    const auto record = [&arguments] {
        append("llama-server.launches", arguments);
        files::write(directory() / "llama-server.pid", std::to_string(processId()));
    };
    if (marker("load-fail")) {
        record();
        std::fprintf(stderr, "failed to allocate model buffer: out of memory\n");
        return 1;
    }
    if (marker("bind-fail")) {
        record();
        files::remove(directory() / "bind-fail");
        std::fprintf(stderr, "couldn't bind HTTP server socket\n");
        return 1;
    }
    std::string apiKey;
    unsigned short port = 0;
    for (std::size_t i = 0; i + 1 < arguments.size(); ++i) {
        if (arguments[i] == "--port") port = static_cast<unsigned short>(std::stoi(arguments[i + 1]));
        if (arguments[i] == "--api-key-file") apiKey = files::read(files::fromUtf8(arguments[i + 1])).value_or("");
    }
    const auto started = std::chrono::steady_clock::now();
    asio::io_context context;
    tcp::acceptor acceptor(context);
    try {
        acceptor = tcp::acceptor(context, {asio::ip::address_v4::loopback(), port});
    } catch (const boost::system::system_error &) {
        // Another test took the port. The daemon tries again, and this launch is not one the test asked for.
        std::fprintf(stderr, "couldn't bind HTTP server socket\n");
        return 1;
    }
    record();
    std::puts("fake llama-server listening");
    std::fflush(stdout);
    // One thread per connection, so that a chat that hangs does not stop the health checks.
    for (;;) std::thread(serve, acceptor.accept(), apiKey, started).detach();
}

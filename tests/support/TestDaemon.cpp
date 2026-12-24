#include "TestDaemon.h"

#include <nukleus/protocol/Text.h>

#include <boost/asio/buffers_iterator.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/streambuf.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/websocket.hpp>

#include <algorithm>
#include <charconv>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#endif

namespace nukleus::test
{
namespace asio = boost::asio;
namespace websocket = boost::beast::websocket;
using asio::ip::tcp;
using boost::system::error_code;
using namespace std::chrono_literals;

bool eventually(const std::function<bool()> &condition, std::chrono::milliseconds patience)
{
    const auto deadline = std::chrono::steady_clock::now() + patience;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

std::uint16_t freePort()
{
    asio::io_context context;
    return tcp::acceptor(context, {asio::ip::address_v4::loopback(), 0}).local_endpoint().port();
}

bool processExists(const std::string &pidText)
{
    int id = 0;
    std::from_chars(pidText.data(), pidText.data() + pidText.size(), id);
    if (id <= 0) return false;
#ifdef _WIN32
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(id));
    const bool alive = process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    if (process) CloseHandle(process);
    return alive;
#else
    // A process whose parent has not collected it yet has ended all the same.
    const auto stat = files::read("/proc/" + std::to_string(id) + "/stat");
    return stat ? stat->find(") Z ") == std::string::npos : ::kill(id, 0) == 0 && !files::exists("/proc/self/stat");
#endif
}

std::string pngHeader(int width, int height)
{
    std::string bytes("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
    for (const int value : {width, height})
        for (int shift = 24; shift >= 0; shift -= 8) bytes += static_cast<char>((value >> shift) & 0xFF);
    return bytes + std::string("\x08\x02\0\0\0", 5);
}

std::string jpegHeader(int width, int height)
{
    std::string bytes("\xFF\xD8\xFF\xE0\0\x04xx\xFF\xC0\0\x11\x08", 13);
    for (const int value : {height, width}) {
        bytes += static_cast<char>(value >> 8);
        bytes += static_cast<char>(value & 0xFF);
    }
    return bytes + "\x03";
}

TestClient::TestClient(std::uint16_t port, const asio::ip::address &address)
{
    m_stream.next_layer().connect({address, port});
    m_stream.next_layer().set_option(tcp::no_delay(true));
    m_stream.handshake("127.0.0.1", "/");
    m_stream.read_message_max(0);
    read();
}

TestClient::~TestClient() { drop(); }

void TestClient::read()
{
    m_stream.async_read(m_buffer, [this](error_code error, std::size_t) {
        if (error) { m_closed = true; return; }
        auto bytes = boost::beast::buffers_to_string(m_buffer.data());
        m_buffer.clear();
        if (m_stream.got_text()) m_messages.push_back(json::parse(bytes).value());
        else m_messages.push_back({{"binary", std::move(bytes)}});
        read();
    });
}

void TestClient::poll(std::chrono::milliseconds duration)
{
    m_context.restart();
    m_context.run_for(duration);
}

const std::vector<Json> &TestClient::messages()
{
    poll(0ms);
    return m_messages;
}

bool TestClient::isClosed()
{
    poll(5ms);
    return m_closed;
}

void TestClient::sendText(const std::string &text)
{
    m_stream.text(true);
    m_stream.write(asio::buffer(text));
}

void TestClient::send(const Json &message) { sendText(json::dump(message)); }

void TestClient::sendBinary(const std::string &bytes)
{
    m_stream.binary(true);
    m_stream.write(asio::buffer(bytes));
}

void TestClient::drop()
{
    error_code ignored;
    m_stream.next_layer().close(ignored);
    poll(0ms);
}

void TestClient::authenticate()
{
    send({{"type", "authenticate"}, {"version", 3}});
    waitFor("capabilities");
}

Json TestClient::waitFor(const std::string &what, const std::function<bool(const Json &)> &wanted)
{
    const auto deadline = std::chrono::steady_clock::now() + Patience;
    for (;;) {
        for (; m_seen < m_messages.size(); ++m_seen)
            if (wanted(m_messages[m_seen])) return m_messages[m_seen++];
        if (m_closed || std::chrono::steady_clock::now() > deadline) {
            std::string received;
            for (const auto &message : m_messages) received += "\n  " + json::dump(message).substr(0, 300);
            throw std::runtime_error("never received " + what + (m_closed ? " (connection closed)" : "") + "; received:" + received);
        }
        m_context.restart();
        m_context.run_one_for(50ms);
    }
}

Json TestClient::waitFor(const std::string &type)
{
    return waitFor(type, [&type](const Json &message) { return json::toString(json::member(message, "type")) == type; });
}

Json TestClient::waitForEnd(const std::string &jobId)
{
    const auto end = waitFor("the end of " + jobId, [&jobId](const Json &message) {
        const auto type = json::toString(json::member(message, "type"));
        return (type == "result" || type == "error") && json::toString(json::member(message, "jobId")) == jobId;
    });
    if (json::has(end, "mimeType")) waitFor("the binary message", [](const Json &message) { return json::has(message, "binary"); });
    return end;
}

HttpFixture::HttpFixture(std::string content)
    : m_content(std::move(content)), m_acceptor(m_context, {asio::ip::address_v4::loopback(), 0})
{
    m_thread = std::thread([this] { serve(); });
}

HttpFixture::~HttpFixture()
{
    m_stopping = true;
    // A connection wakes the thread up.
    asio::io_context context;
    tcp::socket socket(context);
    error_code ignored;
    socket.connect(m_acceptor.local_endpoint(), ignored);
    socket.close(ignored);
    m_thread.join();
}

std::string HttpFixture::url(const std::string &fileName) const
{
    return "http://127.0.0.1:" + std::to_string(m_acceptor.local_endpoint().port()) + "/owner/repo/resolve/main/" + fileName;
}

void HttpFixture::serve()
{
    for (;;) {
        error_code error;
        auto socket = std::make_shared<tcp::socket>(m_context);
        m_acceptor.accept(*socket, error);
        if (m_stopping) return;
        asio::streambuf buffer;
        const auto size = asio::read_until(*socket, buffer, "\r\n\r\n", error);
        if (error) continue; // A download canceled before its request.
        const std::string head(asio::buffers_begin(buffer.data()), asio::buffers_begin(buffer.data()) + static_cast<std::ptrdiff_t>(size));
        const auto line = head.substr(0, head.find('\r'));
        std::string answer;
        if (line.find("slow") != std::string::npos) {
            asio::write(*socket, asio::buffer(std::string("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\npart")), error);
            m_held.push_back(socket);
            continue;
        }
        if (line.find("missing") != std::string::npos) answer = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        else if (line.find("moved") != std::string::npos)
            answer = "HTTP/1.1 302 Found\r\nLocation: http://example.test/x.gguf\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        else answer = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(m_content.size()) + "\r\nConnection: close\r\n\r\n" + m_content;
        asio::write(*socket, asio::buffer(answer), error);
        socket->shutdown(tcp::socket::shutdown_send, error);
    }
}

TestDaemon::TestDaemon(const std::vector<std::string> &toolNames)
{
    if (!m_root.isValid()) throw std::runtime_error("no temporary directory");
    for (const auto &directory : {models(), tools(), temporary(), root() / "home"}) files::makeDirectories(directory);
    const auto install = [](const std::string &source, const files::Path &target) {
        files::makeDirectories(target.parent_path());
        std::filesystem::copy_file(files::fromUtf8(source), target);
    };
#ifdef _WIN32
    const std::string extension = ".exe";
    const files::Path python = "venv/Scripts/python.exe";
#else
    const std::string extension;
    const files::Path python = "venv/bin/python";
#endif
    environment = {{"NUKLEUS_LORA_TRAINER", ""}, {"NUKLEUS_FAKE_DIR", files::toUtf8(tools())}, {"NUKLEUS_LLAMA_SERVER_IDLE_SECONDS", "600"},
                   {"XDG_DATA_HOME", files::toUtf8(root() / "data")}, {"LOCALAPPDATA", files::toUtf8(root() / "data")},
                   {"HOME", files::toUtf8(root() / "home")}, {"TMPDIR", files::toUtf8(temporary())}, {"TEMP", files::toUtf8(temporary())},
                   {"TMP", files::toUtf8(temporary())}, {"NUKLEUS_LOG_FILE", files::toUtf8(root() / "nukleus.log")},
                   // Where a build with sanitizers writes its reports.
                   {"ASAN_OPTIONS", "log_path=" + files::toUtf8(root() / "sanitizer")},
                   {"UBSAN_OPTIONS", "print_stacktrace=1:log_path=" + files::toUtf8(root() / "sanitizer")}};
    // A tool that is not asked for is named where nothing is, so that the host's own is never run.
    for (const auto &[tool, variable] : std::map<std::string, std::string>{{"sd-cli", "NUKLEUS_SD_CLI"}, {"llama-server", "NUKLEUS_LLAMA_SERVER"},
             {"llama-completion", "NUKLEUS_LLAMA_COMPLETION"}, {"ffmpeg", "NUKLEUS_FFMPEG"}}) {
        const auto path = tools() / (tool + extension);
        environment[variable] = files::toUtf8(path);
        if (std::ranges::find(toolNames, tool) != toolNames.end())
            install(tool == "llama-server" ? NUKLEUS_FAKE_LLAMA_SERVER : NUKLEUS_FAKE_TOOL, path);
    }
    if (std::ranges::find(toolNames, "trainer") != toolNames.end()) {
        environment["NUKLEUS_LORA_TRAINER"] = files::toUtf8(trainer());
        install(NUKLEUS_FAKE_LORA_TRAINER, trainer() / python);
        files::write(trainer() / "sdxl_train_network.py", "");
    }
}

TestDaemon::~TestDaemon() { stop(); }

ProcessCommand TestDaemon::command() const
{
    std::vector<std::string> all{"--port", std::to_string(m_port)};
    all.insert(all.end(), arguments.begin(), arguments.end());
    return {files::fromUtf8(environmentValue("NUKLEUSD", NUKLEUSD_EXECUTABLE)), all, root(), environment};
}

void TestDaemon::start(std::uint16_t port)
{
    // Another test running at the same time may take the free port first: its daemon would answer in place of this one.
    for (int attempt = 0; attempt < 5; ++attempt) {
        m_port = port ? port : freePort();
        const auto before = log().size();
        m_process = std::make_unique<ChildProcess>(m_context);
        m_process->start(command(), {}, {});
        const auto logged = [&](const char *words) { return log().find(words, before) != std::string::npos; };
        eventually([&] { return logged("Nukleus listening on") || m_process->waitForExit(0ms); });
        if (logged("Nukleus listening on")) return;
        if (port || !logged("Could not listen on")) break;
    }
    throw std::runtime_error("the daemon did not start:\n" + log());
}

int TestDaemon::runToFailure()
{
    m_port = freePort();
    const auto run = runAndWait(command(), Patience);
    if (!run) throw std::runtime_error("the daemon kept running:\n" + log());
    return run->exit.code;
}

bool TestDaemon::stop()
{
    if (!m_process) return true;
    m_process->terminate();
    const bool ended = m_process->waitForExit(Patience);
    m_process.reset();
    return ended;
}

void TestDaemon::crash()
{
    m_process->kill();
    m_process->waitForExit(Patience);
    m_process.reset();
}

std::unique_ptr<TestClient> TestDaemon::connect()
{
    auto client = std::make_unique<TestClient>(m_port);
    client->authenticate();
    return client;
}

std::string TestDaemon::sanitizerReports() const
{
    std::string reports;
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator(root(), error))
        if (files::toUtf8(entry.path().filename()).starts_with("sanitizer.")) reports += files::read(entry.path()).value_or("");
    return reports;
}

void TestDaemon::addModel(const std::string &relativePath, const std::string &content)
{
    const auto path = models() / files::fromUtf8(relativePath);
    if (!files::makeDirectories(path.parent_path()) || !files::write(path, content)) throw std::runtime_error("cannot write " + relativePath);
}

void TestDaemon::describe(const std::string &directory, const Json &entries)
{
    const auto path = models() / directory / "metadata.json";
    files::makeDirectories(path.parent_path());
    auto metadata = json::parse(files::read(path).value_or("{}")).value();
    metadata.update(entries);
    files::write(path, json::dump(metadata));
}

void TestDaemon::plan(const std::string &tool, const Json &behavior) { files::write(tools() / (tool + ".json"), json::dump(behavior)); }

std::vector<Json> TestDaemon::records(const std::string &name) const
{
    std::vector<Json> result;
    for (const auto &line : text::split(files::read(tools() / name).value_or(""), '\n'))
        if (!line.empty()) result.push_back(json::parse(line).value());
    return result;
}

std::string TestDaemon::normalized(std::string value) const
{
    const auto replace = [&value](const std::string &from, const std::string &to) {
        for (auto at = value.find(from); at != std::string::npos; at = value.find(from, at + to.size())) value.replace(at, from.size(), to);
    };
    replace(files::toUtf8(root()), "<root>");
    // A name that changes with every run follows the prefix, up to the next separator.
    const auto rename = [&value](const std::string &prefix, const std::string &to) {
        for (auto at = value.find(prefix); at != std::string::npos; at = value.find(prefix, at + to.size())) {
            const auto end = std::min(value.find_first_of("/'\" \n:?,", at + prefix.size()), value.size());
            if (end == at + prefix.size()) at = end - to.size();
            else value.replace(at, end - at, to);
        }
    };
    rename("<root>/tmp/", "<job>");
    rename("<root>/data/nukleus/training/", "<training>");
    rename("127.0.0.1:", "127.0.0.1:<port>");
    replace("<root>/data/nukleus/models", "<models>");
    replace("<root>/tools", "<tools>");
    return value;
}

Json TestDaemon::normalized(const Json &value) const
{
    if (value.is_string()) return normalized(json::toString(value));
    if (value.is_array()) {
        Json result = Json::array();
        for (const auto &item : value) result.push_back(normalized(item));
        return result;
    }
    if (!value.is_object()) return value;
    Json result = Json::object();
    for (const auto &[key, member] : value.items()) result[normalized(key)] = key == "durationMs" ? Json(0) : normalized(member);
    return result;
}
} // namespace nukleus::test

#pragma once

#include "ChildProcess.h"
#include "Files.h"

#include <nukleus/protocol/Json.h>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/websocket/stream.hpp>

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// What the behavior tests share: a nukleusd executable running in a directory of its own with fake tools, clients
// that keep everything they receive, and an HTTP server for the downloads.
namespace nukleus::test
{
constexpr auto Patience = std::chrono::seconds(20);

// Calls the condition until it is true. False when it never was.
bool eventually(const std::function<bool()> &condition, std::chrono::milliseconds patience = Patience);
std::uint16_t freePort();
bool processExists(const std::string &pidText);

// A PNG or JPEG that has only the headers the daemon reads.
std::string pngHeader(int width, int height);
std::string jpegHeader(int width, int height);

class TestClient
{
public:
    explicit TestClient(std::uint16_t port, const boost::asio::ip::address &address = boost::asio::ip::address_v4::loopback());
    ~TestClient();

    // Authenticates and waits for the capabilities.
    void authenticate();
    void send(const Json &message);
    void sendText(const std::string &text);
    void sendBinary(const std::string &bytes);
    // Leaves without a closing handshake, as a crashed application does.
    void drop();
    bool isClosed();

    // Waits for a message received after the last one returned by a wait function. Throws when it never comes.
    Json waitFor(const std::string &type);
    Json waitFor(const std::string &what, const std::function<bool(const Json &)> &wanted);
    // Waits for the result or the error of a job, and for the binary message a result announces.
    Json waitForEnd(const std::string &jobId);
    // Everything received so far. A binary message is {"binary": bytes}.
    const std::vector<Json> &messages();

private:
    void read();
    void poll(std::chrono::milliseconds duration);

    boost::asio::io_context m_context;
    boost::beast::websocket::stream<boost::asio::ip::tcp::socket> m_stream{m_context};
    boost::beast::flat_buffer m_buffer;
    std::vector<Json> m_messages;
    std::size_t m_seen = 0;
    bool m_closed = false;
};

// Serves any path under 127.0.0.1 with a fixed content. The file name chooses the behavior: "slow" never ends,
// "missing" answers 404, "moved" redirects to https://example.test.
class HttpFixture
{
public:
    explicit HttpFixture(std::string content = "downloaded weights");
    ~HttpFixture();
    std::string url(const std::string &fileName) const;

private:
    void serve();

    std::string m_content;
    boost::asio::io_context m_context;
    boost::asio::ip::tcp::acceptor m_acceptor;
    std::vector<std::shared_ptr<boost::asio::ip::tcp::socket>> m_held;
    std::atomic_bool m_stopping = false;
    std::thread m_thread;
};

class TestDaemon
{
public:
    // The tools the daemon finds: any of "sd-cli", "llama-server", "llama-completion", "ffmpeg" and "trainer".
    explicit TestDaemon(const std::vector<std::string> &tools = {"sd-cli"});
    ~TestDaemon();

    // Arguments after --port, and environment added to the daemon's own.
    std::vector<std::string> arguments;
    std::map<std::string, std::string> environment;

    // Starts the daemon, on a free port unless one is given, and waits until it accepts connections. Throws when it
    // does not.
    void start(std::uint16_t port = 0);
    // Runs it until it ends by itself, and returns its exit code.
    int runToFailure();
    // Asks it to stop, as a service manager does, and returns false when it had to be killed.
    bool stop();
    void crash();
    std::uint16_t port() const { return m_port; }
    std::unique_ptr<TestClient> connect();

    files::Path root() const { return m_root.path(); }
    files::Path models() const { return root() / "data/nukleus/models"; }
    files::Path tools() const { return root() / "tools"; }
    files::Path trainer() const { return root() / "trainer"; }
    files::Path temporary() const { return root() / "tmp"; }
    // Empty unless a sanitizer found something.
    std::string sanitizerReports() const;
    std::string log() const { return files::read(root() / "nukleus.log").value_or(""); }

    // Writes a file under models(); its catalogue entry too when one is given.
    void addModel(const std::string &relativePath, const std::string &content = "weights");
    // Merges entries into the catalogue of a directory ("", "llm", "companion"...).
    void describe(const std::string &directory, const Json &entries);
    // Says what a fake tool does from its next run on.
    void plan(const std::string &tool, const Json &behavior);
    void mark(const std::string &name) { files::write(tools() / name, ""); }
    void unmark(const std::string &name) { files::remove(tools() / name); }
    // The JSON lines a fake tool wrote.
    std::vector<Json> records(const std::string &name) const;
    std::string toolProcess(const std::string &tool) const { return files::read(tools() / (tool + ".pid")).value_or(""); }

    // The same text for every run: directories, job folders and ports are replaced by names.
    std::string normalized(std::string text) const;
    Json normalized(const Json &value) const;

private:
    ProcessCommand command() const;

    files::TemporaryDirectory m_root;
    std::uint16_t m_port = 0;
    boost::asio::io_context m_context;
    std::unique_ptr<ChildProcess> m_process;
};
} // namespace nukleus::test

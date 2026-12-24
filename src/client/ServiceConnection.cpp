#include "ServiceConnection.h"

#include <boost/asio/connect.hpp>

#include <utility>

namespace nukleus
{
namespace
{
using boost::asio::ip::tcp;
using boost::system::error_code;

constexpr int ProtocolVersion = 3;
constexpr auto ConnectTimeout = std::chrono::seconds(10);
// Results are images and videos.
constexpr std::uint64_t MaximumMessageBytes = 1024ULL * 1024 * 1024;
} // namespace

// Everything that belongs to one connection. Its operations hold it weakly: dropping it silences them.
struct ServiceConnection::Attempt
{
    explicit Attempt(boost::asio::io_context &context) : resolver(context), socket(context), timeout(context) {}

    tcp::resolver resolver;
    tcp::socket socket;
    Timer timeout;
    std::shared_ptr<ClientEvents> events;
    ClientPtr client;
    bool opened = false;
};

ServiceConnection::ServiceConnection(boost::asio::io_context &context, Handlers handlers)
    : m_context(context), m_handlers(std::move(handlers))
{
}

void ServiceConnection::open(const std::string &host, std::uint16_t port, const std::string &token)
{
    close();
    m_attempt = std::make_shared<Attempt>(m_context);
    const std::weak_ptr<Attempt> weak = m_attempt;
    m_attempt->events = std::make_shared<ClientEvents>();
    m_attempt->events->opened = [weak, token](const ClientPtr &client) {
        if (const auto attempt = weak.lock()) attempt->opened = true;
        client->sendText(json::dump({{"type", "authenticate"}, {"version", ProtocolVersion}, {"token", token}}));
    };
    m_attempt->events->text = [this](const ClientPtr &, const std::string &text) {
        if (const auto message = json::parse(text); message && message->is_object()) m_handlers.message(*message);
    };
    m_attempt->events->binary = [this](const ClientPtr &, std::string bytes) {
        if (m_handlers.binary) m_handlers.binary(std::move(bytes));
    };
    m_attempt->events->closed = [this](const ClientPtr &) { failed("The connection was closed"); };
    m_attempt->timeout.start(ConnectTimeout, [this] { failed("The connection timed out"); });
    m_attempt->resolver.async_resolve(host, std::to_string(port), [this, weak, host](error_code error, const tcp::resolver::results_type &found) {
        const auto attempt = weak.lock();
        if (!attempt) return;
        if (error) { failed(error.message()); return; }
        boost::asio::async_connect(attempt->socket, found, [this, weak, host](error_code failure, const tcp::endpoint &) {
            const auto current = weak.lock();
            if (!current) return;
            if (failure) { failed(failure.message()); return; }
            current->timeout.stop(); // The handshake has a limit of its own.
            current->client = std::make_shared<WebSocketClient>(std::move(current->socket), MaximumMessageBytes, current->events);
            current->client->connect(host);
        });
    });
}

void ServiceConnection::close()
{
    if (const auto attempt = std::exchange(m_attempt, nullptr); attempt && attempt->client) {
        attempt->events.reset();
        attempt->client->close();
    }
}

void ServiceConnection::failed(const std::string &error)
{
    const auto attempt = std::exchange(m_attempt, nullptr);
    if (attempt) m_handlers.closed(attempt->opened, error);
}

void ServiceConnection::send(const Json &message)
{
    if (m_attempt && m_attempt->client) m_attempt->client->sendText(json::dump(message));
}

void ServiceConnection::sendBinary(std::string bytes)
{
    if (m_attempt && m_attempt->client) m_attempt->client->sendBinary(std::move(bytes));
}
} // namespace nukleus

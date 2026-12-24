#include "WebSocket.h"

#include "Log.h"

#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/websocket.hpp>

#include <chrono>
#include <utility>

namespace nukleus
{
namespace asio = boost::asio;
namespace websocket = boost::beast::websocket;
using asio::ip::tcp;
using boost::system::error_code;

namespace
{
constexpr auto HandshakeTimeout = std::chrono::seconds(10);
constexpr auto AcceptRetryDelay = std::chrono::milliseconds(100);
// A receive buffer larger than this is released once its message has been handled.
constexpr std::size_t KeptBufferBytes = 1024 * 1024;
} // namespace

WebSocketClient::WebSocketClient(tcp::socket socket, std::uint64_t maximumMessageBytes, std::weak_ptr<const ClientEvents> events)
    : m_stream(std::move(socket)), m_events(std::move(events))
{
    error_code ignored;
    m_peer = m_stream.next_layer().remote_endpoint(ignored).address();
    m_stream.next_layer().set_option(tcp::no_delay(true), ignored);
    // A client may stay silent for as long as it likes: a job can take hours.
    m_stream.set_option(websocket::stream_base::timeout{HandshakeTimeout, websocket::stream_base::none(), false});
    m_stream.read_message_max(maximumMessageBytes);
    m_stream.auto_fragment(false);
}

void WebSocketClient::start()
{
    m_stream.async_accept([self = shared_from_this()](error_code error) {
        if (error) return;
        self->m_open = true;
        self->read();
    });
}

void WebSocketClient::connect(const std::string &host)
{
    m_stream.async_handshake(host, "/", [self = shared_from_this()](error_code error) {
        if (error) { self->disconnected(); return; }
        self->m_open = true;
        if (const auto events = self->m_events.lock(); events && events->opened) events->opened(self);
        self->read();
    });
}

void WebSocketClient::read()
{
    m_stream.async_read(m_buffer, [self = shared_from_this()](error_code error, std::size_t) {
        if (error) { self->disconnected(); return; }
        auto message = boost::beast::buffers_to_string(self->m_buffer.data());
        self->m_buffer.clear();
        if (self->m_buffer.capacity() > KeptBufferBytes) self->m_buffer.shrink_to_fit();
        if (const auto events = self->m_events.lock(); events && self->m_open)
            (self->m_stream.got_text() ? events->text : events->binary)(self, std::move(message));
        self->read();
    });
}

void WebSocketClient::send(Message message)
{
    if (!m_open) return;
    m_outgoing.push_back(std::move(message));
    if (m_outgoing.size() == 1) writeNext();
}

void WebSocketClient::writeNext()
{
    const auto &message = m_outgoing.front();
    m_stream.binary(message.binary);
    m_stream.async_write(asio::buffer(message.bytes), [self = shared_from_this()](error_code error, std::size_t) {
        if (error) { self->disconnected(); return; }
        self->m_outgoing.pop_front();
        if (!self->m_outgoing.empty()) self->writeNext();
        else if (self->m_closing) self->close();
    });
}

void WebSocketClient::close()
{
    if (!m_open && !m_closing) { disconnected(); return; } // The handshake is not over.
    m_closing = true;
    m_open = false;
    if (!m_outgoing.empty()) return; // Called again once they are sent.
    m_stream.async_close(websocket::close_code::normal, [self = shared_from_this()](error_code) { self->disconnected(); });
}

void WebSocketClient::disconnected()
{
    m_open = false;
    error_code ignored;
    m_stream.next_layer().close(ignored);
    // Both the read and the write in progress end here.
    if (const auto events = std::exchange(m_events, {}).lock()) events->closed(shared_from_this());
}

struct WebSocketServer::Listener : std::enable_shared_from_this<WebSocketServer::Listener>
{
    Listener(asio::io_context &context, std::uint64_t maximum, std::shared_ptr<const ClientEvents> clientEvents)
        : acceptor(context), retry(context), maximumMessageBytes(maximum), events(std::move(clientEvents))
    {
    }

    tcp::acceptor acceptor;
    asio::steady_timer retry;
    std::uint64_t maximumMessageBytes;
    std::weak_ptr<const ClientEvents> events;

    void accept()
    {
        acceptor.async_accept([self = shared_from_this()](error_code error, tcp::socket socket) {
            if (!self->acceptor.is_open()) return;
            if (!error) {
                std::make_shared<WebSocketClient>(std::move(socket), self->maximumMessageBytes, self->events)->start();
                self->accept();
                return;
            }
            // Out of file descriptors, for example: the pending connection is still there, so wait a little.
            logWarning("[Nukleus] Could not accept a connection: " + error.message());
            self->retry.expires_after(AcceptRetryDelay);
            self->retry.async_wait([self](error_code canceled) { if (!canceled) self->accept(); });
        });
    }
};

WebSocketServer::WebSocketServer(asio::io_context &context, std::uint64_t maximumMessageBytes, std::shared_ptr<const ClientEvents> events)
    : m_listener(std::make_shared<Listener>(context, maximumMessageBytes, std::move(events)))
{
}

WebSocketServer::~WebSocketServer()
{
    error_code ignored;
    m_listener->acceptor.close(ignored);
    m_listener->retry.cancel();
}

bool WebSocketServer::listen(const asio::ip::address &address, std::uint16_t port, std::string *error)
{
    auto &acceptor = m_listener->acceptor;
    const tcp::endpoint endpoint(address, port);
    error_code failure;
    acceptor.open(endpoint.protocol(), failure);
#ifndef _WIN32
    // On Windows this option would let another program take the port.
    if (!failure) acceptor.set_option(asio::socket_base::reuse_address(true), failure);
#endif
    if (!failure) acceptor.bind(endpoint, failure);
    if (!failure) acceptor.listen(asio::socket_base::max_listen_connections, failure);
    if (failure) {
        if (error) *error = "Could not listen on " + address.to_string() + ":" + std::to_string(port) + ": " + failure.message();
        return false;
    }
    m_listener->accept();
    return true;
}
} // namespace nukleus

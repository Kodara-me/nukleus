#pragma once

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/websocket/stream.hpp>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>

namespace nukleus
{
class WebSocketClient;
using ClientPtr = std::shared_ptr<WebSocketClient>;

// Called from the event loop. closed is called once per client, after which it receives nothing more.
struct ClientEvents
{
    std::function<void(const ClientPtr &, std::string)> text;
    std::function<void(const ClientPtr &, std::string)> binary;
    std::function<void(const ClientPtr &)> closed;
    // Only for a connection opened with connect().
    std::function<void(const ClientPtr &)> opened = {};
};

// One connection. Messages are sent in order; sending to a client that left does nothing.
class WebSocketClient : public std::enable_shared_from_this<WebSocketClient>
{
public:
    WebSocketClient(boost::asio::ip::tcp::socket socket, std::uint64_t maximumMessageBytes, std::weak_ptr<const ClientEvents> events);

    // Answers the WebSocket handshake, then reads messages.
    void start();
    // The same from the other side: asks the server at the end of the socket for the handshake.
    void connect(const std::string &host);
    bool isOpen() const { return m_open; }
    bool isLoopback() const { return m_peer.is_loopback(); }
    std::string address() const { return m_peer.to_string(); }
    void sendText(std::string message) { send({std::move(message), false}); }
    void sendBinary(std::string message) { send({std::move(message), true}); }
    // Closes the connection once the messages already sent have left; whatever still arrives is ignored.
    void close();

private:
    struct Message
    {
        std::string bytes;
        bool binary = false;
    };

    void read();
    void send(Message message);
    void writeNext();
    void disconnected();

    boost::beast::websocket::stream<boost::asio::ip::tcp::socket> m_stream;
    boost::asio::ip::address m_peer;
    std::weak_ptr<const ClientEvents> m_events;
    boost::beast::flat_buffer m_buffer;
    std::deque<Message> m_outgoing;
    bool m_open = false;
    bool m_closing = false;
};

// Accepts connections on one address. Destroying it closes the listener and silences its clients.
class WebSocketServer
{
public:
    WebSocketServer(boost::asio::io_context &context, std::uint64_t maximumMessageBytes, std::shared_ptr<const ClientEvents> events);
    WebSocketServer(const WebSocketServer &) = delete;
    WebSocketServer &operator=(const WebSocketServer &) = delete;

    bool listen(const boost::asio::ip::address &address, std::uint16_t port, std::string *error);

private:
    struct Listener;
    std::shared_ptr<Listener> m_listener;

public:
    ~WebSocketServer();
};
} // namespace nukleus

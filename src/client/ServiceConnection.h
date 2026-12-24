#pragma once

#include "Timer.h"
#include "WebSocket.h"

#include <nukleus/protocol/Json.h>

#include <boost/asio/ip/tcp.hpp>

#include <functional>
#include <memory>
#include <string>

namespace nukleus
{
constexpr std::uint16_t DefaultServicePort = 9384;

// One WebSocket connection to nukleusd, which introduces itself with the token as soon as it opens. The answer,
// "authenticated" or an error, is an ordinary message.
class ServiceConnection
{
public:
    struct Handlers
    {
        std::function<void(const Json &)> message;
        std::function<void(std::string)> binary = {};
        // The connection ended, or could not be opened: then opened is false and error says why.
        std::function<void(bool opened, const std::string &error)> closed;
    };

    ServiceConnection(boost::asio::io_context &context, Handlers handlers);
    ~ServiceConnection() { close(); }
    ServiceConnection(const ServiceConnection &) = delete;
    ServiceConnection &operator=(const ServiceConnection &) = delete;

    // Drops the current connection, if any, and opens another one.
    void open(const std::string &host, std::uint16_t port, const std::string &token);
    // Nothing is reported for a connection closed from here.
    void close();
    void send(const Json &message);
    void sendBinary(std::string bytes);

private:
    struct Attempt;
    void failed(const std::string &error);

    boost::asio::io_context &m_context;
    Handlers m_handlers;
    std::shared_ptr<Attempt> m_attempt;
};
} // namespace nukleus

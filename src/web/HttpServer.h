#pragma once

#include "HostRules.h"

#include <boost/asio/io_context.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nukleus::web
{
struct HttpRequest
{
    std::string method;
    std::string path; // The target without its query.
    std::string query;
    std::map<std::string, std::string, std::less<>> headers; // Names in lower case.
    std::string body;
    Address peer;

    bool hasHeader(std::string_view name) const { return headers.find(name) != headers.end(); }
    // Empty when the request has no such header.
    std::string header(std::string_view name) const;
};

struct HttpResponse
{
    int status = 200;
    std::string contentType = "text/plain; charset=utf-8";
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

// May be called later, or never.
using HttpResponder = std::function<void(HttpResponse)>;
using HttpHandler = std::function<void(const HttpRequest &, HttpResponder)>;

struct HttpServerOptions
{
    std::optional<Address> lanAddress; // Second listen address besides 127.0.0.1.
    std::uint16_t port = 0;            // 0 picks a free port.
    std::string hostName;              // The name the `Host` header may carry.
    std::chrono::milliseconds idleTimeout = std::chrono::minutes(1);
    int maximumConnections = 16;
    std::size_t maximumHeaderBytes = 16 * 1024;
    std::size_t maximumBodyBytes = 100 * 1024 * 1024;
    int maximumBodiesInFlight = 2;
    std::optional<Address> peerForTests; // Every peer counts as this address.
};

// A minimal HTTP/1.1 server: one request per connection, GET and POST only.
class HttpServer
{
public:
    HttpServer(boost::asio::io_context &context, HttpServerOptions options, HttpHandler handler);
    ~HttpServer();
    HttpServer(const HttpServer &) = delete;
    HttpServer &operator=(const HttpServer &) = delete;

    bool listen(std::string *error);
    std::uint16_t port() const;
    std::vector<Address> listenAddresses() const;
    int openConnections() const;
    int bodiesInFlight() const;

private:
    class Connection;
    struct Listener;
    struct State;
    std::shared_ptr<State> m_state;
};
} // namespace nukleus::web

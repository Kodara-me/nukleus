#include "HttpServer.h"

#include "Log.h"
#include "Timer.h"

#include <boost/asio/buffer.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <set>
#include <utility>

namespace nukleus::web
{
namespace
{
namespace asio = boost::asio;
using asio::ip::tcp;
using boost::system::error_code;

constexpr auto DrainGrace = std::chrono::seconds(1);
constexpr auto AcceptRetryDelay = std::chrono::milliseconds(100);
constexpr std::size_t ReadBytes = 64 * 1024;

std::string_view reasonPhrase(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    default: return "Status";
    }
}

std::string_view withoutSpaces(std::string_view text)
{
    constexpr std::string_view Spaces = " \t\r\n\v\f";
    const auto start = text.find_first_not_of(Spaces);
    if (start == std::string_view::npos) return {};
    return text.substr(start, text.find_last_not_of(Spaces) - start + 1);
}

bool contains(const std::vector<std::string> &values, const std::string &value)
{
    return std::find(values.begin(), values.end(), value) != values.end();
}
} // namespace

std::string HttpRequest::header(std::string_view name) const
{
    const auto found = headers.find(name);
    return found == headers.end() ? std::string() : found->second;
}

// What the listeners and the connections share. Once stopped, nothing calls the handler any more.
struct HttpServer::State
{
    State(asio::io_context &ioContext, HttpServerOptions serverOptions, HttpHandler requestHandler)
        : context(ioContext), options(std::move(serverOptions)), handler(std::move(requestHandler))
    {
    }

    asio::io_context &context;
    HttpServerOptions options;
    HttpHandler handler;
    std::vector<std::shared_ptr<Listener>> listeners;
    std::set<std::shared_ptr<Connection>> connections;
    std::vector<std::string> acceptedHosts;
    std::uint16_t port = 0;
    int counted = 0;
    int bodiesInFlight = 0;
};

class HttpServer::Connection : public std::enable_shared_from_this<HttpServer::Connection>
{
public:
    Connection(State &state, tcp::socket socket)
        : m_state(state), m_socket(std::move(socket)), m_idle(state.context), m_counted(state.counted < state.options.maximumConnections)
    {
        if (m_counted) ++m_state.counted;
    }

    // The checks that come before reading anything.
    void begin()
    {
        error_code gone;
        m_request.peer = m_socket.remote_endpoint(gone).address();
        if (gone) { close(); return; }
        if (m_state.options.peerForTests) m_request.peer = *m_state.options.peerForTests;
        if (!m_counted) refuse(503, "The service is busy.");
        else if (!isAllowedSource(m_request.peer)) refuse(403, "Forbidden.");
        else restartIdle();
        read();
    }

    void close()
    {
        if (std::exchange(m_closed, true)) return;
        m_idle.stop();
        error_code ignored;
        m_socket.close(ignored);
        if (m_counted) --m_state.counted;
        endBody();
        m_state.connections.erase(shared_from_this());
    }

private:
    enum class Phase { Head, Body, Handling, Writing, Draining };

    void restartIdle()
    {
        m_idle.start(m_state.options.idleTimeout, [this] { close(); });
    }

    void endBody()
    {
        if (std::exchange(m_inFlight, false)) --m_state.bodiesInFlight;
    }

    void read()
    {
        if (m_closed) return;
        m_socket.async_read_some(asio::buffer(m_chunk), [self = shared_from_this()](error_code error, std::size_t size) {
            if (self->m_closed) return;
            if (error) {
                // A client may end its side and still wait for the answer.
                const bool answering = self->m_phase == Phase::Handling || self->m_phase == Phase::Writing;
                if (error != asio::error::eof || !answering) self->close();
                return;
            }
            self->received({self->m_chunk.data(), size});
            self->read();
        });
    }

    void received(std::string_view data)
    {
        // Past the request nothing more is expected: what comes is dropped.
        if (m_phase != Phase::Head && m_phase != Phase::Body) return;
        restartIdle();
        if (m_phase == Phase::Head) {
            m_head += data;
            parseHead();
        } else {
            m_request.body += data;
            checkBody();
        }
    }

    void parseHead()
    {
        const auto limit = m_state.options.maximumHeaderBytes;
        const auto end = m_head.find("\r\n\r\n");
        if (end == std::string::npos ? m_head.size() > limit : end + 4 > limit) {
            refuse(431, "Request header too large.");
            return;
        }
        if (end == std::string::npos) return;
        const auto rest = m_head.substr(end + 4);
        m_head.resize(end);
        if (!parseLines(std::exchange(m_head, {}))) {
            refuse(400, "Malformed request.");
            return;
        }
        std::size_t length = 0;
        if (!acceptHead(length)) return;
        if (rest.size() > length) {
            refuse(400, "Malformed request.");
            return;
        }
        m_bodyLength = length;
        m_request.body = rest;
        m_phase = Phase::Body;
        if (rest.size() < length) {
            if (m_state.bodiesInFlight >= m_state.options.maximumBodiesInFlight) {
                refuse(503, "The service is busy.");
                return;
            }
            ++m_state.bodiesInFlight;
            m_inFlight = true;
        }
        checkBody();
    }

    // Fills the request from its lines. False when one is malformed.
    bool parseLines(std::string_view head)
    {
        bool first = true;
        while (first || !head.empty()) {
            const auto stop = head.find("\r\n");
            const auto line = head.substr(0, stop);
            head = stop == std::string_view::npos ? std::string_view() : head.substr(stop + 2);
            if (!(first ? parseRequestLine(line) : parseHeader(line))) return false;
            first = false;
        }
        return true;
    }

    bool parseRequestLine(std::string_view line)
    {
        const auto first = line.find(' ');
        if (first == std::string_view::npos) return false;
        const auto second = line.find(' ', first + 1);
        if (second == std::string_view::npos || line.find(' ', second + 1) != std::string_view::npos) return false;
        if (!line.substr(second + 1).starts_with("HTTP/1.")) return false;
        const auto target = line.substr(first + 1, second - first - 1);
        const auto cut = target.find('?');
        m_request.method = line.substr(0, first);
        m_request.path = target.substr(0, cut);
        if (cut != std::string_view::npos) m_request.query = target.substr(cut + 1);
        return target.starts_with('/');
    }

    bool parseHeader(std::string_view line)
    {
        const auto colon = line.find(':');
        if (line.find_first_of("\r\n") != std::string_view::npos || colon == std::string_view::npos || colon == 0) return false;
        if (line.front() == ' ' || line.front() == '\t') return false;
        const auto name = lowerAscii(withoutSpaces(line.substr(0, colon)));
        if ((name == "host" || name == "content-length") && m_request.hasHeader(name)) return false;
        m_request.headers[name] = withoutSpaces(line.substr(colon + 1));
        return true;
    }

    // Answers a request that is refused before its body is read, and returns false then.
    bool acceptHead(std::size_t &length)
    {
        const auto refused = [this](int status, std::string_view message) { refuse(status, message); return false; };
        const bool post = m_request.method == "POST";
        const auto &hosts = m_state.acceptedHosts;
        if (!contains(hosts, lowerAscii(m_request.header("host")))) return refused(403, "Forbidden.");
        if (post && m_request.hasHeader("origin")) {
            const auto origin = lowerAscii(m_request.header("origin"));
            if (!origin.starts_with("http://") || !contains(hosts, origin.substr(7))) return refused(403, "Forbidden.");
        }
        if (m_request.hasHeader("transfer-encoding")) return refused(501, "Transfer-Encoding is not supported.");
        if (m_request.hasHeader("content-length")) {
            const auto value = m_request.header("content-length");
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), length);
            if (error != std::errc() || end != value.data() + value.size()) return refused(400, "Malformed request.");
        } else if (post) {
            return refused(411, "Content-Length is required.");
        }
        if (length > m_state.options.maximumBodyBytes) return refused(413, "Request body too large.");
        if (!post && m_request.method != "GET") return refused(405, "Only GET and POST are supported.");
        if (!post && length > 0) return refused(400, "A GET request has no body.");
        return true;
    }

    void checkBody()
    {
        if (m_request.body.size() < m_bodyLength) return;
        if (m_request.body.size() > m_bodyLength) {
            refuse(400, "Malformed request.");
            return;
        }
        endBody();
        m_phase = Phase::Handling;
        m_idle.stop();
        m_state.handler(m_request, [weak = weak_from_this()](HttpResponse response) {
            if (const auto self = weak.lock(); self && !self->m_closed) self->send(std::move(response), Phase::Handling);
        });
        std::string().swap(m_request.body);
    }

    // Answers without having read the whole request.
    void refuse(int status, std::string_view message)
    {
        endBody();
        HttpResponse response;
        response.status = status;
        response.body = std::string(message) + "\n";
        if (status == 405) response.headers.emplace_back("Allow", "GET, POST");
        m_refused = true;
        send(std::move(response), m_phase);
    }

    void send(HttpResponse response, Phase expected)
    {
        if (m_phase != expected || m_phase == Phase::Writing || m_phase == Phase::Draining) return;
        m_phase = Phase::Writing;
        m_outgoing = "HTTP/1.1 " + std::to_string(response.status) + " " + std::string(reasonPhrase(response.status)) + "\r\n";
        m_outgoing += "Content-Type: " + response.contentType + "\r\n";
        m_outgoing += "Content-Length: " + std::to_string(response.body.size()) + "\r\nConnection: close\r\n";
        for (const auto &[name, value] : response.headers) m_outgoing += name + ": " + value + "\r\n";
        m_outgoing += "\r\n";
        m_outgoing += response.body;
        writeSome(0);
    }

    // The time limit is on each piece the client takes, not on the whole answer.
    void writeSome(std::size_t position)
    {
        restartIdle();
        const auto left = std::string_view(m_outgoing).substr(position);
        m_socket.async_write_some(asio::buffer(left), [self = shared_from_this(), position](error_code error, std::size_t size) {
            if (self->m_closed) return;
            if (error) self->close();
            else if (position + size < self->m_outgoing.size()) self->writeSome(position + size);
            else self->written();
        });
    }

    void written()
    {
        if (!m_refused) { close(); return; }
        // Closing now, with data still to read, would reset the connection and could drop the answer: end this
        // side and let the client finish.
        m_phase = Phase::Draining;
        error_code ignored;
        m_socket.shutdown(tcp::socket::shutdown_send, ignored);
        m_idle.start(DrainGrace, [this] { close(); });
    }

    State &m_state;
    tcp::socket m_socket;
    Timer m_idle;
    bool m_counted;
    bool m_inFlight = false;
    bool m_refused = false;
    bool m_closed = false;
    Phase m_phase = Phase::Head;
    std::array<char, ReadBytes> m_chunk{};
    std::string m_head;
    std::string m_outgoing;
    HttpRequest m_request;
    std::size_t m_bodyLength = 0;
};

struct HttpServer::Listener : std::enable_shared_from_this<HttpServer::Listener>
{
    explicit Listener(State &serverState) : state(serverState), acceptor(serverState.context), retry(serverState.context) {}

    State &state;
    tcp::acceptor acceptor;
    Timer retry;

    error_code listen(const tcp::endpoint &endpoint)
    {
        error_code error;
        acceptor.open(endpoint.protocol(), error);
#ifndef _WIN32
        // On Windows this option would let another program take the port.
        if (!error) acceptor.set_option(asio::socket_base::reuse_address(true), error);
#endif
        if (!error) acceptor.bind(endpoint, error);
        if (!error) acceptor.listen(asio::socket_base::max_listen_connections, error);
        return error;
    }

    void accept()
    {
        acceptor.async_accept([self = shared_from_this()](error_code error, tcp::socket socket) {
            if (!self->acceptor.is_open()) return;
            if (error) {
                // Out of file descriptors, for example: the pending connection is still there, so wait a little.
                logWarning("[Nukleus Web] Could not accept a connection: " + error.message());
                self->retry.start(AcceptRetryDelay, [listener = self.get()] { listener->accept(); });
                return;
            }
            const auto connection = std::make_shared<Connection>(self->state, std::move(socket));
            self->state.connections.insert(connection);
            connection->begin();
            self->accept();
        });
    }

    void close()
    {
        retry.stop();
        error_code ignored;
        acceptor.close(ignored);
    }
};

HttpServer::HttpServer(asio::io_context &context, HttpServerOptions options, HttpHandler handler)
    : m_state(std::make_shared<State>(context, std::move(options), std::move(handler)))
{
}

HttpServer::~HttpServer()
{
    for (const auto &listener : m_state->listeners) listener->close();
    const auto connections = m_state->connections;
    for (const auto &connection : connections) connection->close();
}

bool HttpServer::listen(std::string *error)
{
    const auto &options = m_state->options;
    std::vector<Address> addresses{asio::ip::address_v4::loopback()};
    if (options.lanAddress && *options.lanAddress != addresses.front()) addresses.push_back(*options.lanAddress);
    m_state->port = options.port;
    for (const auto &address : addresses) {
        const auto listener = std::make_shared<Listener>(*m_state);
        if (const auto failure = listener->listen({address, m_state->port}); failure) {
            *error = "Cannot listen on " + address.to_string() + ":" + std::to_string(m_state->port) + ": " + failure.message();
            m_state->listeners.clear();
            return false;
        }
        error_code ignored;
        m_state->port = listener->acceptor.local_endpoint(ignored).port();
        m_state->listeners.push_back(listener);
    }
    m_state->acceptedHosts = acceptedHostValues(options.hostName, options.lanAddress, m_state->port);
    for (const auto &listener : m_state->listeners) listener->accept();
    return true;
}

std::uint16_t HttpServer::port() const { return m_state->port; }

std::vector<Address> HttpServer::listenAddresses() const
{
    std::vector<Address> addresses;
    error_code ignored;
    for (const auto &listener : m_state->listeners) addresses.push_back(listener->acceptor.local_endpoint(ignored).address());
    return addresses;
}

int HttpServer::openConnections() const { return m_state->counted; }
int HttpServer::bodiesInFlight() const { return m_state->bodiesInFlight; }
} // namespace nukleus::web

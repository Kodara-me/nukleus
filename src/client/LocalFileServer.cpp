#include "LocalFileServer.h"

#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http.hpp>

#include <utility>

namespace nukleus
{
namespace
{
namespace beast = boost::beast;
namespace http = beast::http;
using boost::asio::ip::tcp;
using boost::system::error_code;

constexpr std::uint32_t MaximumHeaderBytes = 16 * 1024;
constexpr auto IdleTimeout = std::chrono::minutes(1);

std::string percentEncoded(std::string_view text)
{
    static constexpr std::string_view Unreserved = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    static constexpr std::string_view Digits = "0123456789ABCDEF";
    std::string encoded;
    for (const char character : text) {
        if (Unreserved.find(character) != std::string_view::npos) { encoded += character; continue; }
        const auto byte = static_cast<unsigned char>(character);
        encoded += {'%', Digits[byte >> 4], Digits[byte & 15]};
    }
    return encoded;
}
} // namespace

struct LocalFileServer::State : std::enable_shared_from_this<LocalFileServer::State>
{
    explicit State(boost::asio::io_context &context) : acceptor(context) {}

    // One request and its answer.
    struct Exchange
    {
        explicit Exchange(tcp::socket socket) : stream(std::move(socket)) { parser.header_limit(MaximumHeaderBytes); }

        beast::tcp_stream stream;
        beast::flat_buffer buffer;
        http::request_parser<http::empty_body> parser;
        http::response<http::file_body> file;
        http::response<http::empty_body> refusal{http::status::not_found, 11};
        std::optional<http::response_serializer<http::file_body>> serializer;
    };

    tcp::acceptor acceptor;
    std::map<std::string, files::Path> served; // By request target.

    bool listen()
    {
        if (acceptor.is_open()) return true;
        error_code error;
        const tcp::endpoint endpoint(boost::asio::ip::address_v4::loopback(), 0);
        acceptor.open(endpoint.protocol(), error);
        if (!error) acceptor.bind(endpoint, error);
        if (!error) acceptor.listen(boost::asio::socket_base::max_listen_connections, error);
        if (error) {
            error_code ignored;
            acceptor.close(ignored);
            return false;
        }
        accept();
        return true;
    }

    void accept()
    {
        acceptor.async_accept([self = shared_from_this()](error_code error, tcp::socket socket) {
            if (!self->acceptor.is_open()) return;
            if (!error) self->answer(std::make_shared<Exchange>(std::move(socket)));
            self->accept();
        });
    }

    void answer(const std::shared_ptr<Exchange> &exchange)
    {
        exchange->stream.expires_after(IdleTimeout);
        http::async_read(exchange->stream, exchange->buffer, exchange->parser, [self = shared_from_this(), exchange](error_code error, std::size_t) {
            if (error) return;
            const auto &request = exchange->parser.get();
            const auto file = self->served.find(std::string(request.target()));
            error_code failure;
            if (request.method() == http::verb::get && file != self->served.end())
                exchange->file.body().open(files::toUtf8(file->second).c_str(), beast::file_mode::scan, failure);
            if (failure || !exchange->file.body().is_open()) {
                exchange->refusal.keep_alive(false);
                exchange->refusal.prepare_payload();
                http::async_write(exchange->stream, exchange->refusal, [exchange](error_code, std::size_t) {});
                return;
            }
            exchange->file.keep_alive(false);
            exchange->file.prepare_payload();
            exchange->serializer.emplace(exchange->file);
            sendSome(exchange);
        });
    }

    // Piece by piece: the limit is on the wait for each one, not on the whole file.
    static void sendSome(const std::shared_ptr<Exchange> &exchange)
    {
        exchange->stream.expires_after(IdleTimeout);
        http::async_write_some(exchange->stream, *exchange->serializer, [exchange](error_code error, std::size_t) {
            if (!error && !exchange->serializer->is_done()) sendSome(exchange);
        });
    }
};

LocalFileServer::LocalFileServer(boost::asio::io_context &context) : m_state(std::make_shared<State>(context)) {}

LocalFileServer::~LocalFileServer()
{
    error_code ignored;
    m_state->acceptor.close(ignored);
}

std::optional<std::string> LocalFileServer::add(const files::Path &file)
{
    if (!files::isReadableFile(file) || !m_state->listen()) return std::nullopt;
    const auto target = "/" + files::randomHex(32) + "/" + percentEncoded(files::toUtf8(file.filename()));
    m_state->served[target] = files::absolute(file);
    error_code error;
    const auto port = m_state->acceptor.local_endpoint(error).port();
    return "http://127.0.0.1:" + std::to_string(port) + target;
}
} // namespace nukleus

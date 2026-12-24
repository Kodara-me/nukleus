#include "LoopbackHttp.h"

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>

#include <utility>

namespace nukleus
{
namespace asio = boost::asio;
namespace http = boost::beast::http;
using boost::system::error_code;

struct LoopbackHttp::Exchange : std::enable_shared_from_this<LoopbackHttp::Exchange>
{
    Exchange(asio::io_context &context, Handler function) : socket(context), handler(std::move(function)) {}

    asio::ip::tcp::socket socket;
    Handler handler;
    http::request<http::string_body> request;
    http::response_parser<http::string_body> parser;
    boost::beast::flat_buffer buffer;

    void finish(error_code error)
    {
        if (!handler) return;
        LoopbackReply reply;
        if (error) {
            reply.tooLarge = error == http::error::body_limit;
            reply.error = error.message();
        } else {
            reply.status = parser.get().result_int();
            reply.body = std::move(parser.get().body());
        }
        // The handler may destroy the LoopbackHttp.
        std::exchange(handler, {})(reply);
    }

    void run(std::uint16_t port)
    {
        const asio::ip::tcp::endpoint server(asio::ip::address_v4::loopback(), port);
        socket.async_connect(server, [self = shared_from_this()](error_code connectError) {
            if (connectError) { self->finish(connectError); return; }
            http::async_write(self->socket, self->request, [self](error_code writeError, std::size_t) {
                if (writeError) { self->finish(writeError); return; }
                http::async_read(self->socket, self->buffer, self->parser,
                                 [self](error_code readError, std::size_t) { self->finish(readError); });
            });
        });
    }
};

LoopbackHttp::LoopbackHttp(asio::io_context &context, Request request, Handler handler)
    : m_exchange(std::make_shared<Exchange>(context, std::move(handler)))
{
    auto &message = m_exchange->request;
    message.method(request.body.empty() ? http::verb::get : http::verb::post);
    message.target(request.target);
    message.version(11);
    message.set(http::field::host, "127.0.0.1:" + std::to_string(request.port));
    message.set(http::field::authorization, "Bearer " + request.bearer);
    message.set(http::field::content_type, "application/json");
    message.set(http::field::connection, "close");
    message.body() = std::move(request.body);
    message.prepare_payload();
    m_exchange->parser.body_limit(request.maximumReplyBytes);
    m_exchange->run(request.port);
}

LoopbackHttp::~LoopbackHttp()
{
    m_exchange->handler = {};
    error_code ignored;
    m_exchange->socket.close(ignored);
}
} // namespace nukleus

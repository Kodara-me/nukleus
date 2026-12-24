#pragma once

#include <boost/asio/io_context.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace nukleus
{
struct LoopbackReply
{
    int status = 0; // 0 when no complete reply arrived; error then says why.
    std::string body;
    std::string error;
    bool tooLarge = false;
};

// One HTTP exchange with a server on 127.0.0.1. Destroying it abandons the exchange: its handler is not called.
class LoopbackHttp
{
public:
    struct Request
    {
        std::uint16_t port = 0;
        std::string target;
        std::string bearer;
        std::string body = {}; // JSON, sent with POST; empty for a GET.
        std::uint64_t maximumReplyBytes = 1024 * 1024;
    };
    using Handler = std::function<void(const LoopbackReply &)>;

    LoopbackHttp(boost::asio::io_context &context, Request request, Handler handler);
    ~LoopbackHttp();
    LoopbackHttp(const LoopbackHttp &) = delete;
    LoopbackHttp &operator=(const LoopbackHttp &) = delete;

private:
    struct Exchange;
    std::shared_ptr<Exchange> m_exchange;
};
} // namespace nukleus

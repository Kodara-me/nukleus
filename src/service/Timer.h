#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>

#include <chrono>
#include <functional>
#include <memory>

namespace nukleus
{
// Calls a function once, from the event loop. Restarting, stopping or destroying the timer drops a call that
// has not run yet, even one the event loop already holds.
class Timer
{
public:
    explicit Timer(boost::asio::io_context &context) : m_timer(context) {}
    ~Timer() { stop(); }

    void start(std::chrono::milliseconds delay, std::function<void()> function)
    {
        m_token = std::make_shared<char>();
        m_timer.expires_after(delay);
        m_timer.async_wait([token = std::weak_ptr(m_token), function = std::move(function)](boost::system::error_code error) {
            if (!error && !token.expired()) function();
        });
    }

    void stop()
    {
        m_token.reset();
        m_timer.cancel();
    }

private:
    boost::asio::steady_timer m_timer;
    std::shared_ptr<char> m_token;
};
} // namespace nukleus

#pragma once

#include "Files.h"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <map>
#include <memory>
#include <optional>
#include <string>

namespace nukleus
{
// Hands files of this user to the daemon, which cannot read them itself, over HTTP on 127.0.0.1. Only the files
// added are served, each under an address nobody can guess.
class LocalFileServer
{
public:
    explicit LocalFileServer(boost::asio::io_context &context);
    ~LocalFileServer();
    LocalFileServer(const LocalFileServer &) = delete;
    LocalFileServer &operator=(const LocalFileServer &) = delete;

    // The URL of the file, or nothing when it cannot be read or served.
    std::optional<std::string> add(const files::Path &file);

private:
    struct State;
    std::shared_ptr<State> m_state;
};
} // namespace nukleus

#pragma once

#include "HostRules.h"
#include "ServiceConnection.h"

#include <chrono>

namespace nukleus::web
{
struct WebConfig
{
    std::optional<Address> lanAddress; // IPv4 address to listen on besides 127.0.0.1.
    std::uint16_t port = 9385;
    std::string hostName; // This host's name, for the `Host` check.
    std::string backendHost = "127.0.0.1";
    std::uint16_t backendPort = DefaultPort;
    std::string backendToken; // The LAN token, read from its file for a host that is not loopback only.
    std::chrono::milliseconds idleTimeout = std::chrono::minutes(1);
    std::chrono::milliseconds reconnectInterval = std::chrono::seconds(5);

    // Reads NUKLEUS_WEB_LISTEN, NUKLEUS_WEB_BACKEND_HOST and NUKLEUS_WEB_BACKEND_TOKEN_FILE.
    // On failure, returns nothing, with a message that never holds the token.
    static std::optional<WebConfig> fromEnvironment(std::string *error);
};
} // namespace nukleus::web

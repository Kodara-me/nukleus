#include "WebConfig.h"

#include "Files.h"

#include <nukleus/protocol/Text.h>

#include <boost/asio/ip/host_name.hpp>

namespace nukleus::web
{
std::optional<WebConfig> WebConfig::fromEnvironment(std::string *error)
{
    WebConfig config;
    boost::system::error_code failure;
    config.hostName = boost::asio::ip::host_name(failure);

    if (const auto listen = text::trimmed(environmentValue("NUKLEUS_WEB_LISTEN")); !listen.empty()) {
        const auto address = boost::asio::ip::make_address_v4(listen, failure);
        if (failure || address.is_unspecified() || address.is_multicast()) {
            *error = "NUKLEUS_WEB_LISTEN must be an IPv4 address of this host.";
            return std::nullopt;
        }
        if (!isAllowedSource(address)) {
            *error = "NUKLEUS_WEB_LISTEN must be a private or link-local address: the service answers no other.";
            return std::nullopt;
        }
        config.lanAddress = address;
    }

    if (const auto host = text::trimmed(environmentValue("NUKLEUS_WEB_BACKEND_HOST")); !host.empty()) config.backendHost = host;
    if (isLoopbackHost(config.backendHost)) return config;

    const auto path = text::trimmed(environmentValue("NUKLEUS_WEB_BACKEND_TOKEN_FILE"));
    if (path.empty()) {
        *error = "NUKLEUS_WEB_BACKEND_TOKEN_FILE is required for a backend host that is not loopback.";
        return std::nullopt;
    }
    const auto token = files::read(files::fromUtf8(path));
    if (!token) {
        *error = "Cannot read the backend token file " + path + ".";
        return std::nullopt;
    }
    config.backendToken = text::trimmed(*token);
    if (config.backendToken.empty()) {
        *error = "The backend token file " + path + " is empty.";
        return std::nullopt;
    }
    return config;
}
} // namespace nukleus::web

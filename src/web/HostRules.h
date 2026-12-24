#pragma once

#include <boost/asio/ip/address.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus::web
{
using Address = boost::asio::ip::address;

// ASCII letters in lower case, as host names and header names are compared.
std::string lowerAscii(std::string_view text);

// True for a source address the service answers: loopback, private (10.0.0.0/8, 172.16.0.0/12,
// 192.168.0.0/16) or IPv4 link-local (169.254.0.0/16). IPv4-mapped IPv6 addresses count as their IPv4 form.
bool isAllowedSource(const Address &address);

// True when the backend host name or address designates this machine's loopback.
bool isLoopbackHost(std::string_view host);

// The token to present to nukleusd at this host: none for loopback, the configured one otherwise.
std::string tokenForBackendHost(std::string_view host, const std::string &configuredToken);

// The `Host` header values accepted on a port, lower case: 127.0.0.1, localhost, the LAN address when one is
// configured, the host's name, its first label and that label followed by `.local`.
std::vector<std::string> acceptedHostValues(std::string_view hostName, const std::optional<Address> &lanAddress, std::uint16_t port);
} // namespace nukleus::web

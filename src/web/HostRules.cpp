#include "HostRules.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>

namespace nukleus::web
{
namespace ip = boost::asio::ip;

namespace
{
Address withoutMapping(const Address &address)
{
    if (address.is_v6() && address.to_v6().is_v4_mapped()) return ip::make_address_v4(ip::v4_mapped, address.to_v6());
    return address;
}
} // namespace

std::string lowerAscii(std::string_view text)
{
    std::string lower(text);
    for (char &character : lower)
        if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
    return lower;
}

bool isAllowedSource(const Address &address)
{
    const auto candidate = withoutMapping(address);
    if (candidate.is_loopback()) return true;
    if (!candidate.is_v4()) return false;
    const auto value = candidate.to_v4().to_uint();
    const auto inNetwork = [value](std::uint32_t network, int bits) { return value >> (32 - bits) == network >> (32 - bits); };
    return inNetwork(0x0A000000, 8) || inNetwork(0xAC100000, 12) || inNetwork(0xC0A80000, 16) || inNetwork(0xA9FE0000, 16);
}

bool isLoopbackHost(std::string_view host)
{
    const auto name = lowerAscii(text::trimmed(host));
    if (name == "localhost") return true;
    boost::system::error_code notAnAddress;
    const auto address = ip::make_address(name, notAnAddress);
    return !notAnAddress && withoutMapping(address).is_loopback();
}

std::string tokenForBackendHost(std::string_view host, const std::string &configuredToken)
{
    return isLoopbackHost(host) ? std::string() : configuredToken;
}

std::vector<std::string> acceptedHostValues(std::string_view hostName, const std::optional<Address> &lanAddress, std::uint16_t port)
{
    std::vector<std::string> names{"127.0.0.1", "localhost"};
    if (lanAddress) names.push_back(lanAddress->to_string());
    if (const auto name = lowerAscii(text::trimmed(hostName)); !name.empty()) {
        const auto label = name.substr(0, name.find('.'));
        names.insert(names.end(), {name, label, label + ".local"});
    }
    std::vector<std::string> values;
    for (const auto &name : names) {
        auto value = name + ":" + std::to_string(port);
        if (std::find(values.begin(), values.end(), value) == values.end()) values.push_back(std::move(value));
    }
    return values;
}
} // namespace nukleus::web

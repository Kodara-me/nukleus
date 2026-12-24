#pragma once

#include "Files.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus
{
// A URL as people paste it: characters that should be percent-encoded are accepted, and encoded when it is used.
struct Url
{
    std::string scheme; // Lower case.
    std::string userInfo;
    std::string host; // Lower case, without the brackets of an IPv6 address.
    int port = -1;
    std::string path; // As written.
    std::optional<std::string> query;
    std::optional<std::string> fragment;

    // Nothing when the text has no scheme or an invalid port.
    static std::optional<Url> parse(std::string_view text);

    // The parts of the decoded path, without the empty ones.
    std::vector<std::string> pathSegments() const;
    // The last part of the decoded path; empty when there is none.
    std::string fileName() const;
    bool isLocalFile() const { return scheme == "file"; }
    files::Path localPath() const;
    // Without the user and the fragment.
    std::string encoded() const;
};
} // namespace nukleus

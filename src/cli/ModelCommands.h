#pragma once

#include "CommandLine.h"

#include <cstdint>
#include <iosfwd>

// The commands of nukleusctl: list, add, attach and delete.
namespace nukleus::cli
{
constexpr int Succeeded = 0;
constexpr int Failed = 1;
constexpr int InvalidUsage = 2;

struct Console
{
    std::istream &input;
    std::ostream &output;
    std::ostream &errors;
    // Whether a person can answer a question.
    bool interactive = false;
};

CommandLine commandLine();
// Runs the command against the service on this computer and returns the exit code.
int run(const CommandLine &options, std::uint16_t port, const Console &console);
} // namespace nukleus::cli

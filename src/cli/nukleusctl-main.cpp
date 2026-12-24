#include "ModelCommands.h"
#include "ServiceConnection.h"

#include <csignal>
#include <iostream>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace
{
bool standardInputIsInteractive()
{
#ifdef _WIN32
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}
} // namespace

int main(int argc, char *argv[])
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    using namespace nukleus;
    auto options = cli::commandLine();
    if (!options.parse(programArguments(argc, argv))) {
        std::cerr << options.errorText() << '\n';
        return cli::Failed;
    }
    if (options.helpRequested()) {
        std::cout << options.helpText("nukleusctl");
        return cli::Succeeded;
    }
    if (options.positional().empty()) {
        std::cout << options.helpText("nukleusctl");
        return cli::InvalidUsage;
    }
    return cli::run(options, DefaultServicePort, {std::cin, std::cout, std::cerr, standardInputIsInteractive()});
}

#include "ChildProcessJob.h"
#include "CommandLine.h"
#include "Log.h"
#include "NukleusDaemon.h"
#include "ServiceHost.h"

#include <nukleus/protocol/Text.h>

#include <boost/asio/signal_set.hpp>

#include <charconv>
#include <csignal>
#include <cstdio>

namespace
{
using namespace nukleus;

// Exit codes, also the service-specific exit codes the Service Control Manager shows after a failed start.
constexpr int StartFailed = 1;
constexpr int InvalidOptions = 2;

// Fills the configuration from the options. Returns the reason of a refusal, or an empty text.
std::string configure(const CommandLine &options, DaemonConfiguration &configuration)
{
    const auto modelsDirectory = options.value("models-dir");
    const auto configDirectory = options.value("config-dir");
    if (modelsDirectory.empty() != configDirectory.empty()) return "--models-dir and --config-dir must be given together";
    if (!modelsDirectory.empty()) {
        configuration.modelsPath = files::absolute(files::fromUtf8(modelsDirectory));
        configuration.catalogPath = files::absolute(files::fromUtf8(configDirectory)) / "catalog";
    }
    boost::system::error_code invalidAddress;
    configuration.listenAddress = boost::asio::ip::make_address(options.value("listen"), invalidAddress);
    if (invalidAddress) return "Invalid listen address";
    const auto port = options.value("port");
    const auto [end, error] = std::from_chars(port.data(), port.data() + port.size(), configuration.port);
    if (error != std::errc() || end != port.data() + port.size() || configuration.port == 0) return "Invalid port";
    if (const auto tokenFile = options.value("token-file"); !tokenFile.empty()) {
        const auto token = files::read(files::fromUtf8(tokenFile));
        if (!token) return "Could not read token file";
        configuration.token = text::trimmed(*token);
    }
    return {};
}
} // namespace

int main(int argc, char *argv[])
{
    endChildrenWithThisProcess();
#ifndef _WIN32
    // A client or a tool that goes away is an ordinary write error.
    std::signal(SIGPIPE, SIG_IGN);
#endif
    boost::asio::io_context context;
    ServiceHost host("nukleus", [&context] { context.stop(); });
    host.startPending();
    if (std::string error; !installLogFileFromEnvironment(&error)) report(LogLevel::Warning, error);
    CommandLine options("Nukleus model and job service");
    options.addOption("listen", "Optional LAN IPv4 address; 127.0.0.1 is always also bound (default: 127.0.0.1).", "address", "127.0.0.1");
    options.addOption("port", "WebSocket port.", "port", std::to_string(DefaultPort));
    options.addOption("token-file", "File containing the shared LAN token.", "path");
    options.addOption("models-dir", "Model weight directory; requires --config-dir (default: $XDG_DATA_HOME/nukleus/models).", "path");
    options.addOption("config-dir", "Configuration directory holding the model catalogue in catalog/; requires --models-dir.", "path");
    if (!options.parse(programArguments(argc, argv))) {
        report(LogLevel::Error, options.errorText());
        return host.isService() ? host.failed(InvalidOptions) : StartFailed;
    }
    if (options.helpRequested() && !host.isService()) {
        std::fputs(options.helpText("nukleusd").c_str(), stdout);
        return 0;
    }
    DaemonConfiguration configuration;
    if (const auto error = configure(options, configuration); !error.empty()) {
        report(LogLevel::Error, error);
        return host.failed(InvalidOptions);
    }
    {
        // Its end, with the event loop's, closes the listeners and the running job's processes.
        NukleusDaemon daemon(context, configuration);
        if (std::string error; !daemon.start(&error)) {
            report(LogLevel::Error, error);
            return host.failed(StartFailed);
        }
        const auto port = std::to_string(configuration.port);
        auto listening = "Nukleus listening on 127.0.0.1:" + port;
        if (!configuration.listenAddress.is_loopback()) listening += " and " + configuration.listenAddress.to_string() + ":" + port;
        report(LogLevel::Info, listening);
        boost::asio::signal_set signals(context, SIGINT, SIGTERM);
        signals.async_wait([&context](boost::system::error_code error, int) { if (!error) context.stop(); });
        host.running();
        context.run();
    }
    host.stopped();
    return 0;
}

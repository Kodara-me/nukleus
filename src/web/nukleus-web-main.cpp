#include "Log.h"
#include "ServiceHost.h"
#include "WebService.h"

#include <boost/asio/signal_set.hpp>

#include <csignal>

int main()
{
    using namespace nukleus;
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    boost::asio::io_context context;
    ServiceHost host("nukleus-web", [&context] { context.stop(); });
    host.startPending();
    std::string error;
    if (!installLogFileFromEnvironment(&error)) report(LogLevel::Warning, "nukleus-web: " + error);
    const auto config = web::WebConfig::fromEnvironment(&error);
    if (!config) {
        report(LogLevel::Error, "nukleus-web: " + error);
        return host.failed(1);
    }
    {
        // Its end, with the event loop's, closes the HTTP server and the connection to Nukleus.
        web::WebService service(context, *config);
        if (!service.start(&error)) {
            report(LogLevel::Error, "nukleus-web: " + error);
            return host.failed(1);
        }
        boost::asio::signal_set signals(context, SIGINT, SIGTERM);
        signals.async_wait([&context](boost::system::error_code failure, int) { if (!failure) context.stop(); });
        host.running();
        context.run();
    }
    host.stopped();
    return 0;
}

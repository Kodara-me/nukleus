#include "ChildProcess.h"
#include "ChildProcessJob.h"

#include <cstdio>
#include <thread>

// Stands in for the daemon in the Windows test of its children's lifetime: it ties its children to itself, starts one
// that runs long, prints its process ID and waits to be killed.
int main()
{
    if (!nukleus::endChildrenWithThisProcess()) return 2;
    boost::asio::io_context context;
    nukleus::ChildProcess child(context);
    if (!child.start({nukleus::files::findExecutable("ping"), {"-n", "120", "127.0.0.1"}}, {}, {})) return 3;
    std::printf("%lld\n", static_cast<long long>(child.id()));
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::minutes(5));
    return 0;
}

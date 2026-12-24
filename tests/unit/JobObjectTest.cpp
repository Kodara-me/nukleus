#include "TestDaemon.h"

#include <cstdio>

// Windows: a process that dies without a word, as from Task Manager, takes its children with it.
int main()
{
    boost::asio::io_context context;
    nukleus::ChildProcess holder(context);
    std::string id;
    holder.start({NUKLEUS_JOB_HOLDER, {}}, [&id](std::string_view bytes, bool standardError) { if (!standardError) id += bytes; }, {});
    const auto running = [&id] { return nukleus::test::processExists(id); };
    if (!nukleus::test::eventually([&] { context.restart(); context.poll(); return id.find('\n') != std::string::npos; }) || !running()) {
        std::puts("the child did not start");
        return 1;
    }
    holder.kill();
    if (nukleus::test::eventually([&] { return !running(); })) return 0;
    std::puts("the child outlived its parent");
    return 1;
}

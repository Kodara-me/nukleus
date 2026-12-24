#pragma once

#include "ChildProcess.h"
#include "Timer.h"

#include <chrono>
#include <functional>
#include <string>

namespace nukleus
{
// Owns the processes of one external tool run: the started process and everything it starts in turn, so that
// stopping the run leaves nothing behind (a Python virtual environment's launcher starts the real interpreter as
// its own child). Windows puts the process in a job object of its own, nested in the daemon's; Linux uses the
// process group ChildProcess gives it.
//
// Use: start the ChildProcess suspended, attach() it at once, stop() to end the whole tree.
class ProcessTree
{
public:
    explicit ProcessTree(boost::asio::io_context &context) : m_poll(context) {}
    // Kills what remains of the tree.
    ~ProcessTree();
    ProcessTree(const ProcessTree &) = delete;
    ProcessTree &operator=(const ProcessTree &) = delete;

    // Takes the started process into the tree, before it can start a child. Returns false, with the reason in
    // error, when it could not; the caller then ends the process itself.
    bool attach(const ChildProcess &process, std::string *error = nullptr);
    // True while a process of the tree remains.
    bool isRunning() const;
    // Ends every process of the tree and, once none remains, calls ended from the event loop. Linux sends SIGTERM
    // to the group, then SIGKILL after a short grace period; Windows ends the job object at once. A second call
    // changes nothing.
    void stop(std::function<void()> ended);

private:
    void poll();
    void terminate(bool force);

    Timer m_poll;
    std::function<void()> m_ended;
    std::chrono::steady_clock::time_point m_stopTime;
    bool m_stopping = false;
    bool m_forced = false;
#ifdef _WIN32
    void *m_job = nullptr;
#else
    std::int64_t m_group = 0;
#endif
};
} // namespace nukleus

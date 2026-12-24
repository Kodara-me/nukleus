#pragma once

#include "Files.h"

#include <boost/asio/io_context.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace nukleus
{
struct DownloadResult
{
    bool succeeded = false;
    bool storageFailed = false; // The file could not be written; the source was fine.
    int httpStatus = 0;         // 0 without an HTTP reply, and for a local file.
    std::string error;
    std::string redirectUrl; // Set on a redirection, which is never followed.
};

// Copies a URL (HTTP, HTTPS, or a local file) into a file, on a thread of its own. Handlers run from the event loop.
class Download
{
public:
    using ProgressHandler = std::function<void(std::int64_t received, std::optional<std::int64_t> total)>;
    using FinishedHandler = std::function<void(const DownloadResult &)>;

    Download(boost::asio::io_context &context, std::string url, files::Path target, ProgressHandler progress,
             FinishedHandler finished);
    // The same, from a file of this computer.
    Download(boost::asio::io_context &context, files::Path source, files::Path target, ProgressHandler progress,
             FinishedHandler finished);
    // Stops the transfer and closes the file; no handler is called afterwards.
    ~Download();
    Download(const Download &) = delete;
    Download &operator=(const Download &) = delete;

private:
    struct Handlers;
    class Writer;

    void start(std::function<DownloadResult(Writer &)> transfer);
    DownloadResult transferUrl(Writer &writer, const std::string &url) const;
    DownloadResult transferFile(Writer &writer, const files::Path &source) const;

    boost::asio::io_context &m_context;
    files::Path m_target;
    std::shared_ptr<Handlers> m_handlers;
    void *m_transfers = nullptr; // The curl multi handle, woken up to stop a waiting transfer.
    std::atomic_bool m_stopped = false;
    std::thread m_thread;
};
} // namespace nukleus

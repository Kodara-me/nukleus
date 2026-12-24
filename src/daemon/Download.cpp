#include "Download.h"

#include <boost/asio/post.hpp>
#include <curl/curl.h>

#include <chrono>
#include <fstream>
#include <mutex>
#include <vector>

namespace nukleus
{
namespace
{
using namespace std::chrono_literals;
constexpr auto ProgressInterval = 100ms;

struct CurlClose
{
    void operator()(CURL *handle) const { curl_easy_cleanup(handle); }
};
} // namespace

// Used from the event loop's thread only; the transfer's thread keeps a weak reference to post to.
struct Download::Handlers
{
    ProgressHandler progress;
    FinishedHandler finished;
};

// The target file and the progress events, used from the transfer's thread.
class Download::Writer
{
public:
    Writer(boost::asio::io_context &context, std::weak_ptr<Handlers> handlers, const files::Path &target)
        : m_context(context), m_handlers(std::move(handlers)), m_file(target, std::ios::binary | std::ios::trunc)
    {
    }

    bool isOpen() const { return m_opened; }
    bool failed() const { return m_failed; }
    void expect(std::int64_t total) { m_total = total > 0 ? std::optional(total) : std::nullopt; }

    bool write(const char *bytes, std::size_t size)
    {
        if (!m_file.write(bytes, static_cast<std::streamsize>(size))) { m_failed = true; return false; }
        m_received += static_cast<std::int64_t>(size);
        const auto now = std::chrono::steady_clock::now();
        if (now - m_reported >= ProgressInterval) {
            m_reported = now;
            report();
        }
        return true;
    }

    bool close()
    {
        m_file.close();
        m_failed = m_failed || m_file.fail();
        if (!m_failed) report();
        return !m_failed;
    }

private:
    void report() const
    {
        boost::asio::post(m_context, [handlers = m_handlers, received = m_received, total = m_total] {
            if (const auto current = handlers.lock(); current && current->progress) current->progress(received, total);
        });
    }

    boost::asio::io_context &m_context;
    std::weak_ptr<Handlers> m_handlers;
    std::ofstream m_file;
    const bool m_opened = m_file.is_open();
    std::int64_t m_received = 0;
    std::optional<std::int64_t> m_total;
    std::chrono::steady_clock::time_point m_reported = std::chrono::steady_clock::now();
    bool m_failed = false;
};

Download::Download(boost::asio::io_context &context, std::string url, files::Path target, ProgressHandler progress,
                   FinishedHandler finished)
    : m_context(context), m_target(std::move(target)),
      m_handlers(std::make_shared<Handlers>(std::move(progress), std::move(finished)))
{
    static std::once_flag initialized;
    std::call_once(initialized, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    m_transfers = curl_multi_init();
    start([this, url = std::move(url)](Writer &writer) { return transferUrl(writer, url); });
}

Download::Download(boost::asio::io_context &context, files::Path source, files::Path target, ProgressHandler progress,
                   FinishedHandler finished)
    : m_context(context), m_target(std::move(target)),
      m_handlers(std::make_shared<Handlers>(std::move(progress), std::move(finished)))
{
    start([this, source = std::move(source)](Writer &writer) { return transferFile(writer, source); });
}

Download::~Download()
{
    m_handlers.reset();
    m_stopped = true;
    if (m_transfers) curl_multi_wakeup(m_transfers);
    if (m_thread.joinable()) m_thread.join();
    if (m_transfers) curl_multi_cleanup(m_transfers);
}

void Download::start(std::function<DownloadResult(Writer &)> transfer)
{
    m_thread = std::thread([this, transfer = std::move(transfer), handlers = std::weak_ptr(m_handlers)] {
        DownloadResult result;
        {
            Writer writer(m_context, handlers, m_target);
            if (writer.isOpen()) result = transfer(writer);
            result.succeeded = result.succeeded && writer.close();
            result.storageFailed = !writer.isOpen() || writer.failed();
        }
        boost::asio::post(m_context, [handlers, result = std::move(result)] {
            // The handler may destroy the Download, which waits for this thread: it has nothing left to do.
            if (const auto current = handlers.lock(); current && current->finished) current->finished(result);
        });
    });
}

DownloadResult Download::transferUrl(Writer &writer, const std::string &url) const
{
    DownloadResult result;
    const std::unique_ptr<CURL, CurlClose> handle(curl_easy_init());
    if (!handle || !m_transfers) { result.error = "Could not prepare the transfer"; return result; }
    CURL *transfer = handle.get();
    struct Target
    {
        Writer &writer;
        CURL *transfer;
    } target{writer, transfer};
    const auto receive = +[](char *bytes, std::size_t, std::size_t size, void *data) -> std::size_t {
        auto &destination = *static_cast<Target *>(data);
        long status = 0;
        curl_easy_getinfo(destination.transfer, CURLINFO_RESPONSE_CODE, &status);
        if (status < 200 || status >= 300) return size; // The text of an error or of a redirection.
        curl_off_t total = 0;
        curl_easy_getinfo(destination.transfer, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &total);
        destination.writer.expect(total);
        return destination.writer.write(bytes, size) ? size : 0;
    };
    char error[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(transfer, CURLOPT_URL, url.c_str());
    curl_easy_setopt(transfer, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(transfer, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(transfer, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(transfer, CURLOPT_USERAGENT, "Nukleus");
    curl_easy_setopt(transfer, CURLOPT_CONNECTTIMEOUT, 30L);
    // A source on this computer is never reached through a proxy.
    curl_easy_setopt(transfer, CURLOPT_NOPROXY, "127.0.0.1,localhost");
    curl_easy_setopt(transfer, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(transfer, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(transfer, CURLOPT_WRITEDATA, &target);
#ifdef _WIN32
    curl_easy_setopt(transfer, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));
#endif

    CURLcode code = CURLE_FAILED_INIT;
    if (curl_multi_add_handle(m_transfers, transfer) == CURLM_OK) {
        int running = 1;
        while (!m_stopped && running > 0 && curl_multi_perform(m_transfers, &running) == CURLM_OK)
            if (running > 0) curl_multi_poll(m_transfers, nullptr, 0, 1000, nullptr);
        int remaining = 0;
        while (const auto *message = curl_multi_info_read(m_transfers, &remaining))
            if (message->msg == CURLMSG_DONE) code = message->data.result;
        curl_multi_remove_handle(m_transfers, transfer);
    }
    if (m_stopped) return result;
    long status = 0;
    curl_easy_getinfo(transfer, CURLINFO_RESPONSE_CODE, &status);
    result.httpStatus = static_cast<int>(status);
    const char *redirect = nullptr;
    curl_easy_getinfo(transfer, CURLINFO_REDIRECT_URL, &redirect);
    if (redirect) result.redirectUrl = redirect;
    if (code != CURLE_OK) result.error = *error ? error : curl_easy_strerror(code);
    else if (status < 200 || status >= 300) result.error = "the server refused the download";
    else result.succeeded = true;
    return result;
}

DownloadResult Download::transferFile(Writer &writer, const files::Path &source) const
{
    DownloadResult result;
    std::ifstream file(source, std::ios::binary | std::ios::ate);
    if (!file) { result.error = "Could not read the local file"; return result; }
    writer.expect(static_cast<std::int64_t>(file.tellg()));
    file.seekg(0);
    std::vector<char> buffer(1024 * 1024);
    while (!m_stopped && file) {
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (file.gcount() > 0 && !writer.write(buffer.data(), static_cast<std::size_t>(file.gcount()))) return result;
    }
    if (file.bad()) result.error = "Could not read the local file";
    else result.succeeded = !m_stopped;
    return result;
}
} // namespace nukleus

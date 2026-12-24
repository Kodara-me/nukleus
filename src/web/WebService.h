#pragma once

#include "Backend.h"
#include "HttpServer.h"
#include "ImageUpload.h"
#include "JobStore.h"
#include "Multipart.h"

namespace nukleus::web
{
struct Action;

// The web interface and its API, on top of Nukleus.
class WebService
{
public:
    WebService(boost::asio::io_context &context, const WebConfig &config);

    // Starts the HTTP server and the connection to Nukleus.
    bool start(std::string *error);
    const HttpServer &server() const { return m_server; }
    const Backend &backend() const { return m_backend; }

private:
    // A job accepted from a browser and not sent to Nukleus yet.
    struct WaitingJob
    {
        std::string id;
        std::string operation;
        Json options;
        std::vector<std::string> images;
    };

    void handle(const HttpRequest &request, const HttpResponder &respond);
    HttpResponse answer(const HttpRequest &request);
    HttpResponse status() const;
    Json actionStatus(const Action &action) const;
    HttpResponse submitJob(const HttpRequest &request);
    HttpResponse jobStatus(const WebJob &job) const;
    HttpResponse jobResult(const WebJob &job) const;

    // Asks Nukleus for its models, one request in flight at a time, then calls the function.
    void withFreshModels(std::function<void()> then);
    void finishModelRefresh();

    // Nukleus refuses a submission on a connection with an upload pending: jobs wait here, with their images, until
    // it has everything of the previous one.
    void sendNext();
    void uploadIsOver(const std::string &backendId);
    void jobQueued(const std::string &backendId, int position);
    void jobRunning(const std::string &backendId, int percentage);
    void jobFinished(Backend::JobResult result);

    JobStore m_jobs;
    std::deque<WaitingJob> m_waiting;
    std::string m_uploading; // Nukleus' identifier of the job it may still ask images of, empty when none.
    std::vector<std::function<void()>> m_modelWaiters;
    Timer m_modelTimeout;
    Backend m_backend;
    HttpServer m_server;
};
} // namespace nukleus::web

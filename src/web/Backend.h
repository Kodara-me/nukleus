#pragma once

#include "ServiceConnection.h"
#include "WebConfig.h"

#include <deque>
#include <map>
#include <set>

namespace nukleus::web
{
// The web service's single connection to nukleusd: it tracks whether Nukleus is available and why not,
// reconnects on its own, and runs jobs.
class Backend
{
public:
    enum class State { Connecting, Available, Unavailable };

    struct JobResult
    {
        std::string jobId;
        bool succeeded = false;
        std::string data;
        std::string mimeType;
        std::string error;
    };

    struct Events
    {
        std::function<void()> stateChanged;
        std::function<void()> modelsChanged;
        std::function<void(const std::string &jobId, int position)> queued; // -1 without a position.
        std::function<void(const std::string &jobId)> running;
        std::function<void(const std::string &jobId, int percentage)> progress;
        std::function<void(JobResult)> finished;
    };

    Backend(boost::asio::io_context &context, const WebConfig &config, Events events);

    void start();
    State state() const { return m_state; }
    bool isAvailable() const { return m_state == State::Available; }
    // "unreachable", "authentication-refused" or "incompatible-protocol" while unavailable, empty otherwise.
    const std::string &reason() const { return m_reason; }

    bool supports(const std::string &operation) const { return m_operations.contains(operation); }
    const Json &models(std::string_view category) const;
    void requestModels();
    // Submits a job, whose images are sent when Nukleus asks for them, and returns its identifier.
    std::string submit(const std::string &operation, const Json &options, std::vector<std::string> images);

    // Maps the code of a refusal to the reason the interface shows.
    static std::string reasonForCode(std::string_view code);

private:
    struct Job
    {
        std::vector<std::string> images;
        std::string mimeType;
    };

    void connect();
    void received(const Json &message);
    void receivedForJob(const std::string &jobId, std::string_view type, const Json &message);
    void receivedResult(std::string bytes);
    void closed(bool opened);
    void refused(const std::string &code);
    void failJob(const std::string &jobId, const std::string &message);
    void setState(State state, const std::string &reason);

    std::string m_host;
    std::uint16_t m_port;
    std::string m_token;
    std::chrono::milliseconds m_reconnectInterval;
    Events m_events;
    State m_state = State::Connecting;
    std::string m_reason;
    std::set<std::string> m_operations;
    Json m_models;
    std::map<std::string, Job> m_jobs;
    std::deque<std::string> m_awaitingBytes; // Jobs whose result was announced, in order.
    Timer m_reconnect;
    ServiceConnection m_connection;
};
} // namespace nukleus::web

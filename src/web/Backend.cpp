#include "Backend.h"

#include "Files.h"
#include "Log.h"
#include "ModelList.h"

#include <utility>

namespace nukleus::web
{
Backend::Backend(boost::asio::io_context &context, const WebConfig &config, Events events)
    : m_host(config.backendHost), m_port(config.backendPort), m_token(tokenForBackendHost(config.backendHost, config.backendToken)),
      m_reconnectInterval(config.reconnectInterval), m_events(std::move(events)), m_reconnect(context),
      m_connection(context, {[this](const Json &message) { received(message); }, [this](std::string bytes) { receivedResult(std::move(bytes)); },
                             [this](bool opened, const std::string &) { closed(opened); }})
{
}

void Backend::start() { connect(); }

void Backend::connect()
{
    m_reconnect.stop();
    // Once an attempt has failed, keep saying why until one succeeds: a pending connection to a host that is down
    // must not hide the reason behind "connecting".
    if (m_state != State::Unavailable) setState(State::Connecting, {});
    m_connection.open(m_host, m_port, m_token);
}

std::string Backend::reasonForCode(std::string_view code)
{
    // nukleusd answers "authentication-failed" both for a wrong token and for a protocol version it does not
    // speak, so a mismatch shows as a refused authentication until it has a code of its own.
    if (code == "authentication-failed") return "authentication-refused";
    if (code.find("protocol") != std::string_view::npos || code.find("version") != std::string_view::npos) return "incompatible-protocol";
    return "unreachable";
}

void Backend::closed(bool opened)
{
    // A refusal, or an earlier failure, is a better reason than the end of the connection that follows it.
    const auto reason = opened && m_state == State::Unavailable ? m_reason : reasonForCode({});
    m_operations.clear();
    m_models = {};
    setState(State::Unavailable, reason);
    m_awaitingBytes.clear();
    while (!m_jobs.empty()) failJob(std::string(m_jobs.begin()->first), "The service connection was closed.");
    m_reconnect.start(m_reconnectInterval, [this] { connect(); });
}

void Backend::refused(const std::string &code)
{
    setState(State::Unavailable, reasonForCode(code));
    m_connection.close();
    m_reconnect.start(m_reconnectInterval, [this] { connect(); });
}

void Backend::setState(State state, const std::string &reason)
{
    if (state == m_state && reason == m_reason) return;
    m_state = state;
    m_reason = reason;
    if (state == State::Unavailable) logInfo("[Nukleus Web] Nukleus is unavailable: " + reason + ".");
    else if (state == State::Available) logInfo("[Nukleus Web] Connected to Nukleus.");
    m_events.stateChanged();
}

const Json &Backend::models(std::string_view category) const { return modelsOf(m_models, category); }

void Backend::requestModels()
{
    if (isAvailable()) m_connection.send({{"type", "models.list"}});
}

std::string Backend::submit(const std::string &operation, const Json &options, std::vector<std::string> images)
{
    const auto jobId = files::randomHex(32);
    m_jobs[jobId] = {std::move(images), {}};
    m_connection.send({{"type", "submit"}, {"jobId", jobId}, {"operation", operation}, {"options", options}});
    return jobId;
}

void Backend::received(const Json &message)
{
    const auto type = json::toString(json::member(message, "type"));
    const auto jobId = json::toString(json::member(message, "jobId"));
    if (type == "authenticated") {
        setState(State::Available, {});
        requestModels();
    } else if (type == "capabilities") {
        m_operations.clear();
        for (const auto &operation : json::array(json::member(message, "operations"))) m_operations.insert(json::toString(operation));
    } else if (type == "models.list.result") {
        m_models = message;
        m_events.modelsChanged();
    } else if (type == "models.changed" || type == "models.styles.changed") {
        requestModels();
    } else if (type == "error" && !isAvailable()) {
        refused(json::toString(json::member(message, "code")));
    } else if (m_jobs.contains(jobId)) {
        receivedForJob(jobId, type, message);
    }
}

void Backend::receivedForJob(const std::string &jobId, std::string_view type, const Json &message)
{
    auto &job = m_jobs[jobId];
    if (type == "upload-required") {
        const int index = json::toInt(json::member(message, "inputIndex"));
        if (index >= 0 && static_cast<std::size_t>(index) < job.images.size())
            m_connection.sendBinary(std::exchange(job.images[static_cast<std::size_t>(index)], {}));
    } else if (type == "queued") {
        m_events.queued(jobId, -1);
    } else if (type == "queue-position") {
        m_events.queued(jobId, json::toInt(json::member(message, "position")));
    } else if (type == "running") {
        m_events.running(jobId);
    } else if (type == "progress") {
        m_events.progress(jobId, json::toInt(json::member(json::member(message, "progress"), "percentage")));
    } else if (type == "result") {
        job.mimeType = json::toString(json::member(message, "mimeType"));
        m_awaitingBytes.push_back(jobId);
    } else if (type == "error") {
        failJob(jobId, json::toString(json::member(message, "message")));
    }
}

void Backend::receivedResult(std::string bytes)
{
    if (m_awaitingBytes.empty()) return;
    const auto jobId = m_awaitingBytes.front();
    m_awaitingBytes.pop_front();
    const auto job = m_jobs.extract(jobId);
    if (job) m_events.finished({jobId, true, std::move(bytes), job.mapped().mimeType, {}});
}

void Backend::failJob(const std::string &jobId, const std::string &message)
{
    m_jobs.erase(jobId);
    std::erase(m_awaitingBytes, jobId);
    m_events.finished({jobId, false, {}, {}, message});
}
} // namespace nukleus::web

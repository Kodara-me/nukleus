#include "Scene.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>

namespace nukleus::test
{
namespace
{
std::string typeOf(const Json &message) { return json::toString(json::member(message, "type")); }

// Binary messages and files are written down by their size and first bytes.
Json described(const std::string &bytes)
{
    static const char digits[] = "0123456789abcdef";
    std::string start;
    for (const unsigned char byte : bytes.substr(0, 24)) { start += digits[byte >> 4]; start += digits[byte & 15]; }
    return std::to_string(bytes.size()) + " bytes: " + start;
}

// The words of the network library, which are no part of the protocol, give way to a mark. Whether a crash of
// llama-server is seen first by its connection or by its end is a matter of time.
void maskNetworkErrors(Json &message)
{
    if (typeOf(message) != "error") return;
    auto text = json::toString(json::member(message, "message"));
    if (text.starts_with("Could not download ")) {
        text = text.substr(0, text.find(": ") + 2) + "<network error>";
    } else if (text.starts_with("llama-server request failed: ") || text.starts_with("llama-server stopped (exit code 3)")) {
        const auto line = text.find('\n');
        text = "<llama-server crashed>" + (line == std::string::npos ? "" : text.substr(line));
    }
    message["message"] = text;
}

// How often a download reports its progress depends on its speed: only the files it goes through are kept.
bool repeats(const Json &previous, const Json &message)
{
    if (typeOf(message) == "models.install.progress")
        return typeOf(previous) == "models.install.progress" && json::member(previous, "fileRole") == json::member(message, "fileRole");
    return typeOf(message) == "progress" && previous == message;
}
} // namespace

std::vector<Scenario> &scenarios()
{
    static std::vector<Scenario> all;
    return all;
}

void Scene::start()
{
    m_client.reset();
    daemon.stop();
    daemon.start();
    m_client = daemon.connect();
    m_written = 0;
    write("start", nullptr);
}

void Scene::write(const std::string &title, const Json &sent)
{
    // The answer to this request comes after everything the daemon had to say.
    m_client->send({{"type", "capabilities"}});
    m_client->waitFor("capabilities");
    Json received = Json::array();
    const auto &messages = m_client->messages();
    const auto last = std::ranges::find_if(messages.rbegin(), messages.rend(), [](const Json &m) { return typeOf(m) == "capabilities"; });
    const auto end = static_cast<std::size_t>(messages.rend() - last) - 1;
    for (; m_written < end; ++m_written) {
        auto message = messages[m_written];
        if (json::has(message, "binary")) message["binary"] = described(json::toString(message["binary"]));
        if (typeOf(message) == "models.install.progress") { message.erase("bytesDownloaded"); message.erase("totalBytes"); }
        maskNetworkErrors(message);
        message = daemon.normalized(message);
        if (received.empty() || !repeats(received.back(), message)) received.push_back(std::move(message));
    }
    m_written = end + 1;
    Json step{{"step", title}, {"received", std::move(received)}};
    if (!sent.is_null()) step["sent"] = daemon.normalized(sent);
    m_transcript.push_back(std::move(step));
}

void Scene::note(const std::string &title, const Json &value)
{
    m_transcript.push_back({{"step", title}, {"value", daemon.normalized(value)}});
}

Json Scene::ask(const Json &message, const std::string &replyType)
{
    m_client->send(message);
    const auto reply = m_client->waitFor(replyType + " or an error", [&replyType](const Json &received) {
        return typeOf(received) == replyType || typeOf(received) == "error";
    });
    write(typeOf(message), message);
    return reply;
}

Json Scene::submitAndAnswer(const std::string &operation, const std::string &id, const Json &options, const std::string &until,
                            const std::vector<std::string> &uploads)
{
    m_client->send({{"type", "submit"}, {"operation", operation}, {"jobId", id}, {"options", options}});
    for (std::size_t upload = 0;; ++upload) {
        const auto message = m_client->waitFor("an answer to " + id, [&](const Json &received) {
            const auto type = typeOf(received);
            return json::toString(json::member(received, "jobId")) == id
                && (type == "upload-required" || type == "error" || type == "result" || type == until);
        });
        if (typeOf(message) != "upload-required" || until == "upload-required") return message;
        m_client->sendBinary(upload < uploads.size() ? uploads[upload] : "");
    }
}

Json Scene::job(const std::string &operation, const std::string &id, const Json &options, std::vector<std::string> uploads)
{
    const auto end = submitAndAnswer(operation, id, options, "result", uploads);
    if (json::has(end, "mimeType")) m_client->waitFor("the image", [](const Json &message) { return json::has(message, "binary"); });
    write(operation + " " + id, options);
    return end;
}

void Scene::submit(const std::string &operation, const std::string &id, const Json &options, const std::string &until,
                   std::vector<std::string> uploads)
{
    submitAndAnswer(operation, id, options, until, uploads);
    write(operation + " " + id + " until " + until, options);
}

void Scene::end(const std::string &id)
{
    m_client->waitForEnd(id);
    write("end of " + id, nullptr);
}

void Scene::variations(const std::string &operation, const Json &base, const std::vector<std::pair<std::string, Json>> &changes,
                       const std::vector<std::string> &uploads)
{
    int number = 0;
    for (const auto &[key, value] : changes) {
        auto options = base;
        options[key] = value;
        const auto id = "variation-" + std::to_string(++number);
        const auto end = submitAndAnswer(operation, id, options, "result", uploads);
        if (json::has(end, "mimeType")) m_client->waitFor("the image", [](const Json &message) { return json::has(message, "binary"); });
        write(operation + " with " + key + " = " + json::dump(value).substr(0, 80), nullptr);
    }
}

void Scene::observe(const std::string &title, TestClient &client)
{
    client.send({{"type", "capabilities"}});
    client.waitFor("capabilities");
    Json received = Json::array();
    for (auto message : client.messages()) {
        if (json::has(message, "binary")) message["binary"] = described(json::toString(message["binary"]));
        if (typeOf(message) != "capabilities") received.push_back(std::move(message));
    }
    note(title, received);
}

void Scene::toolRuns(const std::string &tool)
{
    const auto runs = daemon.records(tool == "llama-server" ? "llama-server.launches" : tool + ".calls");
    Json recent = Json::array();
    for (auto &done = m_runs[tool]; done < runs.size(); ++done) recent.push_back(runs[done]);
    note("runs of " + tool, recent);
}

void Scene::storage()
{
    Json found = Json::object();
    const auto root = daemon.models();
    std::error_code error;
    for (const auto &entry : std::filesystem::recursive_directory_iterator(root, error)) {
        if (!entry.is_regular_file()) continue;
        const auto name = files::toUtf8(entry.path().lexically_relative(root));
        const auto bytes = files::read(entry.path()).value_or("unreadable");
        const auto parsed = name.ends_with(".json") ? json::parse(bytes) : std::nullopt;
        found[name] = parsed ? *parsed : Json(bytes);
    }
    note("storage", found);
}

void Scene::require(const std::string &what, bool holds)
{
    if (!holds) m_broken += "  not so: " + what + "\n";
}

void Scene::temporaryFiles()
{
    require("temporary files are gone", eventually([this] { return std::filesystem::is_empty(daemon.temporary()); }, std::chrono::seconds(5)));
}
} // namespace nukleus::test

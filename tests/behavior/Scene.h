#pragma once

#include "TestDaemon.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// A scene drives one nukleusd executable and writes down everything a client can observe: the messages, what the
// tools were given and what is left on disk. The transcript recorded from version 0.6.0 is the reference, kept in
// tests/protocol/; `nukleus-behavior-test --record DIRECTORY` writes it again.
namespace nukleus::test
{
class Scene
{
public:
    explicit Scene(const std::vector<std::string> &tools = {"sd-cli"}) : daemon(tools) {}

    TestDaemon daemon;

    // Starts the daemon and connects the client the other functions use. A second start restarts it.
    void start();
    TestClient &client() { return *m_client; }
    // A client that is not followed: its messages are written down with observe().
    std::unique_ptr<TestClient> other() { return daemon.connect(); }

    // Sends a message and waits for the reply of that type, or for an error.
    Json ask(const Json &message, const std::string &replyType);
    // Submits a job, answers its upload requests (with an empty image once there are none left) and waits for its end.
    Json job(const std::string &operation, const std::string &id, const Json &options, std::vector<std::string> uploads = {});
    // Submits a job and returns once the message of that type came, without waiting for the end.
    void submit(const std::string &operation, const std::string &id, const Json &options, const std::string &until = "running",
                std::vector<std::string> uploads = {});
    // Waits for the end of a job submitted before.
    void end(const std::string &id);
    // The base with each member replaced in turn, each submitted as a job of its own.
    void variations(const std::string &operation, const Json &base, const std::vector<std::pair<std::string, Json>> &changes,
                    const std::vector<std::string> &uploads = {});

    // Writes down what another client received.
    void observe(const std::string &title, TestClient &client);
    // Writes down the runs of a fake tool since the last call.
    void toolRuns(const std::string &tool);
    // Writes down the files under the model directory, with the content of the catalogue.
    void storage();
    // What version 0.7.0 guarantees and 0.6.0 did not always do: checked, never written down.
    void require(const std::string &what, bool holds);
    // Requires that the jobs left nothing in the temporary directory.
    void temporaryFiles();
    void note(const std::string &title, const Json &value);

    const Json &transcript() const { return m_transcript; }
    const std::string &broken() const { return m_broken; }

private:
    void write(const std::string &title, const Json &sent);
    Json submitAndAnswer(const std::string &operation, const std::string &id, const Json &options, const std::string &until,
                         const std::vector<std::string> &uploads);

    std::unique_ptr<TestClient> m_client;
    std::size_t m_written = 0; // Messages of the client already in the transcript.
    std::map<std::string, std::size_t> m_runs;
    Json m_transcript = Json::array();
    std::string m_broken; // The requirements that did not hold.
};

struct Scenario
{
    std::string name;
    std::function<void(Scene &)> play;
    std::vector<std::string> tools;
};

// Every scenario, registered by the files that define them.
std::vector<Scenario> &scenarios();

struct Registration
{
    Registration(std::string name, std::vector<std::string> tools, std::function<void(Scene &)> play)
    {
        scenarios().push_back({std::move(name), std::move(play), std::move(tools)});
    }
};

#define SCENARIO(name, ...)                                                                                                       \
    static void play_##name(nukleus::test::Scene &);                                                                              \
    static const nukleus::test::Registration registration_##name(#name, {__VA_ARGS__}, play_##name);                             \
    static void play_##name([[maybe_unused]] nukleus::test::Scene &scene)
} // namespace nukleus::test

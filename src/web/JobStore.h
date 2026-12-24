#pragma once

#include <deque>
#include <string>
#include <string_view>

namespace nukleus::web
{
struct WebJob
{
    enum class State { Queued, Running, Finished, Failed };

    std::string id;        // The identifier the browser knows: 128 random bits in hexadecimal.
    std::string backendId; // Nukleus' identifier, never sent to a browser; empty until the job is sent.
    State state = State::Queued;
    int queuePosition = -1; // -1 until Nukleus reports one.
    int progress = -1;      // Percentage while running, -1 when unknown.
    std::string error;
    std::string result;
    std::string mimeType;

    bool isOver() const { return state == State::Finished || state == State::Failed; }
};

// The most recent jobs, in memory only. A job the store no longer holds is no longer available.
class JobStore
{
public:
    explicit JobStore(std::size_t capacity = 20) : m_capacity(capacity) {}

    // The oldest job beyond the capacity is dropped.
    WebJob &add();
    // Null when the store does not hold the job.
    WebJob *find(std::string_view id);
    WebJob *findByBackendId(std::string_view backendId);
    std::size_t count() const { return m_jobs.size(); }

private:
    std::size_t m_capacity;
    std::deque<WebJob> m_jobs; // Oldest first.
};
} // namespace nukleus::web

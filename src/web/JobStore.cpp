#include "JobStore.h"

#include "Files.h"

#include <algorithm>

namespace nukleus::web
{
WebJob &JobStore::add()
{
    WebJob job;
    job.id = files::randomHex(32);
    m_jobs.push_back(std::move(job));
    if (m_jobs.size() > m_capacity) m_jobs.pop_front();
    return m_jobs.back();
}

WebJob *JobStore::find(std::string_view id)
{
    const auto job = std::find_if(m_jobs.begin(), m_jobs.end(), [id](const WebJob &candidate) { return candidate.id == id; });
    return job == m_jobs.end() ? nullptr : &*job;
}

WebJob *JobStore::findByBackendId(std::string_view backendId)
{
    if (backendId.empty()) return nullptr;
    const auto job = std::find_if(m_jobs.begin(), m_jobs.end(), [&](const WebJob &candidate) { return candidate.backendId == backendId; });
    return job == m_jobs.end() ? nullptr : &*job;
}
} // namespace nukleus::web

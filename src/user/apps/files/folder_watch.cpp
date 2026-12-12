#include "user/apps/files/folder_watch.h"

namespace FeatherOS::FilesApp
{

void FolderWatch::Arm(uint64_t now_ms, int64_t changed)
{
    m_armed = true;
    m_looked_ms = now_ms;
    m_seen = changed;
}

void FolderWatch::Disarm()
{
    m_armed = false;
}

bool FolderWatch::Armed() const
{
    return m_armed;
}

bool FolderWatch::Poll(uint64_t now_ms, const std::function<bool(int64_t*)>& stat)
{
    // A clock that went back counts as due, so a stale reading cannot silence the check.
    if (!m_armed || (now_ms >= m_looked_ms && now_ms - m_looked_ms < WatchIntervalMs))
    {
        return false;
    }
    m_looked_ms = now_ms;
    int64_t changed = 0;
    if (!stat(&changed) || changed == m_seen)
    {
        return false;
    }
    m_seen = changed;
    return true;
}

} // namespace FeatherOS::FilesApp

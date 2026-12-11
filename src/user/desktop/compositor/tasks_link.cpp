#include "user/desktop/compositor/tasks_link.h"

#include "user/desktop/wire/encoder.h"

#include <string.h>

#include <algorithm>

namespace FeatherOS::Desktop
{

TasksLink::TasksLink(Server* server) : m_server(server) {}

void TasksLink::Reset(ClientId tasks)
{
    m_tasks = tasks;
    for (auto at = m_apps.begin(); at != m_apps.end();)
    {
        if (!at->second.present)
        {
            at = m_apps.erase(at);
            continue;
        }
        at->second.sent = false;
        at->second.dirty = tasks != 0;
        ++at;
    }
}

void TasksLink::Flush()
{
    const ClientId tasks = m_server->TasksClient();
    if (tasks != m_tasks)
    {
        Reset(tasks);
    }
    if (m_tasks == 0)
    {
        return;
    }
    Collect();
    Send();
}

void TasksLink::Collect()
{
    m_infos.clear();
    if (!m_server->Closed())
    {
        m_server->AppsOf(&m_infos);
    }
    if (m_infos.size() > MaxApps)
    {
        m_infos.resize(MaxApps);
    }
    std::vector<uint32_t> seen;
    seen.reserve(m_infos.size());
    for (const Server::AppInfo& info : m_infos)
    {
        seen.push_back(info.client);
        Record& record = m_apps[info.client];
        Wire::TaskApp body = {};
        body.process_low = static_cast<uint32_t>(info.process);
        body.process_high = static_cast<uint32_t>(info.process >> 32);
        body.flags = info.flags & Wire::TaskAppFlagsAllowed;
        Wire::CopyString(body.app_id, Wire::AppIdLength, info.app_id);
        if (!record.present || memcmp(&body, &record.wanted, sizeof(body)) != 0)
        {
            record.wanted = body;
            record.dirty = true;
        }
        record.present = true;
    }
    std::sort(seen.begin(), seen.end());
    for (auto at = m_apps.begin(); at != m_apps.end();)
    {
        Record& record = at->second;
        if (!record.present || std::binary_search(seen.begin(), seen.end(), at->first))
        {
            ++at;
            continue;
        }
        if (!record.sent)
        {
            at = m_apps.erase(at);
            continue;
        }
        record.present = false;
        record.dirty = true;
        ++at;
    }
}

void TasksLink::Send()
{
    for (auto at = m_apps.begin(); at != m_apps.end();)
    {
        Record& record = at->second;
        if (!record.dirty)
        {
            ++at;
            continue;
        }
        if (m_server->QueuedBytes(m_tasks) >= QueueLimit)
        {
            return;
        }
        uint8_t message[Wire::MaxMessageSize];
        size_t size = 0;
        if (record.present)
        {
            size = Wire::Encode(at->first, record.wanted, message, sizeof(message));
            m_server->SendEvent(m_tasks, Wire::Opcode::TaskApp, at->first, message, size);
        }
        else
        {
            size = Wire::EncodeBare(Wire::Opcode::TaskAppGone, at->first, message, sizeof(message));
            m_server->SendEvent(m_tasks, Wire::Opcode::TaskAppGone, at->first, message, size);
        }
        record.dirty = false;
        record.sent = record.present;
        if (!record.present)
        {
            at = m_apps.erase(at);
            continue;
        }
        ++at;
    }
}

bool TasksLink::Waiting() const
{
    return m_tasks != 0 && DirtyCount() != 0 && m_server->QueuedBytes(m_tasks) < QueueLimit;
}

size_t TasksLink::Known() const
{
    size_t known = 0;
    for (const auto& entry : m_apps)
    {
        known += entry.second.present ? 1 : 0;
    }
    return known;
}

size_t TasksLink::DirtyCount() const
{
    size_t dirty = 0;
    for (const auto& entry : m_apps)
    {
        dirty += entry.second.dirty ? 1 : 0;
    }
    return dirty;
}

} // namespace FeatherOS::Desktop

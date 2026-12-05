#include "user/desktop/session/roles.h"

namespace FeatherOS::Desktop::Session
{

bool RoleTable::Grant(const Session::Grant& grant)
{
    if (!ValidGrant(grant))
    {
        return false;
    }
    const uint64_t process = ProcessOf(grant.process_low, grant.process_high);
    Entry* free_entry = nullptr;
    for (Entry& entry : m_entries)
    {
        if (!entry.used)
        {
            if (free_entry == nullptr)
            {
                free_entry = &entry;
            }
        }
        else if (entry.process == process)
        {
            return false;
        }
    }
    if (free_entry == nullptr ||
        ((grant.roles & RoleShell) != 0 && HolderCount(RoleShell) >= MaxShells) ||
        ((grant.roles & RoleAssistive) != 0 && HolderCount(RoleAssistive) >= MaxAssistive))
    {
        return false;
    }
    free_entry->used = true;
    free_entry->process = process;
    free_entry->roles = grant.roles;
    free_entry->flags = grant.flags;
    for (size_t index = 0; index < ControlAppIdLength; ++index)
    {
        free_entry->app_id[index] = grant.app_id[index];
    }
    return true;
}

void RoleTable::Revoke(uint64_t process)
{
    for (Entry& entry : m_entries)
    {
        if (entry.used && entry.process == process)
        {
            entry = Entry();
        }
    }
}

uint32_t RoleTable::Of(uint64_t process) const
{
    for (const Entry& entry : m_entries)
    {
        if (entry.used && entry.process == process)
        {
            return entry.roles;
        }
    }
    return 0;
}

bool RoleTable::Holds(uint64_t process, uint32_t role) const
{
    return role != 0 && (Of(process) & role) == role;
}

const char* RoleTable::AppOf(uint64_t process) const
{
    for (const Entry& entry : m_entries)
    {
        if (entry.used && entry.process == process)
        {
            return entry.app_id;
        }
    }
    return nullptr;
}

bool RoleTable::ByUser(uint64_t process) const
{
    for (const Entry& entry : m_entries)
    {
        if (entry.used && entry.process == process)
        {
            return (entry.flags & GrantByUser) != 0;
        }
    }
    return false;
}

size_t RoleTable::Count() const
{
    size_t count = 0;
    for (const Entry& entry : m_entries)
    {
        count += entry.used ? 1 : 0;
    }
    return count;
}

size_t RoleTable::HolderCount(uint32_t role) const
{
    size_t count = 0;
    for (const Entry& entry : m_entries)
    {
        count += entry.used && (entry.roles & role) != 0 ? 1 : 0;
    }
    return count;
}

} // namespace FeatherOS::Desktop::Session

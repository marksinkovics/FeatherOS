#include "user/desktop/session/grant_store.h"

#include "user/desktop/session/registry.h"

#include <algorithm>

namespace FeatherOS::Desktop::Session
{

namespace
{

std::string_view Trimmed(std::string_view home)
{
    while (home.size() > 1 && home.back() == '/')
    {
        home.remove_suffix(1);
    }
    return home;
}

// path is base or a directory below it.
bool Within(std::string_view path, std::string_view base)
{
    return path.size() >= base.size() && path.substr(0, base.size()) == base &&
           (path.size() == base.size() || path[base.size()] == '/');
}

bool StrictlyWithin(std::string_view path, std::string_view base)
{
    return path.size() > base.size() && Within(path, base);
}

bool CleanText(std::string_view text)
{
    return std::none_of(text.begin(), text.end(), [](char byte)
                        { return static_cast<unsigned char>(byte) < 0x20 || byte == 0x7F; });
}

std::string_view NextWord(std::string_view* rest)
{
    const size_t end = rest->find(' ');
    const std::string_view word = rest->substr(0, end);
    *rest = end == std::string_view::npos ? std::string_view() : rest->substr(end + 1);
    return word;
}

bool ParseLevel(std::string_view word, bool* changes)
{
    if (word != "r" && word != "rw")
    {
        return false;
    }
    *changes = word == "rw";
    return true;
}

} // namespace

bool ValidGrantAppId(std::string_view app_id)
{
    return !app_id.empty() && app_id.size() <= MaxIdLength &&
           std::all_of(app_id.begin(), app_id.end(),
                       [](char byte)
                       {
                           return (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') ||
                                  byte == '-' || byte == '_' || byte == '.';
                       });
}

bool ValidGrantFolder(std::string_view path, std::string_view home)
{
    home = Trimmed(home);
    if (home.size() < 2 || !NormalAbsolutePath(home) || !CleanText(home) || path.empty() ||
        path.size() > MaxGrantPathBytes || !NormalAbsolutePath(path) || !CleanText(path) ||
        path.back() == '/')
    {
        return false;
    }
    const std::string library = std::string(home) + "/Library";
    if (Within(path, library))
    {
        return false;
    }
    return StrictlyWithin(path, home) || StrictlyWithin(path, "/media");
}

std::string DownloadsOf(std::string_view home)
{
    home = Trimmed(home);
    std::string downloads = std::string(home) + "/Downloads";
    return ValidGrantFolder(downloads, home) ? downloads : std::string();
}

size_t GrantStore::Parse(std::string_view text)
{
    m_records.clear();
    size_t skipped = 0;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (line.empty())
        {
            continue;
        }
        GrantRecord record;
        std::string_view rest = line;
        const std::string_view id = NextWord(&rest);
        const std::string_view kind = NextWord(&rest);
        bool ok = ValidGrantAppId(id) && CleanText(line);
        if (ok && kind == "folder")
        {
            record.kind = GrantKind::Folder;
            ok = ParseLevel(NextWord(&rest), &record.changes) && !rest.empty() &&
                 rest.size() <= MaxGrantPathBytes && NormalAbsolutePath(rest) &&
                 FindFolder(id, rest) == nullptr && FolderCount(id) < MaxFolderGrants;
            record.path = rest;
        }
        else if (ok && kind == "full")
        {
            record.kind = GrantKind::FullAccess;
            ok = ParseLevel(NextWord(&rest), &record.changes) && rest.empty() &&
                 FindKind(id, GrantKind::FullAccess) == nullptr;
        }
        else if (ok && kind == "nodefault")
        {
            record.kind = GrantKind::NoDefault;
            ok = rest.empty() && FindKind(id, GrantKind::NoDefault) == nullptr;
        }
        else
        {
            ok = false;
        }
        if (!ok)
        {
            ++skipped;
            continue;
        }
        record.app_id = id;
        m_records.push_back(std::move(record));
    }
    return skipped;
}

std::string GrantStore::Format() const
{
    std::string text;
    for (const GrantRecord& record : m_records)
    {
        text += record.app_id;
        switch (record.kind)
        {
        case GrantKind::Folder:
            text += record.changes ? " folder rw " : " folder r ";
            text += record.path;
            break;
        case GrantKind::FullAccess:
            text += record.changes ? " full rw" : " full r";
            break;
        case GrantKind::NoDefault:
            text += " nodefault";
            break;
        }
        text += '\n';
    }
    return text;
}

const std::vector<GrantRecord>& GrantStore::Records() const
{
    return m_records;
}

GrantRecord* GrantStore::FindFolder(std::string_view app_id, std::string_view path)
{
    for (GrantRecord& record : m_records)
    {
        if (record.kind == GrantKind::Folder && record.app_id == app_id && record.path == path)
        {
            return &record;
        }
    }
    return nullptr;
}

GrantRecord* GrantStore::FindKind(std::string_view app_id, GrantKind kind)
{
    for (GrantRecord& record : m_records)
    {
        if (record.kind == kind && record.app_id == app_id)
        {
            return &record;
        }
    }
    return nullptr;
}

const GrantRecord* GrantStore::FindKind(std::string_view app_id, GrantKind kind) const
{
    return const_cast<GrantStore*>(this)->FindKind(app_id, kind);
}

size_t GrantStore::FolderCount(std::string_view app_id) const
{
    return static_cast<size_t>(
        std::count_if(m_records.begin(), m_records.end(), [app_id](const GrantRecord& record)
                      { return record.kind == GrantKind::Folder && record.app_id == app_id; }));
}

bool GrantStore::DefaultApplies(std::string_view app_id, bool opens_files) const
{
    return opens_files && FindKind(app_id, GrantKind::NoDefault) == nullptr;
}

GrantChangeResult GrantStore::Change(GrantChangeKind kind, std::string_view app_id,
                                     std::string_view path, bool changes, bool opens_files,
                                     std::string_view home)
{
    GrantChangeResult result;
    if (!ValidGrantAppId(app_id))
    {
        return result;
    }
    const std::string downloads = DownloadsOf(home);
    const bool by_default = DefaultApplies(app_id, opens_files) && !downloads.empty() &&
                            FindFolder(app_id, downloads) == nullptr;
    const bool is_default = by_default && path == downloads;
    switch (kind)
    {
    case GrantChangeKind::AddFolder:
        if (!ValidGrantFolder(path, home) || is_default || FindFolder(app_id, path) != nullptr ||
            FolderCount(app_id) + (by_default ? 1 : 0) >= MaxFolderGrants)
        {
            return result;
        }
        m_records.push_back({std::string(app_id), GrantKind::Folder, changes, std::string(path)});
        result.done = true;
        return result;
    case GrantChangeKind::RemoveFolder:
    case GrantChangeKind::RemoveDefault:
        if (is_default || (kind == GrantChangeKind::RemoveDefault && by_default))
        {
            m_records.push_back({std::string(app_id), GrantKind::NoDefault, false, {}});
            result.done = result.narrows = true;
            return result;
        }
        if (GrantRecord* record = FindFolder(app_id, path);
            record != nullptr && kind == GrantChangeKind::RemoveFolder)
        {
            m_records.erase(m_records.begin() + (record - m_records.data()));
            result.done = result.narrows = true;
        }
        return result;
    case GrantChangeKind::SetChanges:
        if (is_default)
        {
            // The default becomes a record of its own, so its level can be kept.
            m_records.push_back({std::string(app_id), GrantKind::NoDefault, false, {}});
            m_records.push_back({std::string(app_id), GrantKind::Folder, changes, downloads});
            result.done = true;
            return result;
        }
        if (GrantRecord* record = FindFolder(app_id, path); record != nullptr)
        {
            result.narrows = record->changes && !changes;
            record->changes = changes;
            result.done = true;
        }
        return result;
    case GrantChangeKind::SetFullAccess:
        if (GrantRecord* record = FindKind(app_id, GrantKind::FullAccess); record != nullptr)
        {
            result.narrows = record->changes && !changes;
            record->changes = changes;
        }
        else
        {
            m_records.push_back({std::string(app_id), GrantKind::FullAccess, changes, {}});
        }
        result.done = true;
        return result;
    case GrantChangeKind::ClearFullAccess:
        if (GrantRecord* record = FindKind(app_id, GrantKind::FullAccess); record != nullptr)
        {
            m_records.erase(m_records.begin() + (record - m_records.data()));
            result.done = result.narrows = true;
        }
        return result;
    case GrantChangeKind::FullAccessAsked:
        result.done = FindKind(app_id, GrantKind::FullAccess) == nullptr;
        return result;
    }
    return result;
}

std::vector<GrantEntry> GrantStore::FoldersOf(std::string_view app_id, bool opens_files,
                                              std::string_view home) const
{
    std::vector<GrantEntry> folders;
    const std::string downloads = DownloadsOf(home);
    if (DefaultApplies(app_id, opens_files) && !downloads.empty() &&
        const_cast<GrantStore*>(this)->FindFolder(app_id, downloads) == nullptr)
    {
        folders.push_back({downloads, false});
    }
    for (const GrantRecord& record : m_records)
    {
        // A record that no longer fits the rules (a changed home) is kept but not given.
        if (record.kind == GrantKind::Folder && record.app_id == app_id &&
            ValidGrantFolder(record.path, home) &&
            std::none_of(folders.begin(), folders.end(),
                         [&record](const GrantEntry& entry) { return entry.path == record.path; }))
        {
            folders.push_back({record.path, record.changes});
        }
    }
    if (folders.size() > MaxFolderGrants)
    {
        folders.resize(MaxFolderGrants);
    }
    return folders;
}

bool GrantStore::FullAccessOf(std::string_view app_id, bool* changes) const
{
    const GrantRecord* record = FindKind(app_id, GrantKind::FullAccess);
    if (record == nullptr)
    {
        return false;
    }
    *changes = record->changes;
    return true;
}

} // namespace FeatherOS::Desktop::Session

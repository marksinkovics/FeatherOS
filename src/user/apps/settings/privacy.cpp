#include "privacy.h"

#include <algorithm>
#include <cstring>

namespace FeatherOS::SettingsApp
{

namespace S = Desktop::Session;

std::vector<PrivacyApp> PrivacyApps(const S::Registry& registry, std::string_view grants,
                                    std::string_view home)
{
    S::GrantStore store;
    store.Parse(grants);
    std::vector<PrivacyApp> apps;
    for (const S::AppEntry& entry : registry.Entries())
    {
        if (!entry.confined)
        {
            continue;
        }
        PrivacyApp app;
        app.id = entry.id;
        app.name = entry.name.empty() ? entry.id : entry.name;
        app.folders = store.FoldersOf(entry.id, (entry.flags & S::AppOpensFiles) != 0, home);
        app.full_access = store.FullAccessOf(entry.id, &app.full_changes);
        apps.push_back(std::move(app));
    }
    std::sort(apps.begin(), apps.end(), [](const PrivacyApp& left, const PrivacyApp& right)
              { return left.name < right.name; });
    return apps;
}

FullLevel FullLevelOf(const PrivacyApp& app)
{
    if (!app.full_access)
    {
        return FullLevel::Off;
    }
    return app.full_changes ? FullLevel::ReadWrite : FullLevel::Read;
}

S::GrantChange MakeGrantChange(S::GrantChangeKind kind, std::string_view app_id,
                               std::string_view path, bool changes)
{
    S::GrantChange change = {};
    change.kind = static_cast<uint32_t>(kind);
    change.changes = changes ? 1 : 0;
    std::memcpy(change.app_id, app_id.data(), std::min(app_id.size(), sizeof(change.app_id) - 1));
    std::memcpy(change.path, path.data(), std::min(path.size(), sizeof(change.path) - 1));
    return change;
}

S::GrantChange FullLevelChange(std::string_view app_id, FullLevel level)
{
    if (level == FullLevel::Off)
    {
        return MakeGrantChange(S::GrantChangeKind::ClearFullAccess, app_id);
    }
    return MakeGrantChange(S::GrantChangeKind::SetFullAccess, app_id, {},
                           level == FullLevel::ReadWrite);
}

bool MayAddFolder(const PrivacyApp& app, std::string_view path, std::string_view home)
{
    return S::ValidGrantFolder(path, home) && app.folders.size() < S::MaxFolderGrants &&
           std::none_of(
               app.folders.begin(), app.folders.end(),
               [path](const S::GrantEntry& folder) { return folder.path == path; });
}

bool WidensGrant(const PrivacyApp& app, const S::GrantChange& change)
{
    switch (static_cast<S::GrantChangeKind>(change.kind))
    {
    case S::GrantChangeKind::AddFolder:
        return true;
    case S::GrantChangeKind::SetChanges:
        return change.changes != 0;
    case S::GrantChangeKind::SetFullAccess:
        return !app.full_access || (change.changes != 0 && !app.full_changes);
    default:
        return false;
    }
}

} // namespace FeatherOS::SettingsApp

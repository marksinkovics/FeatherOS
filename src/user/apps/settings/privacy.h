#ifndef FEATHEROS_USER_APPS_SETTINGS_PRIVACY_H
#define FEATHEROS_USER_APPS_SETTINGS_PRIVACY_H

#include "user/desktop/session/grant_store.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_wire.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::SettingsApp
{

// The Privacy pane (docs/design/folder-grants.md step 4): each confined app with what it holds.
struct PrivacyApp
{
    std::string id;
    std::string name;
    std::vector<Desktop::Session::GrantEntry> folders;
    bool full_access = false;
    bool full_changes = false;
};

struct PrivacyState
{
    std::string home;
    std::vector<PrivacyApp> apps;
};

enum class FullLevel : uint8_t
{
    Off,
    Read,
    ReadWrite,
};

std::vector<PrivacyApp> PrivacyApps(const Desktop::Session::Registry& registry,
                                    std::string_view grants, std::string_view home);
FullLevel FullLevelOf(const PrivacyApp& app);

Desktop::Session::GrantChange MakeGrantChange(Desktop::Session::GrantChangeKind kind,
                                              std::string_view app_id, std::string_view path = {},
                                              bool changes = false);
Desktop::Session::GrantChange FullLevelChange(std::string_view app_id, FullLevel level);
// A folder the user typed: what Settings refuses before asking `desktop` (D3, the seventh grant).
bool MayAddFolder(const PrivacyApp& app, std::string_view path, std::string_view home);
// Whether the change gives the app more than it holds: those are confirmed in a guarded window
// first, which injected input and accessibility actions cannot answer (folder-grants.md D8).
bool WidensGrant(const PrivacyApp& app, const Desktop::Session::GrantChange& change);

} // namespace FeatherOS::SettingsApp

#endif

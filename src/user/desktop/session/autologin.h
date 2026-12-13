#ifndef FEATHEROS_USER_DESKTOP_SESSION_AUTOLOGIN_H
#define FEATHEROS_USER_DESKTOP_SESSION_AUTOLOGIN_H

#include "user/auth/accounts.h"
#include "user/desktop/session/accounts.h"

#include <stdint.h>

#include <string_view>

// The start-up login: the `autologin=` key of /etc/session and the once-per-boot marker
// (docs/design/admin-ui-autologin.md).
namespace FeatherOS::Desktop::Session
{

enum class AutologinKey : uint8_t
{
    Absent,
    Off,
    Name,
    Malformed,
};

struct AutologinSetting
{
    AutologinKey key = AutologinKey::Absent;
    char name[User::Auth::MaximumNameLength + 1] = {};
};

// The text of the whole file. Absent for a text over MaxSessionConfigBytes. A second `autologin=`
// line, even the same, is Malformed.
AutologinSetting ParseAutologin(std::string_view text);

enum class StartupLogin : uint8_t
{
    Greeter,
    Automatic,
};

enum class AutologinNote : uint8_t
{
    None,
    Named,
    Locked,
    NotThePerson,
    Malformed,
    NoAccounts,
};

// Automatic only for the first desktop of the boot. A later one gives the greeter and no note.
StartupLogin DecideStartup(const AutologinSetting& setting, bool person_loaded,
                           const Person& person, bool first_of_boot, AutologinNote* note);

// True only if this call created <directory>/<name>; the directory must be the owner's, not a link,
// and mode & 077 == 0. Every other outcome is false.
bool ClaimBootMarker(const char* directory, const char* name, uint32_t owner);

} // namespace FeatherOS::Desktop::Session

#endif

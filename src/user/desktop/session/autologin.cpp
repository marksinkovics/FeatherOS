#include "user/desktop/session/autologin.h"

#include "user/desktop/session/session_config.h"

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace FeatherOS::Desktop::Session
{

AutologinSetting ParseAutologin(std::string_view text)
{
    constexpr std::string_view Key = "autologin=";
    AutologinSetting setting;
    if (text.size() > MaxSessionConfigBytes)
    {
        return setting;
    }
    bool seen = false;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.substr(0, Key.size()) != Key)
        {
            continue;
        }
        const std::string_view value = line.substr(Key.size());
        if (seen)
        {
            setting = {};
            setting.key = AutologinKey::Malformed;
            return setting;
        }
        seen = true;
        if (value == "off")
        {
            setting.key = AutologinKey::Off;
        }
        else if (User::Auth::ValidName(value.data(), value.size()))
        {
            setting.key = AutologinKey::Name;
            memcpy(setting.name, value.data(), value.size());
            setting.name[value.size()] = '\0';
        }
        else
        {
            setting.key = AutologinKey::Malformed;
        }
    }
    return setting;
}

StartupLogin DecideStartup(const AutologinSetting& setting, bool person_loaded,
                           const Person& person, bool first_of_boot, AutologinNote* note)
{
    *note = AutologinNote::None;
    if (!first_of_boot)
    {
        return StartupLogin::Greeter;
    }
    switch (setting.key)
    {
    case AutologinKey::Absent:
        return person_loaded && person.password == PersonPassword::None ? StartupLogin::Automatic
                                                                        : StartupLogin::Greeter;
    case AutologinKey::Off:
        return StartupLogin::Greeter;
    case AutologinKey::Malformed:
        *note = AutologinNote::Malformed;
        return StartupLogin::Greeter;
    case AutologinKey::Name:
        break;
    }
    if (!person_loaded)
    {
        *note = AutologinNote::NoAccounts;
        return StartupLogin::Greeter;
    }
    if (strcmp(setting.name, person.account.name) != 0)
    {
        *note = AutologinNote::NotThePerson;
        return StartupLogin::Greeter;
    }
    if (person.password == PersonPassword::Unavailable)
    {
        *note = AutologinNote::Locked;
        return StartupLogin::Greeter;
    }
    *note = AutologinNote::Named;
    return StartupLogin::Automatic;
}

bool ClaimBootMarker(const char* directory, const char* name, uint32_t owner)
{
    // The kernel's open() cannot take a directory, so the check is an lstat and the create a
    // path open. It holds because the directory is the owner's and closed to everyone else: no
    // other user can swap it between the two.
    struct stat status = {};
    if (lstat(directory, &status) != 0 || !S_ISDIR(status.st_mode) || status.st_uid != owner ||
        (status.st_mode & 077) != 0)
    {
        return false;
    }
    std::string path = directory;
    path += '/';
    path += name;
    const int descriptor =
        open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (descriptor < 0)
    {
        return false;
    }
    close(descriptor);
    return true;
}

} // namespace FeatherOS::Desktop::Session

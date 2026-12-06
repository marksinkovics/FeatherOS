#include "user/auth/first_accounts.h"

#include "user/auth/shadow_file.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::User::Auth
{

const char FirstPasswd[] = "root:x:0:0:System administrator:/:/system/shell\n"
                           "_dhcp:x:10:10:DHCP client:/:\n"
                           "_ntp:x:11:11:Time client:/:\n"
                           "_httpd:x:12:12:Web server:/:\n"
                           "_greeter:x:21:21:Greeter:/:\n"
                           "feather:x:1000:1000:Feather User:/home/feather:/system/shell\n";
const char FirstGroup[] = "root:x:0:\n"
                          "_dhcp:x:10:\n"
                          "_ntp:x:11:\n"
                          "_httpd:x:12:\n"
                          "_greeter:x:21:\n"
                          "admin:x:100:feather\n"
                          "feather:x:1000:\n";
// "*" is no login; an empty hash is no password.
const char FirstShadow[] = "root:*\n"
                           "_dhcp:*\n"
                           "_ntp:*\n"
                           "_httpd:*\n"
                           "_greeter:*\n"
                           "feather:\n";
const char FirstSecurityVersion[] = "1\n";

namespace
{

constexpr size_t PathSize = 128;
constexpr unsigned BusyMilliseconds = 1000;

enum class Found
{
    Yes,
    No,
    Unknown,
};

Found Look(const char* path)
{
    struct stat status{};
    if (lstat(path, &status) == 0)
    {
        return Found::Yes;
    }
    return errno == ENOENT ? Found::No : Found::Unknown;
}

bool Write(const char* path, const char* text, mode_t mode)
{
    char temporary[PathSize];
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    return CommitFile(path, temporary, text, strlen(text), BusyMilliseconds, mode) == Commit::Done;
}

} // namespace

FirstAccounts CreateFirstAccounts(const char* directory)
{
    char version[PathSize];
    snprintf(version, sizeof(version), "%s/security-version", directory);
    const Found made = Look(version);
    if (made != Found::No)
    {
        return made == Found::Yes ? FirstAccounts::Present : FirstAccounts::Failed;
    }
    const struct
    {
        const char* name;
        const char* text;
        mode_t mode;
    } files[] = {
        {"passwd", FirstPasswd, 0644},
        {"group", FirstGroup, 0644},
        {"shadow", FirstShadow, 0600},
    };
    for (const auto& file : files)
    {
        char path[PathSize];
        snprintf(path, sizeof(path), "%s/%s", directory, file.name);
        const Found found = Look(path);
        if (found == Found::Unknown || (found == Found::No && !Write(path, file.text, file.mode)))
        {
            return FirstAccounts::Failed;
        }
    }
    return Write(version, FirstSecurityVersion, 0644) ? FirstAccounts::Written
                                                      : FirstAccounts::Failed;
}

} // namespace FeatherOS::User::Auth

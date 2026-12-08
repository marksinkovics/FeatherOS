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

// Only a regular file of owner's with this one name is an account file: whoever owns a link's
// target or another name of the file could rewrite it, and the disk's migration gives what is in
// /home away. unlink and rmdir take the name itself, never what a link names.
bool RemoveUntrusted(const char* path, uid_t owner)
{
    struct stat status{};
    if (lstat(path, &status) != 0)
    {
        return errno == ENOENT;
    }
    if (S_ISREG(status.st_mode) && status.st_uid == owner && status.st_nlink == 1)
    {
        return true;
    }
    printf("init: replacing %s: not a file of uid 0 with one name\n", path);
    return (S_ISDIR(status.st_mode) ? rmdir(path) : unlink(path)) == 0;
}

bool Write(const char* path, const char* text, mode_t mode)
{
    char temporary[PathSize];
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    // The name may have been planted as a link, which opening it would follow.
    if (unlink(temporary) != 0 && errno != ENOENT)
    {
        return false;
    }
    return CommitFile(path, temporary, text, strlen(text), BusyMilliseconds, mode) == Commit::Done;
}

} // namespace

FirstAccounts CreateFirstAccounts(const char* directory, uid_t owner)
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
    // Every untrusted name goes before anything is written, so that a write that fails (a full
    // disk) leaves none of them for login.
    int error = 0;
    for (const auto& file : files)
    {
        char path[PathSize];
        snprintf(path, sizeof(path), "%s/%s", directory, file.name);
        if (!RemoveUntrusted(path, owner) && error == 0)
        {
            error = errno;
        }
    }
    if (error != 0)
    {
        errno = error;
        return FirstAccounts::Failed;
    }
    // A stored passwd or shadow is the owner's accounts: the default shadow beside it would give
    // its users the default passwords. Only the version is missing then (I22).
    bool stored = false;
    for (const auto& file : files)
    {
        char path[PathSize];
        snprintf(path, sizeof(path), "%s/%s", directory, file.name);
        const Found found = Look(path);
        if (found == Found::Unknown)
        {
            return FirstAccounts::Failed;
        }
        stored = stored || (found == Found::Yes && strcmp(file.name, "group") != 0);
    }
    for (const auto& file : files)
    {
        if (stored)
        {
            break;
        }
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

bool OnSameVolume(const char* first, const char* second)
{
    struct stat one{};
    struct stat other{};
    return stat(first, &one) == 0 && stat(second, &other) == 0 && one.st_dev == other.st_dev;
}

} // namespace FeatherOS::User::Auth

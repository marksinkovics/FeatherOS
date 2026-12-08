#include "command_line.h"
#include "user/auth/account_files.h"
#include "user/auth/new_user.h"
#include "user/auth/shadow_file.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS::User::Auth;

constexpr char Usage[] = "usage: useradd [-u <uid>] [-c <full name>] <name>";
constexpr char Help[] =
    "usage: useradd [-u <uid>] [-c <full name>] <name>\n"
    "Adds a user with a group of its own and the home /home/<name>. The number is the first free\n"
    "one from 1000, unless -u names one. The user cannot log in until `passwd <name>` sets a\n"
    "password. For uid 0 only.";

constexpr char PasswdPath[] = "/etc/passwd";
constexpr char GroupPath[] = "/etc/group";
constexpr char ShadowPath[] = "/etc/shadow";
constexpr char HomeDirectory[] = "/home";
constexpr unsigned BusyMilliseconds = 1000;
constexpr unsigned LockWaitMilliseconds = 40000;
constexpr size_t PathSize = 64;

char passwd_text[AccountFileCapacity];
char group_text[AccountFileCapacity];
char shadow_text[AccountFileCapacity];
char passwd_next[AccountFileCapacity];
char group_next[AccountFileCapacity];
char shadow_next[AccountFileCapacity];

bool ParseUid(const char* text, uint32_t* uid)
{
    char* end = nullptr;
    errno = 0;
    const unsigned long long value = strtoull(text, &end, 10);
    if (text[0] < '0' || text[0] > '9' || *end != '\0' || errno != 0 || value > MaximumId)
    {
        return false;
    }
    *uid = static_cast<uint32_t>(value);
    return true;
}

const char* Describe(AddUser result)
{
    switch (result)
    {
    case AddUser::BadName:
        return "invalid name";
    case AddUser::BadFullName:
        return "invalid full name";
    case AddUser::NameTaken:
        return "the name is in use";
    case AddUser::IdTaken:
        return "the user or group number is in use";
    case AddUser::NoId:
        return "no free number";
    case AddUser::BadFiles:
        return "the account files are unreadable, malformed or full";
    case AddUser::Done:
        break;
    }
    return "done";
}

bool Replace(const char* path, const char* data, size_t length, mode_t mode)
{
    char temporary[PathSize];
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    const auto result = CommitFile(path, temporary, data, length, BusyMilliseconds, mode);
    if (result != Commit::Done)
    {
        fprintf(stderr, "useradd: %s: %s\n", path,
                result == Commit::Busy ? strerror(EBUSY) : "cannot replace it");
        return false;
    }
    return true;
}

// passwd comes last: a user exists once its line there does.
bool Add(const NewUser& user, uint32_t* uid)
{
    const int lock = OpenWaiting(AccountLockPath, O_WRONLY | O_CREAT, LockWaitMilliseconds);
    if (lock < 0)
    {
        fprintf(stderr, "useradd: %s: %s\n", AccountLockPath, strerror(errno));
        return false;
    }
    const AccountFile passwd = ReadAccountFile(PasswdPath, passwd_text, BusyMilliseconds);
    const AccountFile group = ReadAccountFile(GroupPath, group_text, BusyMilliseconds);
    const AccountFile shadow = ReadAccountFile(ShadowPath, shadow_text, BusyMilliseconds);
    NewFiles files{passwd_next, group_next, shadow_next, 0, 0, 0, 0};
    const AddUser planned = PlanNewUser(passwd, group, shadow, user, &files);
    bool done = false;
    if (planned != AddUser::Done)
    {
        fprintf(stderr, "useradd: %s: %s\n", user.name, Describe(planned));
    }
    else
    {
        done = Replace(GroupPath, files.group, files.group_length, 0644) &&
               Replace(ShadowPath, files.shadow, files.shadow_length, 0600) &&
               Replace(PasswdPath, files.passwd, files.passwd_length, 0644);
        *uid = files.uid;
    }
    close(lock);
    return done;
}

// A home that is already there is left alone: it may be another user's old files. A volume that
// stores no owners refuses lchown with EPERM.
bool MakeHome(const char* name, uint32_t uid)
{
    char path[PathSize];
    snprintf(path, sizeof(path), "%s/%s", HomeDirectory, name);
    if (mkdir(HomeDirectory, 0755) != 0 && errno != EEXIST)
    {
        fprintf(stderr, "useradd: %s: %s\n", HomeDirectory, strerror(errno));
        return false;
    }
    if (mkdir(path, 0755) != 0 || (lchown(path, uid, uid) != 0 && errno != EPERM))
    {
        fprintf(stderr, "useradd: %s: %s\n", path, strerror(errno));
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    NewUser user{nullptr, "", 0, false};
    int index = 1;
    for (; index + 1 < argc && argv[index][0] == '-'; index += 2)
    {
        if (strcmp(argv[index], "-c") == 0)
        {
            user.full_name = argv[index + 1];
        }
        else if (strcmp(argv[index], "-u") == 0 && ParseUid(argv[index + 1], &user.uid))
        {
            user.has_uid = true;
        }
        else
        {
            puts(Usage);
            return 1;
        }
    }
    if (index + 1 != argc || argv[index][0] == '-')
    {
        puts(Usage);
        return 1;
    }
    user.name = argv[index];
    if (geteuid() != RootUser)
    {
        fprintf(stderr, "useradd: %s\n", strerror(EPERM));
        return 1;
    }
    // A run stopped while it holds the lock would keep passwd and others waiting.
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGTSTP);
    sigaddset(&blocked, SIGTTIN);
    sigaddset(&blocked, SIGTTOU);
    sigset_t previous;
    sigprocmask(SIG_BLOCK, &blocked, &previous);
    uint32_t uid = 0;
    const bool added = Add(user, &uid);
    sigprocmask(SIG_SETMASK, &previous, nullptr);
    if (!added)
    {
        return 1;
    }
    return MakeHome(user.name, uid) ? 0 : 1;
}

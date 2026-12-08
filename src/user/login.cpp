#include "command_line.h"
#include "user/auth/account_files.h"
#include "user/auth/accounts.h"
#include "user/auth/elevate.h"
#include "user/auth/login.h"
#include "user/auth/sha256.h"
#include "user/auth/shadow.h"
#include "user/auth/terminal_prompt.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS::User::Auth;
namespace User = FeatherOS::User;

constexpr char Usage[] = "usage: login";
constexpr char Help[] =
    "usage: login\n"
    "Started by init on a console: asks for a user and a password on standard input, then runs\n"
    "the user's shell as a session of its own and exits when it does. Never opens a uid 0 shell.";

constexpr char PasswdPath[] = "/etc/passwd";
constexpr char ShadowPath[] = "/etc/shadow";
constexpr char GroupPath[] = "/etc/group";
constexpr unsigned BusyMilliseconds = 2000;
constexpr mode_t SessionMask = 022;

struct Line
{
    char text[MaximumPasswordLength + 1];
    size_t length;
};

char passwd_text[AccountFileCapacity];
char shadow_text[AccountFileCapacity];
char group_text[AccountFileCapacity];

void SetEnvironment(const PasswdEntry& account, const char* home)
{
    setenv("HOME", home, 1);
    setenv("USER", account.name, 1);
    setenv("LOGNAME", account.name, 1);
    setenv("SHELL", account.shell[0] != '\0' ? account.shell : "shell", 1);
}

int StartShell(const PasswdEntry& account, const uint32_t* groups, size_t group_count,
               const char* home, pid_t* child)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    gid_t supplementary[SessionGroupLimit];
    for (size_t index = 0; index < group_count; ++index)
    {
        supplementary[index] = groups[index];
    }
    posix_spawnattr_setcredentials_np(&attributes, account.uid, account.gid, supplementary,
                                      static_cast<int>(group_count), SessionMask);
    posix_spawnattr_setrights_np(&attributes, SessionRights);
    posix_spawnattr_setdirectory_np(&attributes, home);
    SetEnvironment(account, home);
    const char* shell = account.shell[0] != '\0' ? account.shell : "shell";
    char* argv[] = {const_cast<char*>(shell), nullptr};
    // An ignored signal stays ignored in the child, so the shell gets the defaults back.
    signal(SIGTSTP, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    const int error = posix_spawnp(child, shell, nullptr, &attributes, argv, environ);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    posix_spawnattr_destroy(&attributes);
    return error;
}

// A home that is missing or refused gives the root, not a failed login.
bool Run(const PasswdEntry& account, const uint32_t* groups, size_t group_count)
{
    pid_t child = 0;
    int error = StartShell(account, groups, group_count, account.home, &child);
    if (error != 0 && strcmp(account.home, "/") != 0)
    {
        fprintf(stderr, "login: %s: cannot use %s: %s; starting in /\n", account.name, account.home,
                strerror(error));
        error = StartShell(account, groups, group_count, "/", &child);
    }
    if (error != 0)
    {
        fprintf(stderr, "login: %s: cannot start the shell: %s\n", account.name, strerror(error));
        return false;
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR)
    {
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    if (User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc != 1)
    {
        puts(Usage);
        return 1;
    }
    // A stopped login would leave the console without a prompt.
    signal(SIGTSTP, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    for (;;)
    {
        Line name{};
        Line password{};
        Prompted asked = PromptLine("login: ", true, name.text, sizeof(name.text), &name.length);
        if (asked == Prompted::Done)
        {
            asked = PromptLine("Password: ", false, password.text, sizeof(password.text),
                               &password.length);
        }
        if (asked == Prompted::Closed)
        {
            SecureZero(password.text, sizeof(password.text));
            return 1;
        }
        if (asked == Prompted::TooLong)
        {
            fputs("Login incorrect\n", stderr);
            continue;
        }
        const AccountFile passwd = ReadAccountFile(PasswdPath, passwd_text, BusyMilliseconds);
        const AccountFile shadow = ReadAccountFile(ShadowPath, shadow_text, BusyMilliseconds);
        const AccountFile group = ReadAccountFile(GroupPath, group_text, BusyMilliseconds);
        PasswdEntry account;
        const Verdict verdict =
            Authenticate(passwd, shadow, name.text, password.text, password.length, &account);
        SecureZero(password.text, sizeof(password.text));
        SecureZero(shadow_text, sizeof(shadow_text));
        const Step step = Decide(verdict);
        if (step == Step::Start)
        {
            if (!group.whole)
            {
                fputs("login: warning: groups unreadable\n", stderr);
            }
            uint32_t groups[SessionGroupLimit];
            const size_t count = SupplementaryGroups(group, account, groups);
            if (Run(account, groups, count))
            {
                return 0;
            }
        }
        else if (step == Step::AskAgainUnreadable)
        {
            fputs("login: the accounts cannot be read\n", stderr);
        }
        else
        {
            fputs("Login incorrect\n", stderr);
        }
    }
}

#include "command_line.h"
#include "user/auth/account_files.h"
#include "user/auth/elevate.h"
#include "user/auth/job.h"
#include "user/auth/run_as.h"
#include "user/auth/sha256.h"
#include "user/auth/shadow.h"
#include "user/auth/terminal_prompt.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS::User::Auth;

constexpr char Usage[] = "usage: su [user]";
constexpr char Help[] =
    "usage: su [user]\n"
    "Runs a shell as the user (root without one) in its home directory. It asks for that user's\n"
    "password on the terminal, which real uid 0 does not need; an account without a password\n"
    "cannot be entered.";

constexpr unsigned BusyMilliseconds = 2000;

char passwd_text[AccountFileCapacity];
char group_text[AccountFileCapacity];

bool Authenticate(const char* name)
{
    const char* why = nullptr;
    const int terminal = OpenForegroundTerminal(&why);
    if (terminal < 0)
    {
        fprintf(stderr, "su: %s\n", why);
        return false;
    }
    char password[MaximumPasswordLength + 1];
    size_t length = 0;
    tcflush(terminal, TCIFLUSH);
    const bool asked = PromptLineOn(terminal, terminal, "Password: ", false, password,
                                    sizeof(password), &length) == Prompted::Done;
    close(terminal);
    if (!asked)
    {
        fputs("su: no password read\n", stderr);
        return false;
    }
    bool ticket_failed = false;
    const Guess guess = CheckGuess(getuid(), name, password, length, nullptr, &ticket_failed);
    SecureZero(password, sizeof(password));
    if (guess == Guess::Busy)
    {
        fputs("su: the accounts are in use; try again\n", stderr);
    }
    else if (guess != Guess::Right)
    {
        fputs("su: authentication failed\n", stderr);
    }
    return guess == Guess::Right;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc > 2 || (argc == 2 && argv[1][0] == '-'))
    {
        puts(Usage);
        return 1;
    }
    HeldRights rights{};
    if (geteuid() != 0 || !ReadRights(&rights))
    {
        fputs("su: not set-user-ID root here, or you may not elevate\n", stderr);
        return 1;
    }
    const AccountFile passwd = ReadAccountFile("/etc/passwd", passwd_text, BusyMilliseconds);
    const AccountFile group = ReadAccountFile("/etc/group", group_text, BusyMilliseconds);
    const char* user = argc == 2 ? argv[1] : "root";
    PasswdEntry target;
    if (!passwd.whole || !FindPasswdByName(passwd.text, passwd.length, user, &target))
    {
        fprintf(stderr, "su: %s: no such user\n", user);
        return 1;
    }
    if (getuid() != 0)
    {
        const Login login = ReadLogin(target.name);
        if (login != Login::Password)
        {
            fprintf(stderr, "su: %s: %s\n", target.name,
                    login == Login::None ? "cannot be entered" : "cannot read the accounts");
            return 1;
        }
        if (!Authenticate(target.name))
        {
            return 1;
        }
    }
    Environment environment;
    if (!FixedEnvironment(target, nullptr, &environment))
    {
        fprintf(stderr, "su: %s: an account field is too long\n", target.name);
        return 1;
    }
    CatchJobSignals();
    const char* shell = target.shell[0] != '\0' ? target.shell : DefaultShell;
    char* arguments[] = {const_cast<char*>(shell), nullptr};
    const uint64_t child_rights = ShellRights(rights.own, rights.base);
    pid_t child = 0;
    int error = SpawnAs(&child, target, group, child_rights, target.home, shell, arguments,
                        environment.variables);
    // A home that is missing or refused gives the root directory, not a failed su. A missing
    // shell reports the same errors, and then fails again below.
    if (error != 0 && RetryInRoot(error, target.home))
    {
        fprintf(stderr, "su: cannot start in %s: %s; trying /\n", target.home, strerror(error));
        error = SpawnAs(&child, target, group, child_rights, "/", shell, arguments,
                        environment.variables);
    }
    if (error != 0)
    {
        fprintf(stderr, "su: cannot start the shell: %s\n", strerror(error));
        return 1;
    }
    int status = 0;
    if (!WaitForCommand(child, SystemJobCalls, &status))
    {
        fprintf(stderr, "su: %s\n", strerror(errno));
        return 1;
    }
    return EndAs(status);
}

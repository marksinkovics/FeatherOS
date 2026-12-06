#include "command_line.h"
#include "user/auth/account_files.h"
#include "user/auth/elevate.h"
#include "user/auth/held_file.h"
#include "user/auth/job.h"
#include "user/auth/run_as.h"
#include "user/auth/sha256.h"
#include "user/auth/shadow.h"
#include "user/auth/terminal_prompt.h"
#include "user/auth/ticket.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS::User::Auth;

constexpr char Usage[] = "usage: sudo [-u user] [-S] command [argument...]";
constexpr char Help[] =
    "usage: sudo [-u user] [-S] command [argument...]\n"
    "Runs a command as root, or as the user of -u. For members of admin: it asks for your own\n"
    "password on the terminal, and then not again in that session for 5 minutes. With -S the\n"
    "password is read from standard input and not remembered. The command is a path with a / or\n"
    "a name in /bin:/sbin:/system, and starts with an environment of its own.";

constexpr unsigned BusyMilliseconds = 2000;
constexpr size_t PathSize = 64;
constexpr size_t TicketBatch = 8;

char passwd_text[AccountFileCapacity];
char shadow_text[AccountFileCapacity];
char group_text[AccountFileCapacity];

// Removes the tickets of sessions whose leader is gone; their numbers are never used again.
void DeleteStaleTickets()
{
    const StopSignalBlock block;
    for (;;)
    {
        DIR* directory = opendir(AuthDirectory);
        if (directory == nullptr)
        {
            return;
        }
        char names[TicketBatch][PathSize];
        size_t count = 0;
        while (count < TicketBatch)
        {
            const dirent* entry = readdir(directory);
            if (entry == nullptr)
            {
                break;
            }
            uint32_t uid = 0;
            uint64_t session = 0;
            if (ParseTicketName(entry->d_name, &uid, &session) &&
                kill(static_cast<pid_t>(session), 0) != 0 && errno == ESRCH)
            {
                snprintf(names[count++], PathSize, "%s/%s", AuthDirectory, entry->d_name);
            }
        }
        closedir(directory);
        size_t removed = 0;
        for (size_t index = 0; index < count; ++index)
        {
            removed += unlink(names[index]) == 0 ? 1 : 0;
        }
        if (count < TicketBatch || removed == 0)
        {
            return;
        }
    }
}

bool TicketStands(const char* path)
{
    if (!MakeAuthDirectory(AuthDirectory))
    {
        return false;
    }
    const HeldFile ticket(path, O_RDONLY, BusyMilliseconds);
    char text[TicketTextSize];
    struct timespec now{};
    if (ticket.Descriptor() < 0 || clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return false;
    }
    const ssize_t length = read(ticket.Descriptor(), text, sizeof(text));
    return length > 0 && TicketValid(text, static_cast<size_t>(length),
                                     static_cast<uint64_t>(now.tv_sec) * 1000 +
                                         static_cast<uint64_t>(now.tv_nsec) / 1000000);
}

// The caller's password, from the terminal or with -S from standard input. Says why it refuses.
bool Authenticate(const PasswdEntry& caller, bool from_input)
{
    char path[PathSize];
    const char* ticket = nullptr;
    int terminal = -1;
    if (!from_input)
    {
        const char* why = nullptr;
        terminal = OpenForegroundTerminal(&why);
        if (terminal < 0)
        {
            fprintf(stderr, "sudo: %s (use -S to read the password from input)\n", why);
            return false;
        }
        snprintf(path, sizeof(path), "%s/%u.%d", AuthDirectory, caller.uid,
                 static_cast<int>(getsid(0)));
        ticket = path;
        if (TicketStands(ticket))
        {
            close(terminal);
            return true;
        }
    }
    char password[MaximumPasswordLength + 1];
    size_t length = 0;
    bool asked = false;
    if (from_input)
    {
        asked = ReadInputLine(password, sizeof(password), &length);
    }
    else
    {
        char prompt[MaximumNameLength + 32];
        snprintf(prompt, sizeof(prompt), "[sudo] password for %s: ", caller.name);
        tcflush(terminal, TCIFLUSH);
        asked = PromptLineOn(terminal, terminal, prompt, false, password, sizeof(password),
                             &length) == Prompted::Done;
        close(terminal);
    }
    if (!asked)
    {
        fputs("sudo: no password read\n", stderr);
        return false;
    }
    bool ticket_failed = false;
    const Guess guess =
        CheckGuess(caller.uid, caller.name, password, length, ticket, &ticket_failed);
    SecureZero(password, sizeof(password));
    if (ticket_failed)
    {
        fputs("sudo: warning: the password cannot be remembered\n", stderr);
    }
    switch (guess)
    {
    case Guess::Right:
        return true;
    case Guess::Wrong:
        fputs("sudo: wrong password\n", stderr);
        break;
    case Guess::NoLogin:
        fputs("sudo: this account may not use sudo\n", stderr);
        break;
    case Guess::Busy:
        fputs("sudo: the accounts are in use; try again\n", stderr);
        break;
    case Guess::Failed:
        fputs("sudo: cannot check the password\n", stderr);
        break;
    }
    return false;
}

const char* Refusal(Permit permit)
{
    switch (permit)
    {
    case Permit::NoUser:
        return "you have no account";
    case Permit::NotAdministrator:
        return "you are not in the admin group";
    case Permit::NoLogin:
        return "this account may not use sudo";
    default:
        return "the accounts cannot be read";
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    SudoArguments arguments{};
    if (!ParseSudoArguments(argc, argv, &arguments))
    {
        puts(Usage);
        return 1;
    }
    HeldRights rights{};
    if (geteuid() != 0 || !ReadRights(&rights))
    {
        fputs("sudo: not set-user-ID root here, or you may not elevate\n", stderr);
        return 1;
    }
    const AccountFile passwd = ReadAccountFile("/etc/passwd", passwd_text, BusyMilliseconds);
    const AccountFile group = ReadAccountFile("/etc/group", group_text, BusyMilliseconds);
    PasswdEntry caller;
    Permit permit;
    {
        const StopSignalBlock block;
        const AccountFile shadow = ReadAccountFile("/etc/shadow", shadow_text, BusyMilliseconds);
        permit = MaySudo(passwd, shadow, group, getuid(), &caller);
        SecureZero(shadow_text, sizeof(shadow_text));
    }
    if (permit != Permit::Password && permit != Permit::Free)
    {
        fprintf(stderr, "sudo: %s\n", Refusal(permit));
        return 1;
    }
    const char* user = arguments.user != nullptr ? arguments.user : "root";
    PasswdEntry target;
    if (!passwd.whole || !FindPasswdByName(passwd.text, passwd.length, user, &target))
    {
        fprintf(stderr, "sudo: %s: no such user\n", user);
        return 1;
    }
    if (permit == Permit::Password && !Authenticate(caller, arguments.from_input))
    {
        return 1;
    }
    if (MakeAuthDirectory(AuthDirectory))
    {
        DeleteStaleTickets();
    }
    Environment environment;
    if (!FixedEnvironment(target, caller.name, &environment))
    {
        fprintf(stderr, "sudo: %s: an account field is too long\n", target.name);
        return 1;
    }
    CatchJobSignals();
    const char* command = argv[arguments.command];
    pid_t child = 0;
    const int error =
        SpawnAs(&child, target, group, CommandRights(target.uid, rights.own, rights.base), nullptr,
                command, argv + arguments.command, environment.variables);
    if (error != 0)
    {
        fprintf(stderr, "sudo: %s: %s\n", command, strerror(error));
        return 1;
    }
    int status = 0;
    if (!WaitForCommand(child, SystemJobCalls, &status))
    {
        fprintf(stderr, "sudo: %s: %s\n", command, strerror(errno));
        return 1;
    }
    return EndAs(status);
}

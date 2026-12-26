#ifndef FEATHEROS_USER_AUTH_ELEVATE_H
#define FEATHEROS_USER_AUTH_ELEVATE_H

#include "user/syscall_abi.h"
#include "user/auth/accounts.h"
#include "user/auth/login.h"

#include <stddef.h>
#include <stdint.h>

// What `sudo` and `su` decide (docs/design/security.md 5.9): who may, with which rights, and what
// the command starts with. Pure: the caller read the account files and its own credentials.
namespace FeatherOS::User::Auth
{

// The rights of a console session (docs/design/security.md 5.10).
constexpr uint64_t SessionRights = User::RightSignal | User::RightNetClient | User::RightNetServer |
                                   User::RightIpc | User::RightPower | User::RightSeat |
                                   User::RightElevate | User::RightSound;

constexpr char CommandPath[] = "/bin:/sbin:/system";
// A desktop session's programs: init's own PATH, so the toolchain on /opt resolves in a terminal.
constexpr char SessionPath[] = "/bin:/sbin:/system:/opt/dev:/opt/bin";
constexpr char DefaultShell[] = "shell";

// A session's rights that the caller's base has too, cut to what the program itself holds: the
// kernel refuses a spawn that asks for more.
uint64_t ShellRights(uint64_t own, uint64_t base);
// What `sudo`'s command gets: everything the program holds for uid 0, else ShellRights.
uint64_t CommandRights(uint32_t target_uid, uint64_t own, uint64_t base);

struct SudoArguments
{
    // -S: the password is a line of standard input, and no ticket is read or written.
    bool from_input;
    const char* user;
    // The index in argv of the command, whose own arguments follow it untouched.
    int command;
};

// `sudo [-u user] [-S] [--] command [argument...]`. False for an unknown or repeated option, -u
// without a user, or no command; *arguments is then not to be used.
bool ParseSudoArguments(int argc, const char* const* argv, SudoArguments* arguments);

enum class Permit
{
    // The caller's password is asked for, unless a ticket stands for it.
    Password,
    // Real uid 0, or an administrator with no password set: nothing is asked.
    Free,
    NoUser,
    NotAdministrator,
    // The shadow line is "*" or missing.
    NoLogin,
    Unreadable,
};

// Whether the real uid may use `sudo`, from the account files only, never the process's groups.
// *caller is the uid's line of passwd; for uid 0 without one it is named "root".
Permit MaySudo(const AccountFile& passwd, const AccountFile& shadow, const AccountFile& group,
               uint32_t real_uid, PasswdEntry* caller);

constexpr size_t EnvironmentVariables = 6;
constexpr size_t EnvironmentLineSize = 96;

// What the command starts with instead of the caller's environment. variables ends in a null
// pointer and points into lines, so an Environment is filled where it stays.
struct Environment
{
    char lines[EnvironmentVariables][EnvironmentLineSize];
    char* variables[EnvironmentVariables + 1];
};

// PATH, HOME, USER, LOGNAME and SHELL of the target, and SUDO_USER unless sudo_user is null. False
// if a line does not fit; the environment must then not be used.
bool FixedEnvironment(const PasswdEntry& target, const char* sudo_user, Environment* environment);

enum class Login
{
    Password,
    // No line, or a hash that is empty or "*": there is nothing to guess.
    None,
    Unreadable,
};

Login LoginOf(const AccountFile& shadow, const char* name);

// Whether a spawn that failed with error in home is worth another in "/".
bool RetryInRoot(int error, const char* home);

} // namespace FeatherOS::User::Auth

#endif

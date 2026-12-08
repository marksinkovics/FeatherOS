#ifndef FEATHEROS_USER_AUTH_RUN_AS_H
#define FEATHEROS_USER_AUTH_RUN_AS_H

#include "user/auth/accounts.h"
#include "user/auth/elevate.h"
#include "user/auth/login.h"

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

// What `sudo` and `su` do as the set-id programs they are (docs/design/security.md 5.9). Not host
// built: it uses FeatherOS's spawn attributes and credential calls.
namespace FeatherOS::User::Auth
{

struct HeldRights
{
    // What the program may hand on now.
    uint64_t own;
    // What its caller keeps while not uid 0.
    uint64_t base;
};

// Needs an effective uid of 0, which it leaves for a moment to see the base. For a real uid 0
// caller that empties the program's supplementary groups. False if the credentials cannot be read
// or the effective uid does not come back.
bool ReadRights(HeldRights* rights);

// /dev/tty, close-on-exec, if the caller's process group is in its foreground; -1 otherwise, with
// *why set: no terminal, a hung up one, or a background job.
int OpenForegroundTerminal(const char** why);

enum class Guess
{
    Right,
    Wrong,
    // The account's hash is empty or "*", or it has no line.
    NoLogin,
    Busy,
    Failed,
};

// What /etc/shadow holds for name, read with the stop signals blocked.
Login ReadLogin(const char* name);

// One counted guess of name's password by real_uid, after the delay its wrong ones earned. The
// stop signals are blocked and no terminal is touched while it runs. A right guess writes the time
// to ticket_path (unless null) while passwd is still held off; *ticket_failed says it could not.
// An account with nothing to guess is NoLogin at once, and counts nothing.
Guess CheckGuess(uint32_t real_uid, const char* name, const char* password, size_t length,
                 const char* ticket_path, bool* ticket_failed);

// Starts file (a path, or a name looked up in CommandPath) as target with its groups and rights,
// descriptors 0 to 2 and the environment, in the caller's session and group, in directory unless
// null. Returns 0 or an errno value.
int SpawnAs(pid_t* child, const PasswdEntry& target, const AccountFile& group, uint64_t rights,
            const char* directory, const char* file, char* const argv[], char* const envp[]);

} // namespace FeatherOS::User::Auth

#endif

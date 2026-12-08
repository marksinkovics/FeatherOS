#include "user/auth/run_as.h"

#include "user/auth/account_files.h"
#include "user/auth/attempts.h"
#include "user/auth/elevate.h"
#include "user/auth/held_file.h"
#include "user/auth/sha256.h"
#include "user/auth/shadow.h"
#include "user/auth/ticket.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace FeatherOS::User::Auth
{

namespace
{

constexpr unsigned LockWaitMilliseconds = 40000;
constexpr unsigned ShadowBusyMilliseconds = 2000;
constexpr size_t PathSize = 64;
// Any uid but 0: only the rights seen under it matter.
constexpr uid_t ProbeUser = 65534;

char shadow_text[AccountFileCapacity];

bool WriteTicket(const char* path)
{
    struct timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return false;
    }
    char text[TicketTextSize];
    const size_t length = FormatTicket(static_cast<uint64_t>(now.tv_sec) * 1000 +
                                           static_cast<uint64_t>(now.tv_nsec) / 1000000,
                                       text);
    const HeldFile ticket(path, O_WRONLY | O_CREAT | O_TRUNC, LockWaitMilliseconds);
    return ticket.Descriptor() >= 0 &&
           write(ticket.Descriptor(), text, length) == static_cast<ssize_t>(length);
}

Guess Failure()
{
    return errno == EBUSY ? Guess::Busy : Guess::Failed;
}

} // namespace

bool ReadRights(HeldRights* rights)
{
    struct feather_credentials credentials = {};
    if (feather_credentials(&credentials) != 0)
    {
        return false;
    }
    rights->own = credentials.rights;
    rights->base = 0;
    const uid_t other = getuid() != 0 ? getuid() : ProbeUser;
    // Refused only without the Identity right, and then no other identity can be handed on.
    if (seteuid(other) != 0)
    {
        return true;
    }
    const bool read = feather_credentials(&credentials) == 0;
    if (seteuid(0) != 0 || !read)
    {
        return false;
    }
    rights->base = credentials.rights;
    return true;
}

int OpenForegroundTerminal(const char** why)
{
    const int terminal = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (terminal < 0)
    {
        *why = "no terminal";
        return -1;
    }
    const pid_t foreground = tcgetpgrp(terminal);
    if (foreground != getpgrp())
    {
        *why = foreground < 0 ? "the terminal is gone" : "not in the foreground";
        close(terminal);
        return -1;
    }
    return terminal;
}

Login ReadLogin(const char* name)
{
    const StopSignalBlock block;
    const AccountFile shadow = ReadAccountFile("/etc/shadow", shadow_text, ShadowBusyMilliseconds);
    const Login login = LoginOf(shadow, name);
    SecureZero(shadow_text, sizeof(shadow_text));
    return login;
}

Guess CheckGuess(uint32_t real_uid, const char* name, const char* password, size_t length,
                 const char* ticket_path, bool* ticket_failed)
{
    *ticket_failed = false;
    const Login login = ReadLogin(name);
    if (login != Login::Password)
    {
        return login == Login::None ? Guess::NoLogin : Guess::Failed;
    }
    if (!MakeAuthDirectory(AuthDirectory))
    {
        return Guess::Failed;
    }
    char path[PathSize];
    snprintf(path, sizeof(path), "%s/%u", AuthDirectory, real_uid);
    const HeldFile counter(path, O_RDWR | O_CREAT, LockWaitMilliseconds);
    if (counter.Descriptor() < 0)
    {
        return Failure();
    }
    uint32_t wrong_before = 0;
    if (!CountGuess(counter.Descriptor(), &wrong_before))
    {
        return Guess::Failed;
    }
    for (unsigned left = DelayBefore(wrong_before); left != 0; left = sleep(left))
    {
    }
    const HeldFile lock(AccountLockPath, O_WRONLY | O_CREAT, LockWaitMilliseconds);
    if (lock.Descriptor() < 0)
    {
        return Failure();
    }
    const AccountFile shadow = ReadAccountFile("/etc/shadow", shadow_text, ShadowBusyMilliseconds);
    Guess verdict = Guess::Failed;
    if (shadow.whole)
    {
        ShadowEntry entry;
        if (!FindShadowByName(shadow.text, shadow.length, name, &entry))
        {
            verdict = Guess::NoLogin;
        }
        else
        {
            const Check check = CheckPassword(entry.hash, password, length);
            verdict = check == Check::Match       ? Guess::Right
                      : check == Check::Mismatch  ? Guess::Wrong
                      : check == Check::Malformed ? Guess::Failed
                                                  : Guess::NoLogin;
        }
        SecureZero(entry.hash, sizeof(entry.hash));
    }
    SecureZero(shadow_text, sizeof(shadow_text));
    if (verdict == Guess::Right)
    {
        WriteCount(counter.Descriptor(), 0);
        *ticket_failed = ticket_path != nullptr && !WriteTicket(ticket_path);
    }
    return verdict;
}

int SpawnAs(pid_t* child, const PasswdEntry& target, const AccountFile& group, uint64_t rights,
            const char* directory, const char* file, char* const argv[], char* const envp[])
{
    uint32_t supplementary[SessionGroupLimit];
    const size_t count = SupplementaryGroups(group, target, supplementary);
    gid_t groups[SessionGroupLimit] = {};
    for (size_t index = 0; index < count; ++index)
    {
        groups[index] = supplementary[index];
    }
    const mode_t mask = umask(022);
    umask(mask);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    int error = posix_spawnattr_setcredentials_np(&attributes, target.uid, target.gid, groups,
                                                  static_cast<int>(count), mask);
    if (error == 0)
    {
        error = posix_spawnattr_setrights_np(&attributes, rights);
    }
    if (error == 0)
    {
        error = posix_spawnattr_setdescriptors_np(&attributes, 3);
    }
    if (error == 0 && directory != nullptr)
    {
        error = posix_spawnattr_setdirectory_np(&attributes, directory);
    }
    // posix_spawnp searches the caller's PATH, which a uid 0 caller may have chosen.
    if (error == 0 && setenv("PATH", CommandPath, 1) != 0)
    {
        error = errno;
    }
    if (error == 0)
    {
        error = posix_spawnp(child, file, nullptr, &attributes, argv, envp);
    }
    posix_spawnattr_destroy(&attributes);
    return error;
}

} // namespace FeatherOS::User::Auth

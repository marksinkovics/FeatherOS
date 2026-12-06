#include "command_line.h"
#include "user/auth/account_files.h"
#include "user/auth/accounts.h"
#include "user/auth/attempts.h"
#include "user/auth/held_file.h"
#include "user/auth/sha256.h"
#include "user/auth/shadow.h"
#include "user/auth/shadow_file.h"
#include "user/auth/terminal_prompt.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

namespace
{

using namespace FeatherOS::User::Auth;

constexpr char Usage[] = "usage: passwd [-S] [user]";
constexpr char Help[] =
    "usage: passwd [-S] [user]\n"
    "Changes a password. It asks for the old password (not for real uid 0), then the new one\n"
    "twice. Only real uid 0 may name another user. With -S it reads the old password (not for\n"
    "real uid 0) and the new one, each on a line of standard input, and asks nothing.";

constexpr char ShadowPath[] = "/etc/shadow";
constexpr char ShadowNewPath[] = "/etc/shadow.new";
constexpr unsigned RenameBusyMilliseconds = 1000;
constexpr unsigned LockWaitMilliseconds = 40000;
constexpr size_t PathSize = 64;
constexpr size_t TicketBatch = 8;

struct Secret
{
    char text[MaximumPasswordLength + 1];
    size_t length;
};

enum class Outcome
{
    Done,
    // Changed, but a ticket of the old password could not be removed.
    TicketsLeft,
    Wrong,
    NoLogin,
    NoUser,
    BadShadow,
    Busy,
    Failed,
};

char shadow_text[MaximumShadowSize];
char shadow_next[MaximumShadowSize];

void Forget(Secret* secret)
{
    SecureZero(secret->text, sizeof(secret->text));
    secret->length = 0;
}

bool ReadShadow(size_t* length)
{
    const int descriptor = open(ShadowPath, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return false;
    }
    size_t used = 0;
    bool whole = false;
    for (;;)
    {
        const ssize_t count = read(descriptor, shadow_text + used, sizeof(shadow_text) - used);
        if (count < 0)
        {
            break;
        }
        if (count == 0)
        {
            whole = true;
            break;
        }
        used += static_cast<size_t>(count);
        if (used == sizeof(shadow_text))
        {
            break;
        }
    }
    close(descriptor);
    *length = used;
    return whole;
}

bool RandomSalt(uint8_t salt[SaltSize])
{
    const int descriptor = open("/dev/random", O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return false;
    }
    size_t done = 0;
    while (done < SaltSize)
    {
        const ssize_t count = read(descriptor, salt + done, SaltSize - done);
        if (count <= 0)
        {
            break;
        }
        done += static_cast<size_t>(count);
    }
    close(descriptor);
    return done == SaltSize;
}

// False if a ticket could not be read or removed; the password has changed by then.
bool DeleteTickets(uint32_t uid)
{
    for (;;)
    {
        char names[TicketBatch][PathSize];
        size_t count = 0;
        DIR* directory = opendir(AuthDirectory);
        if (directory == nullptr)
        {
            return false;
        }
        while (count < TicketBatch)
        {
            const dirent* entry = readdir(directory);
            if (entry == nullptr)
            {
                break;
            }
            if (IsTicketOf(entry->d_name, uid))
            {
                snprintf(names[count++], PathSize, "%s/%s", AuthDirectory, entry->d_name);
            }
        }
        const bool more = count == TicketBatch;
        closedir(directory);
        bool removed_any = false;
        for (size_t index = 0; index < count; ++index)
        {
            if (unlink(names[index]) != 0)
            {
                return false;
            }
            removed_any = true;
        }
        if (!more || !removed_any)
        {
            return true;
        }
    }
}

// Nothing in here reads or writes a terminal, and the stop signals are blocked, so no key can
// freeze a run while another waits for its files (docs/design/security.md 5.9).
Outcome Change(const char* name, uint32_t real_uid, uint32_t target_uid, const Secret* old_password,
               const Secret& new_password)
{
    const StopSignalBlock block;
    int counter = -1;
    int lock = -1;
    Outcome outcome = Outcome::Failed;
    do
    {
        if (old_password != nullptr)
        {
            char path[PathSize];
            snprintf(path, sizeof(path), "%s/%u", AuthDirectory, real_uid);
            counter = OpenWaiting(path, O_RDWR | O_CREAT, LockWaitMilliseconds);
            if (counter < 0)
            {
                outcome = errno == EBUSY ? Outcome::Busy : Outcome::Failed;
                break;
            }
            uint32_t stored = 0;
            if (!CountGuess(counter, &stored))
            {
                break;
            }
            sleep(DelayBefore(stored));
        }
        lock = OpenWaiting(AccountLockPath, O_WRONLY | O_CREAT, LockWaitMilliseconds);
        if (lock < 0)
        {
            outcome = errno == EBUSY ? Outcome::Busy : Outcome::Failed;
            break;
        }
        size_t length = 0;
        if (!ReadShadow(&length))
        {
            break;
        }
        ShadowEntry entry;
        if (!FindShadowByName(shadow_text, length, name, &entry))
        {
            outcome = Outcome::NoUser;
            break;
        }
        if (old_password != nullptr)
        {
            const Check verdict =
                CheckPassword(entry.hash, old_password->text, old_password->length);
            if (verdict == Check::NoLogin)
            {
                outcome = Outcome::NoLogin;
                break;
            }
            if (verdict == Check::Malformed)
            {
                outcome = Outcome::BadShadow;
                break;
            }
            if (verdict == Check::Mismatch)
            {
                outcome = Outcome::Wrong;
                break;
            }
        }
        uint8_t salt[SaltSize];
        char hash[MaximumHashTextLength + 1];
        if (!RandomSalt(salt) ||
            !MakeHash(new_password.text, new_password.length, salt, DefaultIterations, hash))
        {
            break;
        }
        size_t next_length = 0;
        const Replace replaced = ReplaceShadowHash(shadow_text, length, name, hash, shadow_next,
                                                   sizeof(shadow_next), &next_length);
        if (replaced == Replace::Malformed)
        {
            outcome = Outcome::BadShadow;
            break;
        }
        if (replaced != Replace::Done)
        {
            break;
        }
        const Commit committed =
            CommitFile(ShadowPath, ShadowNewPath, shadow_next, next_length, RenameBusyMilliseconds);
        if (committed != Commit::Done)
        {
            outcome = committed == Commit::Busy ? Outcome::Busy : Outcome::Failed;
            break;
        }
        outcome = DeleteTickets(target_uid) ? Outcome::Done : Outcome::TicketsLeft;
        if (counter >= 0)
        {
            WriteCount(counter, 0);
        }
    } while (false);
    if (lock >= 0)
    {
        close(lock);
    }
    if (counter >= 0)
    {
        close(counter);
    }
    SecureZero(shadow_text, sizeof(shadow_text));
    SecureZero(shadow_next, sizeof(shadow_next));
    return outcome;
}

const char* Describe(Outcome outcome)
{
    switch (outcome)
    {
    case Outcome::Wrong:
        return "wrong password";
    case Outcome::NoLogin:
        return "this account has no password to change";
    case Outcome::NoUser:
        return "no such user in /etc/shadow";
    case Outcome::BadShadow:
        return "/etc/shadow is malformed or too long; nothing changed";
    case Outcome::Busy:
        return "/etc/shadow is in use; try again";
    default:
        return "cannot change the password";
    }
}

bool ReadLine(Secret* secret)
{
    return ReadInputLine(secret->text, sizeof(secret->text), &secret->length);
}

bool Ask(const char* prompt, Secret* secret)
{
    return PromptLine(prompt, false, secret->text, sizeof(secret->text), &secret->length) ==
           Prompted::Done;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    bool from_input = false;
    const char* target = nullptr;
    for (int index = 1; index < argc; ++index)
    {
        if (strcmp(argv[index], "-S") == 0 && !from_input)
        {
            from_input = true;
        }
        else if (argv[index][0] != '-' && target == nullptr)
        {
            target = argv[index];
        }
        else
        {
            puts(Usage);
            return 1;
        }
    }
    const uid_t real_uid = getuid();
    const passwd* account = target != nullptr ? getpwnam(target) : getpwuid(real_uid);
    if (account == nullptr)
    {
        fprintf(stderr, "passwd: %s: no such user\n", target != nullptr ? target : "you");
        return 1;
    }
    if (real_uid != 0 && account->pw_uid != real_uid)
    {
        fputs("passwd: only root changes another user's password\n", stderr);
        return 1;
    }
    char name[MaximumNameLength + 1];
    strncpy(name, account->pw_name, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    const uint32_t target_uid = account->pw_uid;

    if (!from_input && !isatty(0))
    {
        fputs("passwd: no terminal (use -S to read the passwords from input)\n", stderr);
        return 1;
    }
    Secret old_password{};
    Secret first{};
    Secret second{};
    const bool check_old = real_uid != 0;
    bool asked = true;
    if (from_input)
    {
        asked = (!check_old || ReadLine(&old_password)) && ReadLine(&first);
        second = first;
    }
    else
    {
        tcflush(0, TCIFLUSH);
        fprintf(stderr, "Changing the password of %s.\n", name);
        asked = (!check_old || Ask("Old password: ", &old_password)) &&
                Ask("New password: ", &first) && Ask("New password again: ", &second);
    }
    int status = 1;
    if (!asked)
    {
        fputs("passwd: no password read\n", stderr);
    }
    else if (first.length == 0)
    {
        fputs("passwd: the new password is empty\n", stderr);
    }
    else if (first.length != second.length || memcmp(first.text, second.text, first.length) != 0)
    {
        fputs("passwd: the passwords do not match\n", stderr);
    }
    else
    {
        const Outcome outcome =
            Change(name, real_uid, target_uid, check_old ? &old_password : nullptr, first);
        if (outcome == Outcome::Done || outcome == Outcome::TicketsLeft)
        {
            fputs("passwd: password updated\n", stderr);
            if (outcome == Outcome::TicketsLeft)
            {
                fputs("passwd: warning: sudo tickets could not be removed\n", stderr);
            }
            else
            {
                status = 0;
            }
        }
        else
        {
            fprintf(stderr, "passwd: %s\n", Describe(outcome));
        }
    }
    Forget(&old_password);
    Forget(&first);
    Forget(&second);
    return status;
}

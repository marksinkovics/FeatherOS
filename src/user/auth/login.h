#ifndef FEATHEROS_USER_AUTH_LOGIN_H
#define FEATHEROS_USER_AUTH_LOGIN_H

#include "user/auth/accounts.h"

#include <stddef.h>
#include <stdint.h>

// What `login` decides (docs/design/security.md 5.10, 5.12), from the text of the account files it
// read. It fails closed: whatever cannot be read or parsed is a refusal, and no answer is a uid 0
// session.
namespace FeatherOS::User::Auth
{

constexpr size_t SessionGroupLimit = 4;

// A file as login read it: whole, or not (an error, a size past the buffer, a writer's EBUSY).
struct AccountFile
{
    const char* text;
    size_t length;
    bool whole;
};

enum class Verdict
{
    Accepted,
    // Unknown user, uid 0, no login, no password given for one that has none, or a wrong one:
    // the user is told the same for all.
    Refused,
    // An account file could not be read whole, or the hash is broken.
    Unreadable,
};

// What login does with a verdict. Only Accepted starts a session; every other answer asks again,
// with a message that tells a refusal from accounts that cannot be read.
enum class Step
{
    Start,
    AskAgain,
    AskAgainUnreadable,
};

Step Decide(Verdict verdict);

// An empty hash accepts only an empty password. A user with uid 0 never logs in here, whatever
// its hash. On Accepted, *account is the user's line of passwd; otherwise it is left untouched.
Verdict Authenticate(const AccountFile& passwd, const AccountFile& shadow, const char* name,
                     const char* password, size_t password_length, PasswdEntry* account);

// In the group `admin`, as its primary group or as a listed member.
bool IsAdministrator(const AccountFile& group, const PasswdEntry& account);

// The groups, other than the primary one, that list the user as a member, in file order, at most
// SessionGroupLimit of them (the kernel's limit); returns the count. A group file that was not
// read whole gives none.
size_t SupplementaryGroups(const AccountFile& group, const PasswdEntry& account, uint32_t* groups);

} // namespace FeatherOS::User::Auth

#endif

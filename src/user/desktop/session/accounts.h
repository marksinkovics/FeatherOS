#ifndef FEATHEROS_USER_DESKTOP_SESSION_ACCOUNTS_H
#define FEATHEROS_USER_DESKTOP_SESSION_ACCOUNTS_H

#include "user/auth/login.h"
#include "user/auth/shadow.h"
#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>

// The one person the desktop logs in (M43 "Scope" and 1.7 "Who"), from the text of the account
// files the caller read.
namespace FeatherOS::Desktop::Session
{

enum class PersonPassword : uint8_t
{
    // "*" or no line in shadow: nobody logs in.
    Unavailable,
    // The field is empty.
    None,
    Set,
};

struct Person
{
    User::Auth::PasswdEntry account;
    bool administrator;
    PersonPassword password;
    // shadow's field, for Auth::Verifier. "*" unless the password is Set, or None, which is empty:
    // Verifier refuses "*", so a person nobody may log in as can never be matched, even by an
    // empty password.
    char hash[User::Auth::MaximumHashTextLength + 1] = {'*'};
};

// The person is the lowest uid from FirstPersonId in passwd, or with `uid` the first line with it,
// which must be from FirstPersonId. False, with *person reset (no account, no password, hash "*"),
// when there is none, or when one of the three files was not read whole, has a malformed line or
// has more lines than are read: nobody logs in then, and no part of a file is trusted.
bool LoadPerson(const User::Auth::AccountFile& passwd, const User::Auth::AccountFile& group,
                const User::Auth::AccountFile& shadow, Person* person, uint32_t uid = User::KeepId);

// Who a session's programs run as.
struct SessionIdentity
{
    User::Auth::PasswdEntry account;
    uint32_t groups[User::Auth::SessionGroupLimit] = {};
    size_t group_count = 0;
};

// False, with *identity reset, unless passwd and group were read whole and clean and the first line
// of passwd with `uid` is a person's: from FirstPersonId, with a primary group other than 0. A
// session is never given an identity that is a guess.
bool LoadIdentity(const User::Auth::AccountFile& passwd, const User::Auth::AccountFile& group,
                  uint32_t uid, SessionIdentity* identity);

} // namespace FeatherOS::Desktop::Session

#endif

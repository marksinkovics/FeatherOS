#ifndef FEATHEROS_USER_AUTH_FIRST_ACCOUNTS_H
#define FEATHEROS_USER_AUTH_FIRST_ACCOUNTS_H

#include <sys/types.h>

// The accounts init makes where none were ever stored (docs/design/security.md 4.7, 5.12): root
// and the services without a login, and `feather` without a password (Q1, Q8).
namespace FeatherOS::User::Auth
{

extern const char FirstPasswd[];
extern const char FirstGroup[];
extern const char FirstShadow[];
// What security-version holds once they are written.
extern const char FirstSecurityVersion[];

enum class FirstAccounts
{
    // security-version is there: the accounts were made once, whatever is left of them.
    Present,
    Written,
    // errno says why; security-version is not written, so the next boot tries again.
    Failed,
};

// Writes into directory (as /etc) each of passwd, group and shadow that is missing, and then
// security-version; nothing when security-version is there. A stored passwd or shadow with no
// security-version gets only the version: the default files beside it would hand its users the
// default passwords. One that is there is kept only as a
// regular file of owner's with one link; anything else is removed and written anew, and what it
// held is no account any more. A directory with entries stays and the result is Failed.
FirstAccounts CreateFirstAccounts(const char* directory, uid_t owner = 0);

// Whether both paths are on one filesystem. False when either cannot be looked at. The disk
// migration walks the root only when /etc is on it: with the RAM /etc over the root (read-only or
// unusable root) a walk would start on a disk the copy of its accounts changes nothing on.
bool OnSameVolume(const char* first, const char* second);

} // namespace FeatherOS::User::Auth

#endif

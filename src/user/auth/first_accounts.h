#ifndef FEATHEROS_USER_AUTH_FIRST_ACCOUNTS_H
#define FEATHEROS_USER_AUTH_FIRST_ACCOUNTS_H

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

// Writes into directory (as /etc) each of passwd, group and shadow that is missing, never one
// that is there, and then security-version; nothing when security-version is there.
FirstAccounts CreateFirstAccounts(const char* directory);

} // namespace FeatherOS::User::Auth

#endif

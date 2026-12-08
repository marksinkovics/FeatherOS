#ifndef FEATHEROS_USER_AUTH_ACCOUNT_FILES_H
#define FEATHEROS_USER_AUTH_ACCOUNT_FILES_H

#include "user/auth/login.h"

#include <stddef.h>

// How the programs that run as uid 0 reach the account files (docs/design/security.md 4.7, 5.10).
namespace FeatherOS::User::Auth
{

// Room for the longest account file that can pass the walkers; a file that fills it is not whole.
constexpr size_t AccountFileCapacity = MaximumLines * (MaximumLineLength + 2);

constexpr char AuthDirectory[] = "/tmp/.auth";
// Held open for writing while an account file is rewritten.
constexpr char AccountLockPath[] = "/tmp/.auth/shadow";

// Reads path into buffer (AccountFileCapacity bytes), trying again while a writer holds it
// (EBUSY) for busy_milliseconds.
AccountFile ReadAccountFile(const char* path, char* buffer, unsigned busy_milliseconds);

// open() with O_CLOEXEC and mode 0600, tried again while it gives EBUSY for milliseconds.
int OpenWaiting(const char* path, int flags, unsigned milliseconds);

// Makes path a directory of mode 0700 owned by the caller; false when it cannot be one, as when
// another user made it first.
bool MakeAuthDirectory(const char* path);

} // namespace FeatherOS::User::Auth

#endif

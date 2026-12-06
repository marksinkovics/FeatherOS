#ifndef FEATHEROS_USER_FILE_MODE_H
#define FEATHEROS_USER_FILE_MODE_H

#include <sys/types.h>

namespace FeatherOS::User
{

// POSIX chmod's mode operand: one to four octal digits (up to 07777, all of the bits), or a list
// of comma-separated clauses "[ugoa]*([-+=][rwxXst]*|[-+=][ugo])+". Without who letters a clause
// acts on every class except the bits in file_mask, for - as well as + and =. X sets execute only
// for a directory or a file that already has an execute bit. "=" first clears the permission bits
// of its classes, the set-user-ID bit when they include u, the set-group-ID bit when they include
// g, and the sticky bit when they are all three. "s" sets set-user-ID for u and set-group-ID for
// g (both without class letters), "t" the sticky bit. Fails, leaving *result alone, for anything
// else.
bool ParseMode(const char* text, mode_t current, mode_t file_mask, bool is_directory,
               mode_t* result);

constexpr uid_t KeepId = static_cast<uid_t>(-1);

// chown's owner operand with no account database yet: "uid", "uid:gid" or ":gid", in decimal.
// A half that is not given stays KeepId.
bool ParseOwner(const char* text, uid_t* user, gid_t* group);

} // namespace FeatherOS::User

#endif

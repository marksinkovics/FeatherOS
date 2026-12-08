#ifndef FEATHEROS_USER_ACCOUNT_NAMES_H
#define FEATHEROS_USER_ACCOUNT_NAMES_H

#include <stddef.h>
#include <sys/types.h>

namespace FeatherOS::User
{

// The name /etc/passwd or /etc/group gives the number, in out (capacity bytes with the NUL); false
// with out unchanged when there is no file, no such line or the name does not fit. The last answer
// is kept, so a listing that repeats an owner reads the file once.
bool UserName(uid_t uid, char* out, size_t capacity);
bool GroupName(gid_t gid, char* out, size_t capacity);

// The name, or the number in decimal when there is none.
void UserLabel(uid_t uid, char* out, size_t capacity);
void GroupLabel(gid_t gid, char* out, size_t capacity);

} // namespace FeatherOS::User

#endif

#ifndef FEATHEROS_USER_SECURITY_NAMES_H
#define FEATHEROS_USER_SECURITY_NAMES_H

#include <stdint.h>

// The names of the rights of syscall_abi.h and the `view=` grammar (docs/design/security.md 3 and
// 4.6): the registry and init read the same text.
namespace FeatherOS::User
{

// nullptr from RightCount on.
const char* RightName(uint64_t bit);

// text[0, length) is "all", "none" or right names separated by commas; false for anything else,
// with *rights untouched.
bool ParseRights(const char* text, uint64_t length, uint64_t* rights);

// text[0, length) is empty (no view) or `<path>:<rwx>,...`: at most MaximumViewEntries entries,
// each an absolute path without ".." and one to three of r, w, x with no letter twice.
bool ValidView(const char* text, uint64_t length);

} // namespace FeatherOS::User

#endif

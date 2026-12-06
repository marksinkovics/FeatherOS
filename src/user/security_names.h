#ifndef FEATHEROS_USER_SECURITY_NAMES_H
#define FEATHEROS_USER_SECURITY_NAMES_H

#include <stdint.h>

// The names of the rights of syscall_abi.h (docs/design/security.md 3 and 4.6).
namespace FeatherOS::User
{

// nullptr from RightCount on.
const char* RightName(uint64_t bit);

// text[0, length) is "all", "none" or right names separated by commas; false for anything else,
// with *rights untouched.
bool ParseRights(const char* text, uint64_t length, uint64_t* rights);

} // namespace FeatherOS::User

#endif

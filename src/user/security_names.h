#ifndef FEATHEROS_USER_SECURITY_NAMES_H
#define FEATHEROS_USER_SECURITY_NAMES_H

#include "syscall_abi.h"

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

// The longest view text ParseView takes, and what it copies.
constexpr uint64_t MaximumViewTextLength = 256;

struct ViewTextEntry
{
    const char* path;
    // ViewRead, ViewWrite and ViewExecute.
    uint32_t access;
};

struct ViewText
{
    // The paths, each ended by a NUL; entries[i].path points here, so a ViewText is not copied.
    char text[MaximumViewTextLength];
    ViewTextEntry entries[MaximumViewEntries];
    uint32_t count;
};

// ValidView's grammar, with the entries in order. False, with out->count 0, for text ValidView
// refuses and for one of MaximumViewTextLength or more bytes. Empty text gives no entries.
bool ParseView(const char* text, uint64_t length, ViewText* out);

} // namespace FeatherOS::User

#endif

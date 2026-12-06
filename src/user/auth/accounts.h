#ifndef FEATHEROS_USER_AUTH_ACCOUNTS_H
#define FEATHEROS_USER_AUTH_ACCOUNTS_H

#include <stddef.h>
#include <stdint.h>

// /etc/passwd and /etc/group (docs/design/security.md 4.7), parsed from text a caller read. The
// libc's getpwnam family compiles this file too, so it may not use the heap or the C++ library.
namespace FeatherOS::User::Auth
{

constexpr size_t MaximumLines = 64;
constexpr size_t MaximumLineLength = 255;
constexpr size_t MaximumNameLength = 31;
// What the files may hold of a line, in bytes without the terminator; a longer field makes the
// line malformed.
constexpr size_t MaximumFullNameLength = 80;
constexpr size_t MaximumHomeLength = 80;
constexpr size_t MaximumShellLength = 40;
constexpr size_t MaximumMembersLength = MaximumLineLength;
// The largest ID; 0xffffffff is "keep the old one" in chown and the setuid family.
constexpr uint32_t MaximumId = 0xfffffffeu;

constexpr uint32_t RootUser = 0;
constexpr uint32_t AdminGroup = 100;
constexpr uint32_t FirstPersonId = 1000;

struct PasswdEntry
{
    char name[MaximumNameLength + 1];
    uint32_t uid;
    uint32_t gid;
    char full_name[MaximumFullNameLength + 1];
    char home[MaximumHomeLength + 1];
    char shell[MaximumShellLength + 1];
};

struct GroupEntry
{
    char name[MaximumNameLength + 1];
    uint32_t gid;
    // The member names, comma-separated, as in the file.
    char members[MaximumMembersLength + 1];
};

enum class Next
{
    Entry,
    // No more text.
    End,
    // The line at *cursor on entry is not valid; *cursor is past it, so a caller may go on.
    Malformed,
    // The text has a line past MaximumLines; *cursor is at the end.
    TooMany,
};

// *line_count counts the lines seen so far (blank lines too); start it at 0. Blank lines are
// skipped. The text need not end in a newline.
Next NextPasswd(const char** cursor, const char* end, size_t* line_count, PasswdEntry* entry);
Next NextGroup(const char** cursor, const char* end, size_t* line_count, GroupEntry* entry);

// [a-z_][a-z0-9_-]{0,30}
bool ValidName(const char* name, size_t length);

// The first valid line that matches, passing over malformed ones; false when there is none or when
// the match would be past MaximumLines.
bool FindPasswdByName(const char* text, size_t length, const char* name, PasswdEntry* entry);
bool FindPasswdById(const char* text, size_t length, uint32_t uid, PasswdEntry* entry);
bool FindGroupByName(const char* text, size_t length, const char* name, GroupEntry* entry);
bool FindGroupById(const char* text, size_t length, uint32_t gid, GroupEntry* entry);

// Whether user is one of the entry's members; the user's primary group is the caller's to check.
bool HasMember(const GroupEntry& entry, const char* user);

// Splits the members into names, ending each in a NUL, in storage of capacity bytes, and points
// pointers at them; returns the count, or -1 if either array is too small.
int SplitMembers(const GroupEntry& entry, char* storage, size_t capacity, char** pointers,
                 size_t pointer_capacity);

} // namespace FeatherOS::User::Auth

#endif

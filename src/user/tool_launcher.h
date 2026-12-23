#ifndef FEATHEROS_USER_TOOL_LAUNCHER_H
#define FEATHEROS_USER_TOOL_LAUNCHER_H

#include <stddef.h>

// The table behind toolrun: a tool's name, the page limit it runs under and the program to run.
namespace FeatherOS::User
{

struct LauncherEntry
{
    char name[32];
    unsigned long pages;
    char program[96];
};

// Reads lines of "<name> <pages> <program>"; blank lines, '#' comments and lines that do not
// parse (a missing field, a page count of 0 or text after the number) are skipped. Returns the
// number of entries stored, at most capacity.
size_t ParseLauncherConfig(const char* text, LauncherEntry* entries, size_t capacity);

const LauncherEntry* FindLauncherEntry(const LauncherEntry* entries, size_t count,
                                       const char* name);

// The part of a path after its last '/'.
const char* LauncherBaseName(const char* path);

} // namespace FeatherOS::User

#endif

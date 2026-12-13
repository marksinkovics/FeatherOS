#ifndef FEATHEROS_LIBC_DIRECTORY_STREAM_H
#define FEATHEROS_LIBC_DIRECTORY_STREAM_H

#include "user/syscall_abi.h"

#include <stdint.h>

namespace FeatherOS::LibC
{

constexpr uint32_t DirectoryBatch = 16;

// What readdir holds between calls; all zero is the start of a walk.
struct DirectoryStream
{
    uint64_t cursor;
    uint32_t count;
    uint32_t next;
    User::DirectoryEntry entries[DirectoryBatch];
};

using ReadEntriesCall = uint64_t (*)(const char* path, User::DirectoryRead* read);

// Reads the first batch, so a folder that cannot be listed (a view's hidden folder answers
// ENOENT) fails opendir rather than reading as empty.
uint64_t OpenDirectoryStream(DirectoryStream& stream, const char* path, ReadEntriesCall read);

// Returns 0 or a syscall error. With 0, *entry is the next one, or null at the end, which a
// directory removed during the walk reaches too, as on Linux.
uint64_t NextDirectoryEntry(DirectoryStream& stream, const char* path, ReadEntriesCall read,
                            const User::DirectoryEntry** entry);

} // namespace FeatherOS::LibC

#endif

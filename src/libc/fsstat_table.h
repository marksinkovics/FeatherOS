#ifndef FEATHEROS_LIBC_FSSTAT_TABLE_H
#define FEATHEROS_LIBC_FSSTAT_TABLE_H

#include <stddef.h>
#include <stdint.h>

// The lines of /proc/fsstat: "<point> <block_bytes> <total_blocks> <free_blocks> <total_nodes>
// <free_nodes> <ro|rw>", one per mount. A space, tab, newline or backslash in the point is written
// as a backslash and three octal digits.
namespace FeatherOS::LibC::Fsstat
{

// The longest text the kernel generates (Procfs::MaximumFsstatFileSize).
constexpr size_t MaximumTextSize = 20 * 1024;

struct Entry
{
    const char* point;
    size_t point_length;
    uint64_t block_bytes;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t total_nodes;
    uint64_t free_nodes;
    bool read_only;
};

// The next well-formed line; malformed lines are skipped. false at the end of the text. The point
// points into the text, still escaped.
bool NextEntry(const char** cursor, const char* end, Entry* entry);
// The entry whose point is the longest one that is path or a parent directory of it; the first
// of equal ones. path is absolute and resolved.
bool Find(const char* text, size_t length, const char* path, Entry* found);
// The point unescaped, terminated and cut to capacity; its length. capacity is not 0.
size_t CopyPoint(const Entry& entry, char* out, size_t capacity);

} // namespace FeatherOS::LibC::Fsstat

#endif

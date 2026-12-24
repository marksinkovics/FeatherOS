#ifndef FEATHEROS_USER_TOOLS_TAR_FORMAT_H
#define FEATHEROS_USER_TOOLS_TAR_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

namespace FeatherOS::User::Tools
{

struct TarEntry
{
    std::string name;
    std::string link;
    // '0' file, '1' hard link, '2' symbolic link, '5' directory.
    char type = '0';
    uint32_t mode = 0644;
    uint32_t uid = 0;
    uint32_t gid = 0;
    uint64_t size = 0;
    int64_t mtime = 0;
    // Where the file's bytes start in the archive, when the entry was parsed.
    size_t offset = 0;
};

// The header blocks of entry: a ustar header, with a pax extended header ahead of it when the
// name or link does not fit (a name over 100 bytes splits at a slash into prefix and name when
// it can).
std::string TarHeader(const TarEntry& entry);

// Zero padding that rounds size up to a whole block.
std::string TarPadding(uint64_t size);

// The two empty blocks that end an archive.
std::string TarEnd();

// Entries in order; understands ustar, old v7 headers, pax 'x' and 'g', and GNU 'L' and 'K'.
bool TarParse(const std::string& archive, std::vector<TarEntry>* entries, std::string* error);

} // namespace FeatherOS::User::Tools

#endif

#include "user/desktop/shell/disk_watch.h"

#include "libc/fsstat_table.h"

#include <algorithm>

namespace FeatherOS::Desktop::Shell
{

std::string DiskWatch::Read(std::string_view fsstat, std::string_view home)
{
    if (m_told)
    {
        return {};
    }
    const std::string path(home);
    for (const char* of : {"/", path.c_str()})
    {
        LibC::Fsstat::Entry entry = {};
        // A volume with no blocks has no counts, and nothing can fill one that is read-only.
        if (*of != '/' || !LibC::Fsstat::Find(fsstat.data(), fsstat.size(), of, &entry) ||
            entry.read_only || entry.total_blocks == 0)
        {
            continue;
        }
        const uint64_t total = entry.total_blocks * entry.block_bytes;
        const uint64_t free = entry.free_blocks * entry.block_bytes;
        if (free < std::min(total / 100 * DiskFullPercent, DiskFullBytes))
        {
            m_told = true;
            return "The disk is almost full. " + std::to_string(free / (1024 * 1024)) +
                   " MB are left";
        }
    }
    return {};
}

} // namespace FeatherOS::Desktop::Shell

#include "user/desktop/shell/disk_watch.h"

#include "libc/fsstat_table.h"

#include <algorithm>

namespace FeatherOS::Desktop::Shell
{

std::vector<DiskNotice> DiskWatch::Read(std::string_view fsstat, std::string_view mounts,
                                        std::string_view home)
{
    std::vector<DiskNotice> notices;
    const std::string path(home);
    for (const char* of : {"/", path.c_str()})
    {
        LibC::Fsstat::Entry entry = {};
        if (*of != '/' || !LibC::Fsstat::Find(fsstat.data(), fsstat.size(), of, &entry))
        {
            continue;
        }
        const std::string point(entry.point, entry.point_length);
        const bool was_writable =
            std::find(m_writable.begin(), m_writable.end(), point) != m_writable.end();
        if (entry.read_only)
        {
            if (was_writable && !m_told_read_only)
            {
                m_told_read_only = true;
                notices.push_back({"The disk has a problem and can only be read\nWhat you change "
                                   "now is not saved. Restart to repair it",
                                   true});
            }
            continue;
        }
        if (!was_writable)
        {
            m_writable.push_back(point);
        }
        // A volume with no blocks has no counts.
        if (m_told_full || entry.total_blocks == 0)
        {
            continue;
        }
        const uint64_t total = entry.total_blocks * entry.block_bytes;
        const uint64_t free = entry.free_blocks * entry.block_bytes;
        if (free < std::min(total / 100 * DiskFullPercent, DiskFullBytes))
        {
            m_told_full = true;
            notices.push_back({"The disk is almost full. " + std::to_string(free / (1024 * 1024)) +
                               " MB are left"});
        }
    }
    // The kernel's RAM root is the tmpfs "root" at "/"; a home below another mount is not on it.
    LibC::Fsstat::Entry entry = {};
    const bool ram_root = mounts.rfind("root / tmpfs ", 0) == 0 ||
                          mounts.find("\nroot / tmpfs ") != std::string_view::npos;
    if (!m_told_not_kept && ram_root && !path.empty() &&
        LibC::Fsstat::Find(fsstat.data(), fsstat.size(), path.c_str(), &entry) &&
        std::string_view(entry.point, entry.point_length) == "/")
    {
        m_told_not_kept = true;
        notices.push_back({"This computer runs from memory\nNothing you change is kept after a "
                           "restart"});
    }
    return notices;
}

} // namespace FeatherOS::Desktop::Shell

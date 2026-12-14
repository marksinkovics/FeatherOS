#ifndef FEATHEROS_USER_DESKTOP_SHELL_DISK_WATCH_H
#define FEATHEROS_USER_DESKTOP_SHELL_DISK_WATCH_H

#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// "Almost full" (M45 D23): less free than 5% of the volume or this much, whichever is smaller.
constexpr uint64_t DiskFullBytes = 16ULL * 1024 * 1024;
constexpr uint64_t DiskFullPercent = 5;
constexpr uint32_t DiskWatchMs = 60000;

struct DiskNotice
{
    std::string text; // the title, then a newline and the body
    bool restart = false;
};

class DiskWatch final
{
public:
    // The notices that are new with this reading of /proc/fsstat and /proc/mounts, each state once
    // in the watch's life: the root's or the home's volume almost full, one of them turned
    // read-only since an earlier reading, the home on a RAM root. `home` is resolved and absolute.
    std::vector<DiskNotice> Read(std::string_view fsstat, std::string_view mounts,
                                 std::string_view home);

private:
    std::vector<std::string> m_writable;
    bool m_told_full = false;
    bool m_told_read_only = false;
    bool m_told_not_kept = false;
};

} // namespace FeatherOS::Desktop::Shell

#endif

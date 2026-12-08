#ifndef FEATHEROS_USER_DESKTOP_SHELL_DISK_WATCH_H
#define FEATHEROS_USER_DESKTOP_SHELL_DISK_WATCH_H

#include <stdint.h>

#include <string>
#include <string_view>

namespace FeatherOS::Desktop::Shell
{

// "Almost full" (M45 D23): less free than 5% of the volume or this much, whichever is smaller.
constexpr uint64_t DiskFullBytes = 16ULL * 1024 * 1024;
constexpr uint64_t DiskFullPercent = 5;
constexpr uint32_t DiskWatchMs = 60000;

class DiskWatch final
{
public:
    // The notice's sentence when the text of /proc/fsstat first shows the root's or the home's
    // volume almost full, else empty: once in the watch's life. `home` is resolved and absolute.
    std::string Read(std::string_view fsstat, std::string_view home);

private:
    bool m_told = false;
};

} // namespace FeatherOS::Desktop::Shell

#endif

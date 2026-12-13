#include "user/ui/drag.h"

#include <sys/stat.h>

namespace FeatherOS::UI
{

bool FileStillThere(const FileListEntry& entry)
{
    struct stat status = {};
    return lstat(entry.path.c_str(), &status) == 0 &&
           static_cast<uint64_t>(status.st_dev) == entry.volume &&
           static_cast<uint64_t>(status.st_ino) == entry.node;
}

} // namespace FeatherOS::UI

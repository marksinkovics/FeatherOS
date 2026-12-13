#include "user/ui/drag.h"

#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::UI
{

DroppedFile::DroppedFile(int descriptor) : m_descriptor(descriptor) {}

DroppedFile::~DroppedFile()
{
    if (m_descriptor >= 0)
    {
        close(m_descriptor);
    }
}

int DroppedFile::Descriptor() const
{
    return m_descriptor;
}

bool FileStillThere(const FileListEntry& entry)
{
    struct stat status = {};
    return lstat(entry.path.c_str(), &status) == 0 &&
           static_cast<uint64_t>(status.st_dev) == entry.volume &&
           static_cast<uint64_t>(status.st_ino) == entry.node;
}

} // namespace FeatherOS::UI

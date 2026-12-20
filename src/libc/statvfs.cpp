#include "libc/fsstat_table.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace
{

constexpr unsigned long NameMaximum = 255;

bool ReadFsstat(char* text, size_t capacity, size_t* length)
{
    const int descriptor = open("/proc/fsstat", O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    size_t used = 0;
    bool failed = false;
    while (used < capacity)
    {
        const ssize_t count = read(descriptor, text + used, capacity - used);
        if (count < 0)
        {
            failed = true;
            break;
        }
        if (count == 0)
        {
            break;
        }
        used += static_cast<size_t>(count);
    }
    close(descriptor);
    *length = used;
    return !failed;
}

} // namespace

int fstatvfs(int descriptor, struct statvfs*)
{
    struct stat status;
    if (fstat(descriptor, &status) != 0)
    {
        return -1;
    }
    errno = ENOSYS;
    return -1;
}

int statvfs(const char* path, struct statvfs* buffer)
{
    if (path == nullptr || buffer == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    char resolved[PATH_MAX];
    if (realpath(path, resolved) == nullptr)
    {
        return -1;
    }
    char text[FeatherOS::LibC::Fsstat::MaximumTextSize];
    size_t length = 0;
    FeatherOS::LibC::Fsstat::Entry entry = {};
    if (!ReadFsstat(text, sizeof(text), &length) ||
        !FeatherOS::LibC::Fsstat::Find(text, length, resolved, &entry))
    {
        errno = EIO;
        return -1;
    }
    buffer->f_bsize = entry.block_bytes;
    buffer->f_frsize = entry.block_bytes;
    buffer->f_blocks = entry.total_blocks;
    buffer->f_bfree = entry.free_blocks;
    buffer->f_bavail = entry.free_blocks;
    buffer->f_files = entry.total_nodes;
    buffer->f_ffree = entry.free_nodes;
    buffer->f_favail = entry.free_nodes;
    buffer->f_fsid = 0;
    buffer->f_flag = entry.read_only ? ST_RDONLY : 0;
    buffer->f_namemax = NameMaximum;
    return 0;
}

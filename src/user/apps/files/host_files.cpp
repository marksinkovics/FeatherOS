#include "user/apps/files/host_files.h"

#include "user/desktop/session/removable.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace FeatherOS::FilesApp
{

using Desktop::Trash::Error;
using Desktop::Trash::NodeKind;

namespace
{

Error FromErrno(int error)
{
    switch (error)
    {
    case ENOENT:
    case ENOTDIR:
    case ELOOP:
        return Error::NotFound;
    case EACCES:
        return Error::Denied;
    case EEXIST:
        return Error::Exists;
    case EXDEV:
        return Error::CrossDevice;
    case EPERM:
    case ENOSYS:
    case EOPNOTSUPP:
        return Error::NotSupported;
    case EBUSY:
        return Error::Busy;
    case ENOTEMPTY:
        return Error::NotEmpty;
    case EFBIG:
        return Error::TooBig;
    case ENOSPC:
        return Error::NoSpace;
    case EROFS:
        return Error::ReadOnly;
    case EIO:
    case ENXIO:
    case ENODEV:
        return Error::Io;
    case ENAMETOOLONG:
    case EILSEQ:
    case EINVAL:
        return Error::NameRefused;
    default:
        return Error::Other;
    }
}

void Fill(const struct stat& status, FileInfo* info)
{
    info->kind = S_ISDIR(status.st_mode)   ? NodeKind::Directory
                 : S_ISLNK(status.st_mode) ? NodeKind::Link
                 : S_ISREG(status.st_mode) ? NodeKind::File
                                           : NodeKind::Other;
    info->node = static_cast<uint64_t>(status.st_ino);
    info->volume = static_cast<uint64_t>(status.st_dev);
    info->size = static_cast<uint64_t>(status.st_size);
    info->changed = static_cast<int64_t>(status.st_ctime);
    info->modified = static_cast<int64_t>(status.st_mtime);
    info->mode = static_cast<uint32_t>(status.st_mode & 07777);
    info->owner = static_cast<uint32_t>(status.st_uid);
    info->group = static_cast<uint32_t>(status.st_gid);
}

Error Opened(int descriptor, int64_t* handle, FileInfo* info)
{
    struct stat status;
    if (fstat(descriptor, &status) != 0)
    {
        const Error error = FromErrno(errno);
        close(descriptor);
        return error;
    }
    Fill(status, info);
    *handle = static_cast<int64_t>(descriptor) + 1;
    return Error::None;
}

VolumeKind KindOfType(const std::string& type)
{
    return type == "ext2" || type == "ext3" || type == "ext4" ? VolumeKind::Ext
           : type == "fat16"                                  ? VolumeKind::Fat16
           : type == "fat32"                                  ? VolumeKind::Fat32
           : type == "exfat"                                  ? VolumeKind::ExFat
           : type == "tmpfs"                                  ? VolumeKind::Temporary
                                                              : VolumeKind::Other;
}

// The type of the longest mount point that holds the path; Other when /proc/mounts is missing.
VolumeKind KindOf(const std::string& real)
{
    FILE* file = fopen("/proc/mounts", "r");
    if (file == nullptr)
    {
        return VolumeKind::Other;
    }
    VolumeKind kind = VolumeKind::Other;
    size_t best = 0;
    char line[2 * PATH_MAX];
    while (fgets(line, sizeof(line), file) != nullptr)
    {
        // "<source> <point> <type> <ro|rw> 0 0"
        char* point = strchr(line, ' ');
        char* type = point == nullptr ? nullptr : strchr(point + 1, ' ');
        char* end = type == nullptr ? nullptr : strchr(type + 1, ' ');
        if (end == nullptr)
        {
            continue;
        }
        const std::string mount = Desktop::Session::UnescapeWord(
            std::string_view(point + 1, static_cast<size_t>(type - point - 1)));
        const bool holds = real == mount || mount == "/" ||
                           (real.size() > mount.size() &&
                            real.compare(0, mount.size(), mount) == 0 && real[mount.size()] == '/');
        if (holds && mount.size() >= best)
        {
            best = mount.size();
            kind = KindOfType(std::string(type + 1, static_cast<size_t>(end - type - 1)));
        }
    }
    fclose(file);
    return kind;
}

} // namespace

HostFiles::~HostFiles()
{
    for (DIR* directory : m_open)
    {
        if (directory != nullptr)
        {
            closedir(directory);
        }
    }
}

Error HostFiles::Stat(const std::string& path, bool follow, NodeKind* kind)
{
    return m_system.Stat(path, follow, kind);
}

Error HostFiles::MakeDirectory(const std::string& path)
{
    return m_system.MakeDirectory(path);
}

Error HostFiles::CreateFile(const std::string& path, const std::string& contents)
{
    return m_system.CreateFile(path, contents);
}

Error HostFiles::ReadFile(const std::string& path, size_t limit, std::string* contents)
{
    return m_system.ReadFile(path, limit, contents);
}

Error HostFiles::Rename(const std::string& from, const std::string& to)
{
    return m_system.Rename(from, to);
}

Error HostFiles::Replace(const std::string& from, const std::string& to)
{
    return m_system.Replace(from, to);
}

Error HostFiles::Link(const std::string& from, const std::string& to)
{
    return m_system.Link(from, to);
}

Error HostFiles::Unlink(const std::string& path)
{
    return m_system.Unlink(path);
}

Error HostFiles::RemoveDirectory(const std::string& path)
{
    return m_system.RemoveDirectory(path);
}

Error HostFiles::ListDirectory(const std::string& path,
                               const std::function<bool(const std::string&)>& visit)
{
    return m_system.ListDirectory(path, visit);
}

Error HostFiles::IsMountPoint(const std::string& path, bool* mounted)
{
    return m_system.IsMountPoint(path, mounted);
}

Error HostFiles::Lstat(const std::string& path, FileInfo* info)
{
    struct stat status;
    if (lstat(path.c_str(), &status) != 0)
    {
        return FromErrno(errno);
    }
    Fill(status, info);
    return Error::None;
}

Error HostFiles::Resolve(const std::string& path, std::string* real)
{
    char buffer[PATH_MAX];
    if (realpath(path.c_str(), buffer) == nullptr)
    {
        return FromErrno(errno);
    }
    *real = buffer;
    return Error::None;
}

Error HostFiles::OpenRead(const std::string& path, int64_t* handle, FileInfo* opened)
{
    const int descriptor = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    return descriptor < 0 ? FromErrno(errno) : Opened(descriptor, handle, opened);
}

Error HostFiles::CreateExclusive(const std::string& path, uint32_t mode, int64_t* handle,
                                 FileInfo* created)
{
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                                static_cast<mode_t>(mode));
    return descriptor < 0 ? FromErrno(errno) : Opened(descriptor, handle, created);
}

Error HostFiles::ReadChunk(int64_t handle, char* buffer, size_t capacity, size_t* got)
{
    if (handle < 1)
    {
        return Error::Other;
    }
    ssize_t count;
    do
    {
        count = read(static_cast<int>(handle - 1), buffer, capacity);
    } while (count < 0 && errno == EINTR);
    if (count < 0)
    {
        return FromErrno(errno);
    }
    *got = static_cast<size_t>(count);
    return Error::None;
}

Error HostFiles::WriteChunk(int64_t handle, const char* data, size_t size)
{
    if (handle < 1)
    {
        return Error::Other;
    }
    size_t written = 0;
    while (written < size)
    {
        const ssize_t count = write(static_cast<int>(handle - 1), data + written, size - written);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            return count < 0 ? FromErrno(errno) : Error::Other;
        }
        written += static_cast<size_t>(count);
    }
    return Error::None;
}

Error HostFiles::CloseFile(int64_t handle)
{
    if (handle < 1)
    {
        return Error::Other;
    }
    return close(static_cast<int>(handle - 1)) == 0 ? Error::None : FromErrno(errno);
}

Error HostFiles::ReadLink(const std::string& path, std::string* target)
{
    char buffer[PATH_MAX];
    const ssize_t count = readlink(path.c_str(), buffer, sizeof(buffer));
    if (count < 0)
    {
        return FromErrno(errno);
    }
    if (static_cast<size_t>(count) == sizeof(buffer))
    {
        return Error::NameRefused;
    }
    target->assign(buffer, static_cast<size_t>(count));
    return Error::None;
}

Error HostFiles::MakeLink(const std::string& target, const std::string& path)
{
    return symlink(target.c_str(), path.c_str()) == 0 ? Error::None : FromErrno(errno);
}

Error HostFiles::SetMode(const std::string& path, uint32_t mode)
{
    return chmod(path.c_str(), static_cast<mode_t>(mode & 07777)) == 0 ? Error::None
                                                                       : FromErrno(errno);
}

Error HostFiles::Volume(const std::string& path, VolumeInfo* info)
{
    std::string real;
    Error error = Resolve(path, &real);
    if (error != Error::None)
    {
        return error;
    }
    struct statvfs space;
    if (statvfs(real.c_str(), &space) != 0)
    {
        return FromErrno(errno);
    }
    info->free_bytes = static_cast<uint64_t>(space.f_bavail) * space.f_frsize;
    info->block_bytes = space.f_frsize != 0 ? static_cast<uint32_t>(space.f_frsize) : 4096;
    info->read_only = (space.f_flag & ST_RDONLY) != 0;
    info->kind = KindOf(real);
    return Error::None;
}

void HostFiles::Sync()
{
    sync();
}

Error HostFiles::Open(const std::string& path, int64_t* handle)
{
    DIR* directory = opendir(path.c_str());
    if (directory == nullptr)
    {
        return FromErrno(errno);
    }
    for (size_t index = 0; index < m_open.size(); ++index)
    {
        if (m_open[index] == nullptr)
        {
            m_open[index] = directory;
            *handle = static_cast<int64_t>(index) + 1;
            return Error::None;
        }
    }
    m_open.push_back(directory);
    *handle = static_cast<int64_t>(m_open.size());
    return Error::None;
}

Error HostFiles::ReadNames(int64_t handle, size_t max, std::vector<std::string>* names)
{
    if (handle < 1 || static_cast<size_t>(handle) > m_open.size() ||
        m_open[static_cast<size_t>(handle) - 1] == nullptr)
    {
        return Error::Other;
    }
    DIR* directory = m_open[static_cast<size_t>(handle) - 1];
    size_t added = 0;
    while (added < max)
    {
        errno = 0;
        const struct dirent* entry = readdir(directory);
        if (entry == nullptr)
        {
            return errno == 0 ? Error::None : FromErrno(errno);
        }
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }
        names->emplace_back(entry->d_name);
        ++added;
    }
    return Error::None;
}

void HostFiles::Close(int64_t handle)
{
    if (handle >= 1 && static_cast<size_t>(handle) <= m_open.size() &&
        m_open[static_cast<size_t>(handle) - 1] != nullptr)
    {
        closedir(m_open[static_cast<size_t>(handle) - 1]);
        m_open[static_cast<size_t>(handle) - 1] = nullptr;
    }
}

} // namespace FeatherOS::FilesApp

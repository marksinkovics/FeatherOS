#include "user/apps/files/host_files.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

namespace FeatherOS::FilesApp
{

using Desktop::Trash::Error;
using Desktop::Trash::NodeKind;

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
        return errno == ENOENT || errno == ENOTDIR ? Error::NotFound : Error::Other;
    }
    info->kind = S_ISDIR(status.st_mode)   ? NodeKind::Directory
                 : S_ISLNK(status.st_mode) ? NodeKind::Link
                 : S_ISREG(status.st_mode) ? NodeKind::File
                                           : NodeKind::Other;
    info->node = static_cast<uint64_t>(status.st_ino);
    info->volume = static_cast<uint64_t>(status.st_dev);
    info->size = static_cast<uint64_t>(status.st_size);
    info->changed = static_cast<int64_t>(status.st_ctime);
    info->mode = static_cast<uint32_t>(status.st_mode & 07777);
    info->owner = static_cast<uint32_t>(status.st_uid);
    info->group = static_cast<uint32_t>(status.st_gid);
    return Error::None;
}

Error HostFiles::Resolve(const std::string& path, std::string* real)
{
    char buffer[PATH_MAX];
    if (realpath(path.c_str(), buffer) == nullptr)
    {
        return errno == ENOENT || errno == ENOTDIR ? Error::NotFound : Error::Other;
    }
    *real = buffer;
    return Error::None;
}

Error HostFiles::Open(const std::string& path, int64_t* handle)
{
    DIR* directory = opendir(path.c_str());
    if (directory == nullptr)
    {
        return errno == EACCES                       ? Error::Denied
               : errno == ENOENT || errno == ENOTDIR ? Error::NotFound
                                                     : Error::Other;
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
            return errno == 0 ? Error::None : errno == EACCES ? Error::Denied : Error::Other;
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

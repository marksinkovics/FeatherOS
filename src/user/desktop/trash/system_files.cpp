#include "user/desktop/trash/system_files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::Desktop::Trash
{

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

Error Check(int status)
{
    return status == 0 ? Error::None : FromErrno(errno);
}

} // namespace

Error SystemFiles::Stat(const std::string& path, bool follow, NodeKind* kind)
{
    struct stat status;
    const Error error = Check(follow ? stat(path.c_str(), &status) : lstat(path.c_str(), &status));
    if (error == Error::None)
    {
        *kind = S_ISDIR(status.st_mode)   ? NodeKind::Directory
                : S_ISLNK(status.st_mode) ? NodeKind::Link
                : S_ISREG(status.st_mode) ? NodeKind::File
                                          : NodeKind::Other;
    }
    return error;
}
Error SystemFiles::MakeDirectory(const std::string& path)
{
    return Check(mkdir(path.c_str(), 0700));
}
Error SystemFiles::CreateFile(const std::string& path, const std::string& contents)
{
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (descriptor < 0)
    {
        return FromErrno(errno);
    }
    size_t written = 0;
    while (written < contents.size())
    {
        const ssize_t count =
            write(descriptor, contents.data() + written, contents.size() - written);
        if (count <= 0)
        {
            const Error error = FromErrno(errno);
            close(descriptor);
            unlink(path.c_str());
            return error == Error::None ? Error::Other : error;
        }
        written += static_cast<size_t>(count);
    }
    if (close(descriptor) != 0)
    {
        const Error error = FromErrno(errno);
        unlink(path.c_str());
        return error;
    }
    return Error::None;
}
Error SystemFiles::ReadFile(const std::string& path, size_t limit, std::string* contents)
{
    const int descriptor = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
    if (descriptor < 0)
    {
        return FromErrno(errno);
    }
    contents->clear();
    char buffer[512];
    for (;;)
    {
        const ssize_t count = read(descriptor, buffer, sizeof(buffer));
        if (count < 0)
        {
            const Error error = FromErrno(errno);
            close(descriptor);
            return error == Error::None ? Error::Other : error;
        }
        if (count == 0)
        {
            break;
        }
        contents->append(buffer, static_cast<size_t>(count));
        if (contents->size() > limit)
        {
            close(descriptor);
            return Error::TooBig;
        }
    }
    close(descriptor);
    return Error::None;
}
Error SystemFiles::Rename(const std::string& from, const std::string& to)
{
#if defined(FEATHEROS_HOST_TEST) && defined(__APPLE__)
    return Check(renamex_np(from.c_str(), to.c_str(), RENAME_EXCL));
#else
    return Check(renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE));
#endif
}
Error SystemFiles::Replace(const std::string& from, const std::string& to)
{
    return Check(rename(from.c_str(), to.c_str()));
}
Error SystemFiles::Link(const std::string& from, const std::string& to)
{
    return Check(link(from.c_str(), to.c_str()));
}
Error SystemFiles::Unlink(const std::string& path)
{
    return Check(unlink(path.c_str()));
}
Error SystemFiles::RemoveDirectory(const std::string& path)
{
    return Check(rmdir(path.c_str()));
}
Error SystemFiles::ListDirectory(const std::string& path,
                                 const std::function<bool(const std::string&)>& visit)
{
    DIR* directory = opendir(path.c_str());
    if (directory == nullptr)
    {
        return FromErrno(errno);
    }
    while (const struct dirent* entry = readdir(directory))
    {
        if (!visit(entry->d_name))
        {
            break;
        }
    }
    closedir(directory);
    return Error::None;
}
Error SystemFiles::IsMountPoint(const std::string& path, bool* mounted)
{
    *mounted = false;
    FILE* file = fopen("/proc/mounts", "r");
    if (file == nullptr)
    {
        return FromErrno(errno);
    }
    char line[2 * PATH_MAX];
    while (fgets(line, sizeof(line), file) != nullptr)
    {
        // "<source> <point> <type> <ro|rw> 0 0"
        const char* point = strchr(line, ' ');
        if (point == nullptr)
        {
            continue;
        }
        ++point;
        const char* end = strchr(point, ' ');
        if (end != nullptr && static_cast<size_t>(end - point) == path.size() &&
            strncmp(point, path.c_str(), path.size()) == 0)
        {
            *mounted = true;
            break;
        }
    }
    fclose(file);
    return Error::None;
}

} // namespace FeatherOS::Desktop::Trash

#include "document.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

FileError FromErrno(int error)
{
    switch (error)
    {
    case ENOENT:
        return FileError::NotFound;
    case EEXIST:
        return FileError::Exists;
#ifdef EACCES
    case EACCES:
#endif
    case EPERM:
        return FileError::Denied;
    case EISDIR:
        return FileError::IsDirectory;
    case ENOTDIR:
        return FileError::NotDirectory;
    case EFBIG:
        return FileError::TooBig;
    case ENOSPC:
        return FileError::NoSpace;
    case EROFS:
        return FileError::ReadOnly;
    case EBUSY:
        return FileError::Busy;
    case ENOSYS:
    case EOPNOTSUPP:
        return FileError::NotSupported;
    case ELOOP:
        return FileError::Loop;
    default:
        return FileError::Failed;
    }
}

FileError Check(int status)
{
    return status == 0 ? FileError::None : FromErrno(errno);
}

// libc has neither fsync nor fchmod, nor users: the temporary is made with its mode (which a
// kernel that ignores it leaves at its own default), `sync` stands in for fsync, and everybody is
// owner 0 until S6.
class SystemFiles final : public DocumentFiles
{
public:
    FileError Resolve(const std::string& path, std::string* real) override
    {
        char buffer[PATH_MAX];
        if (realpath(path.c_str(), buffer) == nullptr)
        {
            return FromErrno(errno);
        }
        *real = buffer;
        return FileError::None;
    }
    FileError Stat(const std::string& path, bool follow, FileStatus* status) override
    {
        struct stat info;
        const FileError error =
            Check(follow ? stat(path.c_str(), &info) : lstat(path.c_str(), &info));
        if (error == FileError::None)
        {
            status->kind = S_ISREG(info.st_mode)   ? FileKind::File
                           : S_ISDIR(info.st_mode) ? FileKind::Directory
                           : S_ISLNK(info.st_mode) ? FileKind::Link
                                                   : FileKind::Other;
            status->mode = info.st_mode & 0777;
            status->owner = static_cast<uint32_t>(info.st_uid);
            status->size = static_cast<uint64_t>(info.st_size);
            status->volume = static_cast<uint64_t>(info.st_dev);
            status->node = static_cast<uint64_t>(info.st_ino);
        }
        return error;
    }

    FileError Adopt(int descriptor, Handle* handle, FileStatus* status) override
    {
        struct stat info;
        if (fstat(descriptor, &info) != 0)
        {
            const FileError error = FromErrno(errno);
            close(descriptor);
            return error;
        }
        status->kind = S_ISREG(info.st_mode) ? FileKind::File : FileKind::Other;
        status->size = static_cast<uint64_t>(info.st_size);
        status->volume = static_cast<uint64_t>(info.st_dev);
        status->node = static_cast<uint64_t>(info.st_ino);
        // The offset is shared with the sender's descriptor.
        lseek(descriptor, 0, SEEK_SET);
        *handle = descriptor;
        return FileError::None;
    }

    FileError OpenRead(const std::string& path, Handle* handle) override
    {
        return Open(path.c_str(), O_RDONLY | O_CLOEXEC, 0, handle);
    }
    FileError Read(Handle handle, char* buffer, size_t count, size_t* got) override
    {
        for (;;)
        {
            const ssize_t result = read(Descriptor(handle), buffer, count);
            if (result >= 0)
            {
                *got = static_cast<size_t>(result);
                return FileError::None;
            }
            if (errno != EINTR)
            {
                return FromErrno(errno);
            }
        }
    }
    FileError CreateTemp(const std::string& path, uint32_t mode, Handle* handle) override
    {
        return Open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                    static_cast<mode_t>(mode), handle);
    }
    FileError Write(Handle handle, const char* data, size_t count, size_t* written) override
    {
        for (;;)
        {
            const ssize_t result = write(Descriptor(handle), data, count);
            if (result >= 0)
            {
                *written = static_cast<size_t>(result);
                return FileError::None;
            }
            if (errno != EINTR)
            {
                return FromErrno(errno);
            }
        }
    }
    FileError SetMode(Handle, uint32_t) override
    {
        return FileError::NotSupported;
    }
    FileError Sync(Handle) override
    {
        sync();
        return FileError::None;
    }
    FileError Close(Handle handle) override
    {
        return Check(close(Descriptor(handle)));
    }
    FileError Rename(const std::string& from, const std::string& to) override
    {
        return Check(rename(from.c_str(), to.c_str()));
    }
    FileError Unlink(const std::string& path) override
    {
        return Check(unlink(path.c_str()));
    }
    FileError MakeDirectory(const std::string& path, uint32_t mode) override
    {
        return Check(mkdir(path.c_str(), static_cast<mode_t>(mode)));
    }

    FileError OpenDirectory(const std::string& path, Handle* handle) override
    {
        DIR* directory = opendir(path.c_str());
        if (directory == nullptr)
        {
            return FromErrno(errno);
        }
        *handle = static_cast<Handle>(reinterpret_cast<intptr_t>(directory));
        return FileError::None;
    }
    FileError ReadName(Handle handle, std::string* name, bool* end) override
    {
        DIR* directory = reinterpret_cast<DIR*>(static_cast<intptr_t>(handle));
        for (;;)
        {
            errno = 0;
            const struct dirent* entry = readdir(directory);
            if (entry == nullptr)
            {
                *end = true;
                return errno == 0 ? FileError::None : FromErrno(errno);
            }
            const std::string_view found(entry->d_name);
            if (found != "." && found != "..")
            {
                *name = std::string(found);
                *end = false;
                return FileError::None;
            }
        }
    }
    FileError CloseDirectory(Handle handle) override
    {
        return Check(closedir(reinterpret_cast<DIR*>(static_cast<intptr_t>(handle))));
    }

    uint32_t ProcessId() override
    {
        return static_cast<uint32_t>(getpid());
    }
    uint32_t CurrentUser() override
    {
#ifdef FEATHEROS_DOCUMENT_HOST_USER
        return static_cast<uint32_t>(geteuid());
#else
        return static_cast<uint32_t>(getuid());
#endif
    }

private:
    static int Descriptor(Handle handle)
    {
        return static_cast<int>(handle);
    }
    static FileError Open(const char* path, int flags, mode_t mode, Handle* handle)
    {
        const int descriptor = open(path, flags, mode);
        if (descriptor < 0)
        {
            return FromErrno(errno);
        }
        *handle = descriptor;
        return FileError::None;
    }
};

} // namespace

DocumentFiles& SystemDocumentFiles()
{
    static SystemFiles files;
    return files;
}

std::unique_ptr<Document> DocumentFactory::FromPath(std::string path, bool is_new)
{
    return FromPath(SystemDocumentFiles(), std::move(path), is_new);
}

std::unique_ptr<Document> DocumentFactory::FromPath(DocumentFiles& files, std::string path,
                                                    bool is_new)
{
    return std::unique_ptr<Document>(new Document(files, std::move(path), is_new));
}

std::unique_ptr<Document> DocumentFactory::FromDescriptor(int descriptor, std::string path,
                                                          size_t limit)
{
    return FromDescriptor(SystemDocumentFiles(), descriptor, std::move(path), limit);
}

std::unique_ptr<Document> DocumentFactory::FromHeld(int descriptor, const std::string& name,
                                                    size_t limit)
{
    return FromHeld(SystemDocumentFiles(), descriptor, name, limit);
}

bool RawPath::Of(const Document& document, std::string* path)
{
    *path = document.m_path;
    return !document.m_held;
}

} // namespace FeatherOS::UI

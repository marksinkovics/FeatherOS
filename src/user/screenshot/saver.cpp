#include "user/screenshot/saver.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::Screenshot
{

int PosixFiles::MakeDirectory(const char* path, mode_t mode)
{
    return mkdir(path, mode) == 0 ? 0 : errno;
}

int PosixFiles::List(const char* path, std::vector<std::string>* names)
{
    DIR* directory = opendir(path);
    if (directory == nullptr)
    {
        return errno;
    }
    while (const dirent* entry = readdir(directory))
    {
        names->emplace_back(entry->d_name);
    }
    closedir(directory);
    return 0;
}

int PosixFiles::Probe(pid_t pid)
{
    return kill(pid, 0) == 0 ? 0 : errno;
}

int PosixFiles::Open(const char* path, int flags, mode_t mode, int* descriptor)
{
    *descriptor = open(path, flags, mode);
    return *descriptor >= 0 ? 0 : errno;
}

int PosixFiles::Write(int descriptor, const uint8_t* bytes, size_t count, size_t* written)
{
    const ssize_t done = write(descriptor, bytes, count);
    *written = done > 0 ? static_cast<size_t>(done) : 0;
    return done >= 0 ? 0 : errno;
}

int PosixFiles::Close(int descriptor)
{
    return close(descriptor) == 0 ? 0 : errno;
}

int PosixFiles::Unlink(const char* path)
{
    return unlink(path) == 0 ? 0 : errno;
}

int PosixFiles::Rename(const char* from, const char* to)
{
    return rename(from, to) == 0 ? 0 : errno;
}

namespace
{

constexpr std::string_view PartPrefix = ".screenshot-";
constexpr std::string_view PartSuffix = ".part";
constexpr int CreateNew = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC;
constexpr int32_t RowsPerStep = 64;

std::string InFolder(const std::string& folder, std::string_view name)
{
    std::string path = folder;
    path += '/';
    path += name;
    return path;
}

// 0 for a name that is not a part's.
pid_t PartOwner(std::string_view name)
{
    if (!name.starts_with(PartPrefix) || !name.ends_with(PartSuffix) ||
        name.size() <= PartPrefix.size() + PartSuffix.size())
    {
        return 0;
    }
    name.remove_prefix(PartPrefix.size());
    name.remove_suffix(PartSuffix.size());
    int64_t pid = 0;
    for (const char digit : name)
    {
        if (digit < '0' || digit > '9')
        {
            return 0;
        }
        pid = pid * 10 + (digit - '0');
        if (pid > INT32_MAX)
        {
            return 0;
        }
    }
    return static_cast<pid_t>(pid);
}

void Sweep(Files& files, const std::string& folder, pid_t self)
{
    std::vector<std::string> names;
    // A folder that cannot be listed fails again, with its reason, at the part's open.
    if (files.List(folder.c_str(), &names) != 0)
    {
        return;
    }
    for (const std::string& name : names)
    {
        const pid_t owner = PartOwner(name);
        // Process IDs restart with the system, so a part under our own is an old one.
        if (owner != 0 && (owner == self || files.Probe(owner) == ESRCH))
        {
            files.Unlink(InFolder(folder, name).c_str());
        }
    }
}

class FileSink final : public Graphics::ByteSink
{
public:
    FileSink(Files& files, int descriptor) : m_files(files), m_descriptor(descriptor) {}

    bool Write(const uint8_t* bytes, size_t count) override
    {
        while (count != 0)
        {
            size_t written = 0;
            const int error = m_files.Write(m_descriptor, bytes, count, &written);
            if (error == EINTR)
            {
                continue;
            }
            if (error != 0 || written == 0)
            {
                m_error = error != 0 ? error : EIO;
                return false;
            }
            bytes += written;
            count -= written;
        }
        return true;
    }

    int Error() const
    {
        return m_error;
    }

private:
    Files& m_files;
    int m_descriptor;
    int m_error = 0;
};

int Encode(Files& files, int descriptor, const SaveRequest& request)
{
    FileSink sink(files, descriptor);
    Graphics::PngWriter writer;
    Graphics::PngResult result = writer.Begin(request.image, &sink);
    if (result == Graphics::PngResult::Ok)
    {
        while ((result = writer.Step(RowsPerStep)) == Graphics::PngResult::More)
        {
            if (request.between != nullptr)
            {
                request.between(request.context);
            }
        }
    }
    if (result == Graphics::PngResult::Ok)
    {
        return 0;
    }
    if (result == Graphics::PngResult::BadImage)
    {
        return EINVAL;
    }
    return sink.Error() != 0 ? sink.Error() : ENOMEM;
}

std::string Name(const struct tm& time, int number)
{
    char stem[48];
    if (strftime(stem, sizeof(stem), "Screenshot %Y-%m-%d at %H.%M.%S", &time) == 0)
    {
        stem[0] = '\0';
    }
    char name[64];
    if (number == 1)
    {
        snprintf(name, sizeof(name), "%s.png", stem);
    }
    else
    {
        snprintf(name, sizeof(name), "%s (%d).png", stem, number);
    }
    return name;
}

} // namespace

Saved Save(Files& files, const SaveRequest& request)
{
    Saved saved;
    saved.error = files.MakeDirectory(request.folder.c_str(), 0755);
    if (saved.error != 0 && saved.error != EEXIST)
    {
        return saved;
    }
    Sweep(files, request.folder, request.pid);

    std::string part_name(PartPrefix);
    part_name += std::to_string(request.pid);
    part_name += PartSuffix;
    const std::string part = InFolder(request.folder, part_name);
    int descriptor = -1;
    saved.error = files.Open(part.c_str(), CreateNew, 0644, &descriptor);
    if (saved.error != 0)
    {
        return saved;
    }
    saved.error = Encode(files, descriptor, request);
    const int closed = files.Close(descriptor);
    saved.error = saved.error != 0 ? saved.error : closed;

    std::string name;
    std::string path;
    for (int number = 1; saved.error == 0; ++number)
    {
        name = Name(request.time, number);
        path = InFolder(request.folder, name);
        const int error = files.Open(path.c_str(), CreateNew, 0644, &descriptor);
        if (error == 0)
        {
            files.Close(descriptor);
            break;
        }
        if (error != EEXIST || number == MaxNameNumber)
        {
            saved.error = error;
        }
    }
    if (saved.error == 0)
    {
        saved.error = files.Rename(part.c_str(), path.c_str());
        if (saved.error == 0)
        {
            saved.name = name;
            return saved;
        }
        files.Unlink(path.c_str());
    }
    files.Unlink(part.c_str());
    return saved;
}

} // namespace FeatherOS::Screenshot

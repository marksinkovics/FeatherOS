#include "user/desktop/session/directory_source.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <utility>

namespace FeatherOS::Desktop::Session
{

DirectorySource::DirectorySource(std::string directory) : m_directory(std::move(directory)) {}

bool DirectorySource::List(std::vector<std::string>* names, size_t limit)
{
    DIR* directory = opendir(m_directory.c_str());
    if (directory == nullptr)
    {
        return false;
    }
    names->clear();
    while (names->size() < limit)
    {
        const dirent* entry = readdir(directory);
        if (entry == nullptr)
        {
            break;
        }
        if (entry->d_name[0] != '.')
        {
            names->emplace_back(entry->d_name);
        }
    }
    closedir(directory);
    return true;
}

bool DirectorySource::Read(const std::string& name, std::string* bytes, size_t limit)
{
    if (name.empty() || name.find('/') != std::string::npos)
    {
        return false;
    }
    const std::string path = m_directory + "/" + name;
    const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0)
    {
        return false;
    }
    struct stat details = {};
    bool ok = fstat(file, &details) == 0 && S_ISREG(details.st_mode);
    bytes->clear();
    char chunk[512];
    while (ok && bytes->size() <= limit)
    {
        const size_t room = limit + 1 - bytes->size();
        const ssize_t count = read(file, chunk, room < sizeof(chunk) ? room : sizeof(chunk));
        if (count < 0)
        {
            ok = false;
        }
        else if (count == 0)
        {
            break;
        }
        else
        {
            bytes->append(chunk, static_cast<size_t>(count));
        }
    }
    close(file);
    return ok;
}

} // namespace FeatherOS::Desktop::Session

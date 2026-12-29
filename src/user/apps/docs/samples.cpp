#include "samples.h"

#include "book.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::DocsApp
{

namespace
{

bool CopyFile(const std::string& from, const std::string& to)
{
    const int source = open(from.c_str(), O_RDONLY);
    if (source < 0)
    {
        return false;
    }
    const int target = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (target < 0)
    {
        close(source);
        return false;
    }
    char buffer[4096];
    bool good = true;
    for (;;)
    {
        const ssize_t count = read(source, buffer, sizeof(buffer));
        if (count < 0)
        {
            good = false;
            break;
        }
        if (count == 0)
        {
            break;
        }
        if (write(target, buffer, static_cast<size_t>(count)) != count)
        {
            good = false;
            break;
        }
    }
    close(source);
    return close(target) == 0 && good;
}

bool CopyTree(const std::string& from, const std::string& to, unsigned depth, unsigned* entries)
{
    if (depth > MaxSampleDepth)
    {
        return false;
    }
    if (mkdir(to.c_str(), 0755) != 0 && errno != EEXIST)
    {
        return false;
    }
    DIR* directory = opendir(from.c_str());
    if (directory == nullptr)
    {
        return false;
    }
    bool good = true;
    while (good)
    {
        const dirent* entry = readdir(directory);
        if (entry == nullptr)
        {
            break;
        }
        const std::string name = entry->d_name;
        if (name == "." || name == "..")
        {
            continue;
        }
        if (++*entries > MaxSampleEntries)
        {
            good = false;
            break;
        }
        std::string source = from;
        source += '/';
        source += name;
        std::string target = to;
        target += '/';
        target += name;
        struct stat status;
        if (lstat(source.c_str(), &status) != 0)
        {
            continue;
        }
        if (S_ISDIR(status.st_mode))
        {
            good = CopyTree(source, target, depth + 1, entries);
        }
        else if (S_ISREG(status.st_mode))
        {
            good = CopyFile(source, target);
        }
    }
    closedir(directory);
    return good;
}

} // namespace

bool EnsureSample(std::string_view name, const std::string& shipped, const std::string& work,
                  std::string* error)
{
    if (!ValidId(name))
    {
        *error = "not a sample name";
        return false;
    }
    const std::string target = work + "/" + std::string(name);
    struct stat status;
    if (stat(target.c_str(), &status) == 0)
    {
        if (S_ISDIR(status.st_mode))
        {
            return true;
        }
        *error = target + " is not a folder";
        return false;
    }
    const std::string source = shipped + "/" + std::string(name);
    if (stat(source.c_str(), &status) != 0 || !S_ISDIR(status.st_mode))
    {
        *error = "the sample " + std::string(name) + " is not on this system";
        return false;
    }
    unsigned entries = 0;
    if (!CopyTree(source, target, 0, &entries))
    {
        *error = std::string("cannot copy the sample to ") + target + ": " + strerror(errno);
        return false;
    }
    return true;
}

} // namespace FeatherOS::DocsApp

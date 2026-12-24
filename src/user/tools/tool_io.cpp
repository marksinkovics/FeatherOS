#include "tool_io.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

namespace FeatherOS::User::Tools
{

std::string ProgramName(const char* argv0)
{
    const char* slash = strrchr(argv0, '/');
    return slash == nullptr ? argv0 : slash + 1;
}

bool ReadAll(const std::string& path, std::string* data)
{
    data->clear();
    const int descriptor = path == "-" ? 0 : open(path.c_str(), O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    char buffer[8192];
    while (true)
    {
        const ssize_t count = read(descriptor, buffer, sizeof(buffer));
        if (count < 0)
        {
            const int saved = errno;
            if (descriptor != 0)
            {
                close(descriptor);
            }
            errno = saved;
            return false;
        }
        if (count == 0)
        {
            break;
        }
        data->append(buffer, static_cast<size_t>(count));
    }
    if (descriptor != 0)
    {
        close(descriptor);
    }
    return true;
}

bool WriteAll(int descriptor, const std::string& data)
{
    size_t done = 0;
    while (done < data.size())
    {
        const ssize_t count = write(descriptor, data.data() + done, data.size() - done);
        if (count <= 0)
        {
            return false;
        }
        done += static_cast<size_t>(count);
    }
    return true;
}

bool WriteFile(const std::string& path, const std::string& data, unsigned mode)
{
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (descriptor < 0)
    {
        return false;
    }
    const bool ok = WriteAll(descriptor, data);
    const int saved = errno;
    close(descriptor);
    errno = saved;
    return ok;
}

void ReportError(const char* program, const std::string& subject, int error)
{
    fprintf(stderr, "%s: %s: %s\n", program, subject.c_str(), strerror(error));
}

std::string JoinPath(const std::string& directory, const std::string& name)
{
    if (directory.empty() || directory.back() == '/')
    {
        return directory + name;
    }
    return directory + "/" + name;
}

bool Walk(const std::string& path, bool after_children, WalkVisitor visit, void* context,
          int max_depth)
{
    struct Local
    {
        static bool Go(const std::string& path, int depth, bool after, WalkVisitor visit,
                       void* context, int max_depth)
        {
            struct stat status;
            if (lstat(path.c_str(), &status) != 0)
            {
                return false;
            }
            WalkEntry entry{path, S_ISDIR(status.st_mode), S_ISLNK(status.st_mode), depth};
            if (!after && !visit(entry, context))
            {
                return true;
            }
            bool ok = true;
            if (entry.directory && depth < max_depth)
            {
                DIR* directory = opendir(path.c_str());
                if (directory == nullptr)
                {
                    return false;
                }
                std::vector<std::string> names;
                while (const dirent* item = readdir(directory))
                {
                    if (strcmp(item->d_name, ".") != 0 && strcmp(item->d_name, "..") != 0)
                    {
                        names.push_back(item->d_name);
                    }
                }
                closedir(directory);
                std::sort(names.begin(), names.end());
                for (const std::string& name : names)
                {
                    ok =
                        Go(JoinPath(path, name), depth + 1, after, visit, context, max_depth) && ok;
                }
            }
            if (after)
            {
                visit(entry, context);
            }
            return ok;
        }
    };
    return Local::Go(path, 0, after_children, visit, context, max_depth);
}

bool MakeDirectories(const std::string& path, unsigned mode)
{
    for (size_t at = 1; at <= path.size(); ++at)
    {
        if (at == path.size() || path[at] == '/')
        {
            const std::string part = path.substr(0, at);
            if (mkdir(part.c_str(), mode) != 0 && errno != EEXIST)
            {
                return false;
            }
        }
    }
    struct stat status;
    return stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode);
}

} // namespace FeatherOS::User::Tools

#include "command_line.h"
#include "file_copy.h"
#include "tools/tool_io.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace FeatherOS::User::Tools;

constexpr char Help[] = "usage: cp [-r] [-p] [-f] <source>... <target>\n"
                        "Copies files; -r (or -R, -a) copies directories with their contents, -p\n"
                        "keeps the permissions. With several sources the target is a directory.";

namespace
{

bool CopyTree(const std::string& source, const std::string& target)
{
    struct stat information;
    if (lstat(source.c_str(), &information) != 0)
    {
        printf("cp: %s: %s\n", source.c_str(), strerror(errno));
        return false;
    }
    if (S_ISLNK(information.st_mode))
    {
        char buffer[PATH_MAX];
        const ssize_t length = readlink(source.c_str(), buffer, sizeof(buffer) - 1);
        if (length < 0)
        {
            return false;
        }
        buffer[length] = '\0';
        unlink(target.c_str());
        return symlink(buffer, target.c_str()) == 0;
    }
    if (!S_ISDIR(information.st_mode))
    {
        unlink(target.c_str());
        const bool ok = FeatherOS::User::CopyFile("cp", source.c_str(), target.c_str());
        if (ok)
        {
            chmod(target.c_str(), information.st_mode & 07777);
        }
        return ok;
    }
    if (mkdir(target.c_str(), (information.st_mode & 0777) | 0700) != 0 && errno != EEXIST)
    {
        printf("cp: %s: %s\n", target.c_str(), strerror(errno));
        return false;
    }
    bool ok = true;
    struct Local
    {
        static bool Go(const std::string& dir, const std::string& out, bool* ok)
        {
            DIR* handle = opendir(dir.c_str());
            if (handle == nullptr)
            {
                return false;
            }
            std::vector<std::string> names;
            while (const dirent* item = readdir(handle))
            {
                if (strcmp(item->d_name, ".") != 0 && strcmp(item->d_name, "..") != 0)
                {
                    names.push_back(item->d_name);
                }
            }
            closedir(handle);
            for (const std::string& name : names)
            {
                *ok = CopyTree(JoinPath(dir, name), JoinPath(out, name)) && *ok;
            }
            return true;
        }
    };
    ok = Local::Go(source, target, &ok) && ok;
    chmod(target.c_str(), information.st_mode & 07777);
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    bool recursive = false;
    std::vector<std::string> operands;
    for (int i = 1; i < argc; ++i)
    {
        if (argv[i][0] == '-' && argv[i][1] != '\0' && strcmp(argv[i], "--") != 0)
        {
            for (const char* c = argv[i] + 1; *c != '\0'; ++c)
            {
                recursive = recursive || *c == 'r' || *c == 'R' || *c == 'a';
            }
        }
        else if (strcmp(argv[i], "--") != 0)
        {
            operands.push_back(argv[i]);
        }
    }
    if (operands.size() < 2)
    {
        puts("usage: cp [-r] <source>... <target>");
        return 1;
    }
    const std::string target = operands.back();
    struct stat information;
    const bool into_directory =
        stat(target.c_str(), &information) == 0 && S_ISDIR(information.st_mode);
    if (operands.size() > 2 && !into_directory)
    {
        printf("cp: %s: not a directory\n", target.c_str());
        return 1;
    }
    int status = 0;
    for (size_t i = 0; i + 1 < operands.size(); ++i)
    {
        const std::string& source = operands[i];
        struct stat s;
        if (stat(source.c_str(), &s) == 0 && S_ISDIR(s.st_mode) && !recursive)
        {
            printf("cp: %s: is a directory (use -r)\n", source.c_str());
            status = 1;
            continue;
        }
        std::string destination = target;
        if (into_directory)
        {
            std::string base = source;
            while (base.size() > 1 && base.back() == '/')
            {
                base.pop_back();
            }
            const size_t slash = base.rfind('/');
            destination =
                JoinPath(target, slash == std::string::npos ? base : base.substr(slash + 1));
        }
        if (!recursive)
        {
            char path[2 * PATH_MAX];
            if (!FeatherOS::User::ResolveTarget("cp", source.c_str(), target.c_str(), path,
                                                sizeof(path)) ||
                !FeatherOS::User::CopyFile("cp", source.c_str(), path))
            {
                status = 1;
            }
        }
        else if (!CopyTree(source, destination))
        {
            status = 1;
        }
    }
    return status;
}

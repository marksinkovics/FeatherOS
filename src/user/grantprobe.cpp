// Test program for folder grants (docs/design/folder-grants.md, smoke APPS_PART=grants): run as a
// confined app, it tries each line "<r|w|s|l> <path>" of <folder>/probes and writes what each gave
// to <folder>/result, then its own view.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace
{

const char* Outcome(int error)
{
    switch (error)
    {
    case 0:
        return "ok";
    case ENOENT:
        return "ENOENT";
    case EACCES:
        return "EACCES";
    default:
        return "other";
    }
}

int Try(char op, const char* path)
{
    if (op == 's')
    {
        struct stat status = {};
        return stat(path, &status) == 0 ? 0 : errno;
    }
    if (op == 'l')
    {
        DIR* directory = opendir(path);
        if (directory == nullptr)
        {
            return errno;
        }
        // opendir only looks the folder up; the listing is what needs r.
        errno = 0;
        const bool listed = readdir(directory) != nullptr || errno == 0;
        const int error = errno;
        closedir(directory);
        return listed ? 0 : error;
    }
    const int flags = op == 'w' ? O_WRONLY | O_CREAT | O_TRUNC : O_RDONLY;
    const int descriptor = open(path, flags, 0600);
    if (descriptor < 0)
    {
        return errno;
    }
    close(descriptor);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        return 2;
    }
    const std::string folder = argv[1];
    FILE* probes = fopen((folder + "/probes").c_str(), "r");
    if (probes == nullptr)
    {
        return 1;
    }
    FILE* result = fopen((folder + "/result").c_str(), "w");
    if (result == nullptr)
    {
        fclose(probes);
        return 1;
    }
    char line[512];
    while (fgets(line, sizeof(line), probes) != nullptr)
    {
        std::string probe(line);
        if (!probe.empty() && probe.back() == '\n')
        {
            probe.pop_back();
        }
        if (probe.size() < 3 || probe[1] != ' ')
        {
            continue;
        }
        const std::string path = probe.substr(2);
        fprintf(result, "%c %s %s\n", probe[0], path.c_str(), Outcome(Try(probe[0], path.c_str())));
    }
    fclose(probes);
    FILE* view = fopen("/proc/self/view", "r");
    if (view != nullptr)
    {
        while (fgets(line, sizeof(line), view) != nullptr)
        {
            fprintf(result, "view %s", line);
        }
        fclose(view);
    }
    fprintf(result, "grantprobe done\n");
    fclose(result);
    return 0;
}

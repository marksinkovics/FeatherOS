#include "tool_io.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

using namespace FeatherOS::User::Tools;

namespace
{

struct Totals
{
    long long total = 0;
};

bool Add(const WalkEntry& entry, void* data)
{
    struct stat s;
    if (lstat(entry.path.c_str(), &s) == 0)
    {
        static_cast<Totals*>(data)->total += (s.st_size + 1023) / 1024;
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    bool summary = false;
    bool human = false;
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i)
    {
        if (argv[i][0] == '-' && argv[i][1] != '\0')
        {
            summary = summary || strchr(argv[i], 's') != nullptr;
            human = human || strchr(argv[i], 'h') != nullptr;
        }
        else
        {
            paths.push_back(argv[i]);
        }
    }
    if (paths.empty())
    {
        paths.push_back(".");
    }
    int status = 0;
    for (const std::string& path : paths)
    {
        Totals totals;
        if (!Walk(path, false, Add, &totals))
        {
            ReportError("du", path, errno);
            status = 1;
            continue;
        }
        if (human)
        {
            printf("%lldK\t%s\n", totals.total, path.c_str());
        }
        else
        {
            printf("%lld\t%s\n", totals.total, path.c_str());
        }
    }
    (void)summary;
    return status;
}

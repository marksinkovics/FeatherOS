#include "tool_io.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    unsigned mode = 0755;
    bool directories = false;
    std::vector<std::string> operands;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a.compare(0, 2, "-m") == 0)
        {
            mode = static_cast<unsigned>(
                strtoul(a.size() > 2 ? a.c_str() + 2 : argv[++i], nullptr, 8));
        }
        else if (a == "-d")
        {
            directories = true;
        }
        else if (a == "-c" || a == "-p" || a == "-s" || a == "-v")
        {
        }
        else if (a.compare(0, 2, "-o") == 0 || a.compare(0, 2, "-g") == 0)
        {
            if (a.size() == 2)
            {
                ++i;
            }
        }
        else if (a == "-D")
        {
        }
        else
        {
            operands.push_back(a);
        }
    }
    if (directories)
    {
        for (const std::string& d : operands)
        {
            if (!MakeDirectories(d, 0755))
            {
                ReportError("install", d, errno);
                return 1;
            }
            chmod(d.c_str(), mode);
        }
        return 0;
    }
    if (operands.size() < 2)
    {
        fprintf(stderr, "usage: install [-m mode] source... dest | install -d dir...\n");
        return 1;
    }
    const std::string dest = operands.back();
    struct stat s;
    const bool into_dir = stat(dest.c_str(), &s) == 0 && S_ISDIR(s.st_mode);
    if (operands.size() > 2 && !into_dir)
    {
        fprintf(stderr, "install: %s is not a directory\n", dest.c_str());
        return 1;
    }
    int status = 0;
    for (size_t i = 0; i + 1 < operands.size(); ++i)
    {
        std::string data;
        if (!ReadAll(operands[i], &data))
        {
            ReportError("install", operands[i], errno);
            status = 1;
            continue;
        }
        std::string target = dest;
        if (into_dir)
        {
            const size_t slash = operands[i].rfind('/');
            target = JoinPath(dest, slash == std::string::npos ? operands[i]
                                                               : operands[i].substr(slash + 1));
        }
        unlink(target.c_str());
        if (!WriteFile(target, data, mode) || chmod(target.c_str(), mode) != 0)
        {
            ReportError("install", target, errno);
            status = 1;
        }
    }
    return status;
}

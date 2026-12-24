#include "diff_engine.h"
#include "tool_io.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <set>

using namespace FeatherOS::User::Tools;

namespace
{

size_t context_lines = 3;
bool recursive = false;
bool brief = false;
bool new_file = false;
int status = 0;

bool IsDirectory(const std::string& path)
{
    struct stat s;
    return stat(path.c_str(), &s) == 0 && S_ISDIR(s.st_mode);
}

std::set<std::string> Names(const std::string& path)
{
    std::set<std::string> names;
    if (DIR* d = opendir(path.c_str()))
    {
        while (const dirent* e = readdir(d))
        {
            if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
            {
                names.insert(e->d_name);
            }
        }
        closedir(d);
    }
    return names;
}

void Files(const std::string& a, const std::string& b)
{
    std::string left;
    std::string right;
    const bool have_left = ReadAll(a, &left);
    const bool have_right = ReadAll(b, &right);
    if ((!have_left && !new_file) || (!have_right && !new_file))
    {
        ReportError("diff", have_left ? b : a, errno);
        status = 2;
        return;
    }
    const std::string out = UnifiedDiff(left, right, a, b, context_lines);
    if (!out.empty())
    {
        status = std::max(status, 1);
        if (brief)
        {
            printf("Files %s and %s differ\n", a.c_str(), b.c_str());
        }
        else
        {
            WriteAll(1, out);
        }
    }
}

void Paths(const std::string& a, const std::string& b)
{
    const bool da = IsDirectory(a);
    const bool db = IsDirectory(b);
    if (da && db)
    {
        if (!recursive)
        {
            printf("Common subdirectories: %s and %s\n", a.c_str(), b.c_str());
            return;
        }
        std::set<std::string> names = Names(a);
        for (const std::string& n : Names(b))
        {
            names.insert(n);
        }
        for (const std::string& n : names)
        {
            const std::string pa = JoinPath(a, n);
            const std::string pb = JoinPath(b, n);
            struct stat s;
            const bool ea = lstat(pa.c_str(), &s) == 0;
            const bool eb = lstat(pb.c_str(), &s) == 0;
            if (ea && eb)
            {
                Paths(pa, pb);
            }
            else if (new_file)
            {
                Files(ea ? pa : "/dev/null", eb ? pb : "/dev/null");
            }
            else
            {
                printf("Only in %s: %s\n", ea ? a.c_str() : b.c_str(), n.c_str());
                status = std::max(status, 1);
            }
        }
        return;
    }
    if (da || db)
    {
        printf("File %s is a %s while file %s is a %s\n", a.c_str(),
               da ? "directory" : "regular file", b.c_str(), db ? "directory" : "regular file");
        status = std::max(status, 1);
        return;
    }
    Files(a, b);
}

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "-u" || a == "-p" || a == "--unified")
        {
        }
        else if (a == "-r" || a == "--recursive")
        {
            recursive = true;
        }
        else if (a == "-q" || a == "--brief")
        {
            brief = true;
        }
        else if (a == "-N" || a == "--new-file")
        {
            new_file = true;
        }
        else if (a == "-ur" || a == "-ru" || a == "-urN" || a == "-ruN" || a == "-rN" ||
                 a == "-Nr" || a == "-uN" || a == "-Nu")
        {
            recursive = a.find('r') != std::string::npos;
            new_file = a.find('N') != std::string::npos;
        }
        else if (a.compare(0, 2, "-U") == 0)
        {
            context_lines = strtoul(a.size() > 2 ? a.c_str() + 2 : argv[++i], nullptr, 10);
        }
        else if (a == "-c" || a == "-C" || a.compare(0, 2, "-x") == 0 || a == "-a" || a == "-w" ||
                 a == "-b")
        {
        }
        else if (a.size() > 1 && a[0] == '-')
        {
            fprintf(stderr, "diff: unknown option %s\n", argv[i]);
            return 2;
        }
        else
        {
            paths.push_back(a);
        }
    }
    if (paths.size() != 2)
    {
        fprintf(stderr, "usage: diff [-u] [-r] [-N] [-U n] [-q] old new\n");
        return 2;
    }
    Paths(paths[0], paths[1]);
    return status;
}

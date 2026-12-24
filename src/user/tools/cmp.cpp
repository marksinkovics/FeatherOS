#include "diff_engine.h"
#include "tool_io.h"

#include <stdio.h>
#include <string.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    bool silent = false;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--quiet") == 0)
        {
            silent = true;
        }
        else
        {
            files.push_back(argv[i]);
        }
    }
    if (files.size() < 2)
    {
        fprintf(stderr, "usage: cmp [-s] file1 file2\n");
        return 2;
    }
    std::string left;
    std::string right;
    if (!ReadAll(files[0], &left))
    {
        ReportError("cmp", files[0], errno);
        return 2;
    }
    if (!ReadAll(files[1], &right))
    {
        ReportError("cmp", files[1], errno);
        return 2;
    }
    size_t line = 0;
    const size_t at = FirstDifference(left, right, &line);
    if (at == 0)
    {
        return 0;
    }
    if (!silent)
    {
        printf("%s %s differ: byte %zu, line %zu\n", files[0].c_str(), files[1].c_str(), at, line);
    }
    return 1;
}

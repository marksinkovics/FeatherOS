#include "text_ops.h"
#include "tool_io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    UniqOptions options;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "-c")
        {
            options.count = true;
        }
        else if (a == "-d")
        {
            options.duplicates_only = true;
        }
        else if (a == "-u")
        {
            options.unique_only = true;
        }
        else if (a == "-i")
        {
            options.ignore_case = true;
        }
        else if (a == "-f" && i + 1 < argc)
        {
            options.skip_fields = strtoul(argv[++i], nullptr, 10);
        }
        else if (a == "-s" && i + 1 < argc)
        {
            options.skip_chars = strtoul(argv[++i], nullptr, 10);
        }
        else if (a.size() > 1 && a[0] == '-')
        {
            fprintf(stderr, "uniq: unknown option %s\n", argv[i]);
            return 2;
        }
        else
        {
            files.push_back(a);
        }
    }
    std::string text;
    if (!ReadAll(files.empty() ? "-" : files[0], &text))
    {
        ReportError("uniq", files.empty() ? "-" : files[0], errno);
        return 1;
    }
    const std::string out = Uniq(text, options);
    if (files.size() > 1)
    {
        return WriteFile(files[1], out, 0644) ? 0 : 1;
    }
    return WriteAll(1, out) ? 0 : 1;
}

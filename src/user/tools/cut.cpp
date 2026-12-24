#include "text_ops.h"
#include "tool_io.h"

#include <stdio.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    std::string list;
    bool by_field = false;
    bool only_delimited = false;
    bool have_list = false;
    char delimiter = '\t';
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto value = [&](size_t skip)
        {
            return a.size() > skip ? a.substr(skip)
                                   : (i + 1 < argc ? std::string(argv[++i]) : std::string());
        };
        if (a.compare(0, 2, "-f") == 0 || a.compare(0, 2, "-c") == 0 || a.compare(0, 2, "-b") == 0)
        {
            by_field = a[1] == 'f';
            list = value(2);
            have_list = true;
        }
        else if (a.compare(0, 2, "-d") == 0)
        {
            const std::string text = value(2);
            delimiter = text.empty() ? '\t' : text[0];
        }
        else if (a == "-s")
        {
            only_delimited = true;
        }
        else if (a.size() > 1 && a[0] == '-')
        {
            fprintf(stderr, "cut: unknown option %s\n", argv[i]);
            return 2;
        }
        else
        {
            files.push_back(a);
        }
    }
    std::vector<Range> ranges;
    if (!have_list || !ParseCutList(list, &ranges))
    {
        fprintf(stderr, "usage: cut -f|-c|-b list [-d delim] [-s] [file...]\n");
        return 2;
    }
    if (files.empty())
    {
        files.push_back("-");
    }
    int status = 0;
    for (const std::string& file : files)
    {
        std::string text;
        if (!ReadAll(file, &text))
        {
            ReportError("cut", file, errno);
            status = 1;
            continue;
        }
        std::string out;
        size_t from = 0;
        while (from < text.size())
        {
            const size_t newline = text.find('\n', from);
            const std::string line =
                text.substr(from, newline == std::string::npos ? newline : newline - from);
            std::string cut;
            if (CutLine(line, ranges, delimiter, by_field, only_delimited, &cut))
            {
                out += cut + "\n";
            }
            if (newline == std::string::npos)
            {
                break;
            }
            from = newline + 1;
        }
        WriteAll(1, out);
    }
    return status;
}

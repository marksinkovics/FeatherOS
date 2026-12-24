#include "text_ops.h"
#include "tool_io.h"

#include <stdio.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    TrOptions options;
    std::vector<std::string> sets;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (sets.empty() && a.size() > 1 && a[0] == '-' &&
            a.find_first_not_of("cCds", 1) == std::string::npos)
        {
            for (const char c : a.substr(1))
            {
                options.complement = options.complement || c == 'c' || c == 'C';
                options.delete_chars = options.delete_chars || c == 'd';
                options.squeeze = options.squeeze || c == 's';
            }
        }
        else
        {
            sets.push_back(a);
        }
    }
    if (sets.empty() || sets.size() > 2 ||
        (sets.size() == 1 && !options.delete_chars && !options.squeeze))
    {
        fprintf(stderr, "usage: tr [-cds] set1 [set2]\n");
        return 2;
    }
    std::string text;
    ReadAll("-", &text);
    const std::string second = sets.size() > 1 ? ExpandTrSet(sets[1]) : "";
    return WriteAll(1, Translate(text, ExpandTrSet(sets[0]), second, options)) ? 0 : 1;
}

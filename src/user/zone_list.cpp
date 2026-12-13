#include "zone_list.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>

namespace FeatherOS::User::Zones
{

namespace
{

char Folded(char c)
{
    if (c == ' ')
    {
        return '_';
    }
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace

// From SHA256SUMS, which names every zone file: one read, where walking the directories is too
// slow for a window to answer the compositor meanwhile.
std::vector<std::string> ShippedZones(const char* directory)
{
    std::vector<std::string> names;
    std::string path = directory;
    path += "/SHA256SUMS";
    FILE* file = fopen(path.c_str(), "r");
    if (file == nullptr)
    {
        return names;
    }
    char line[160];
    while (fgets(line, sizeof(line), file) != nullptr)
    {
        const std::string_view text(line, strcspn(line, "\r\n"));
        const size_t gap = text.find("  ");
        if (gap != std::string_view::npos && gap + 2 < text.size())
        {
            names.emplace_back(text.substr(gap + 2));
        }
    }
    fclose(file);
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::string> MatchZones(const std::vector<std::string>& names, std::string_view query,
                                    size_t limit, size_t* total)
{
    std::vector<std::string> matches;
    *total = 0;
    if (query.empty())
    {
        return matches;
    }
    for (const std::string& name : names)
    {
        if (std::search(name.begin(), name.end(), query.begin(), query.end(),
                        [](char a, char b) { return Folded(a) == Folded(b); }) == name.end())
        {
            continue;
        }
        if (++*total <= limit)
        {
            matches.push_back(name);
        }
    }
    return matches;
}

} // namespace FeatherOS::User::Zones

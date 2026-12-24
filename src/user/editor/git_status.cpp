#include "git_status.h"

#include <algorithm>
#include <stddef.h>

namespace FeatherOS::Editor
{

namespace
{

std::string Unquote(std::string_view path)
{
    if (path.size() < 2 || path.front() != '"' || path.back() != '"')
    {
        return std::string(path);
    }
    std::string result;
    for (size_t at = 1; at + 1 < path.size(); ++at)
    {
        if (path[at] == '\\' && at + 2 < path.size())
        {
            ++at;
            result.push_back(path[at] == 'n' ? '\n' : path[at] == 't' ? '\t' : path[at]);
        }
        else
        {
            result.push_back(path[at]);
        }
    }
    return result;
}

char ChipOf(char index, char tree)
{
    if (index == '?' || tree == '?')
    {
        return '?';
    }
    if (index == 'U' || tree == 'U' || (index == 'A' && tree == 'A') ||
        (index == 'D' && tree == 'D'))
    {
        return 'U';
    }
    if (index == 'A')
    {
        return 'A';
    }
    if (index == 'D' || tree == 'D')
    {
        return 'D';
    }
    return 'M';
}

} // namespace

std::vector<GitChange> ParseGitStatus(std::string_view output)
{
    std::vector<GitChange> changes;
    while (!output.empty())
    {
        const size_t end = std::min(output.find('\n'), output.size());
        std::string_view line = output.substr(0, end);
        output.remove_prefix(std::min(end + 1, output.size()));
        if (line.size() < 4 || line[2] != ' ' || line[0] == '!')
        {
            continue;
        }
        std::string_view path = line.substr(3);
        const size_t arrow = path.find(" -> ");
        if (arrow != std::string_view::npos)
        {
            path.remove_prefix(arrow + 4);
        }
        GitChange change;
        change.chip = ChipOf(line[0], line[1]);
        change.staged = line[0] != ' ' && line[0] != '?';
        change.path = Unquote(path);
        changes.push_back(std::move(change));
    }
    return changes;
}

std::vector<std::string> GitStatusCommand()
{
    return {"git", "status", "--porcelain=v1", "-uall"};
}

} // namespace FeatherOS::Editor

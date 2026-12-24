#include "diff_engine.h"

#include <stdlib.h>
#include <string.h>

#include <algorithm>

namespace FeatherOS::User::Tools
{

std::vector<std::string> SplitLines(const std::string& text, bool* missing_newline)
{
    std::vector<std::string> lines;
    size_t from = 0;
    *missing_newline = false;
    while (from < text.size())
    {
        const size_t newline = text.find('\n', from);
        if (newline == std::string::npos)
        {
            lines.push_back(text.substr(from));
            *missing_newline = true;
            break;
        }
        lines.push_back(text.substr(from, newline - from));
        from = newline + 1;
    }
    return lines;
}

size_t FirstDifference(const std::string& left, const std::string& right, size_t* line)
{
    size_t current = 1;
    const size_t common = std::min(left.size(), right.size());
    for (size_t i = 0; i < common; ++i)
    {
        if (left[i] != right[i])
        {
            *line = current;
            return i + 1;
        }
        if (left[i] == '\n')
        {
            ++current;
        }
    }
    *line = current;
    return left.size() == right.size() ? 0 : common + 1;
}

namespace
{

struct Edit
{
    char kind;
    size_t old_index;
    size_t new_index;
};

std::vector<Edit> Script(const std::vector<std::string>& a, const std::vector<std::string>& b)
{
    size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix])
    {
        ++prefix;
    }
    size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix])
    {
        ++suffix;
    }
    const size_t n = a.size() - prefix - suffix;
    const size_t m = b.size() - prefix - suffix;
    std::vector<Edit> edits;
    edits.reserve(prefix + suffix + n + m);
    for (size_t i = 0; i < prefix; ++i)
    {
        edits.push_back({' ', i, i});
    }
    // Longest common subsequence by dynamic programming; a middle too big for it is one
    // replacement.
    if (n * m > 50000000UL)
    {
        for (size_t i = 0; i < n; ++i)
        {
            edits.push_back({'-', prefix + i, prefix});
        }
        for (size_t j = 0; j < m; ++j)
        {
            edits.push_back({'+', prefix + n, prefix + j});
        }
    }
    else
    {
        std::vector<unsigned> table((n + 1) * (m + 1), 0);
        auto at = [&](size_t i, size_t j) -> unsigned& { return table[i * (m + 1) + j]; };
        for (size_t i = n; i-- > 0;)
        {
            for (size_t j = m; j-- > 0;)
            {
                at(i, j) = a[prefix + i] == b[prefix + j] ? at(i + 1, j + 1) + 1
                                                          : std::max(at(i + 1, j), at(i, j + 1));
            }
        }
        size_t i = 0;
        size_t j = 0;
        while (i < n || j < m)
        {
            if (i < n && j < m && a[prefix + i] == b[prefix + j])
            {
                edits.push_back({' ', prefix + i, prefix + j});
                ++i;
                ++j;
            }
            else if (i < n && (j >= m || at(i + 1, j) >= at(i, j + 1)))
            {
                edits.push_back({'-', prefix + i, prefix + j});
                ++i;
            }
            else
            {
                edits.push_back({'+', prefix + i, prefix + j});
                ++j;
            }
        }
    }
    for (size_t k = 0; k < suffix; ++k)
    {
        edits.push_back({' ', a.size() - suffix + k, b.size() - suffix + k});
    }
    return edits;
}

std::string Range(size_t start, size_t count)
{
    if (count == 1)
    {
        return std::to_string(start);
    }
    return std::to_string(count == 0 ? start - 1 : start) + "," + std::to_string(count);
}

} // namespace

std::string UnifiedDiff(const std::string& old_text, const std::string& new_text,
                        const std::string& old_label, const std::string& new_label, size_t context)
{
    bool old_missing = false;
    bool new_missing = false;
    const std::vector<std::string> a = SplitLines(old_text, &old_missing);
    const std::vector<std::string> b = SplitLines(new_text, &new_missing);
    if (a == b && old_missing == new_missing)
    {
        return "";
    }
    std::vector<Edit> edits = Script(a, b);
    std::string out = "--- " + old_label + "\n+++ " + new_label + "\n";
    size_t index = 0;
    while (index < edits.size())
    {
        if (edits[index].kind == ' ' && !(old_missing != new_missing && false))
        {
            ++index;
            continue;
        }
        // Back up over the context before the change.
        size_t start = index;
        size_t back = 0;
        while (start > 0 && back < context && edits[start - 1].kind == ' ')
        {
            --start;
            ++back;
        }
        size_t end = index;
        size_t quiet = 0;
        size_t last_change = index;
        while (end < edits.size())
        {
            if (edits[end].kind == ' ')
            {
                ++quiet;
                if (quiet > 2 * context)
                {
                    break;
                }
            }
            else
            {
                quiet = 0;
                last_change = end;
            }
            ++end;
        }
        end = std::min(edits.size(), last_change + 1 + context);
        size_t old_count = 0;
        size_t new_count = 0;
        for (size_t k = start; k < end; ++k)
        {
            old_count += edits[k].kind != '+' ? 1 : 0;
            new_count += edits[k].kind != '-' ? 1 : 0;
        }
        const size_t old_start = edits[start].old_index + 1;
        const size_t new_start = edits[start].new_index + 1;
        out += "@@ -" + Range(old_start, old_count) + " +" + Range(new_start, new_count) + " @@\n";
        for (size_t k = start; k < end; ++k)
        {
            const Edit& edit = edits[k];
            const std::string& line = edit.kind == '+' ? b[edit.new_index] : a[edit.old_index];
            out += std::string(1, edit.kind) + line + "\n";
            const bool last_old = edit.kind != '+' && edit.old_index + 1 == a.size() && old_missing;
            const bool last_new = edit.kind != '-' && edit.new_index + 1 == b.size() && new_missing;
            if (last_old || last_new)
            {
                out += "\\ No newline at end of file\n";
            }
        }
        index = end;
    }
    return out;
}

namespace
{

bool ParseRange(const char** at, long* start, long* count)
{
    char* end = nullptr;
    *start = strtol(*at, &end, 10);
    if (end == *at)
    {
        return false;
    }
    *count = 1;
    if (*end == ',')
    {
        const char* next = end + 1;
        *count = strtol(next, &end, 10);
        if (end == next)
        {
            return false;
        }
    }
    *at = end;
    return true;
}

std::string HeaderName(const std::string& rest)
{
    std::string name = rest.substr(0, rest.find('\t'));
    if (!name.empty() && name[0] != '"')
    {
        const size_t space = name.find(" 20");
        if (space != std::string::npos && name.find(':', space) != std::string::npos)
        {
            name.resize(space);
        }
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '\r'))
    {
        name.pop_back();
    }
    return name;
}

} // namespace

bool ParsePatch(const std::string& text, std::vector<FilePatch>* patches, std::string* error)
{
    bool missing = false;
    const std::vector<std::string> lines = SplitLines(text, &missing);
    size_t i = 0;
    while (i < lines.size())
    {
        if (lines[i].compare(0, 4, "--- ") != 0 || i + 1 >= lines.size() ||
            lines[i + 1].compare(0, 4, "+++ ") != 0)
        {
            ++i;
            continue;
        }
        FilePatch patch;
        patch.old_name = HeaderName(lines[i].substr(4));
        patch.new_name = HeaderName(lines[i + 1].substr(4));
        i += 2;
        while (i < lines.size() && lines[i].compare(0, 3, "@@ ") == 0)
        {
            Hunk hunk;
            const char* at = lines[i].c_str() + 3;
            const bool minus = *at == '-';
            if (minus)
            {
                ++at;
            }
            if (!minus || !ParseRange(&at, &hunk.old_start, &hunk.old_count) || *at != ' ' ||
                at[1] != '+')
            {
                *error = "malformed patch at line " + std::to_string(i + 1);
                return false;
            }
            at += 2;
            if (!ParseRange(&at, &hunk.new_start, &hunk.new_count))
            {
                *error = "malformed patch at line " + std::to_string(i + 1);
                return false;
            }
            ++i;
            long old_left = hunk.old_count;
            long new_left = hunk.new_count;
            while (i < lines.size() &&
                   (old_left > 0 || new_left > 0 || (!lines[i].empty() && lines[i][0] == '\\')))
            {
                const std::string& line = lines[i];
                if (!line.empty() && line[0] == '\\')
                {
                    if (!hunk.lines.empty())
                    {
                        const char marker = hunk.lines.back()[0];
                        if (marker != '+')
                        {
                            hunk.old_missing_newline = true;
                        }
                        if (marker != '-')
                        {
                            hunk.new_missing_newline = true;
                        }
                    }
                    ++i;
                    continue;
                }
                const char marker = line.empty() ? ' ' : line[0];
                if (marker == ' ' || line.empty())
                {
                    hunk.lines.push_back(" " + (line.empty() ? std::string() : line.substr(1)));
                    --old_left;
                    --new_left;
                }
                else if (marker == '-')
                {
                    hunk.lines.push_back(line);
                    --old_left;
                }
                else if (marker == '+')
                {
                    hunk.lines.push_back(line);
                    --new_left;
                }
                else
                {
                    *error = "malformed patch at line " + std::to_string(i + 1);
                    return false;
                }
                ++i;
            }
            patch.hunks.push_back(std::move(hunk));
        }
        patches->push_back(std::move(patch));
    }
    if (patches->empty())
    {
        *error = "no unified diff found";
        return false;
    }
    return true;
}

std::string StripComponents(const std::string& name, int count)
{
    size_t at = 0;
    for (int i = 0; i < count; ++i)
    {
        while (at < name.size() && name[at] == '/')
        {
            ++at;
        }
        const size_t slash = name.find('/', at);
        if (slash == std::string::npos)
        {
            return name.substr(at);
        }
        at = slash + 1;
    }
    return name.substr(at);
}

bool ApplyPatch(const FilePatch& patch, bool reverse, std::vector<std::string>* lines,
                bool* missing_newline, std::vector<long>* offsets, std::string* error)
{
    std::vector<std::string> work = *lines;
    bool work_missing = *missing_newline;
    long shift = 0;
    int number = 0;
    for (const Hunk& hunk : patch.hunks)
    {
        ++number;
        std::vector<std::string> before;
        std::vector<std::string> after;
        const char drop = reverse ? '+' : '-';
        const char add = reverse ? '-' : '+';
        for (const std::string& line : hunk.lines)
        {
            if (line[0] != add)
            {
                before.push_back(line.substr(1));
            }
            if (line[0] != drop)
            {
                after.push_back(line.substr(1));
            }
        }
        long expected = (reverse ? hunk.new_start : hunk.old_start) - 1 + shift;
        if ((reverse ? hunk.new_count : hunk.old_count) == 0)
        {
            ++expected;
        }
        auto fits = [&](long position)
        {
            if (position < 0 || static_cast<size_t>(position) + before.size() > work.size())
            {
                return false;
            }
            for (size_t k = 0; k < before.size(); ++k)
            {
                if (work[static_cast<size_t>(position) + k] != before[k])
                {
                    return false;
                }
            }
            return true;
        };
        long found = -1;
        long found_offset = 0;
        for (long distance = 0; distance <= 4096 && found < 0; ++distance)
        {
            if (fits(expected - distance))
            {
                found = expected - distance;
                found_offset = -distance;
            }
            else if (fits(expected + distance))
            {
                found = expected + distance;
                found_offset = distance;
            }
        }
        if (found < 0)
        {
            *error =
                "Hunk #" + std::to_string(number) + " FAILED at " + std::to_string(expected + 1);
            return false;
        }
        work.erase(work.begin() + found, work.begin() + found + static_cast<long>(before.size()));
        work.insert(work.begin() + found, after.begin(), after.end());
        shift += found_offset + static_cast<long>(after.size()) - static_cast<long>(before.size());
        offsets->push_back(found_offset);
        const bool ends_here = static_cast<size_t>(found) + after.size() == work.size();
        if (ends_here)
        {
            work_missing = reverse ? hunk.old_missing_newline : hunk.new_missing_newline;
        }
    }
    *lines = std::move(work);
    *missing_newline = work_missing;
    return true;
}

} // namespace FeatherOS::User::Tools

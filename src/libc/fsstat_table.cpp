#include "libc/fsstat_table.h"

namespace FeatherOS::LibC::Fsstat
{
namespace
{

bool ParseNumber(const char** cursor, const char* end, uint64_t* value)
{
    const char* position = *cursor;
    if (position >= end || *position != ' ')
    {
        return false;
    }
    ++position;
    if (position >= end || *position < '0' || *position > '9')
    {
        return false;
    }
    uint64_t result = 0;
    for (; position < end && *position >= '0' && *position <= '9'; ++position)
    {
        const uint64_t digit = static_cast<uint64_t>(*position - '0');
        if (result > (UINT64_MAX - digit) / 10)
        {
            return false;
        }
        result = result * 10 + digit;
    }
    *value = result;
    *cursor = position;
    return true;
}

// The next byte of a point; a backslash without three octal digits stands for itself.
char NextByte(const char** cursor, const char* end)
{
    const char* const at = *cursor;
    if (*at == '\\' && end - at >= 4 && at[1] >= '0' && at[1] <= '3' && at[2] >= '0' &&
        at[2] <= '7' && at[3] >= '0' && at[3] <= '7')
    {
        *cursor = at + 4;
        return static_cast<char>((at[1] - '0') * 64 + (at[2] - '0') * 8 + (at[3] - '0'));
    }
    *cursor = at + 1;
    return *at;
}

// The unescaped length of the point if it is path or a parent directory of it, else 0.
size_t ParentLength(const Entry& entry, const char* path)
{
    const char* cursor = entry.point;
    const char* const end = entry.point + entry.point_length;
    if (entry.point_length == 0 || *cursor != '/')
    {
        return 0;
    }
    size_t length = 0;
    while (cursor < end)
    {
        const char byte = NextByte(&cursor, end);
        if (byte == '\0' || path[length] != byte)
        {
            return 0;
        }
        ++length;
    }
    if (length == 1)
    {
        return 1;
    }
    return path[length] == '\0' || path[length] == '/' ? length : 0;
}

} // namespace

bool NextEntry(const char** cursor, const char* end, Entry* entry)
{
    while (*cursor < end)
    {
        const char* line = *cursor;
        const char* line_end = line;
        while (line_end < end && *line_end != '\n')
        {
            ++line_end;
        }
        *cursor = line_end < end ? line_end + 1 : end;

        const char* point_end = line;
        while (point_end < line_end && *point_end != ' ')
        {
            ++point_end;
        }
        const char* position = point_end;
        Entry parsed = {line, static_cast<size_t>(point_end - line), 0, 0, 0, 0, 0, false};
        if (parsed.point_length == 0 || !ParseNumber(&position, line_end, &parsed.block_bytes) ||
            !ParseNumber(&position, line_end, &parsed.total_blocks) ||
            !ParseNumber(&position, line_end, &parsed.free_blocks) ||
            !ParseNumber(&position, line_end, &parsed.total_nodes) ||
            !ParseNumber(&position, line_end, &parsed.free_nodes))
        {
            continue;
        }
        const size_t rest = static_cast<size_t>(line_end - position);
        if (rest != 3 || position[0] != ' ' || position[1] != 'r' ||
            (position[2] != 'o' && position[2] != 'w'))
        {
            continue;
        }
        parsed.read_only = position[2] == 'o';
        *entry = parsed;
        return true;
    }
    return false;
}

bool Find(const char* text, size_t length, const char* path, Entry* found)
{
    const char* cursor = text;
    const char* const end = text + length;
    Entry entry = {};
    size_t best = 0;
    while (NextEntry(&cursor, end, &entry))
    {
        const size_t parent = ParentLength(entry, path);
        if (parent > best)
        {
            *found = entry;
            best = parent;
        }
    }
    return best != 0;
}

size_t CopyPoint(const Entry& entry, char* out, size_t capacity)
{
    const char* cursor = entry.point;
    const char* const end = entry.point + entry.point_length;
    size_t length = 0;
    while (cursor < end && length + 1 < capacity)
    {
        out[length++] = NextByte(&cursor, end);
    }
    out[length] = '\0';
    return length;
}

} // namespace FeatherOS::LibC::Fsstat

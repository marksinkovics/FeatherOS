#include "user/auth/accounts.h"

#include <string.h>

namespace FeatherOS::User::Auth
{
namespace
{

struct Field
{
    const char* text;
    size_t length;
};

bool NameCharacter(char character, bool first)
{
    if (character >= 'a' && character <= 'z')
    {
        return true;
    }
    if (character == '_')
    {
        return true;
    }
    return !first && ((character >= '0' && character <= '9') || character == '-');
}

bool Printable(const Field& field)
{
    for (size_t index = 0; index < field.length; ++index)
    {
        const auto byte = static_cast<unsigned char>(field.text[index]);
        if (byte < 0x20 || byte == 0x7f)
        {
            return false;
        }
    }
    return true;
}

bool ParseId(const Field& field, uint32_t* id)
{
    if (field.length == 0 || field.length > 10 || (field.length > 1 && field.text[0] == '0'))
    {
        return false;
    }
    uint64_t value = 0;
    for (size_t index = 0; index < field.length; ++index)
    {
        if (field.text[index] < '0' || field.text[index] > '9')
        {
            return false;
        }
        value = value * 10 + static_cast<uint64_t>(field.text[index] - '0');
    }
    if (value > MaximumId)
    {
        return false;
    }
    *id = static_cast<uint32_t>(value);
    return true;
}

// The line at *cursor without its newline; false at the end of the text. A line longer than the
// limit is reported with too_long, and its text is not usable.
bool TakeLine(const char** cursor, const char* end, size_t* line_count, Field* line, bool* too_long)
{
    if (*cursor >= end)
    {
        return false;
    }
    const char* start = *cursor;
    const char* stop = start;
    while (stop < end && *stop != '\n')
    {
        ++stop;
    }
    *cursor = stop < end ? stop + 1 : end;
    ++*line_count;
    size_t length = static_cast<size_t>(stop - start);
    if (length > 0 && start[length - 1] == '\r')
    {
        --length;
    }
    *too_long = length > MaximumLineLength;
    *line = {start, length};
    return true;
}

// Splits line at colons into exactly count fields.
bool Split(const Field& line, size_t count, Field* fields)
{
    size_t found = 0;
    const char* start = line.text;
    const char* const end = line.text + line.length;
    for (const char* at = start; at <= end; ++at)
    {
        if (at == end || *at == ':')
        {
            if (found == count)
            {
                return false;
            }
            fields[found++] = {start, static_cast<size_t>(at - start)};
            start = at + 1;
        }
    }
    return found == count;
}

bool Copy(const Field& field, char* out, size_t capacity)
{
    if (field.length > capacity || !Printable(field))
    {
        return false;
    }
    memcpy(out, field.text, field.length);
    out[field.length] = '\0';
    return true;
}

bool IsX(const Field& field)
{
    return field.length == 1 && field.text[0] == 'x';
}

template <typename Entry, typename Parse>
Next Walk(const char** cursor, const char* end, size_t* line_count, Entry* entry, Parse parse)
{
    for (;;)
    {
        if (*cursor >= end)
        {
            return Next::End;
        }
        if (*line_count >= MaximumLines)
        {
            *cursor = end;
            return Next::TooMany;
        }
        Field line = {nullptr, 0};
        bool too_long = false;
        TakeLine(cursor, end, line_count, &line, &too_long);
        if (!too_long && line.length == 0)
        {
            continue;
        }
        return !too_long && parse(line, entry) ? Next::Entry : Next::Malformed;
    }
}

bool ParsePasswdLine(const Field& line, PasswdEntry* entry)
{
    Field fields[7];
    PasswdEntry parsed = {};
    if (!Split(line, 7, fields) || !ValidName(fields[0].text, fields[0].length) ||
        !IsX(fields[1]) || !ParseId(fields[2], &parsed.uid) || !ParseId(fields[3], &parsed.gid) ||
        !Copy(fields[0], parsed.name, MaximumNameLength) ||
        !Copy(fields[4], parsed.full_name, MaximumFullNameLength) ||
        !Copy(fields[5], parsed.home, MaximumHomeLength) ||
        !Copy(fields[6], parsed.shell, MaximumShellLength))
    {
        return false;
    }
    if (parsed.home[0] != '/' || (parsed.shell[0] != '\0' && parsed.shell[0] != '/'))
    {
        return false;
    }
    *entry = parsed;
    return true;
}

bool ParseGroupLine(const Field& line, GroupEntry* entry)
{
    Field fields[4];
    GroupEntry parsed = {};
    if (!Split(line, 4, fields) || !ValidName(fields[0].text, fields[0].length) ||
        !IsX(fields[1]) || !ParseId(fields[2], &parsed.gid) ||
        !Copy(fields[0], parsed.name, MaximumNameLength) ||
        !Copy(fields[3], parsed.members, MaximumMembersLength))
    {
        return false;
    }
    const char* start = fields[3].text;
    const char* const end = start + fields[3].length;
    if (start != end)
    {
        for (const char* at = start; at <= end; ++at)
        {
            if (at == end || *at == ',')
            {
                if (!ValidName(start, static_cast<size_t>(at - start)))
                {
                    return false;
                }
                start = at + 1;
            }
        }
    }
    *entry = parsed;
    return true;
}

template <typename Entry, typename Step, typename Match>
bool Find(const char* text, size_t length, Entry* entry, Step step, Match match)
{
    const char* cursor = text;
    size_t lines = 0;
    Entry candidate;
    for (;;)
    {
        const Next result = step(&cursor, text + length, &lines, &candidate);
        if (result == Next::Entry && match(candidate))
        {
            *entry = candidate;
            return true;
        }
        if (result == Next::End || result == Next::TooMany)
        {
            return false;
        }
    }
}

} // namespace

bool ValidName(const char* name, size_t length)
{
    if (length == 0 || length > MaximumNameLength)
    {
        return false;
    }
    for (size_t index = 0; index < length; ++index)
    {
        if (!NameCharacter(name[index], index == 0))
        {
            return false;
        }
    }
    return true;
}

Next NextPasswd(const char** cursor, const char* end, size_t* line_count, PasswdEntry* entry)
{
    return Walk(cursor, end, line_count, entry, ParsePasswdLine);
}

Next NextGroup(const char** cursor, const char* end, size_t* line_count, GroupEntry* entry)
{
    return Walk(cursor, end, line_count, entry, ParseGroupLine);
}

bool FindPasswdByName(const char* text, size_t length, const char* name, PasswdEntry* entry)
{
    return Find(text, length, entry, NextPasswd,
                [name](const PasswdEntry& found) { return strcmp(found.name, name) == 0; });
}

bool FindPasswdById(const char* text, size_t length, uint32_t uid, PasswdEntry* entry)
{
    return Find(text, length, entry, NextPasswd,
                [uid](const PasswdEntry& found) { return found.uid == uid; });
}

bool FindGroupByName(const char* text, size_t length, const char* name, GroupEntry* entry)
{
    return Find(text, length, entry, NextGroup,
                [name](const GroupEntry& found) { return strcmp(found.name, name) == 0; });
}

bool FindGroupById(const char* text, size_t length, uint32_t gid, GroupEntry* entry)
{
    return Find(text, length, entry, NextGroup,
                [gid](const GroupEntry& found) { return found.gid == gid; });
}

bool HasMember(const GroupEntry& entry, const char* user)
{
    const size_t wanted = strlen(user);
    const char* start = entry.members;
    for (const char* at = start;; ++at)
    {
        if (*at == ',' || *at == '\0')
        {
            if (static_cast<size_t>(at - start) == wanted && memcmp(start, user, wanted) == 0)
            {
                return true;
            }
            if (*at == '\0')
            {
                return false;
            }
            start = at + 1;
        }
    }
}

int SplitMembers(const GroupEntry& entry, char* storage, size_t capacity, char** pointers,
                 size_t pointer_capacity)
{
    const size_t length = strlen(entry.members);
    if (length == 0)
    {
        return 0;
    }
    if (length + 1 > capacity)
    {
        return -1;
    }
    memcpy(storage, entry.members, length + 1);
    size_t count = 0;
    char* start = storage;
    for (char* at = storage;; ++at)
    {
        if (*at == ',' || *at == '\0')
        {
            if (count == pointer_capacity)
            {
                return -1;
            }
            pointers[count++] = start;
            if (*at == '\0')
            {
                return static_cast<int>(count);
            }
            *at = '\0';
            start = at + 1;
        }
    }
}

} // namespace FeatherOS::User::Auth

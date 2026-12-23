#include "tool_launcher.h"

#include <string.h>

namespace FeatherOS::User
{

namespace
{

bool IsBlank(char letter)
{
    return letter == ' ' || letter == '\t';
}

// Copies the next blank-separated word of [*cursor, end) into out; false when there is none or
// it does not fit.
bool NextWord(const char** cursor, const char* end, char* out, size_t capacity)
{
    const char* position = *cursor;
    while (position < end && IsBlank(*position))
    {
        position++;
    }
    const char* start = position;
    while (position < end && !IsBlank(*position))
    {
        position++;
    }
    *cursor = position;
    const size_t length = static_cast<size_t>(position - start);
    if (length == 0 || length >= capacity)
    {
        return false;
    }
    memcpy(out, start, length);
    out[length] = '\0';
    return true;
}

bool ParseLine(const char* line, const char* end, LauncherEntry* entry)
{
    const char* cursor = line;
    char pages[16];
    if (!NextWord(&cursor, end, entry->name, sizeof(entry->name)) || entry->name[0] == '#' ||
        !NextWord(&cursor, end, pages, sizeof(pages)) ||
        !NextWord(&cursor, end, entry->program, sizeof(entry->program)))
    {
        return false;
    }
    unsigned long value = 0;
    for (const char* digit = pages; *digit != '\0'; digit++)
    {
        if (*digit < '0' || *digit > '9')
        {
            return false;
        }
        value = value * 10 + static_cast<unsigned long>(*digit - '0');
    }
    while (cursor < end && IsBlank(*cursor))
    {
        cursor++;
    }
    if (value == 0 || cursor < end)
    {
        return false;
    }
    entry->pages = value;
    return true;
}

} // namespace

size_t ParseLauncherConfig(const char* text, LauncherEntry* entries, size_t capacity)
{
    size_t count = 0;
    const char* line = text;
    while (*line != '\0' && count < capacity)
    {
        const char* end = line;
        while (*end != '\0' && *end != '\n')
        {
            end++;
        }
        if (ParseLine(line, end, &entries[count]))
        {
            count++;
        }
        line = *end == '\n' ? end + 1 : end;
    }
    return count;
}

const LauncherEntry* FindLauncherEntry(const LauncherEntry* entries, size_t count, const char* name)
{
    for (size_t index = 0; index < count; index++)
    {
        if (strcmp(entries[index].name, name) == 0)
        {
            return &entries[index];
        }
    }
    return nullptr;
}

const char* LauncherBaseName(const char* path)
{
    const char* slash = strrchr(path, '/');
    return slash == nullptr ? path : slash + 1;
}

} // namespace FeatherOS::User

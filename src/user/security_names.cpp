#include "security_names.h"

#include "syscall_abi.h"

namespace FeatherOS::User
{
namespace
{

// In bit order.
constexpr const char* RightNames[] = {
    "identity", "elevate", "signal", "mount",   "net-admin", "net-client", "net-server",
    "time",     "power",   "seat",   "service", "ipc",       "sound",      "pages",
};
static_assert(sizeof(RightNames) / sizeof(RightNames[0]) == RightCount);

bool Is(const char* text, uint64_t length, const char* word)
{
    uint64_t index = 0;
    while (index < length && word[index] != '\0' && text[index] == word[index])
    {
        ++index;
    }
    return index == length && word[index] == '\0';
}

} // namespace

const char* RightName(uint64_t bit)
{
    return bit < RightCount ? RightNames[bit] : nullptr;
}

bool ParseRights(const char* text, uint64_t length, uint64_t* rights)
{
    if (Is(text, length, "all"))
    {
        *rights = RightsAll;
        return true;
    }
    if (Is(text, length, "none"))
    {
        *rights = 0;
        return true;
    }
    uint64_t mask = 0;
    uint64_t start = 0;
    for (uint64_t end = 0; end <= length; ++end)
    {
        if (end != length && text[end] != ',')
        {
            continue;
        }
        uint64_t bit = 0;
        while (bit < RightCount && !Is(text + start, end - start, RightNames[bit]))
        {
            ++bit;
        }
        if (bit == RightCount)
        {
            return false;
        }
        mask |= 1ULL << bit;
        start = end + 1;
    }
    *rights = mask;
    return true;
}

namespace
{

// The grammar of ValidView; with out set, also copies each path into it.
bool ReadView(const char* text, uint64_t length, ViewText* out)
{
    if (out != nullptr)
    {
        out->count = 0;
        if (length >= MaximumViewTextLength)
        {
            return false;
        }
    }
    if (length == 0)
    {
        return true;
    }
    uint64_t entries = 0;
    uint64_t start = 0;
    uint64_t used = 0;
    for (uint64_t end = 0; end <= length; ++end)
    {
        if (end != length && text[end] != ',')
        {
            continue;
        }
        const char* entry = text + start;
        const uint64_t size = end - start;
        start = end + 1;
        uint64_t colon = size;
        for (uint64_t at = 0; at < size; ++at)
        {
            if (entry[at] == ':')
            {
                colon = at;
            }
            if (at + 1 < size && entry[at] == '.' && entry[at + 1] == '.')
            {
                return false;
            }
        }
        if (++entries > MaximumViewEntries || colon == size || size == 0 || entry[0] != '/')
        {
            return false;
        }
        const uint64_t letters = size - colon - 1;
        if (letters == 0 || letters > 3)
        {
            return false;
        }
        uint32_t seen = 0;
        for (uint64_t at = colon + 1; at < size; ++at)
        {
            const uint32_t bit = entry[at] == 'r'   ? ViewRead
                                 : entry[at] == 'w' ? ViewWrite
                                 : entry[at] == 'x' ? ViewExecute
                                                    : 0;
            if (bit == 0 || (seen & bit) != 0)
            {
                return false;
            }
            seen |= bit;
        }
        if (out != nullptr)
        {
            char* path = out->text + used;
            for (uint64_t at = 0; at < colon; ++at)
            {
                path[at] = entry[at];
            }
            path[colon] = '\0';
            used += colon + 1;
            out->entries[out->count++] = {path, seen};
        }
    }
    return true;
}

} // namespace

bool ValidView(const char* text, uint64_t length)
{
    return ReadView(text, length, nullptr);
}

bool ParseView(const char* text, uint64_t length, ViewText* out)
{
    if (out == nullptr)
    {
        return false;
    }
    const bool valid = ReadView(text, length, out);
    out->count = valid ? out->count : 0;
    return valid;
}

} // namespace FeatherOS::User

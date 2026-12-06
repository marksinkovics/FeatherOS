#include "security_names.h"

#include "syscall_abi.h"

namespace FeatherOS::User
{
namespace
{

// In bit order.
constexpr const char* RightNames[] = {
    "identity",   "elevate", "signal", "mount", "net-admin", "net-client",
    "net-server", "time",    "power",  "seat",  "service",   "ipc",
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

} // namespace FeatherOS::User

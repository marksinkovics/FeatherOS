#include "user/auth/attempts.h"

namespace FeatherOS::User::Auth
{

uint32_t DelayBefore(uint32_t wrong)
{
    if (wrong == 0)
    {
        return 0;
    }
    uint32_t delay = FirstDelaySeconds;
    for (uint32_t step = 1; step < wrong && delay < MaximumDelaySeconds; ++step)
    {
        delay *= 2;
    }
    return delay < MaximumDelaySeconds ? delay : MaximumDelaySeconds;
}

uint32_t ParseCount(const char* text, size_t length, bool* valid)
{
    if (length > 0 && text[length - 1] == '\n')
    {
        --length;
    }
    uint64_t count = 0;
    bool good = length > 0 && length <= 10;
    for (size_t index = 0; good && index < length; ++index)
    {
        good = text[index] >= '0' && text[index] <= '9';
        count = count * 10 + static_cast<uint64_t>(text[index] - '0');
    }
    if (valid != nullptr)
    {
        *valid = good;
    }
    if (!good)
    {
        return 0;
    }
    return count > 0xffffffffull ? 0xffffffffu : static_cast<uint32_t>(count);
}

size_t FormatCount(uint32_t count, char out[CountTextSize])
{
    char digits[CountTextSize];
    size_t used = 0;
    do
    {
        digits[used++] = static_cast<char>('0' + count % 10);
        count /= 10;
    } while (count > 0);
    size_t length = 0;
    while (used > 0)
    {
        out[length++] = digits[--used];
    }
    out[length++] = '\n';
    return length;
}

uint32_t CountedBeforeCheck(uint32_t stored)
{
    return stored == 0xffffffffu ? stored : stored + 1;
}

bool IsTicketOf(const char* name, uint32_t uid)
{
    char digits[CountTextSize];
    const size_t length = FormatCount(uid, digits) - 1;
    size_t at = 0;
    for (; at < length; ++at)
    {
        if (name[at] != digits[at])
        {
            return false;
        }
    }
    if (name[at] != '.')
    {
        return false;
    }
    ++at;
    if (name[at] < '1' || name[at] > '9')
    {
        return false;
    }
    size_t session_digits = 0;
    for (; name[at] != '\0'; ++at, ++session_digits)
    {
        if (name[at] < '0' || name[at] > '9')
        {
            return false;
        }
    }
    return session_digits <= 20;
}

} // namespace FeatherOS::User::Auth

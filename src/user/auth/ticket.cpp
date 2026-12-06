#include "user/auth/ticket.h"

namespace FeatherOS::User::Auth
{

namespace
{

// A decimal number up to limit; *cursor ends at the first byte that is not a digit.
bool Number(const char** cursor, const char* end, uint64_t limit, uint64_t* value)
{
    const char* start = *cursor;
    *value = 0;
    for (; *cursor != end && **cursor >= '0' && **cursor <= '9'; ++*cursor)
    {
        const uint64_t digit = static_cast<uint64_t>(**cursor - '0');
        if (*value > (limit - digit) / 10)
        {
            return false;
        }
        *value = *value * 10 + digit;
    }
    return *cursor != start;
}

} // namespace

size_t FormatTicket(uint64_t milliseconds, char out[TicketTextSize])
{
    char digits[TicketTextSize];
    size_t count = 0;
    do
    {
        digits[count++] = static_cast<char>('0' + milliseconds % 10);
        milliseconds /= 10;
    } while (milliseconds != 0);
    size_t length = 0;
    while (count != 0)
    {
        out[length++] = digits[--count];
    }
    out[length++] = '\n';
    out[length] = '\0';
    return length;
}

bool TicketValid(const char* text, size_t length, uint64_t now)
{
    const char* cursor = text;
    const char* end = text + length;
    uint64_t given = 0;
    if (!Number(&cursor, end, UINT64_MAX, &given) || end - cursor != 1 || *cursor != '\n')
    {
        return false;
    }
    return given <= now && now - given < TicketLifetimeMilliseconds;
}

bool ParseTicketName(const char* name, uint32_t* uid, uint64_t* session)
{
    const char* end = name;
    while (*end != '\0')
    {
        ++end;
    }
    const char* cursor = name;
    uint64_t user = 0;
    const bool user_leads_with_zero = end - cursor > 1 && cursor[0] == '0' && cursor[1] != '.';
    if (user_leads_with_zero || !Number(&cursor, end, UINT32_MAX, &user) || cursor == end ||
        *cursor != '.')
    {
        return false;
    }
    ++cursor;
    if (cursor == end || *cursor == '0' || !Number(&cursor, end, INT32_MAX, session) ||
        cursor != end)
    {
        return false;
    }
    *uid = static_cast<uint32_t>(user);
    return true;
}

} // namespace FeatherOS::User::Auth

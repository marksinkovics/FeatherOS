#include "user/auth/shadow.h"

#include "user/auth/sha256.h"

#include <string.h>

namespace FeatherOS::User::Auth
{
namespace
{

constexpr char Prefix[] = "$fp1$";
constexpr size_t PrefixLength = sizeof(Prefix) - 1;
constexpr char HexDigits[] = "0123456789abcdef";

struct Parts
{
    uint32_t iterations;
    uint8_t salt[SaltSize];
    uint8_t hash[HashSize];
};

int HexValue(char character)
{
    if (character >= '0' && character <= '9')
    {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f')
    {
        return character - 'a' + 10;
    }
    return -1;
}

bool DecodeHex(const char* text, size_t digits, uint8_t* out)
{
    for (size_t index = 0; index < digits; index += 2)
    {
        const int high = HexValue(text[index]);
        const int low = HexValue(text[index + 1]);
        if (high < 0 || low < 0)
        {
            return false;
        }
        out[index / 2] = static_cast<uint8_t>(high << 4 | low);
    }
    return true;
}

bool ParseHash(const char* text, Parts* parts)
{
    if (strncmp(text, Prefix, PrefixLength) != 0)
    {
        return false;
    }
    const char* cursor = text + PrefixLength;
    uint64_t iterations = 0;
    size_t digits = 0;
    while (cursor[digits] >= '0' && cursor[digits] <= '9')
    {
        iterations = iterations * 10 + static_cast<uint64_t>(cursor[digits] - '0');
        if (++digits > 7)
        {
            return false;
        }
    }
    if (digits == 0 || (digits > 1 && cursor[0] == '0') || iterations == 0 ||
        iterations > MaximumIterations || cursor[digits] != '$')
    {
        return false;
    }
    cursor += digits + 1;
    if (strlen(cursor) != 2 * SaltSize + 1 + 2 * HashSize || cursor[2 * SaltSize] != '$')
    {
        return false;
    }
    Parts parsed = {};
    parsed.iterations = static_cast<uint32_t>(iterations);
    if (!DecodeHex(cursor, 2 * SaltSize, parsed.salt) ||
        !DecodeHex(cursor + 2 * SaltSize + 1, 2 * HashSize, parsed.hash))
    {
        return false;
    }
    *parts = parsed;
    return true;
}

bool ParseShadowLine(const char* start, size_t length, ShadowEntry* entry)
{
    const char* colon = static_cast<const char*>(memchr(start, ':', length));
    if (colon == nullptr)
    {
        return false;
    }
    const auto name_length = static_cast<size_t>(colon - start);
    const size_t hash_length = length - name_length - 1;
    if (!ValidName(start, name_length) || hash_length > MaximumHashTextLength ||
        memchr(colon + 1, ':', hash_length) != nullptr)
    {
        return false;
    }
    ShadowEntry parsed = {};
    memcpy(parsed.name, start, name_length);
    memcpy(parsed.hash, colon + 1, hash_length);
    Parts ignored;
    if (parsed.hash[0] != '\0' && strcmp(parsed.hash, "*") != 0 &&
        !ParseHash(parsed.hash, &ignored))
    {
        return false;
    }
    *entry = parsed;
    return true;
}

} // namespace

Next NextShadow(const char** cursor, const char* end, size_t* line_count, ShadowEntry* entry)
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
        const char* start = *cursor;
        const char* stop = start;
        while (stop < end && *stop != '\n')
        {
            ++stop;
        }
        *cursor = stop < end ? stop + 1 : end;
        ++*line_count;
        auto length = static_cast<size_t>(stop - start);
        if (length > 0 && start[length - 1] == '\r')
        {
            --length;
        }
        if (length == 0)
        {
            continue;
        }
        return length <= MaximumLineLength && ParseShadowLine(start, length, entry)
                   ? Next::Entry
                   : Next::Malformed;
    }
}

bool FindShadowByName(const char* text, size_t length, const char* name, ShadowEntry* entry)
{
    const char* cursor = text;
    size_t lines = 0;
    ShadowEntry candidate;
    for (;;)
    {
        const Next result = NextShadow(&cursor, text + length, &lines, &candidate);
        if (result == Next::Entry && strcmp(candidate.name, name) == 0)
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

Replace ReplaceShadowHash(const char* text, size_t length, const char* name, const char* hash,
                          char* out, size_t capacity, size_t* out_length)
{
    const char* cursor = text;
    const char* const end = text + length;
    size_t lines = 0;
    size_t used = 0;
    bool replaced = false;
    const size_t name_length = strlen(name);
    const size_t hash_length = strlen(hash);
    while (cursor < end)
    {
        if (lines >= MaximumLines)
        {
            return Replace::Malformed;
        }
        ++lines;
        const char* stop = cursor;
        while (stop < end && *stop != '\n')
        {
            ++stop;
        }
        const char* const next = stop < end ? stop + 1 : end;
        const char* one = cursor;
        size_t counted = 0;
        ShadowEntry entry;
        const Next result = NextShadow(&one, stop, &counted, &entry);
        if (result == Next::Malformed || result == Next::TooMany)
        {
            return Replace::Malformed;
        }
        if (result == Next::Entry && !replaced && strcmp(entry.name, name) == 0)
        {
            if (used + name_length + 1 + hash_length + 1 > capacity)
            {
                return Replace::TooSmall;
            }
            for (size_t at = 0; at < name_length; ++at)
            {
                out[used++] = name[at];
            }
            out[used++] = ':';
            for (size_t at = 0; at < hash_length; ++at)
            {
                out[used++] = hash[at];
            }
            out[used++] = '\n';
            replaced = true;
        }
        else
        {
            const auto span = static_cast<size_t>(stop - cursor);
            if (used + span + 1 > capacity)
            {
                return Replace::TooSmall;
            }
            memcpy(out + used, cursor, span);
            used += span;
            out[used++] = '\n';
        }
        cursor = next;
    }
    if (!replaced)
    {
        return Replace::NoUser;
    }
    *out_length = used;
    return Replace::Done;
}

Check CheckPassword(const char* stored, const char* password, size_t password_length)
{
    if (stored[0] == '\0')
    {
        return Check::NoPassword;
    }
    if (strcmp(stored, "*") == 0)
    {
        return Check::NoLogin;
    }
    Parts parts;
    if (!ParseHash(stored, &parts))
    {
        return Check::Malformed;
    }
    uint8_t derived[HashSize];
    if (password_length > MaximumPasswordLength ||
        !Pbkdf2HmacSha256(reinterpret_cast<const uint8_t*>(password), password_length, parts.salt,
                          SaltSize, parts.iterations, derived, HashSize))
    {
        return Check::Mismatch;
    }
    uint8_t difference = 0;
    for (size_t index = 0; index < HashSize; ++index)
    {
        difference |= static_cast<uint8_t>(derived[index] ^ parts.hash[index]);
    }
    SecureZero(derived, sizeof(derived));
    return difference == 0 ? Check::Match : Check::Mismatch;
}

bool MakeHash(const char* password, size_t password_length, const uint8_t salt[SaltSize],
              uint32_t iterations, char* out)
{
    if (iterations == 0 || iterations > MaximumIterations ||
        password_length > MaximumPasswordLength)
    {
        return false;
    }
    uint8_t derived[HashSize];
    if (!Pbkdf2HmacSha256(reinterpret_cast<const uint8_t*>(password), password_length, salt,
                          SaltSize, iterations, derived, HashSize))
    {
        return false;
    }
    char* at = out;
    memcpy(at, Prefix, PrefixLength);
    at += PrefixLength;
    char digits[8];
    size_t count = 0;
    for (uint32_t rest = iterations; rest > 0; rest /= 10)
    {
        digits[count++] = static_cast<char>('0' + rest % 10);
    }
    while (count > 0)
    {
        *at++ = digits[--count];
    }
    *at++ = '$';
    for (size_t index = 0; index < SaltSize; ++index)
    {
        *at++ = HexDigits[salt[index] >> 4];
        *at++ = HexDigits[salt[index] & 15];
    }
    *at++ = '$';
    for (size_t index = 0; index < HashSize; ++index)
    {
        *at++ = HexDigits[derived[index] >> 4];
        *at++ = HexDigits[derived[index] & 15];
    }
    *at = '\0';
    SecureZero(derived, sizeof(derived));
    return true;
}

} // namespace FeatherOS::User::Auth

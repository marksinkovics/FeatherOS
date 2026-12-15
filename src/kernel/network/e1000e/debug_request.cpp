#include "debug_request.h"

namespace FeatherOS::Network::E1000e
{
namespace
{

constexpr uint32_t MaximumWords = 5;
constexpr uint32_t WordLimit = 16;

struct Words
{
    char text[MaximumWords][WordLimit + 1] = {};
    uint32_t count = 0;
};

bool IsSpace(char character)
{
    return character == ' ' || character == '\t' || character == '\n' || character == '\r';
}

bool Split(const char* text, size_t length, Words* words)
{
    size_t index = 0;
    for (;;)
    {
        while (index < length && IsSpace(text[index]))
        {
            ++index;
        }
        if (index == length)
        {
            return words->count > 0;
        }
        if (words->count == MaximumWords)
        {
            return false;
        }
        size_t size = 0;
        while (index < length && !IsSpace(text[index]))
        {
            if (text[index] == '\0' || size == WordLimit)
            {
                return false;
            }
            words->text[words->count][size++] = text[index++];
        }
        ++words->count;
    }
}

bool Equals(const char* left, const char* right)
{
    while (*left != '\0' && *left == *right)
    {
        ++left;
        ++right;
    }
    return *left == *right;
}

int DigitValue(char character, uint32_t base)
{
    int digit = -1;
    if (character >= '0' && character <= '9')
    {
        digit = character - '0';
    }
    else if (base == 16 && character >= 'a' && character <= 'f')
    {
        digit = character - 'a' + 10;
    }
    else if (base == 16 && character >= 'A' && character <= 'F')
    {
        digit = character - 'A' + 10;
    }
    return digit;
}

bool ParseNumber(const char* text, uint32_t limit, uint32_t* value)
{
    uint32_t base = 10;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        base = 16;
        text += 2;
    }
    if (*text == '\0')
    {
        return false;
    }
    uint64_t result = 0;
    for (; *text != '\0'; ++text)
    {
        const int digit = DigitValue(*text, base);
        if (digit < 0)
        {
            return false;
        }
        result = (result * base) + static_cast<uint64_t>(digit);
        if (result > limit)
        {
            return false;
        }
    }
    *value = static_cast<uint32_t>(result);
    return true;
}

bool ParsePhy(const Words& words, uint32_t first, DebugRequest* request)
{
    const uint32_t arguments = words.count - first;
    if (arguments != 2 && arguments != 3)
    {
        return false;
    }
    uint32_t page;
    uint32_t phy_register;
    if (!ParseNumber(words.text[first], DebugPageLimit - 1, &page) ||
        !ParseNumber(words.text[first + 1], 31, &phy_register))
    {
        return false;
    }
    request->page = static_cast<uint16_t>(page);
    request->phy_register = static_cast<uint16_t>(phy_register);
    request->operation = DebugOperation::ReadPhy;
    if (arguments == 3)
    {
        request->operation = DebugOperation::WritePhy;
        return ParseNumber(words.text[first + 2], 0xFFFF, &request->value);
    }
    return true;
}

} // namespace

bool ParseDebugRequest(const char* text, size_t length, DebugRequest* request)
{
    Words words;
    if (text == nullptr || length > DebugRequestLimit || !Split(text, length, &words))
    {
        return false;
    }
    *request = {};
    const char* verb = words.text[0];
    if (Equals(verb, "stats"))
    {
        return words.count == 1;
    }
    if (Equals(verb, "reinit"))
    {
        request->operation = DebugOperation::Reinit;
        return words.count == 1;
    }
    if (Equals(verb, "mac"))
    {
        if ((words.count != 2 && words.count != 3) ||
            !ParseNumber(words.text[1], DebugRegisterLimit - 4, &request->offset) ||
            request->offset % 4 != 0)
        {
            return false;
        }
        request->operation = DebugOperation::ReadMac;
        if (words.count == 3)
        {
            request->operation = DebugOperation::WriteMac;
            return ParseNumber(words.text[2], UINT32_MAX, &request->value);
        }
        return true;
    }
    if (Equals(verb, "cfg"))
    {
        request->operation = DebugOperation::ReadConfig;
        return words.count == 2 &&
               ParseNumber(words.text[1], DebugConfigLimit - 4, &request->offset) &&
               request->offset % 4 == 0;
    }
    if (Equals(verb, "phy"))
    {
        return ParsePhy(words, 1, request);
    }
    if (Equals(verb, "phyat"))
    {
        uint32_t address;
        if (words.count < 2 || !ParseNumber(words.text[1], 2, &address) || address == 0)
        {
            return false;
        }
        request->phy_address = static_cast<uint16_t>(address);
        return ParsePhy(words, 2, request);
    }
    return false;
}

} // namespace FeatherOS::Network::E1000e

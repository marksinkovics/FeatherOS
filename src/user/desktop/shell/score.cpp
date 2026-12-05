#include "user/desktop/shell/score.h"

#include <stddef.h>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr size_t MinimumSpreadLength = 3;

char Fold(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character + ('a' - 'A'))
                                                : character;
}

bool MatchesAt(std::string_view text, size_t position, std::string_view query)
{
    if (position > text.size() || text.size() - position < query.size())
    {
        return false;
    }
    for (size_t index = 0; index < query.size(); ++index)
    {
        if (Fold(text[position + index]) != Fold(query[index]))
        {
            return false;
        }
    }
    return true;
}

bool HasWordStart(std::string_view text, std::string_view query)
{
    for (size_t position = 1; position <= text.size(); ++position)
    {
        if (text[position - 1] == ' ' && MatchesAt(text, position, query))
        {
            return true;
        }
    }
    return false;
}

bool Contains(std::string_view text, std::string_view query)
{
    for (size_t position = 0; position + query.size() <= text.size(); ++position)
    {
        if (MatchesAt(text, position, query))
        {
            return true;
        }
    }
    return false;
}

size_t CodePoints(std::string_view text)
{
    size_t count = 0;
    for (const char character : text)
    {
        if ((static_cast<unsigned char>(character) & 0xC0U) != 0x80U)
        {
            ++count;
        }
    }
    return count;
}

bool Spread(std::string_view text, std::string_view query)
{
    for (size_t start = 0; start < text.size(); ++start)
    {
        if (Fold(text[start]) != Fold(query[0]))
        {
            continue;
        }
        size_t matched = 0;
        for (size_t at = start;
             at < text.size() && at - start < query.size() * 2 && matched < query.size(); ++at)
        {
            if (Fold(text[at]) == Fold(query[matched]))
            {
                ++matched;
            }
        }
        if (matched == query.size())
        {
            return true;
        }
    }
    return false;
}

} // namespace

int QScore(std::string_view query, std::string_view text)
{
    if (text.size() == query.size() && MatchesAt(text, 0, query))
    {
        return ScoreWhole;
    }
    if (MatchesAt(text, 0, query))
    {
        return ScorePrefix;
    }
    if (HasWordStart(text, query))
    {
        return ScoreWord;
    }
    if (Contains(text, query))
    {
        return ScoreInside;
    }
    if (CodePoints(query) < MinimumSpreadLength)
    {
        return 0;
    }
    return Spread(text, query) ? ScoreSpread : 0;
}

} // namespace FeatherOS::Desktop::Shell

#include "search.h"

#include <algorithm>

namespace FeatherOS::Editor
{

namespace
{

unsigned char Fold(unsigned char byte)
{
    return byte >= 'A' && byte <= 'Z' ? static_cast<unsigned char>(byte + ('a' - 'A')) : byte;
}

bool MatchesAt(std::string_view text, size_t at, std::string_view needle,
               const SearchOptions& options)
{
    if (at + needle.size() > text.size())
    {
        return false;
    }
    for (size_t index = 0; index < needle.size(); ++index)
    {
        const unsigned char left = static_cast<unsigned char>(text[at + index]);
        const unsigned char right = static_cast<unsigned char>(needle[index]);
        if (options.match_case ? left != right : Fold(left) != Fold(right))
        {
            return false;
        }
    }
    if (options.whole_word)
    {
        if (at > 0 && IsWordByte(static_cast<unsigned char>(text[at - 1])))
        {
            return false;
        }
        const size_t end = at + needle.size();
        if (end < text.size() && IsWordByte(static_cast<unsigned char>(text[end])))
        {
            return false;
        }
    }
    return true;
}

std::optional<Match> Scan(std::string_view text, std::string_view needle, size_t first, size_t last,
                          bool forward, const SearchOptions& options)
{
    if (needle.empty() || needle.size() > text.size() || first > last)
    {
        return std::nullopt;
    }
    const size_t limit = text.size() - needle.size();
    if (forward)
    {
        for (size_t at = first; at <= last && at <= limit; ++at)
        {
            if (MatchesAt(text, at, needle, options))
            {
                return Match{at, needle.size()};
            }
        }
        return std::nullopt;
    }
    size_t at = std::min(last, limit);
    for (;;)
    {
        if (at < first)
        {
            return std::nullopt;
        }
        if (MatchesAt(text, at, needle, options))
        {
            return Match{at, needle.size()};
        }
        if (at == 0)
        {
            return std::nullopt;
        }
        --at;
    }
}

} // namespace

bool IsWordByte(unsigned char byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= '0' && byte <= '9') || byte == '_' || byte >= 0x80;
}

std::optional<Match> FindNext(std::string_view text, std::string_view needle, size_t from,
                              bool forward, bool wrap, const SearchOptions& options)
{
    if (options.regex || needle.empty())
    {
        return std::nullopt;
    }
    from = std::min(from, text.size());
    if (forward)
    {
        if (auto found = Scan(text, needle, from, text.size(), true, options))
        {
            return found;
        }
        return wrap ? Scan(text, needle, 0, text.size(), true, options) : std::nullopt;
    }
    // A backward match ends at or before `from`, so it starts at or before from - length.
    if (from >= needle.size())
    {
        if (auto found = Scan(text, needle, 0, from - needle.size(), false, options))
        {
            return found;
        }
    }
    return wrap ? Scan(text, needle, 0, text.size(), false, options) : std::nullopt;
}

std::vector<Match> FindAll(std::string_view text, std::string_view needle,
                           const SearchOptions& options, size_t limit)
{
    std::vector<Match> all;
    if (options.regex || needle.empty())
    {
        return all;
    }
    size_t from = 0;
    while (all.size() < limit)
    {
        const auto found = Scan(text, needle, from, text.size(), true, options);
        if (!found)
        {
            break;
        }
        all.push_back(*found);
        from = found->offset + found->length;
    }
    return all;
}

size_t ReplaceAll(Document& document, std::string_view needle, std::string_view replacement,
                  const SearchOptions& options)
{
    const std::string text = document.Text();
    const std::vector<Match> all = FindAll(text, needle, options, text.size() + 1);
    if (all.empty())
    {
        return 0;
    }
    document.BeginGroup();
    for (size_t index = all.size(); index-- > 0;)
    {
        document.Replace(all[index].offset, all[index].length, replacement);
    }
    document.EndGroup();
    return all.size();
}

} // namespace FeatherOS::Editor

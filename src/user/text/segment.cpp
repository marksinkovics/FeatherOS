#include "segment.h"

#include "utf8.h"

#include <algorithm>
#include <iterator>

namespace FeatherOS::Text
{

namespace
{

enum class Kind : uint8_t
{
    Space,
    Newline,
    Word,
    Mark,
};

struct Range
{
    char32_t first;
    char32_t last;
};

constexpr Range SpaceRanges[] = {
    {0x00A0, 0x00A0}, {0x1680, 0x1680}, {0x2000, 0x200A}, {0x2028, 0x2029},
    {0x202F, 0x202F}, {0x205F, 0x205F}, {0x3000, 0x3000},
};

// Punctuation and symbols outside ASCII; every other non-ASCII code point counts as a letter,
// since there is no Unicode table to tell.
constexpr Range MarkRanges[] = {
    {0x00A1, 0x00A9}, {0x00AB, 0x00B4}, {0x00B6, 0x00B9}, {0x00BB, 0x00BF}, {0x00D7, 0x00D7},
    {0x00F7, 0x00F7}, {0x2010, 0x2027}, {0x2030, 0x205E}, {0x2190, 0x2BFF}, {0x3001, 0x303F},
    {0xFF01, 0xFF0F}, {0xFF1A, 0xFF20}, {0xFF5B, 0xFF65}, {0xFFFD, 0xFFFD}, {0x1F000, 0x1FAFF},
};

template <size_t Count> bool InRanges(const Range (&ranges)[Count], char32_t code_point)
{
    return std::any_of(std::begin(ranges), std::end(ranges), [code_point](const Range& range)
                       { return code_point >= range.first && code_point <= range.last; });
}

Kind KindOf(char32_t code_point)
{
    if (code_point == '\n')
    {
        return Kind::Newline;
    }
    if (code_point < 0x80)
    {
        if (code_point == ' ' || code_point == '\t')
        {
            return Kind::Space;
        }
        const bool word = (code_point >= '0' && code_point <= '9') ||
                          (code_point >= 'A' && code_point <= 'Z') ||
                          (code_point >= 'a' && code_point <= 'z') || code_point == '_';
        return word ? Kind::Word : Kind::Mark;
    }
    if (InRanges(SpaceRanges, code_point))
    {
        return Kind::Space;
    }
    return InRanges(MarkRanges, code_point) ? Kind::Mark : Kind::Word;
}

bool IsBlank(Kind kind)
{
    return kind == Kind::Space || kind == Kind::Newline;
}

bool IsContinuation(char byte)
{
    return (static_cast<uint8_t>(byte) & 0xC0) == 0x80;
}

Kind KindAt(std::string_view text, size_t offset)
{
    size_t used = 0;
    return KindOf(DecodeNext(text.data() + offset, text.size() - offset, &used));
}

} // namespace

// A byte that is not a continuation byte always starts a unit, and a unit is at most four bytes, so
// the unit that holds `offset` starts at the nearest such byte within three bytes before it, or at
// the byte itself when it follows a longer run of continuation bytes (each of those stands alone).
size_t ClusterStart(std::string_view text, size_t offset)
{
    if (offset >= text.size())
    {
        return text.size();
    }
    size_t anchor = offset;
    const size_t floor = offset >= 3 ? offset - 3 : 0;
    while (anchor > floor && IsContinuation(text[anchor]))
    {
        --anchor;
    }
    if (IsContinuation(text[anchor]) && anchor != 0)
    {
        return offset;
    }
    size_t start = anchor;
    for (;;)
    {
        size_t used = 0;
        DecodeNext(text.data() + start, text.size() - start, &used);
        if (start + used > offset)
        {
            return start;
        }
        start += used;
    }
}

size_t NextCluster(std::string_view text, size_t offset)
{
    if (offset >= text.size())
    {
        return text.size();
    }
    const size_t start = ClusterStart(text, offset);
    size_t used = 0;
    DecodeNext(text.data() + start, text.size() - start, &used);
    return start + used;
}

size_t PreviousCluster(std::string_view text, size_t offset)
{
    if (offset == 0)
    {
        return 0;
    }
    return ClusterStart(text, std::min(offset, text.size()) - 1);
}

size_t NextWord(std::string_view text, size_t offset)
{
    offset = std::min(offset, text.size());
    while (offset < text.size() && IsBlank(KindAt(text, offset)))
    {
        offset = NextCluster(text, offset);
    }
    if (offset == text.size())
    {
        return offset;
    }
    const Kind kind = KindAt(text, offset);
    while (offset < text.size() && KindAt(text, offset) == kind)
    {
        offset = NextCluster(text, offset);
    }
    return offset;
}

size_t PreviousWord(std::string_view text, size_t offset)
{
    offset = std::min(offset, text.size());
    while (offset > 0)
    {
        const size_t before = PreviousCluster(text, offset);
        if (!IsBlank(KindAt(text, before)))
        {
            break;
        }
        offset = before;
    }
    if (offset == 0)
    {
        return 0;
    }
    const Kind kind = KindAt(text, PreviousCluster(text, offset));
    while (offset > 0)
    {
        const size_t before = PreviousCluster(text, offset);
        if (KindAt(text, before) != kind)
        {
            break;
        }
        offset = before;
    }
    return offset;
}

void WordAt(std::string_view text, size_t offset, size_t* begin, size_t* end)
{
    if (text.empty())
    {
        *begin = 0;
        *end = 0;
        return;
    }
    offset = ClusterStart(text, offset);
    size_t from = offset == text.size() ? PreviousCluster(text, offset) : offset;
    const Kind kind = KindAt(text, from);
    size_t to = NextCluster(text, from);
    if (kind != Kind::Newline)
    {
        while (from > 0)
        {
            const size_t before = PreviousCluster(text, from);
            if (KindAt(text, before) != kind)
            {
                break;
            }
            from = before;
        }
        while (to < text.size() && KindAt(text, to) == kind)
        {
            to = NextCluster(text, to);
        }
    }
    *begin = from;
    *end = to;
}

} // namespace FeatherOS::Text

#include "user/vt/selection.h"

#include <algorithm>

#include "user/text/utf8.h"

namespace FeatherOS::Vt
{

namespace
{

enum class CharacterClass : uint8_t
{
    Blank,
    Word,
    Other,
};

CharacterClass ClassOf(const Cell* cells, uint32_t length, uint32_t column)
{
    if (cells == nullptr || column >= length)
    {
        return CharacterClass::Blank;
    }
    const Cell code = cells[column] & CodePointMask;
    if (code == 0 || code == ' ')
    {
        return CharacterClass::Blank;
    }
    const bool word = (code >= '0' && code <= '9') || (code >= 'a' && code <= 'z') ||
                      (code >= 'A' && code <= 'Z') || code == '_' || code >= 0x80;
    return word ? CharacterClass::Word : CharacterClass::Other;
}

} // namespace

bool operator<(const Position& left, const Position& right)
{
    return left.line != right.line ? left.line < right.line : left.column < right.column;
}

Selection::Range Selection::Expand(Position at, Unit unit, const LineSource& source)
{
    if (unit == Unit::Cell)
    {
        return {at, at};
    }
    if (unit == Unit::Row)
    {
        return {{at.line, 0}, {at.line, AnyColumn}};
    }
    uint32_t length = 0;
    const Cell* cells = source.Cells(at.line, &length);
    const CharacterClass kind = ClassOf(cells, length, at.column);
    uint32_t begin = std::min(at.column, length);
    uint32_t end = AnyColumn;
    if (at.column < length)
    {
        begin = at.column;
        end = at.column;
        while (end + 1 < length && ClassOf(cells, length, end + 1) == kind)
        {
            ++end;
        }
        if (kind == CharacterClass::Blank && end + 1 >= length)
        {
            end = AnyColumn;
        }
    }
    while (begin > 0 && ClassOf(cells, length, begin - 1) == kind)
    {
        --begin;
    }
    return {{at.line, begin}, {at.line, end}};
}

void Selection::Start(Position at, Unit unit, const LineSource& source)
{
    m_unit = unit;
    m_active = true;
    m_anchor = Expand(at, unit, source);
    m_range = m_anchor;
    m_empty = unit == Unit::Cell;
}

void Selection::Extend(Position to, const LineSource& source)
{
    if (!m_active)
    {
        return;
    }
    const Range reached = Expand(to, m_unit, source);
    m_range.begin = reached.begin < m_anchor.begin ? reached.begin : m_anchor.begin;
    m_range.end = m_anchor.end < reached.end ? reached.end : m_anchor.end;
    m_empty = m_unit == Unit::Cell && m_range.begin == m_range.end;
}

void Selection::SelectAll(const LineSource& source)
{
    uint64_t last = source.EndLine();
    while (last > source.FirstLine())
    {
        uint32_t length = 0;
        source.Cells(last - 1, &length);
        if (length > 0)
        {
            break;
        }
        --last;
    }
    if (last == source.FirstLine())
    {
        Clear();
        return;
    }
    m_unit = Unit::Row;
    m_active = false;
    m_empty = false;
    m_range = {{source.FirstLine(), 0}, {last - 1, AnyColumn}};
}

void Selection::Clear()
{
    m_active = false;
    m_empty = true;
}

void Selection::Dropped(uint64_t first)
{
    if (m_empty && !m_active)
    {
        return;
    }
    if (m_range.end.line < first)
    {
        Clear();
        return;
    }
    if (m_range.begin.line < first)
    {
        m_range.begin = {first, 0};
    }
    if (m_anchor.begin.line < first)
    {
        m_anchor.begin = {first, 0};
    }
    if (m_anchor.end.line < first)
    {
        m_anchor.end = {first, 0};
    }
}

bool Selection::Empty() const
{
    return m_empty;
}

Position Selection::Begin() const
{
    return m_range.begin;
}

Position Selection::End() const
{
    return m_range.end;
}

bool Selection::Contains(uint64_t line, uint32_t column) const
{
    if (m_empty)
    {
        return false;
    }
    const Position at{line, column};
    return !(at < m_range.begin) && !(m_range.end < at);
}

std::string Selection::Text(const LineSource& source) const
{
    std::string text;
    if (m_empty)
    {
        return text;
    }
    const uint64_t first = std::max(m_range.begin.line, source.FirstLine());
    const uint64_t last = std::min(m_range.end.line + 1, source.EndLine());
    for (uint64_t line = first; line < last; ++line)
    {
        uint32_t length = 0;
        const Cell* cells = source.Cells(line, &length);
        const uint32_t from = line == m_range.begin.line ? m_range.begin.column : 0;
        const uint32_t stop = line == m_range.end.line && m_range.end.column < length
                                  ? m_range.end.column + 1
                                  : length;
        std::string row;
        uint32_t blanks = 0;
        for (uint32_t column = from; column < stop; ++column)
        {
            const Cell code = cells[column] & CodePointMask;
            if (code == 0 || code == ' ')
            {
                ++blanks;
                continue;
            }
            row.append(blanks, ' ');
            blanks = 0;
            char bytes[4];
            const size_t size = ::FeatherOS::Text::EncodeUtf8(code, bytes);
            row.append(bytes, size);
        }
        if (line != first)
        {
            text += '\n';
        }
        text += row;
    }
    return text;
}

} // namespace FeatherOS::Vt

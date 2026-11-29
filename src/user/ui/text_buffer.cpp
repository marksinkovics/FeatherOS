#include "text_buffer.h"

#include "../text/utf8.h"

#include <algorithm>
#include <iterator>

namespace FeatherOS::UI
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

size_t Encode(char32_t code_point, char (&out)[4])
{
    if (code_point < 0x80)
    {
        out[0] = static_cast<char>(code_point);
        return 1;
    }
    if (code_point < 0x800)
    {
        out[0] = static_cast<char>(0xC0 | (code_point >> 6));
        out[1] = static_cast<char>(0x80 | (code_point & 0x3F));
        return 2;
    }
    if (code_point < 0x10000)
    {
        out[0] = static_cast<char>(0xE0 | (code_point >> 12));
        out[1] = static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        out[2] = static_cast<char>(0x80 | (code_point & 0x3F));
        return 3;
    }
    out[0] = static_cast<char>(0xF0 | (code_point >> 18));
    out[1] = static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
    out[2] = static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
    out[3] = static_cast<char>(0x80 | (code_point & 0x3F));
    return 4;
}

constexpr std::string_view ReplacementBytes = "\xEF\xBF\xBD";

// False once a newline has ended a field's text.
bool Append(std::string& out, const Text::Utf8Unit& unit, bool multiline)
{
    if (!unit.valid)
    {
        out.append(ReplacementBytes);
        return true;
    }
    if (unit.length == 1)
    {
        const char byte = static_cast<char>(unit.bytes[0]);
        if (byte == '\n')
        {
            if (!multiline)
            {
                return false;
            }
        }
        else if (unit.bytes[0] < 0x20 || unit.bytes[0] == 0x7F)
        {
            return true;
        }
    }
    out.append(reinterpret_cast<const char*>(unit.bytes), unit.length);
    return true;
}

} // namespace

TextBuffer::TextBuffer(size_t limit, bool multiline)
    : m_limit(limit), m_multiline(multiline), m_caret(0), m_anchor(0), m_steps(0)
{
}

const std::string& TextBuffer::Text() const
{
    return m_text;
}

size_t TextBuffer::Size() const
{
    return m_text.size();
}

size_t TextBuffer::Limit() const
{
    return m_limit;
}

bool TextBuffer::Multiline() const
{
    return m_multiline;
}

size_t TextBuffer::Caret() const
{
    return m_caret;
}

size_t TextBuffer::Anchor() const
{
    return m_anchor;
}

bool TextBuffer::HasSelection() const
{
    return m_caret != m_anchor;
}

size_t TextBuffer::SelectionBegin() const
{
    return std::min(m_caret, m_anchor);
}

size_t TextBuffer::SelectionEnd() const
{
    return std::max(m_caret, m_anchor);
}

std::string_view TextBuffer::Selected() const
{
    return std::string_view(m_text).substr(SelectionBegin(), SelectionEnd() - SelectionBegin());
}

uint64_t TextBuffer::Steps() const
{
    return m_steps;
}

const TextBuffer::Edit& TextBuffer::LastEdit() const
{
    return m_edit;
}

std::string TextBuffer::Sanitize(std::string_view text, bool multiline, size_t stop_after)
{
    std::string out;
    out.reserve(std::min(text.size(), stop_after));
    Text::Utf8Units units;
    Text::Utf8Unit found[Text::Utf8Units::MaximumUnits];
    for (const char byte : text)
    {
        const size_t count = units.Push(static_cast<uint8_t>(byte), found);
        for (size_t index = 0; index < count; ++index)
        {
            if (!Append(out, found[index], multiline))
            {
                return out;
            }
        }
        if (out.size() > stop_after)
        {
            return out;
        }
    }
    if (units.Finish(found) == 1)
    {
        Append(out, found[0], multiline);
    }
    return out;
}

bool TextBuffer::Replace(size_t begin, size_t end, std::string_view piece)
{
    if (m_text.size() - (end - begin) + piece.size() > m_limit)
    {
        return false;
    }
    m_text.replace(begin, end - begin, piece);
    m_edit = {begin, end - begin, piece.size()};
    m_caret = begin + piece.size();
    m_anchor = m_caret;
    return true;
}

bool TextBuffer::EraseRange(size_t begin, size_t end)
{
    if (begin >= end)
    {
        return false;
    }
    m_text.erase(begin, end - begin);
    m_edit = {begin, end - begin, 0};
    m_caret = begin;
    m_anchor = begin;
    return true;
}

bool TextBuffer::SetText(std::string_view text)
{
    const std::string clean = Sanitize(text, m_multiline, m_limit);
    if (clean.size() > m_limit)
    {
        return false;
    }
    m_edit = {0, m_text.size(), clean.size()};
    m_text = clean;
    m_caret = m_text.size();
    m_anchor = m_caret;
    return true;
}

bool TextBuffer::Insert(char32_t code_point)
{
    const bool surrogate = code_point >= 0xD800 && code_point <= 0xDFFF;
    const bool control = code_point < 0x20 || code_point == 0x7F;
    if (surrogate || code_point > 0x10FFFF || (control && !(code_point == '\n' && m_multiline)))
    {
        return false;
    }
    char bytes[4];
    const size_t length = Encode(code_point, bytes);
    return Replace(SelectionBegin(), SelectionEnd(), std::string_view(bytes, length));
}

bool TextBuffer::Paste(std::string_view text)
{
    const std::string clean = Sanitize(text, m_multiline, m_limit);
    if (clean.empty())
    {
        return false;
    }
    return Replace(SelectionBegin(), SelectionEnd(), clean);
}

bool TextBuffer::DeleteSelection()
{
    return EraseRange(SelectionBegin(), SelectionEnd());
}

bool TextBuffer::Backspace()
{
    if (HasSelection())
    {
        return DeleteSelection();
    }
    return EraseRange(PreviousBoundary(m_caret), m_caret);
}

bool TextBuffer::Delete()
{
    if (HasSelection())
    {
        return DeleteSelection();
    }
    return EraseRange(m_caret, NextBoundary(m_caret));
}

bool TextBuffer::BackspaceWord()
{
    if (HasSelection())
    {
        return DeleteSelection();
    }
    return EraseRange(WordLeft(m_caret), m_caret);
}

bool TextBuffer::DeleteWord()
{
    if (HasSelection())
    {
        return DeleteSelection();
    }
    return EraseRange(m_caret, WordRight(m_caret));
}

void TextBuffer::Move(size_t offset, bool extend)
{
    m_caret = offset;
    if (!extend)
    {
        m_anchor = offset;
    }
}

void TextBuffer::MoveLeft(bool extend)
{
    if (!extend && HasSelection())
    {
        Move(SelectionBegin(), false);
        return;
    }
    Move(PreviousBoundary(m_caret), extend);
}

void TextBuffer::MoveRight(bool extend)
{
    if (!extend && HasSelection())
    {
        Move(SelectionEnd(), false);
        return;
    }
    Move(NextBoundary(m_caret), extend);
}

void TextBuffer::MoveWordLeft(bool extend)
{
    Move(WordLeft(m_caret), extend);
}

void TextBuffer::MoveWordRight(bool extend)
{
    Move(WordRight(m_caret), extend);
}

void TextBuffer::MoveHome(bool extend)
{
    Move(LineStart(m_caret), extend);
}

void TextBuffer::MoveEnd(bool extend)
{
    Move(LineEnd(m_caret), extend);
}

void TextBuffer::MoveToStart(bool extend)
{
    Move(0, extend);
}

void TextBuffer::MoveToEnd(bool extend)
{
    Move(m_text.size(), extend);
}

void TextBuffer::MoveTo(size_t offset, bool extend)
{
    offset = std::min(offset, m_text.size());
    while (offset > 0 && offset < m_text.size() && IsContinuation(m_text[offset]))
    {
        --offset;
        ++m_steps;
    }
    Move(offset, extend);
}

void TextBuffer::SelectAll()
{
    m_anchor = 0;
    m_caret = m_text.size();
}

size_t TextBuffer::PreviousBoundary(size_t offset) const
{
    offset = std::min(offset, m_text.size());
    if (offset == 0)
    {
        return 0;
    }
    --offset;
    while (offset > 0 && IsContinuation(m_text[offset]))
    {
        --offset;
        ++m_steps;
    }
    return offset;
}

size_t TextBuffer::NextBoundary(size_t offset) const
{
    if (offset >= m_text.size())
    {
        return m_text.size();
    }
    ++offset;
    while (offset < m_text.size() && IsContinuation(m_text[offset]))
    {
        ++offset;
        ++m_steps;
    }
    return offset;
}

char32_t TextBuffer::CodePointAt(size_t offset) const
{
    size_t used = 0;
    return Text::DecodeNext(m_text.data() + offset, std::min<size_t>(m_text.size() - offset, 4),
                            &used);
}

size_t TextBuffer::WordLeft(size_t offset) const
{
    offset = std::min(offset, m_text.size());
    while (offset > 0)
    {
        const size_t before = PreviousBoundary(offset);
        if (!IsBlank(KindOf(CodePointAt(before))))
        {
            break;
        }
        offset = before;
    }
    if (offset == 0)
    {
        return 0;
    }
    const Kind kind = KindOf(CodePointAt(PreviousBoundary(offset)));
    while (offset > 0)
    {
        const size_t before = PreviousBoundary(offset);
        if (KindOf(CodePointAt(before)) != kind)
        {
            break;
        }
        offset = before;
    }
    return offset;
}

size_t TextBuffer::WordRight(size_t offset) const
{
    offset = std::min(offset, m_text.size());
    while (offset < m_text.size() && IsBlank(KindOf(CodePointAt(offset))))
    {
        offset = NextBoundary(offset);
    }
    if (offset == m_text.size())
    {
        return offset;
    }
    const Kind kind = KindOf(CodePointAt(offset));
    while (offset < m_text.size() && KindOf(CodePointAt(offset)) == kind)
    {
        offset = NextBoundary(offset);
    }
    return offset;
}

size_t TextBuffer::LineStart(size_t offset) const
{
    offset = std::min(offset, m_text.size());
    while (offset > 0 && m_text[offset - 1] != '\n')
    {
        --offset;
    }
    return offset;
}

size_t TextBuffer::LineEnd(size_t offset) const
{
    offset = std::min(offset, m_text.size());
    while (offset < m_text.size() && m_text[offset] != '\n')
    {
        ++offset;
    }
    return offset;
}

void TextBuffer::SelectWordAt(size_t offset)
{
    if (m_text.empty())
    {
        m_caret = 0;
        m_anchor = 0;
        return;
    }
    MoveTo(offset, false);
    size_t begin = m_caret == m_text.size() ? PreviousBoundary(m_caret) : m_caret;
    const Kind kind = KindOf(CodePointAt(begin));
    size_t end = NextBoundary(begin);
    if (kind != Kind::Newline)
    {
        while (begin > 0)
        {
            const size_t before = PreviousBoundary(begin);
            if (KindOf(CodePointAt(before)) != kind)
            {
                break;
            }
            begin = before;
        }
        while (end < m_text.size() && KindOf(CodePointAt(end)) == kind)
        {
            end = NextBoundary(end);
        }
    }
    m_anchor = begin;
    m_caret = end;
}

} // namespace FeatherOS::UI

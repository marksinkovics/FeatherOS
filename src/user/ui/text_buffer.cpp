#include "text_buffer.h"

#include "../text/segment.h"
#include "../text/utf8.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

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
    : m_limit(limit), m_multiline(multiline), m_caret(0), m_anchor(0), m_steps(0),
      m_composing(false), m_cursor_begin(0), m_cursor_end(0), m_segment_begin(0), m_segment_end(0)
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

namespace
{

bool ValidPreedit(std::string_view text)
{
    if (text.size() > PreeditLimit || !Text::IsValidUtf8(text.data(), text.size()))
    {
        return false;
    }
    for (size_t at = 0; at < text.size();)
    {
        size_t used = 0;
        const char32_t code_point = Text::DecodeNext(text.data() + at, text.size() - at, &used);
        if (code_point < 0x20 || (code_point >= 0x7F && code_point <= 0x9F))
        {
            return false;
        }
        at += used;
    }
    return true;
}

} // namespace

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

namespace
{

void Zero(std::string& text)
{
    volatile char* bytes = text.data();
    for (size_t index = 0; index < text.capacity(); ++index)
    {
        bytes[index] = 0;
    }
    text.clear();
}

} // namespace

void TextBuffer::ReserveLimit()
{
    m_text.reserve(m_limit);
}

void TextBuffer::Wipe()
{
    Zero(m_text);
    Zero(m_preedit);
    Zero(m_display);
    m_composing = false;
    m_caret = 0;
    m_anchor = 0;
    m_cursor_begin = m_cursor_end = m_segment_begin = m_segment_end = 0;
    m_edit = {0, 0, 0};
}

bool TextBuffer::SetText(std::string_view text)
{
    const std::string clean = Sanitize(text, m_multiline, m_limit);
    if (clean.size() > m_limit)
    {
        return false;
    }
    ClearPreedit();
    m_edit = {0, m_text.size(), clean.size()};
    m_text = clean;
    m_caret = m_text.size();
    m_anchor = m_caret;
    return true;
}

bool TextBuffer::Insert(char32_t code_point)
{
    EndComposition();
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
    EndComposition();
    const std::string clean = Sanitize(text, m_multiline, m_limit);
    if (clean.empty())
    {
        return false;
    }
    return Replace(SelectionBegin(), SelectionEnd(), clean);
}

bool TextBuffer::DeleteSelection()
{
    EndComposition();
    return EraseRange(SelectionBegin(), SelectionEnd());
}

bool TextBuffer::Backspace()
{
    EndComposition();
    if (HasSelection())
    {
        return DeleteSelection();
    }
    return EraseRange(PreviousBoundary(m_caret), m_caret);
}

bool TextBuffer::Delete()
{
    EndComposition();
    if (HasSelection())
    {
        return DeleteSelection();
    }
    return EraseRange(m_caret, NextBoundary(m_caret));
}

bool TextBuffer::BackspaceWord()
{
    EndComposition();
    if (HasSelection())
    {
        return DeleteSelection();
    }
    return EraseRange(WordLeft(m_caret), m_caret);
}

bool TextBuffer::DeleteWord()
{
    EndComposition();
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
    EndComposition();
    if (!extend && HasSelection())
    {
        Move(SelectionBegin(), false);
        return;
    }
    Move(PreviousBoundary(m_caret), extend);
}

void TextBuffer::MoveRight(bool extend)
{
    EndComposition();
    if (!extend && HasSelection())
    {
        Move(SelectionEnd(), false);
        return;
    }
    Move(NextBoundary(m_caret), extend);
}

void TextBuffer::MoveWordLeft(bool extend)
{
    EndComposition();
    Move(WordLeft(m_caret), extend);
}

void TextBuffer::MoveWordRight(bool extend)
{
    EndComposition();
    Move(WordRight(m_caret), extend);
}

void TextBuffer::MoveHome(bool extend)
{
    EndComposition();
    Move(LineStart(m_caret), extend);
}

void TextBuffer::MoveEnd(bool extend)
{
    EndComposition();
    Move(LineEnd(m_caret), extend);
}

void TextBuffer::MoveToStart(bool extend)
{
    EndComposition();
    Move(0, extend);
}

void TextBuffer::MoveToEnd(bool extend)
{
    EndComposition();
    Move(m_text.size(), extend);
}

void TextBuffer::MoveTo(size_t offset, bool extend)
{
    EndComposition();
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
    EndComposition();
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

size_t TextBuffer::WordLeft(size_t offset) const
{
    return Text::PreviousWord(m_text, offset);
}

size_t TextBuffer::WordRight(size_t offset) const
{
    return Text::NextWord(m_text, offset);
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
    EndComposition();
    if (m_text.empty())
    {
        m_caret = 0;
        m_anchor = 0;
        return;
    }
    MoveTo(offset, false);
    size_t begin = 0;
    size_t end = 0;
    Text::WordAt(m_text, m_caret, &begin, &end);
    m_anchor = begin;
    m_caret = end;
}

void TextBuffer::EndComposition()
{
    CommitPreedit();
}

bool TextBuffer::Composing() const
{
    return m_composing;
}

bool TextBuffer::SetPreedit(const Preedit& preedit)
{
    if (preedit.text.empty())
    {
        ClearPreedit();
        return true;
    }
    const std::string_view text = preedit.text;
    if (!ValidPreedit(text) || preedit.cursor_begin > preedit.cursor_end ||
        preedit.segment_begin > preedit.segment_end || preedit.cursor_end > text.size() ||
        preedit.segment_end > text.size())
    {
        return false;
    }
    for (const uint32_t offset :
         {preedit.cursor_begin, preedit.cursor_end, preedit.segment_begin, preedit.segment_end})
    {
        if (Text::ClusterStart(text, offset) != offset)
        {
            return false;
        }
    }
    const size_t removed = m_composing ? 0 : SelectionEnd() - SelectionBegin();
    if (m_text.size() - removed + text.size() > m_limit)
    {
        return false;
    }
    if (!m_composing)
    {
        DeleteSelection();
    }
    m_preedit.assign(text);
    m_cursor_begin = preedit.cursor_begin;
    m_cursor_end = preedit.cursor_end;
    m_segment_begin = preedit.segment_begin;
    m_segment_end = preedit.segment_end;
    m_display = m_text;
    m_display.insert(m_caret, m_preedit);
    m_composing = true;
    return true;
}

bool TextBuffer::CommitPreedit()
{
    if (!m_composing)
    {
        return false;
    }
    m_composing = false;
    m_text.insert(m_caret, m_preedit);
    m_edit = {m_caret, 0, m_preedit.size()};
    m_caret += m_preedit.size();
    m_anchor = m_caret;
    m_preedit.clear();
    m_display.clear();
    return true;
}

void TextBuffer::ClearPreedit()
{
    m_composing = false;
    m_preedit.clear();
    m_display.clear();
}

std::string_view TextBuffer::DisplayText() const
{
    return m_composing ? std::string_view(m_display) : std::string_view(m_text);
}

const std::string& TextBuffer::DisplayString() const
{
    return m_composing ? m_display : m_text;
}

size_t TextBuffer::ToDisplay(size_t offset) const
{
    return m_composing && offset > m_caret ? offset + m_preedit.size() : offset;
}

size_t TextBuffer::FromDisplay(size_t offset) const
{
    if (!m_composing || offset <= m_caret)
    {
        return offset;
    }
    return offset >= m_caret + m_preedit.size() ? offset - m_preedit.size() : m_caret;
}

size_t TextBuffer::DisplayCaret() const
{
    return m_composing ? m_caret + m_cursor_end : m_caret;
}

void TextBuffer::Decorations(Text::Decoration out[2]) const
{
    out[0] = {};
    out[1] = {};
    if (!m_composing)
    {
        return;
    }
    out[0] = {static_cast<uint32_t>(m_caret), static_cast<uint32_t>(m_caret + m_preedit.size()),
              Text::DecorationKind::Preedit};
    if (m_segment_end > m_segment_begin)
    {
        out[1] = {static_cast<uint32_t>(m_caret + m_segment_begin),
                  static_cast<uint32_t>(m_caret + m_segment_end), Text::DecorationKind::Segment};
    }
}

} // namespace FeatherOS::UI

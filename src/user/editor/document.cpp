#include "document.h"

#include <string.h>

#include <algorithm>

namespace FeatherOS::Editor
{

namespace
{

bool Continuation(char c)
{
    return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
}

std::string Normalized(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
            continue;
        out.push_back(text[i]);
    }
    return out;
}

} // namespace

Document::Document()
{
    Reset(std::string());
}

void Document::Reset(std::string&& text)
{
    m_original = std::move(text);
    m_added.clear();
    m_size = m_original.size();
    m_pieces.clear();
    if (m_size != 0)
        m_pieces.push_back({false, 0, m_size});
    m_prefix_valid = false;
    RebuildLines();
}

void Document::RebuildLines()
{
    m_lines.clear();
    m_lines.push_back(0);
    const char* base = m_original.data();
    // Only called with the text flat in m_original.
    for (size_t i = 0; i < m_size;)
    {
        const void* hit = memchr(base + i, '\n', m_size - i);
        if (hit == nullptr)
            break;
        i = static_cast<size_t>(static_cast<const char*>(hit) - base) + 1;
        m_lines.push_back(i);
    }
}

void Document::Load(std::string_view bytes)
{
    size_t crlf = 0;
    size_t lf = 0;
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        if (bytes[i] != '\n')
            continue;
        if (i > 0 && bytes[i - 1] == '\r')
            ++crlf;
        else
            ++lf;
    }
    m_mixed = crlf > 0 && lf > 0;
    m_eol = crlf > lf ? Eol::Crlf : Eol::Lf;
    std::string text;
    if (crlf > 0)
        text = Normalized(bytes);
    else
        text.assign(bytes.data(), bytes.size());
    Reset(std::move(text));
    m_history.clear();
    m_cursor = 0;
    m_saved_cursor = 0;
    m_saved_valid = true;
    m_group_depth = 0;
    m_open_group = 0;
    m_coalesce = false;
    Touch();
}

size_t Document::Size() const
{
    return m_size;
}

std::string Document::Text() const
{
    return Substr(0, m_size);
}

std::string Document::Substr(size_t offset, size_t length) const
{
    std::string out;
    if (offset >= m_size)
        return out;
    length = std::min(length, m_size - offset);
    out.reserve(length);
    size_t i = PieceAt(offset);
    size_t local = offset - m_prefix[i];
    while (length > 0 && i < m_pieces.size())
    {
        const Piece& piece = m_pieces[i];
        const size_t take = std::min(piece.length - local, length);
        const std::string& buffer = piece.added ? m_added : m_original;
        out.append(buffer, piece.start + local, take);
        length -= take;
        local = 0;
        ++i;
    }
    return out;
}

std::string Document::Serialize() const
{
    std::string text = Text();
    if (m_eol == Eol::Lf)
        return text;
    std::string out;
    out.reserve(text.size() + m_lines.size());
    for (char c : text)
    {
        if (c == '\n')
            out.push_back('\r');
        out.push_back(c);
    }
    return out;
}

Document::Eol Document::LineEnding() const
{
    return m_eol;
}

void Document::SetLineEnding(Eol eol)
{
    m_eol = eol;
}

bool Document::MixedLineEndings() const
{
    return m_mixed;
}

size_t Document::LineCount() const
{
    return m_lines.size();
}

size_t Document::LineStart(size_t line) const
{
    return line < m_lines.size() ? m_lines[line] : m_size;
}

size_t Document::LineEnd(size_t line) const
{
    if (line + 1 < m_lines.size())
        return m_lines[line + 1] - 1;
    return m_size;
}

std::string Document::LineText(size_t line) const
{
    if (line >= m_lines.size())
        return std::string();
    return Substr(m_lines[line], LineEnd(line) - m_lines[line]);
}

size_t Document::LineOf(size_t offset) const
{
    return static_cast<size_t>(std::upper_bound(m_lines.begin(), m_lines.end(), offset) -
                               m_lines.begin()) -
           1;
}

std::vector<std::string> Document::Lines(size_t first, size_t count) const
{
    std::vector<std::string> out;
    for (size_t line = first; line < m_lines.size() && out.size() < count; ++line)
        out.push_back(LineText(line));
    return out;
}

void Document::EnsurePrefix() const
{
    if (m_prefix_valid)
        return;
    m_prefix.resize(m_pieces.size());
    size_t at = 0;
    for (size_t i = 0; i < m_pieces.size(); ++i)
    {
        m_prefix[i] = at;
        at += m_pieces[i].length;
    }
    m_prefix_valid = true;
}

size_t Document::PieceAt(size_t offset) const
{
    EnsurePrefix();
    if (m_prefix.empty())
        return 0;
    return static_cast<size_t>(std::upper_bound(m_prefix.begin(), m_prefix.end(), offset) -
                               m_prefix.begin()) -
           1;
}

void Document::Flatten()
{
    Reset(Text());
}

void Document::RawInsert(size_t offset, std::string_view text)
{
    if (text.empty())
        return;
    offset = std::min(offset, m_size);
    const size_t added_at = m_added.size();
    m_added.append(text.data(), text.size());
    const Piece fresh{true, added_at, text.size()};

    size_t index = m_pieces.size();
    if (offset < m_size)
    {
        index = PieceAt(offset);
        const size_t local = offset - m_prefix[index];
        if (local > 0)
        {
            const Piece old = m_pieces[index];
            m_pieces[index].length = local;
            m_pieces.insert(m_pieces.begin() + static_cast<ptrdiff_t>(index) + 1,
                            {old.added, old.start + local, old.length - local});
            ++index;
        }
    }
    if (index > 0 && m_pieces[index - 1].added &&
        m_pieces[index - 1].start + m_pieces[index - 1].length == added_at)
        m_pieces[index - 1].length += fresh.length;
    else
        m_pieces.insert(m_pieces.begin() + static_cast<ptrdiff_t>(index), fresh);
    m_prefix_valid = false;
    m_size += text.size();

    const size_t line = LineOf(offset);
    for (size_t k = line + 1; k < m_lines.size(); ++k)
        m_lines[k] += text.size();
    std::vector<size_t> starts;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '\n')
            starts.push_back(offset + i + 1);
    }
    m_lines.insert(m_lines.begin() + static_cast<ptrdiff_t>(line) + 1, starts.begin(),
                   starts.end());

    if (m_pieces.size() > MaxPieces)
        Flatten();
}

void Document::RawErase(size_t offset, size_t length)
{
    if (offset >= m_size)
        return;
    length = std::min(length, m_size - offset);
    if (length == 0)
        return;
    const size_t first = PieceAt(offset);
    size_t local = offset - m_prefix[first];
    size_t last = first;
    size_t remaining = length;
    std::vector<Piece> keep;
    while (remaining > 0)
    {
        const Piece piece = m_pieces[last];
        const size_t take = std::min(piece.length - local, remaining);
        if (local > 0)
            keep.push_back({piece.added, piece.start, local});
        if (local + take < piece.length)
            keep.push_back({piece.added, piece.start + local + take, piece.length - local - take});
        remaining -= take;
        local = 0;
        ++last;
    }
    m_pieces.erase(m_pieces.begin() + static_cast<ptrdiff_t>(first),
                   m_pieces.begin() + static_cast<ptrdiff_t>(last));
    m_pieces.insert(m_pieces.begin() + static_cast<ptrdiff_t>(first), keep.begin(), keep.end());
    m_prefix_valid = false;
    m_size -= length;

    auto begin = std::upper_bound(m_lines.begin(), m_lines.end(), offset);
    auto end = std::upper_bound(m_lines.begin(), m_lines.end(), offset + length);
    begin = m_lines.erase(begin, end);
    for (; begin != m_lines.end(); ++begin)
        *begin -= length;
}

void Document::Touch()
{
    ++m_revision;
}

void Document::Record(size_t offset, std::string removed, std::string inserted, Kind kind)
{
    if (m_cursor < m_history.size())
    {
        m_history.resize(m_cursor);
        if (m_saved_cursor > m_cursor)
            m_saved_valid = false;
        m_coalesce = false;
    }
    const bool typing = kind == Kind::Typing && m_group_depth == 0;
    const bool newline = inserted.find('\n') != std::string::npos;
    if (typing && m_coalesce && !m_history.empty() && !newline)
    {
        Edit& last = m_history.back();
        if (removed.empty() && last.removed.empty() && !last.inserted.empty() &&
            last.offset + last.inserted.size() == offset)
        {
            last.inserted += inserted;
            return;
        }
        if (inserted.empty() && last.inserted.empty() && !last.removed.empty())
        {
            if (offset + removed.size() == last.offset)
            {
                last.offset = offset;
                last.removed = removed + last.removed;
                return;
            }
            if (offset == last.offset)
            {
                last.removed += removed;
                return;
            }
        }
    }
    uint64_t group;
    if (m_group_depth > 0)
    {
        if (m_open_group == 0)
            m_open_group = m_next_group++;
        group = m_open_group;
    }
    else
    {
        group = m_next_group++;
    }
    m_history.push_back({offset, std::move(removed), std::move(inserted), group});
    m_cursor = m_history.size();
    m_coalesce = typing && !newline;
}

bool Document::Insert(size_t offset, std::string_view text, Kind kind)
{
    std::string clean = Normalized(text);
    if (clean.empty())
        return false;
    offset = std::min(offset, m_size);
    RawInsert(offset, clean);
    Record(offset, std::string(), std::move(clean), kind);
    Touch();
    return true;
}

bool Document::Erase(size_t offset, size_t length, Kind kind)
{
    if (offset >= m_size || length == 0)
        return false;
    length = std::min(length, m_size - offset);
    std::string removed = Substr(offset, length);
    RawErase(offset, length);
    Record(offset, std::move(removed), std::string(), kind);
    Touch();
    return true;
}

bool Document::Replace(size_t offset, size_t length, std::string_view text)
{
    BeginGroup();
    const bool erased = Erase(offset, length);
    const bool inserted = Insert(offset, text);
    EndGroup();
    return erased || inserted;
}

void Document::BeginGroup()
{
    if (++m_group_depth == 1)
        m_open_group = 0;
    m_coalesce = false;
}

void Document::EndGroup()
{
    if (m_group_depth == 0)
        return;
    if (--m_group_depth == 0)
        m_open_group = 0;
    m_coalesce = false;
}

void Document::Break()
{
    m_coalesce = false;
}

bool Document::CanUndo() const
{
    return m_cursor > 0;
}

bool Document::CanRedo() const
{
    return m_cursor < m_history.size();
}

size_t Document::Undo()
{
    size_t where = 0;
    if (m_cursor == 0)
        return where;
    const uint64_t group = m_history[m_cursor - 1].group;
    while (m_cursor > 0 && m_history[m_cursor - 1].group == group)
    {
        const Edit& edit = m_history[--m_cursor];
        RawErase(edit.offset, edit.inserted.size());
        RawInsert(edit.offset, edit.removed);
        where = edit.offset + edit.removed.size();
    }
    m_coalesce = false;
    Touch();
    return where;
}

size_t Document::Redo()
{
    size_t where = 0;
    if (m_cursor >= m_history.size())
        return where;
    const uint64_t group = m_history[m_cursor].group;
    while (m_cursor < m_history.size() && m_history[m_cursor].group == group)
    {
        const Edit& edit = m_history[m_cursor++];
        RawErase(edit.offset, edit.removed.size());
        RawInsert(edit.offset, edit.inserted);
        where = edit.offset + edit.inserted.size();
    }
    m_coalesce = false;
    Touch();
    return where;
}

bool Document::Dirty() const
{
    return !(m_saved_valid && m_cursor == m_saved_cursor);
}

void Document::MarkSaved()
{
    m_saved_cursor = m_cursor;
    m_saved_valid = true;
    m_coalesce = false;
}

uint64_t Document::Revision() const
{
    return m_revision;
}

size_t Document::NextBoundary(std::string_view text, size_t offset)
{
    if (offset >= text.size())
        return text.size();
    ++offset;
    while (offset < text.size() && Continuation(text[offset]))
        ++offset;
    return offset;
}

size_t Document::PrevBoundary(std::string_view text, size_t offset)
{
    offset = std::min(offset, text.size());
    if (offset == 0)
        return 0;
    --offset;
    while (offset > 0 && Continuation(text[offset]))
        --offset;
    return offset;
}

size_t Document::ColumnOf(std::string_view line, size_t byte, int tab_width)
{
    const size_t tab = tab_width > 0 ? static_cast<size_t>(tab_width) : 1;
    size_t column = 0;
    size_t i = 0;
    while (i < byte && i < line.size())
    {
        column = line[i] == '\t' ? (column / tab + 1) * tab : column + 1;
        i = NextBoundary(line, i);
    }
    return column;
}

size_t Document::ByteAtColumn(std::string_view line, size_t column, int tab_width)
{
    const size_t tab = tab_width > 0 ? static_cast<size_t>(tab_width) : 1;
    size_t col = 0;
    size_t i = 0;
    while (i < line.size() && col < column)
    {
        const size_t next = line[i] == '\t' ? (col / tab + 1) * tab : col + 1;
        if (next > column)
            return i;
        col = next;
        i = NextBoundary(line, i);
    }
    return i;
}

} // namespace FeatherOS::Editor

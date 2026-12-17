#include "markdown.h"

#include <algorithm>

namespace FeatherOS::NotesApp
{

namespace
{

UI::Tone ToneOf(MarkdownKind kind)
{
    switch (kind)
    {
    case MarkdownKind::Heading:
    case MarkdownKind::Bullet:
        return UI::Tone::Accent;
    case MarkdownKind::Marker:
        return UI::Tone::Warn;
    case MarkdownKind::Code:
        return UI::Tone::Ok;
    case MarkdownKind::Link:
        return UI::Tone::Info;
    case MarkdownKind::Quote:
        return UI::Tone::Muted;
    }
    return UI::Tone::Text;
}

char Lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool EndsWith(std::string_view name, std::string_view suffix)
{
    if (name.size() < suffix.size())
    {
        return false;
    }
    const std::string_view tail = name.substr(name.size() - suffix.size());
    for (size_t index = 0; index < suffix.size(); ++index)
    {
        if (Lower(tail[index]) != suffix[index])
        {
            return false;
        }
    }
    return true;
}

bool Blank(char c)
{
    return c == ' ' || c == '\t';
}

bool Word(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           static_cast<unsigned char>(c) >= 0x80;
}

size_t Indent(std::string_view line)
{
    size_t index = 0;
    while (index < line.size() && index < 3 && line[index] == ' ')
    {
        ++index;
    }
    return index;
}

size_t RunLength(std::string_view line, size_t at)
{
    size_t end = at;
    while (end < line.size() && line[end] == line[at])
    {
        ++end;
    }
    return end - at;
}

size_t BulletEnd(std::string_view line, size_t from)
{
    size_t index = from;
    if (index < line.size() && (line[index] == '-' || line[index] == '*' || line[index] == '+'))
    {
        ++index;
    }
    else
    {
        const size_t digits = index;
        while (index < line.size() && line[index] >= '0' && line[index] <= '9')
        {
            ++index;
        }
        if (index == digits || index - digits > 9 || index >= line.size() ||
            (line[index] != '.' && line[index] != ')'))
        {
            return 0;
        }
        ++index;
    }
    return index < line.size() && Blank(line[index]) ? index : 0;
}

void Add(std::vector<MarkdownSpan>& out, size_t begin, size_t end, MarkdownKind kind)
{
    if (end > begin)
    {
        out.push_back({begin, end, kind});
    }
}

size_t Inline(std::string_view line, size_t at, std::vector<MarkdownSpan>& out)
{
    const char c = line[at];
    if (c == '\\')
    {
        return std::min(line.size(), at + 2);
    }
    if (c == '`')
    {
        const size_t count = RunLength(line, at);
        for (size_t close = at + count; close < line.size();)
        {
            if (line[close] != '`')
            {
                ++close;
                continue;
            }
            const size_t closing = RunLength(line, close);
            if (closing == count)
            {
                Add(out, at, close + count, MarkdownKind::Code);
                return close + count;
            }
            close += closing;
        }
        return at + count;
    }
    if (c == '[')
    {
        const size_t label = line.find(']', at + 1);
        if (label != std::string_view::npos && label + 1 < line.size() && line[label + 1] == '(')
        {
            const size_t url = line.find(')', label + 2);
            if (url != std::string_view::npos)
            {
                Add(out, at, url + 1, MarkdownKind::Link);
                return url + 1;
            }
        }
        return at + 1;
    }
    if (c == '*' || c == '_')
    {
        const size_t count = RunLength(line, at);
        const bool opens = at + count < line.size() && !Blank(line[at + count]) && count <= 3 &&
                           (c == '*' || at == 0 || !Word(line[at - 1]));
        if (opens)
        {
            for (size_t close = at + count; close < line.size();)
            {
                if (line[close] != c)
                {
                    ++close;
                    continue;
                }
                const size_t closing = RunLength(line, close);
                const bool ends =
                    closing == count && !Blank(line[close - 1]) &&
                    (c == '*' || close + closing >= line.size() || !Word(line[close + closing]));
                if (ends)
                {
                    Add(out, at, at + count, MarkdownKind::Marker);
                    Add(out, close, close + count, MarkdownKind::Marker);
                    return close + count;
                }
                close += closing;
            }
        }
        return at + count;
    }
    return at + 1;
}

} // namespace

bool IsMarkdownName(std::string_view name)
{
    return EndsWith(name, ".md") || EndsWith(name, ".markdown");
}

bool IsMarkdownFence(std::string_view line)
{
    const size_t from = Indent(line);
    if (from >= line.size() || (line[from] != '`' && line[from] != '~'))
    {
        return false;
    }
    return RunLength(line, from) >= 3;
}

void TokenizeMarkdownLine(std::string_view line, bool in_fence, std::vector<MarkdownSpan>& out)
{
    if (line.empty())
    {
        return;
    }
    if (in_fence || IsMarkdownFence(line))
    {
        Add(out, 0, line.size(), MarkdownKind::Code);
        return;
    }
    const size_t from = Indent(line);
    if (from < line.size() && line[from] == '#')
    {
        const size_t hashes = RunLength(line, from);
        if (hashes <= 6 && (from + hashes == line.size() || Blank(line[from + hashes])))
        {
            Add(out, 0, line.size(), MarkdownKind::Heading);
            return;
        }
    }
    if (from < line.size() && line[from] == '>')
    {
        Add(out, 0, line.size(), MarkdownKind::Quote);
        return;
    }
    size_t at = 0;
    size_t indent = 0;
    while (indent < line.size() && Blank(line[indent]))
    {
        ++indent;
    }
    if (const size_t bullet = BulletEnd(line, indent); bullet != 0)
    {
        Add(out, indent, bullet, MarkdownKind::Bullet);
        at = bullet;
    }
    while (at < line.size())
    {
        at = Inline(line, at, out);
    }
}

void MarkdownStyler::Reset()
{
    m_scanned = false;
}

bool MarkdownStyler::InFence(const std::string& text, size_t line_begin)
{
    if (!m_scanned || m_scanned_size != text.size())
    {
        m_fences.clear();
        size_t at = 0;
        while (at < text.size())
        {
            size_t stop = text.find('\n', at);
            if (stop == std::string::npos)
            {
                stop = text.size();
            }
            if (IsMarkdownFence(std::string_view(text).substr(at, stop - at)))
            {
                m_fences.push_back(at);
            }
            at = stop + 1;
        }
        m_scanned = true;
        m_scanned_size = text.size();
    }
    const size_t before = static_cast<size_t>(
        std::lower_bound(m_fences.begin(), m_fences.end(), line_begin) - m_fences.begin());
    return before % 2 == 1;
}

void MarkdownStyler::Style(const std::string& text, size_t begin, size_t end,
                           std::vector<UI::TextArea::StyleSpan>& out)
{
    end = std::min(end, text.size());
    size_t first = begin;
    if (begin > 0 && begin - 1 < text.size() && text[begin - 1] != '\n')
    {
        const size_t newline = text.rfind('\n', begin - 1);
        const size_t line = newline == std::string::npos ? 0 : newline + 1;
        if (begin - line <= MaxContext)
        {
            first = line;
        }
    }
    size_t stop = text.find('\n', end);
    if (stop == std::string::npos)
    {
        stop = text.size();
    }
    if (stop - first > MaxContext)
    {
        stop = end;
    }
    const std::string_view line = std::string_view(text).substr(first, stop - first);
    const bool fenced = InFence(text, first);
    std::vector<MarkdownSpan> spans;
    TokenizeMarkdownLine(line, fenced, spans);
    for (const MarkdownSpan& span : spans)
    {
        const size_t from = std::max(first + span.begin, begin);
        const size_t to = std::min(first + span.end, end);
        if (to > from)
        {
            out.push_back({from, to, ToneOf(span.kind)});
        }
    }
}

} // namespace FeatherOS::NotesApp

#include "label.h"

#include "../../text/utf8.h"
#include "../fonts.h"

#include <algorithm>

namespace FeatherOS::UI
{

Graphics::Color ToneColor(const Theme& theme, Tone tone)
{
    switch (tone)
    {
    case Tone::Text:
        return theme.text;
    case Tone::Muted:
        return theme.muted;
    case Tone::Accent:
        return theme.accent;
    case Tone::OnAccent:
        return theme.on_accent;
    case Tone::Ok:
        return theme.ok;
    case Tone::Warn:
        return theme.warn;
    case Tone::Bad:
        return theme.bad;
    case Tone::Info:
        return theme.info;
    }
    return theme.text;
}

Label::Label(std::string_view text, TypeRole role, Tone tone)
    : m_text(text), m_type_role(role), m_tone(tone), m_wrap(false)
{
    SetRole(Role::Label);
    SetLabel(m_text);
}

const std::string& Label::Text() const
{
    return m_text;
}

void Label::SetText(std::string_view text)
{
    if (m_text == text)
    {
        return;
    }
    m_text.assign(text);
    SetLabel(m_text);
    Invalidate();
    InvalidateLayout();
}

TypeRole Label::GetTypeRole() const
{
    return m_type_role;
}

void Label::SetTypeRole(TypeRole role)
{
    if (m_type_role != role)
    {
        m_type_role = role;
        Invalidate();
        InvalidateLayout();
    }
}

Tone Label::GetTone() const
{
    return m_tone;
}

void Label::SetTone(Tone tone)
{
    if (m_tone != tone)
    {
        m_tone = tone;
        Invalidate();
    }
}

bool Label::Wrapping() const
{
    return m_wrap;
}

void Label::SetWrapping(bool wrap)
{
    if (m_wrap != wrap)
    {
        m_wrap = wrap;
        Invalidate();
        InvalidateLayout();
    }
}

bool Label::StateAffectsPaint() const
{
    return false;
}

namespace
{

using Line = Label::Line;

void WrapParagraph(const Graphics::Font& font, const std::string& text, size_t begin, size_t end,
                   int32_t width, std::vector<Line>& lines)
{
    const int32_t space = font.Advance(U' ');
    size_t line_begin = begin;
    size_t line_end = begin;
    int64_t used = 0;
    bool has_word = false;
    size_t offset = begin;
    while (true)
    {
        const size_t spaces_begin = offset;
        while (offset < end && text[offset] == ' ')
        {
            ++offset;
        }
        const int64_t gap = static_cast<int64_t>(offset - spaces_begin) * space;
        if (offset >= end)
        {
            break;
        }
        const size_t word_begin = offset;
        int64_t word_width = 0;
        while (offset < end && text[offset] != ' ')
        {
            size_t size = 0;
            word_width += font.Advance(Text::DecodeNext(text.data() + offset, end - offset, &size));
            offset += size;
        }
        if (!has_word)
        {
            used = gap;
        }
        else if (used + gap + word_width <= width)
        {
            used += gap + word_width;
            line_end = offset;
            continue;
        }
        else
        {
            lines.push_back({line_begin, line_end});
            line_begin = word_begin;
            used = 0;
        }
        has_word = true;
        if (used + word_width <= width)
        {
            used += word_width;
            line_end = offset;
            continue;
        }
        // A word longer than the line breaks wherever the next character would not fit.
        for (size_t at = word_begin; at < offset;)
        {
            size_t size = 0;
            const int32_t advance =
                font.Advance(Text::DecodeNext(text.data() + at, end - at, &size));
            if (used + advance > width && at > line_begin)
            {
                lines.push_back({line_begin, at});
                line_begin = at;
                used = 0;
            }
            used += advance;
            at += size;
        }
        line_end = offset;
    }
    lines.push_back({line_begin, has_word ? line_end : line_begin});
}

} // namespace

std::vector<Label::Line> Label::Lines(int32_t width) const
{
    const Graphics::Font& font = FontOf(m_type_role);
    std::vector<Line> lines;
    if (!m_wrap)
    {
        lines.push_back({0, m_text.size()});
        return lines;
    }
    size_t begin = 0;
    while (true)
    {
        size_t end = m_text.find('\n', begin);
        if (end == std::string::npos)
        {
            end = m_text.size();
        }
        if (width != Unbounded)
        {
            WrapParagraph(font, m_text, begin, end, width, lines);
        }
        else
        {
            lines.push_back({begin, end});
        }
        if (end >= m_text.size())
        {
            break;
        }
        begin = end + 1;
    }
    return lines;
}

Size Label::Measure(int32_t available_width)
{
    const Graphics::Font& font = FontOf(m_type_role);
    const int32_t line_height = font.LineHeight();
    if (!m_wrap)
    {
        const int32_t width = font.MeasureText(m_text.c_str());
        return {available_width == Unbounded ? width : std::min(width, available_width),
                line_height};
    }
    const std::vector<Line> lines = Lines(available_width);
    int32_t widest = 0;
    for (const Line& line : lines)
    {
        const std::string piece = m_text.substr(line.begin, line.end - line.begin);
        widest = std::max(widest, font.MeasureText(piece.c_str()));
    }
    return {available_width == Unbounded ? widest : std::min(widest, available_width),
            Saturate(static_cast<int64_t>(lines.size()) * line_height)};
}

void Label::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Graphics::Font& font = FontOf(m_type_role);
    const Graphics::Color color = ToneColor(context.theme, m_tone);
    const Rectangle bounds = Bounds();
    if (!m_wrap)
    {
        canvas.DrawTextEllipsis(font, {0, 0, bounds.width, bounds.height}, m_text.c_str(), color);
        return;
    }
    const int32_t line_height = font.LineHeight();
    int32_t y = 0;
    for (const Line& line : Lines(bounds.width))
    {
        if (y >= bounds.height)
        {
            break;
        }
        const std::string piece = m_text.substr(line.begin, line.end - line.begin);
        canvas.DrawText(font, 0, y, piece.c_str(), color);
        y += line_height;
    }
}

} // namespace FeatherOS::UI

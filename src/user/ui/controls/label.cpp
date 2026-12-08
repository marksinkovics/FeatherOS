#include "label.h"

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

const Text::Layout& Label::Laid(int32_t width) const
{
    Text::Layout::Options options;
    options.wrap = true;
    options.width = width;
    // Lines have always kept the spaces that begin a paragraph with its first word.
    options.leading_spaces_stay = true;
    return m_cache.Lay(m_text, TextStyle(m_type_role), options);
}

std::vector<Label::Line> Label::Lines(int32_t width) const
{
    std::vector<Line> lines;
    if (!m_wrap)
    {
        lines.push_back({0, m_text.size()});
        return lines;
    }
    const Text::Layout& layout = Laid(width);
    for (size_t index = 0; index < layout.LineCount(); ++index)
    {
        const size_t begin = layout.LineBegin(index);
        size_t end = layout.LineEnd(index);
        while (width != Unbounded && end > begin && m_text[end - 1] == ' ')
        {
            --end;
        }
        lines.push_back({begin, end});
    }
    return lines;
}

Size Label::Measure(int32_t available_width)
{
    const Text::Style style = TextStyle(m_type_role);
    if (!m_wrap)
    {
        const int32_t width = m_cache.Width(m_text, style);
        return {available_width == Unbounded ? width : std::min(width, available_width),
                FontSetOf(style).LineHeight()};
    }
    const Text::Layout& layout = Laid(available_width);
    int32_t widest = 0;
    for (size_t line = 0; line < layout.LineCount(); ++line)
    {
        // Spaces that end a paragraph's line hang, except that a line of nothing else, left
        // before a first word that breaks, has always counted.
        const size_t begin = layout.LineBegin(line);
        const size_t end = layout.LineEnd(line);
        const bool spaces_only = available_width != Unbounded && end > begin &&
                                 m_text.find_first_not_of(' ', begin) >= end &&
                                 line + 1 < layout.LineCount() && !layout.LineEndsHard(line);
        widest =
            std::max(widest, layout.LineWidth(line, available_width == Unbounded || spaces_only));
    }
    return {available_width == Unbounded ? widest : std::min(widest, available_width),
            layout.Extent().height};
}

void Label::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Graphics::Color color = ToneColor(context.theme, m_tone);
    const Rectangle bounds = Bounds();
    const Text::Style style = TextStyle(m_type_role);
    if (!m_wrap)
    {
        canvas.DrawLayout(m_cache.Line(m_text, style, bounds.width),
                          {0, 0, bounds.width, bounds.height}, color);
        return;
    }
    const Text::Layout& layout = Laid(bounds.width);
    const int32_t line_height = layout.LineHeight();
    int32_t y = 0;
    for (size_t line = 0; line < layout.LineCount() && y < bounds.height; ++line)
    {
        layout.DrawLine(canvas, line, {0, y}, color);
        y += line_height;
    }
}

} // namespace FeatherOS::UI

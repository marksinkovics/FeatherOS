#include "rich_text.h"

#include "user/ui/fonts.h"

#include <algorithm>

namespace FeatherOS::DocsApp
{

namespace UI = FeatherOS::UI;

RichText::RichText(std::vector<Span> spans, UI::TypeRole role, bool bold, UI::Tone tone)
    : m_spans(std::move(spans)), m_role(role), m_bold(bold), m_tone(tone)
{
    SetRole(UI::Role::Label);
    SetLabel(PlainText(m_spans));
    bool space = false;
    for (size_t index = 0; index < m_spans.size(); ++index)
    {
        const std::string& text = m_spans[index].text;
        size_t at = 0;
        while (at < text.size())
        {
            if (text[at] == ' ')
            {
                space = true;
                ++at;
                continue;
            }
            size_t end = text.find(' ', at);
            if (end == std::string::npos)
            {
                end = text.size();
            }
            m_words.push_back({text.substr(at, end - at), index, space});
            space = false;
            at = end;
        }
    }
}

void RichText::SetMarker(std::string marker)
{
    m_marker = std::move(marker);
    m_flow_width = -2;
    InvalidateLayout();
}

void RichText::SetOnLink(std::function<void(const std::string&)> callback)
{
    m_on_link = std::move(callback);
}

const std::vector<Span>& RichText::Spans() const
{
    return m_spans;
}

Text::Style RichText::StyleOf(const Span& span) const
{
    Text::Style style = TextStyle(span.kind == SpanKind::Code ? UI::TypeRole::Mono : m_role);
    if ((m_bold || span.kind == SpanKind::Bold) && style.family == Text::Family::Sans)
    {
        style.weight = Text::Weight::Bold;
    }
    return style;
}

bool RichText::Clickable(const Span& span) const
{
    return span.kind == SpanKind::Link && span.target.compare(0, 6, "topic:") == 0 &&
           static_cast<bool>(m_on_link);
}

void RichText::Flow(int32_t width)
{
    if (width == m_flow_width && Scale() == m_flow_scale)
    {
        return;
    }
    m_flow_width = width;
    m_flow_scale = Scale();
    m_placed.clear();
    const int32_t indent = m_marker.empty() ? 0 : Px(MarkerIndent);
    m_line = UI::FontSetOf(TextStyle(m_role)).LineHeight();
    m_line = std::max(m_line, UI::FontSetOf(TextStyle(UI::TypeRole::Mono)).LineHeight());
    m_line += Px(2);
    const bool bounded = width != UI::Unbounded;
    const int32_t limit = bounded ? std::max(width - indent, 1) : INT32_MAX;
    int32_t x = 0;
    int32_t y = 0;
    m_widest = 0;
    for (size_t index = 0; index < m_words.size(); ++index)
    {
        const Word& word = m_words[index];
        const Span& span = m_spans[word.span];
        const Text::Style style = StyleOf(span);
        const int32_t size = m_cache.Width(word.text, style);
        const int32_t gap = word.space_before && x > 0 ? m_cache.Width(" ", style) : 0;
        if (x > 0 && bounded && x + gap + size > limit)
        {
            x = 0;
            y += m_line;
        }
        else
        {
            x += gap;
        }
        m_placed.push_back({index, indent + x, y, size});
        x += size;
        m_widest = std::max(m_widest, indent + x);
    }
    m_height = y + m_line;
}

UI::Size RichText::Measure(int32_t available_width)
{
    Flow(available_width);
    return {m_widest, m_height};
}

size_t RichText::WordAt(UI::Point point) const
{
    for (size_t index = 0; index < m_placed.size(); ++index)
    {
        const Placed& placed = m_placed[index];
        if (point.x >= placed.x && point.x < placed.x + placed.width && point.y >= placed.y &&
            point.y < placed.y + m_line)
        {
            return index;
        }
    }
    return SIZE_MAX;
}

void RichText::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const UI::Rectangle bounds = Bounds();
    Flow(bounds.width);
    const Graphics::Color text_color = UI::ToneColor(context.theme, m_tone);
    if (!m_marker.empty())
    {
        const Text::Style style = TextStyle(m_role);
        canvas.DrawLayout(m_cache.Line(m_marker, style, Px(MarkerIndent)),
                          {Px(4), 0, Px(MarkerIndent), m_line},
                          UI::ToneColor(context.theme, UI::Tone::Muted));
    }
    for (const Placed& placed : m_placed)
    {
        const Word& word = m_words[placed.word];
        const Span& span = m_spans[word.span];
        const Text::Style style = StyleOf(span);
        Graphics::Color color = text_color;
        if (span.kind == SpanKind::Code)
        {
            canvas.FillRoundedRectangle(
                {placed.x - Px(2), placed.y, placed.width + Px(4), m_line - Px(1)}, Px(3),
                context.theme.sunken);
        }
        else if (Clickable(span))
        {
            color = context.theme.accent;
        }
        canvas.DrawLayout(m_cache.Line(word.text, style, placed.width + Px(4)),
                          {placed.x, placed.y + Px(1), placed.width + Px(4), m_line}, color);
        if (Clickable(span))
        {
            canvas.FillRectangle({placed.x, placed.y + m_line - Px(2), placed.width, Px(1)}, color);
        }
    }
}

bool RichText::OnPointer(const UI::PointerEvent& event)
{
    const size_t hit = WordAt(event.position);
    const bool link = hit != SIZE_MAX && Clickable(m_spans[m_words[m_placed[hit].word].span]);
    if (event.kind == UI::PointerKind::Move || event.kind == UI::PointerKind::Enter)
    {
        if (link)
        {
            SetPointerShape(UI::PointerId::Link);
        }
        else
        {
            ClearPointerShape();
        }
        return false;
    }
    if (event.kind == UI::PointerKind::Leave || event.kind == UI::PointerKind::Cancel)
    {
        ClearPointerShape();
        m_pressed = SIZE_MAX;
        return false;
    }
    if (event.kind == UI::PointerKind::Press && event.button == UI::Button::Left && link)
    {
        m_pressed = m_words[m_placed[hit].word].span;
        return true;
    }
    if (event.kind == UI::PointerKind::Release && m_pressed != SIZE_MAX)
    {
        const size_t pressed = std::exchange(m_pressed, SIZE_MAX);
        if (link && m_words[m_placed[hit].word].span == pressed && m_on_link)
        {
            const std::string target = m_spans[pressed].target;
            m_on_link(target);
        }
        return true;
    }
    return false;
}

bool RichText::StateAffectsPaint() const
{
    return false;
}

} // namespace FeatherOS::DocsApp

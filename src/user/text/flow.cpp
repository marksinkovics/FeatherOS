#include "flow.h"

#include <algorithm>

namespace FeatherOS::Text
{

void Flow::SetText(const std::string& text, const FontSet& fonts, const Style& style, int32_t width)
{
    m_text = &text;
    m_fonts = fonts;
    m_style = style;
    m_width = width;
    m_line_height = fonts.LineHeight();
    m_space = 0;
    uint32_t record = 0;
    if (fonts.Count() != 0 && fonts.Primary().Locate(U' ', &record))
    {
        m_space = fonts.Primary().View().GlyphAt(record).advance;
    }
    Build();
}

void Flow::SetWidth(int32_t width)
{
    m_width = width;
    Build();
}

void Flow::Attach(const std::string& text)
{
    m_text = &text;
}

void Flow::Build()
{
    m_starts.assign(1, 0);
    if (m_text == nullptr)
    {
        return;
    }
    const std::string_view text = *m_text;
    size_t current = 0;
    for (;;)
    {
        const size_t next = NextLineStart(text, current, m_width, true, m_fonts, m_style,
                                          Policy::Own, nullptr, &m_work);
        if (!LineBeginsAt(text, next, current, true))
        {
            break;
        }
        m_starts.push_back(next);
        current = next;
    }
}

bool Flow::Apply(const std::string& text, const Edit& edit, size_t* first_line, size_t* last_line)
{
    m_text = &text;
    const std::string_view view = text;
    const int64_t delta = static_cast<int64_t>(edit.inserted) - static_cast<int64_t>(edit.removed);
    const size_t new_end = edit.begin + edit.inserted;
    const size_t containing = static_cast<size_t>(
        std::upper_bound(m_starts.begin(), m_starts.end(), edit.begin) - m_starts.begin() - 1);
    const size_t first = containing >= 2 ? containing - 2 : 0;
    std::vector<size_t> fresh;
    size_t tail = m_starts.size();
    size_t current = m_starts[first];
    for (;;)
    {
        const size_t next = NextLineStart(view, current, m_width, true, m_fonts, m_style,
                                          Policy::Own, nullptr, &m_work);
        if (!LineBeginsAt(view, next, current, true))
        {
            break;
        }
        if (next >= new_end)
        {
            const size_t old_position = static_cast<size_t>(static_cast<int64_t>(next) - delta);
            const auto found =
                std::lower_bound(m_starts.begin() + static_cast<std::ptrdiff_t>(first),
                                 m_starts.end(), old_position);
            if (found != m_starts.end() && *found == old_position)
            {
                tail = static_cast<size_t>(found - m_starts.begin());
                break;
            }
        }
        fresh.push_back(next);
        current = next;
    }
    std::vector<size_t> result(m_starts.begin(),
                               m_starts.begin() + static_cast<std::ptrdiff_t>(first) + 1);
    result.insert(result.end(), fresh.begin(), fresh.end());
    for (size_t index = tail; index < m_starts.size(); ++index)
    {
        result.push_back(static_cast<size_t>(static_cast<int64_t>(m_starts[index]) + delta));
    }
    const bool count_changed = result.size() != m_starts.size();
    if (first_line != nullptr)
    {
        *first_line = first;
    }
    if (last_line != nullptr)
    {
        *last_line = std::min(first + fresh.size() + 1, result.size() - 1);
    }
    m_starts = std::move(result);
    return count_changed;
}

int32_t Flow::Width() const
{
    return m_width;
}

uint64_t Flow::Work() const
{
    return m_work;
}

const std::vector<size_t>& Flow::LineStarts() const
{
    return m_starts;
}

std::string_view Flow::Content() const
{
    return m_text != nullptr ? std::string_view(*m_text) : std::string_view();
}

size_t Flow::LineCount() const
{
    return m_starts.size();
}

size_t Flow::LineBegin(size_t line) const
{
    return m_starts[line];
}

size_t Flow::LineStop(size_t line) const
{
    return line + 1 < m_starts.size() ? m_starts[line + 1] : Content().size();
}

int32_t Flow::LineHeight() const
{
    return m_line_height;
}

int32_t Flow::SpaceWidth() const
{
    return m_space;
}

const Cluster* Flow::LineClusters(size_t line, size_t* count) const
{
    const std::string_view text = Content();
    const size_t begin = LineBegin(line);
    const size_t end = LineEnd(line);
    m_scratch.resize(end - begin);
    *count =
        Shape(text.substr(0, end), begin, m_fonts, m_style, m_scratch.data(), m_scratch.size());
    return m_scratch.data();
}

const FontSet& Flow::Fonts() const
{
    return m_fonts;
}

} // namespace FeatherOS::Text

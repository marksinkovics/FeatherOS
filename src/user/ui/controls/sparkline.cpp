#include "sparkline.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

int64_t RoundedDivide(int64_t numerator, int64_t denominator)
{
    const int64_t half = denominator / 2;
    return numerator >= 0 ? (numerator + half) / denominator : -((-numerator + half) / denominator);
}

int32_t PointColumn(size_t count, size_t index, int32_t width)
{
    const size_t slot = Sparkline::MaximumPoints - count + index;
    return static_cast<int32_t>(static_cast<int64_t>(slot) * (width - 1) /
                                static_cast<int64_t>(Sparkline::MaximumPoints - 1));
}

int32_t PointRow(uint64_t value, uint64_t scale, int32_t range)
{
    if (scale == 0)
    {
        return range;
    }
    // Keeps 2 * range * scale inside 64 bits for a byte rate near 2^60.
    value = std::min(value, scale);
    while (scale > (uint64_t{1} << 40))
    {
        scale >>= 1;
        value >>= 1;
    }
    const uint64_t numerator = 2 * static_cast<uint64_t>(range) * (scale - value) + scale;
    return static_cast<int32_t>(numerator / (2 * scale));
}

} // namespace

Sparkline::Sparkline(Tone tone) : m_maximum(0), m_automatic(false), m_tone(tone)
{
    SetRole(Role::Image);
}

void Sparkline::SetPoints(const uint64_t* values, size_t count)
{
    const size_t kept = std::min(count, MaximumPoints);
    const uint64_t* first = values + (count - kept);
    if (m_points.size() == kept && std::equal(m_points.begin(), m_points.end(), first))
    {
        return;
    }
    m_points.assign(first, first + kept);
    Invalidate();
}

size_t Sparkline::Count() const
{
    return m_points.size();
}

uint64_t Sparkline::At(size_t index) const
{
    return index < m_points.size() ? m_points[index] : 0;
}

void Sparkline::SetMaximum(uint64_t maximum)
{
    if (m_automatic || m_maximum != maximum)
    {
        m_automatic = false;
        m_maximum = maximum;
        Invalidate();
    }
}

void Sparkline::SetAutoMaximum(uint64_t floor)
{
    if (!m_automatic || m_maximum != floor)
    {
        m_automatic = true;
        m_maximum = floor;
        Invalidate();
    }
}

uint64_t Sparkline::Ceiling() const
{
    if (!m_automatic)
    {
        return m_maximum;
    }
    uint64_t top = m_maximum;
    for (const uint64_t value : m_points)
    {
        top = std::max(top, value);
    }
    return top;
}

Tone Sparkline::GetTone() const
{
    return m_tone;
}

void Sparkline::SetTone(Tone tone)
{
    if (m_tone != tone)
    {
        m_tone = tone;
        Invalidate();
    }
}

int32_t Sparkline::LineTop(const uint64_t* values, size_t count, uint64_t scale, int32_t width,
                           int32_t height, int32_t line, int32_t x)
{
    if (count == 0 || count > MaximumPoints || x < 0 || x >= width || height < line)
    {
        return -1;
    }
    const int32_t range = height - line;
    if (x < PointColumn(count, 0, width))
    {
        return -1;
    }
    size_t next = 0;
    while (next + 1 < count && PointColumn(count, next, width) < x)
    {
        ++next;
    }
    const int32_t next_column = PointColumn(count, next, width);
    if (next == 0 || next_column == x)
    {
        return PointRow(values[next], scale, range);
    }
    const int32_t previous_column = PointColumn(count, next - 1, width);
    const int32_t from = PointRow(values[next - 1], scale, range);
    const int32_t to = PointRow(values[next], scale, range);
    if (next_column == previous_column)
    {
        return to;
    }
    return from + static_cast<int32_t>(
                      RoundedDivide(static_cast<int64_t>(to - from) * (x - previous_column),
                                    next_column - previous_column));
}

Size Sparkline::Measure(int32_t available_width)
{
    return {available_width == Unbounded ? Px(DefaultWidth) : available_width, Px(DefaultHeight)};
}

bool Sparkline::StateAffectsPaint() const
{
    return false;
}

void Sparkline::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle bounds = Bounds();
    const int32_t line = std::max(1, Px(LineWidth));
    const uint64_t scale = Ceiling();
    const Graphics::Color color = ToneColor(context.theme, m_tone);
    const Graphics::Color fill = Graphics::WithAlpha(color, FillAlpha);
    int32_t current =
        LineTop(m_points.data(), m_points.size(), scale, bounds.width, bounds.height, line, 0);
    for (int32_t x = 0; x < bounds.width; ++x)
    {
        const int32_t following = x + 1 < bounds.width
                                      ? LineTop(m_points.data(), m_points.size(), scale,
                                                bounds.width, bounds.height, line, x + 1)
                                      : current;
        if (current >= 0)
        {
            const int32_t top = following >= 0 ? std::min(current, following) : current;
            const int32_t bottom = following >= 0 ? std::max(current, following) : current;
            canvas.FillRectangle({x, top, 1, bottom - top + line}, color);
            const int32_t below = bottom + line;
            if (below < bounds.height)
            {
                canvas.FillRectangle({x, below, 1, bounds.height - below}, fill);
            }
        }
        current = following;
    }
}

} // namespace FeatherOS::UI

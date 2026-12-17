#include "lines.h"

#include "../graphics/canvas.h"
#include "segment.h"

#include <algorithm>

namespace FeatherOS::Text
{

namespace
{

int32_t Saturate(int64_t value)
{
    return value > INT32_MAX ? INT32_MAX
                             : (value < INT32_MIN ? INT32_MIN : static_cast<int32_t>(value));
}

bool IsSynthetic(const Cluster& cluster)
{
    return (cluster.flags & ClusterFlag::Synthetic) != 0;
}

} // namespace

void Lines::Hidden(uint32_t* begin, uint32_t* end) const
{
    *begin = 0;
    *end = 0;
}

bool Lines::HardBreaks() const
{
    return true;
}

bool Lines::LineEndsHard(size_t line) const
{
    const size_t begin = LineBegin(line);
    const size_t stop = LineStop(line);
    return HardBreaks() && stop > begin && Content()[stop - 1] == '\n';
}

size_t Lines::LineEnd(size_t line) const
{
    return LineEndsHard(line) ? LineStop(line) - 1 : LineStop(line);
}

int32_t Lines::LineWidth(size_t line, bool with_trailing_spaces) const
{
    size_t count = 0;
    const Cluster* clusters = LineClusters(line, &count);
    while (!with_trailing_spaces && count > 0 &&
           (clusters[count - 1].flags & ClusterFlag::Space) != 0)
    {
        --count;
    }
    return TotalAdvance(clusters, count);
}

size_t Lines::LineHolding(size_t offset) const
{
    size_t low = 0;
    size_t high = LineCount();
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (LineBegin(middle) <= offset)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

size_t Lines::LineOf(Caret caret) const
{
    const size_t line = LineHolding(caret.offset);
    if (caret.upstream && line > 0 && caret.offset == LineBegin(line) && !LineEndsHard(line - 1))
    {
        return line - 1;
    }
    return line;
}

int32_t Lines::PenAt(size_t line, size_t offset) const
{
    size_t count = 0;
    const Cluster* clusters = LineClusters(line, &count);
    uint32_t hidden_begin = 0;
    uint32_t hidden_end = 0;
    Hidden(&hidden_begin, &hidden_end);
    int64_t pen = 0;
    for (size_t index = 0; index < count; ++index)
    {
        const Cluster& cluster = clusters[index];
        const bool before = IsSynthetic(cluster) ? offset >= hidden_end : cluster.offset < offset;
        if (before)
        {
            pen += cluster.advance;
        }
    }
    return Saturate(pen);
}

int32_t Lines::CaretX(Caret caret) const
{
    return PenAt(LineOf(caret), caret.offset);
}

Rectangle Lines::CaretRectangle(Caret caret) const
{
    const size_t line = LineOf(caret);
    return {PenAt(line, caret.offset), Saturate(static_cast<int64_t>(line) * LineHeight()), 1,
            LineHeight()};
}

Caret Lines::HitTestLine(size_t line, int64_t x) const
{
    size_t count = 0;
    const Cluster* clusters = LineClusters(line, &count);
    uint32_t hidden_begin = 0;
    uint32_t hidden_end = 0;
    Hidden(&hidden_begin, &hidden_end);
    int64_t pen = 0;
    for (size_t index = 0; index < count; ++index)
    {
        const Cluster& cluster = clusters[index];
        if (IsSynthetic(cluster))
        {
            int64_t total = 0;
            while (index < count && IsSynthetic(clusters[index]))
            {
                total += clusters[index++].advance;
            }
            --index;
            if (x < pen + total)
            {
                return {2 * x < 2 * pen + total ? hidden_begin : hidden_end, false};
            }
            pen += total;
            continue;
        }
        if (2 * x < 2 * pen + cluster.advance)
        {
            return {cluster.offset, false};
        }
        pen += cluster.advance;
    }
    return {static_cast<uint32_t>(LineEnd(line)), !LineEndsHard(line) && line + 1 < LineCount()};
}

Caret Lines::HitTest(Point point) const
{
    const int32_t height = LineHeight();
    size_t line = 0;
    if (point.y > 0 && height > 0)
    {
        line = static_cast<size_t>(
            std::min<int64_t>(point.y / height, static_cast<int64_t>(LineCount()) - 1));
    }
    return HitTestLine(line, point.x);
}

size_t Lines::SelectionRectangles(size_t begin, size_t end, Rectangle* out, size_t capacity) const
{
    if (begin > end)
    {
        std::swap(begin, end);
    }
    if (begin == end || capacity == 0)
    {
        return 0;
    }
    size_t used = 0;
    for (size_t line = LineHolding(begin); line < LineCount() && LineBegin(line) < end; ++line)
    {
        const size_t line_end = LineEnd(line);
        const size_t from = std::max(begin, LineBegin(line));
        const size_t to = std::min(end, line_end);
        const int32_t x0 = PenAt(line, from);
        const int32_t x1 = PenAt(line, std::max(from, to));
        const Rectangle rectangle{x0, Saturate(static_cast<int64_t>(line) * LineHeight()),
                                  std::max(0, x1 - x0), LineHeight()};
        if (used < capacity)
        {
            out[used++] = rectangle;
            continue;
        }
        Rectangle& last = out[capacity - 1];
        const int64_t left = std::min(last.x, rectangle.x);
        const int64_t top = std::min(last.y, rectangle.y);
        const int64_t right =
            std::max<int64_t>(int64_t{last.x} + last.width, int64_t{rectangle.x} + rectangle.width);
        const int64_t bottom = std::max<int64_t>(int64_t{last.y} + last.height,
                                                 int64_t{rectangle.y} + rectangle.height);
        last = {Saturate(left), Saturate(top), Saturate(right - left), Saturate(bottom - top)};
    }
    return used;
}

Caret Lines::Move(Caret from, Motion motion, int32_t* goal_x) const
{
    const std::string_view text = Content();
    const size_t offset = std::min<size_t>(from.offset, text.size());
    const size_t line = LineOf(from);
    int32_t keep = -1;
    Caret result{static_cast<uint32_t>(offset), false};
    switch (motion)
    {
    case Motion::Left:
        result.offset = static_cast<uint32_t>(PreviousCluster(text, offset));
        break;
    case Motion::Right:
        result.offset = static_cast<uint32_t>(NextCluster(text, offset));
        break;
    case Motion::WordLeft:
        result.offset = static_cast<uint32_t>(PreviousWord(text, offset));
        break;
    case Motion::WordRight:
        result.offset = static_cast<uint32_t>(NextWord(text, offset));
        break;
    case Motion::LineStart:
        result.offset = static_cast<uint32_t>(LineBegin(line));
        break;
    case Motion::LineEnd:
        result = {static_cast<uint32_t>(LineEnd(line)),
                  !LineEndsHard(line) && line + 1 < LineCount()};
        break;
    case Motion::Up:
    case Motion::Down:
    {
        const int32_t x = goal_x != nullptr && *goal_x >= 0 ? *goal_x : PenAt(line, offset);
        keep = x;
        if (motion == Motion::Down)
        {
            result = line + 1 < LineCount() ? HitTestLine(line + 1, x)
                                            : Caret{static_cast<uint32_t>(text.size()), false};
        }
        else
        {
            result = line > 0 ? HitTestLine(line - 1, x) : Caret{0, false};
        }
        break;
    }
    }
    if (goal_x != nullptr)
    {
        *goal_x = keep;
    }
    return result;
}

size_t Lines::Range(size_t offset, Unit unit, size_t* end) const
{
    const std::string_view text = Content();
    offset = std::min(offset, text.size());
    switch (unit)
    {
    case Unit::Cluster:
    {
        const size_t begin = ClusterStart(text, offset);
        *end = NextCluster(text, begin);
        return begin;
    }
    case Unit::Word:
    {
        size_t begin = 0;
        WordAt(text, offset, &begin, end);
        return begin;
    }
    case Unit::Line:
    {
        const size_t line = LineHolding(offset);
        *end = LineStop(line);
        return LineBegin(line);
    }
    case Unit::Paragraph:
    {
        const size_t before = text.substr(0, offset).rfind('\n');
        const size_t after = text.find('\n', offset);
        *end = after == std::string_view::npos ? text.size() : after + 1;
        return before == std::string_view::npos ? 0 : before + 1;
    }
    }
    *end = offset;
    return offset;
}

void Lines::DrawLine(Graphics::Canvas& canvas, size_t line, Point origin,
                     Graphics::Color color) const
{
    size_t count = 0;
    const Cluster* clusters = LineClusters(line, &count);
    canvas.DrawClusters(Fonts(), clusters, count, origin.x, origin.y, color);
}

void Lines::DrawLineRuns(Graphics::Canvas& canvas, size_t line, Point origin, Graphics::Color color,
                         const ColorRun* runs, size_t run_count) const
{
    size_t count = 0;
    const Cluster* clusters = LineClusters(line, &count);
    const FontSet& fonts = Fonts();
    size_t run = 0;
    const auto color_of = [&](size_t index, size_t* cursor)
    {
        while (*cursor < run_count && runs[*cursor].end <= clusters[index].offset)
        {
            ++*cursor;
        }
        return *cursor < run_count && runs[*cursor].begin <= clusters[index].offset
                   ? runs[*cursor].color
                   : color;
    };
    int32_t x = origin.x;
    size_t index = 0;
    while (index < count)
    {
        const Graphics::Color piece = color_of(index, &run);
        size_t stop = index + 1;
        size_t probe = run;
        while (stop < count && color_of(stop, &probe) == piece)
        {
            ++stop;
        }
        x = canvas.DrawClusters(fonts, clusters + index, stop - index, x, origin.y, piece);
        index = stop;
    }
}

void Lines::Draw(Graphics::Canvas& canvas, Point origin, Graphics::Color color) const
{
    const Rectangle clip = canvas.Clip();
    const int64_t height = LineHeight();
    for (size_t line = 0; line < LineCount(); ++line)
    {
        const int64_t top = int64_t{origin.y} + static_cast<int64_t>(line) * height;
        const int64_t absolute = top + canvas.OriginY();
        if (absolute >= int64_t{clip.y} + clip.height)
        {
            break;
        }
        if (absolute + height <= clip.y)
        {
            continue;
        }
        DrawLine(canvas, line, {origin.x, Saturate(top)}, color);
    }
}

} // namespace FeatherOS::Text

#include "layout.h"

#include <algorithm>
#include <vector>

namespace FeatherOS::UI
{

namespace
{

constexpr int32_t MaximumStretch = 1 << 16;

struct Placed
{
    Widget* child;
    size_t index;
    Size size;
    Rectangle rect;
};

Insets CleanInsets(const Insets& insets)
{
    return {std::max(insets.left, 0), std::max(insets.top, 0), std::max(insets.right, 0),
            std::max(insets.bottom, 0)};
}

int64_t Horizontal(const Insets& insets)
{
    return static_cast<int64_t>(insets.left) + insets.right;
}

int64_t Vertical(const Insets& insets)
{
    return static_cast<int64_t>(insets.top) + insets.bottom;
}

Size MeasureChild(Widget& child, int32_t width)
{
    const Size size = child.Measure(width);
    return {std::max(size.width, 0), std::max(size.height, 0)};
}

// An unbounded width stays -1; any other is the space left for content, never negative.
int32_t InnerWidth(int32_t available_width, const Insets& padding)
{
    if (available_width < 0)
    {
        return Unbounded;
    }
    return Saturate(
        std::max<int64_t>(static_cast<int64_t>(available_width) - Horizontal(padding), 0));
}

std::vector<Placed> VisibleChildren(const Widget& parent)
{
    std::vector<Placed> children;
    for (size_t index = 0; index < parent.ChildCount(); ++index)
    {
        Widget* child = parent.ChildAt(index);
        if (child->Visible())
        {
            children.push_back({child, index, {0, 0}, {0, 0, 0, 0}});
        }
    }
    return children;
}

// A child that an earlier Arrange removed is not touched: it may be gone.
bool StillChild(const Widget& parent, const Placed& placed)
{
    if (parent.ChildAt(placed.index) == placed.child)
    {
        return true;
    }
    for (size_t index = 0; index < parent.ChildCount(); ++index)
    {
        if (parent.ChildAt(index) == placed.child)
        {
            return true;
        }
    }
    return false;
}

void ArrangeAll(Widget& parent, const std::vector<Placed>& children)
{
    for (const Placed& placed : children)
    {
        if (StillChild(parent, placed))
        {
            placed.child->Arrange(placed.rect);
        }
    }
}

int64_t Offset(Align align, int64_t space, int64_t size)
{
    switch (align)
    {
    case Align::Center:
        return (space - size) / 2;
    case Align::End:
        return space - size;
    case Align::Start:
    case Align::Fill:
        break;
    }
    return 0;
}

int32_t Stretch(const Widget& child)
{
    return std::clamp(child.Layout().stretch, 0, MaximumStretch);
}

// Gives `extra` to the stretching children by weight, the remainder pixels to the first ones.
std::vector<int64_t> Shares(const std::vector<Placed>& children, int64_t extra)
{
    std::vector<int64_t> shares(children.size(), 0);
    int64_t total = 0;
    for (const Placed& placed : children)
    {
        total += Stretch(*placed.child);
    }
    if (total == 0 || extra <= 0)
    {
        return shares;
    }
    int64_t given = 0;
    for (size_t index = 0; index < children.size(); ++index)
    {
        shares[index] = extra * Stretch(*children[index].child) / total;
        given += shares[index];
    }
    for (size_t index = 0; index < children.size() && given < extra; ++index)
    {
        if (Stretch(*children[index].child) > 0)
        {
            ++shares[index];
            ++given;
        }
    }
    return shares;
}

struct BoxPlan
{
    std::vector<Placed> children;
    Size content;
};

BoxPlan PlanColumn(const Widget& parent, int32_t spacing, const Insets& padding,
                   int32_t available_width, const Rectangle* bounds)
{
    BoxPlan plan{VisibleChildren(parent), {0, 0}};
    const int32_t inner = InnerWidth(available_width, padding);
    int64_t width = 0;
    int64_t height = 0;
    for (Placed& placed : plan.children)
    {
        placed.size = MeasureChild(*placed.child, inner);
        width = std::max<int64_t>(width, placed.size.width);
        height += placed.size.height;
    }
    if (!plan.children.empty())
    {
        height += static_cast<int64_t>(spacing) * static_cast<int64_t>(plan.children.size() - 1);
    }
    plan.content = {Saturate(width), Saturate(height)};
    if (bounds == nullptr)
    {
        return plan;
    }
    const int64_t extra = static_cast<int64_t>(bounds->height) - Vertical(padding) - height;
    const std::vector<int64_t> shares = Shares(plan.children, extra);
    const int64_t space = inner < 0 ? width : inner;
    int64_t y = padding.top;
    for (size_t index = 0; index < plan.children.size(); ++index)
    {
        Placed& placed = plan.children[index];
        const Align align = placed.child->Layout().align;
        const int64_t w =
            align == Align::Fill ? std::max<int64_t>(placed.size.width, space) : placed.size.width;
        const int64_t h = static_cast<int64_t>(placed.size.height) + shares[index];
        const int64_t x = padding.left + Offset(align, space, w);
        placed.rect = {Saturate(x), Saturate(y), Saturate(w), Saturate(h)};
        y += h + spacing;
    }
    return plan;
}

BoxPlan PlanRow(const Widget& parent, int32_t spacing, const Insets& padding,
                int32_t available_width, const Rectangle* bounds)
{
    BoxPlan plan{VisibleChildren(parent), {0, 0}};
    int64_t width = 0;
    for (Placed& placed : plan.children)
    {
        placed.size = MeasureChild(*placed.child, Unbounded);
        width += placed.size.width;
    }
    if (!plan.children.empty())
    {
        width += static_cast<int64_t>(spacing) * static_cast<int64_t>(plan.children.size() - 1);
    }
    const int32_t inner = InnerWidth(available_width, padding);
    // Only Arrange re-measures a stretched child at the width it grows to; Measure would call
    // every nested row twice and so double its cost per level. Wider never makes a child taller,
    // so the height Measure reports is at worst more than Arrange needs.
    const std::vector<int64_t> shares =
        bounds == nullptr || inner < 0 ? std::vector<int64_t>(plan.children.size(), 0)
                                       : Shares(plan.children, static_cast<int64_t>(inner) - width);
    int64_t height = 0;
    for (size_t index = 0; index < plan.children.size(); ++index)
    {
        Placed& placed = plan.children[index];
        if (shares[index] > 0)
        {
            const int32_t grown = Saturate(placed.size.width + shares[index]);
            placed.size = MeasureChild(*placed.child, grown);
            placed.size.width = grown;
        }
        height = std::max<int64_t>(height, placed.size.height);
    }
    plan.content = {Saturate(width), Saturate(height)};
    if (bounds == nullptr)
    {
        return plan;
    }
    const int64_t space =
        std::max<int64_t>(static_cast<int64_t>(bounds->height) - Vertical(padding), 0);
    int64_t x = padding.left;
    for (Placed& placed : plan.children)
    {
        const Align align = placed.child->Layout().align;
        const int64_t h = align == Align::Fill ? std::max<int64_t>(placed.size.height, space)
                                               : placed.size.height;
        const int64_t y = padding.top + Offset(align, space, h);
        placed.rect = {Saturate(x), Saturate(y), placed.size.width, Saturate(h)};
        x += static_cast<int64_t>(placed.size.width) + spacing;
    }
    return plan;
}

struct FlowPlan
{
    std::vector<Placed> children;
    Size content;
};

FlowPlan PlanFlow(const Widget& parent, int32_t horizontal, int32_t vertical, const Insets& padding,
                  int32_t available_width)
{
    FlowPlan plan{VisibleChildren(parent), {0, 0}};
    const int32_t inner = InnerWidth(available_width, padding);
    for (Placed& placed : plan.children)
    {
        placed.size = MeasureChild(*placed.child, inner);
    }
    int64_t y = 0;
    int64_t widest = 0;
    size_t first = 0;
    while (first < plan.children.size())
    {
        int64_t x = 0;
        int64_t line_height = 0;
        size_t end = first;
        while (end < plan.children.size())
        {
            const int64_t w = plan.children[end].size.width;
            const int64_t next = end == first ? w : x + horizontal + w;
            if (end != first && inner >= 0 && next > inner)
            {
                break;
            }
            x = next;
            line_height = std::max<int64_t>(line_height, plan.children[end].size.height);
            ++end;
        }
        int64_t cursor = 0;
        for (size_t index = first; index < end; ++index)
        {
            Placed& placed = plan.children[index];
            const int64_t offset = (line_height - placed.size.height) / 2;
            placed.rect = {Saturate(padding.left + cursor), Saturate(padding.top + y + offset),
                           placed.size.width, placed.size.height};
            cursor += static_cast<int64_t>(placed.size.width) + horizontal;
        }
        widest = std::max(widest, x);
        y += line_height + (end < plan.children.size() ? vertical : 0);
        first = end;
    }
    plan.content = {Saturate(widest), Saturate(y)};
    return plan;
}

struct GridPlan
{
    std::vector<Placed> children;
    int64_t width;
    int64_t height;
};

GridPlan PlanGrid(const Widget& parent, int32_t minimum, int32_t column_gap, int32_t row_gap,
                  const Insets& padding, int32_t available_width)
{
    GridPlan plan{VisibleChildren(parent), 0, 0};
    const int32_t least = std::max(minimum, 1);
    const int32_t inner = InnerWidth(available_width, padding);
    int64_t columns = 1;
    int64_t spanning = 0;
    for (const Placed& placed : plan.children)
    {
        spanning += placed.child->Layout().span ? 1 : 0;
    }
    if (inner >= 0)
    {
        columns = GridLayout::ColumnCount(inner, least, column_gap);
        const int64_t cells = static_cast<int64_t>(plan.children.size()) - spanning;
        if (spanning == 0 && cells < columns)
        {
            columns = std::max<int64_t>(cells, 1);
        }
    }
    const int64_t gaps = static_cast<int64_t>(column_gap) * (columns - 1);
    const int64_t room = std::max<int64_t>(inner < 0 ? least : inner, columns == 1 ? least : 0);
    const int64_t shared = std::max<int64_t>(room - gaps, 0);
    const int64_t base = shared / columns;
    const int64_t remainder = shared % columns;
    plan.width = shared + gaps;
    int64_t y = 0;
    int64_t column = 0;
    int64_t row_height = 0;
    bool first_row = true;
    size_t row_start = 0;
    const auto close_row = [&](size_t end)
    {
        if (end == row_start)
        {
            return;
        }
        if (!first_row)
        {
            y += row_gap;
        }
        for (size_t index = row_start; index < end; ++index)
        {
            plan.children[index].rect.y = Saturate(y);
        }
        y += row_height;
        first_row = false;
        row_height = 0;
        column = 0;
        row_start = end;
    };
    for (size_t index = 0; index < plan.children.size(); ++index)
    {
        Placed& placed = plan.children[index];
        if (placed.child->Layout().span)
        {
            close_row(index);
            const Size size = MeasureChild(*placed.child, Saturate(plan.width));
            placed.rect = {padding.left, 0, Saturate(plan.width), size.height};
            row_height = size.height;
            close_row(index + 1);
            continue;
        }
        const int64_t width = base + (column < remainder ? 1 : 0);
        const int64_t x = column * base + std::min(column, remainder) + column * column_gap;
        const Size size = MeasureChild(*placed.child, Saturate(width));
        placed.rect = {Saturate(padding.left + x), 0, Saturate(width), size.height};
        row_height = std::max<int64_t>(row_height, size.height);
        if (++column == columns)
        {
            close_row(index + 1);
        }
    }
    close_row(plan.children.size());
    plan.height = y;
    for (Placed& placed : plan.children)
    {
        placed.rect.y = Saturate(static_cast<int64_t>(placed.rect.y) + padding.top);
    }
    return plan;
}

Insets ScaledInsets(const Widget& widget, const Insets& design)
{
    return {widget.Px(design.left), widget.Px(design.top), widget.Px(design.right),
            widget.Px(design.bottom)};
}

} // namespace

Box::Box(Direction direction) : m_direction(direction), m_spacing(0), m_padding{0, 0, 0, 0} {}

void Box::SetSpacing(int32_t spacing)
{
    m_spacing = std::max(spacing, 0);
    InvalidateLayout();
}

void Box::SetPadding(const Insets& padding)
{
    m_padding = CleanInsets(padding);
    InvalidateLayout();
}

Size Box::Measure(int32_t available_width)
{
    const int32_t spacing = Px(m_spacing);
    const Insets padding = ScaledInsets(*this, m_padding);
    const BoxPlan plan = m_direction == Direction::Column
                             ? PlanColumn(*this, spacing, padding, available_width, nullptr)
                             : PlanRow(*this, spacing, padding, available_width, nullptr);
    return {Saturate(plan.content.width + Horizontal(padding)),
            Saturate(plan.content.height + Vertical(padding))};
}

void Box::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const Rectangle own = Bounds();
    const int32_t spacing = Px(m_spacing);
    const Insets padding = ScaledInsets(*this, m_padding);
    const BoxPlan plan = m_direction == Direction::Column
                             ? PlanColumn(*this, spacing, padding, own.width, &own)
                             : PlanRow(*this, spacing, padding, own.width, &own);
    ArrangeAll(*this, plan.children);
}

Flow::Flow() : m_horizontal(0), m_vertical(0), m_padding{0, 0, 0, 0} {}

void Flow::SetSpacing(int32_t horizontal, int32_t vertical)
{
    m_horizontal = std::max(horizontal, 0);
    m_vertical = std::max(vertical, 0);
    InvalidateLayout();
}

void Flow::SetPadding(const Insets& padding)
{
    m_padding = CleanInsets(padding);
    InvalidateLayout();
}

Size Flow::Measure(int32_t available_width)
{
    const Insets padding = ScaledInsets(*this, m_padding);
    const FlowPlan plan =
        PlanFlow(*this, Px(m_horizontal), Px(m_vertical), padding, available_width);
    return {Saturate(plan.content.width + Horizontal(padding)),
            Saturate(plan.content.height + Vertical(padding))};
}

void Flow::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const FlowPlan plan = PlanFlow(*this, Px(m_horizontal), Px(m_vertical),
                                   ScaledInsets(*this, m_padding), Bounds().width);
    ArrangeAll(*this, plan.children);
}

GridLayout::GridLayout() : m_minimum(1), m_column_gap(0), m_row_gap(0), m_padding{0, 0, 0, 0} {}

void GridLayout::SetMinimumColumnWidth(int32_t width)
{
    m_minimum = std::max(width, 1);
    InvalidateLayout();
}

void GridLayout::SetGaps(int32_t column_gap, int32_t row_gap)
{
    m_column_gap = std::max(column_gap, 0);
    m_row_gap = std::max(row_gap, 0);
    InvalidateLayout();
}

void GridLayout::SetPadding(const Insets& padding)
{
    m_padding = CleanInsets(padding);
    InvalidateLayout();
}

int32_t GridLayout::ColumnCount(int64_t width, int32_t minimum, int32_t gap)
{
    const int64_t least = std::max(minimum, 1);
    const int64_t between = std::max(gap, 0);
    if (width < 0)
    {
        return 1;
    }
    return Saturate(std::max<int64_t>((width + between) / (least + between), 1));
}

Size GridLayout::Measure(int32_t available_width)
{
    const Insets padding = ScaledInsets(*this, m_padding);
    const GridPlan plan =
        PlanGrid(*this, Px(m_minimum), Px(m_column_gap), Px(m_row_gap), padding, available_width);
    return {Saturate(plan.width + Horizontal(padding)), Saturate(plan.height + Vertical(padding))};
}

void GridLayout::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const GridPlan plan = PlanGrid(*this, Px(m_minimum), Px(m_column_gap), Px(m_row_gap),
                                   ScaledInsets(*this, m_padding), Bounds().width);
    ArrangeAll(*this, plan.children);
}

Size Stack::Measure(int32_t available_width)
{
    int64_t width = 0;
    int64_t height = 0;
    for (size_t index = 0; index < ChildCount(); ++index)
    {
        Widget* child = ChildAt(index);
        if (child->Visible())
        {
            const Size size = MeasureChild(*child, available_width);
            width = std::max<int64_t>(width, size.width);
            height = std::max<int64_t>(height, size.height);
        }
    }
    return {Saturate(width), Saturate(height)};
}

void Stack::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    std::vector<Placed> children = VisibleChildren(*this);
    const Rectangle own = Bounds();
    for (Placed& placed : children)
    {
        placed.rect = {0, 0, own.width, own.height};
    }
    ArrangeAll(*this, children);
}

bool Box::StateAffectsPaint() const
{
    return false;
}

bool Flow::StateAffectsPaint() const
{
    return false;
}

bool GridLayout::StateAffectsPaint() const
{
    return false;
}

bool Stack::StateAffectsPaint() const
{
    return false;
}

} // namespace FeatherOS::UI

#ifndef FEATHEROS_USER_UI_LAYOUT_H
#define FEATHEROS_USER_UI_LAYOUT_H

#include "widget.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::UI
{

// Every layout skips hidden children, never shrinks a child below its Measure (the child is
// clipped instead), and treats a negative spacing, gap or padding as 0. Spacing, gaps, padding and
// the grid's minimum column width are design pixels: they pass through Px, each value once.

// A row or a column. A child's size across the axis follows its `align`; along the axis it is
// its natural size plus a share of what is left over in proportion to its `stretch`, the
// remainder pixels going to the first stretching children. A row measures every child unbounded
// and, when arranged, again at the width a stretching child grows to.
class Box : public Widget
{
public:
    enum class Direction : uint8_t
    {
        Row,
        Column,
    };

    explicit Box(Direction direction);

    void SetSpacing(int32_t spacing);
    void SetPadding(const Insets& padding);

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    bool StateAffectsPaint() const override;

private:
    Direction m_direction;
    int32_t m_spacing;
    Insets m_padding;
};

// Children in a row that wraps, centred on the row's cross axis; unbounded, it is one row.
class Flow : public Widget
{
public:
    Flow();

    void SetSpacing(int32_t horizontal, int32_t vertical);
    void SetPadding(const Insets& padding);

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    bool StateAffectsPaint() const override;

private:
    int32_t m_horizontal;
    int32_t m_vertical;
    Insets m_padding;
};

// The prototype's `repeat(auto-fit, minmax(min, 1fr))`: as many equal columns of at least
// the minimum width as fit, with the remainder pixels given to the first columns, and empty
// columns collapsed when no child spans. A child whose layout is `span` takes a row across every
// column. A row is as tall as its tallest child, which sits at the row's top and is as wide as
// its cell. Unbounded, there is one column of the minimum width.
class GridLayout : public Widget
{
public:
    GridLayout();

    void SetMinimumColumnWidth(int32_t width);
    void SetGaps(int32_t column_gap, int32_t row_gap);
    void SetPadding(const Insets& padding);

    // The number of columns for a content width, as the layout uses it.
    static int32_t ColumnCount(int64_t width, int32_t minimum, int32_t gap);

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    bool StateAffectsPaint() const override;

private:
    int32_t m_minimum;
    int32_t m_column_gap;
    int32_t m_row_gap;
    Insets m_padding;
};

// Children over each other, each as large as the stack.
class Stack : public Widget
{
public:
    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    bool StateAffectsPaint() const override;
};

} // namespace FeatherOS::UI

#endif

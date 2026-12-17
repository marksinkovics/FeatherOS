#include "bar.h"

#include "../layout.h"
#include "../tokens.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

bool Shown(const Widget& slot)
{
    for (size_t index = 0; index < slot.ChildCount(); ++index)
    {
        if (slot.ChildAt(index)->Visible())
        {
            return true;
        }
    }
    return false;
}

class Row final : public Box
{
public:
    Row() : Box(Direction::Row)
    {
        SetSpacing(ControlBar::Gap);
        SetPadding(
            {ControlBar::RingRoom, ControlBar::Padding, ControlBar::RingRoom, ControlBar::Padding});
    }

    bool SemanticTransparent() const override
    {
        return true;
    }
};

// Unlike a Box, gives its child the width it has even when that is below the child's own measure.
class MiddleSlot final : public Widget
{
public:
    Size Measure(int32_t available_width) override
    {
        const Insets room = Room();
        Widget* child = Child();
        const Size size =
            child != nullptr
                ? child->Measure(available_width < 0
                                     ? available_width
                                     : std::max(available_width - room.left - room.right, 0))
                : Size{0, 0};
        return {Saturate(int64_t{size.width} + room.left + room.right),
                Saturate(int64_t{size.height} + room.top + room.bottom)};
    }

    void Arrange(const Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        if (Widget* child = Child())
        {
            const Insets room = Room();
            const int32_t width = std::max(bounds.width - room.left - room.right, 0);
            const int32_t space = std::max(bounds.height - room.top - room.bottom, 0);
            const int32_t height = std::min(child->Measure(width).height, space);
            child->Arrange({room.left, room.top + (space - height) / 2, width, height});
        }
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

private:
    Insets Room() const
    {
        return {Px(ControlBar::RingRoom), Px(ControlBar::Padding), Px(ControlBar::RingRoom),
                Px(ControlBar::Padding)};
    }

    Widget* Child() const
    {
        return ChildCount() > 0 ? ChildAt(0) : nullptr;
    }
};

} // namespace

ControlBar::ControlBar(Edge line, const char* label)
    : m_line(line), m_leading(nullptr), m_middle(nullptr), m_trailing(nullptr)
{
    SetRole(Role::Group);
    SetLabel(label);
    auto leading = std::make_unique<Row>();
    auto middle = std::make_unique<MiddleSlot>();
    auto trailing = std::make_unique<Row>();
    m_leading = leading.get();
    m_middle = middle.get();
    m_trailing = trailing.get();
    Add(std::move(leading));
    Add(std::move(middle));
    Add(std::move(trailing));
}

Widget& ControlBar::Place(Widget& slot, std::unique_ptr<Widget> child)
{
    LayoutParams params = child->Layout();
    params.align = Align::Center;
    child->SetLayout(params);
    return slot.Add(std::move(child));
}

Widget& ControlBar::AddLeading(std::unique_ptr<Widget> child)
{
    return Place(*m_leading, std::move(child));
}

Widget& ControlBar::SetMiddle(std::unique_ptr<Widget> child)
{
    while (m_middle->ChildCount() > 0)
    {
        m_middle->Remove(*m_middle->ChildAt(0));
    }
    return Place(*m_middle, std::move(child));
}

Widget& ControlBar::AddTrailing(std::unique_ptr<Widget> child)
{
    return Place(*m_trailing, std::move(child));
}

Widget* ControlBar::Middle() const
{
    return m_middle->ChildCount() > 0 ? m_middle->ChildAt(0) : nullptr;
}

bool ControlBar::SetChildVisible(Widget& child, bool visible)
{
    Widget* slot = child.Parent();
    if (slot != m_leading && slot != m_middle && slot != m_trailing)
    {
        return false;
    }
    child.SetVisible(visible);
    InvalidateLayout();
    return true;
}

Size ControlBar::Measure(int32_t available_width)
{
    const int32_t room = 2 * Px(RingRoom);
    int64_t width = 2 * int64_t{Px(Padding)};
    int64_t height = Px(ControlHeight) + 2 * int64_t{Px(Padding)};
    int64_t shown = 0;
    for (Widget* slot : {m_leading, m_middle, m_trailing})
    {
        if (Shown(*slot))
        {
            const Size size = slot->Measure(Unbounded);
            width += std::max(size.width - room, 0) + (shown > 0 ? Px(Gap) : 0);
            height = std::max<int64_t>(height, size.height);
            ++shown;
        }
    }
    const int32_t wanted = Saturate(width);
    return {available_width == Unbounded ? wanted : std::min(wanted, available_width),
            Saturate(height)};
}

// Each slot reaches RingRoom past its content and over the bar's height, so that the focus ring
// of its first and last child is not cut by the slot's clip.
void ControlBar::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const int32_t pad = Px(Padding);
    const int32_t gap = Px(Gap);
    const int32_t room = Px(RingRoom);
    const int32_t inner = std::max(bounds.width - 2 * pad, 0);
    const bool has_leading = Shown(*m_leading);
    const bool has_trailing = Shown(*m_trailing);

    const int32_t leading =
        has_leading ? std::min(std::max(m_leading->Measure(Unbounded).width - 2 * room, 0), inner)
                    : 0;
    const int32_t after_leading = has_leading ? leading + gap : 0;
    const int32_t trailing =
        has_trailing ? std::min(std::max(m_trailing->Measure(Unbounded).width - 2 * room, 0),
                                std::max(inner - after_leading, 0))
                     : 0;
    const int32_t before_trailing = has_trailing ? trailing + gap : 0;
    const int32_t middle = std::max(inner - after_leading - before_trailing, 0);

    m_leading->Arrange({pad - room, 0, leading + 2 * room, bounds.height});
    m_middle->Arrange({pad + after_leading - room, 0, middle + 2 * room, bounds.height});
    m_trailing->Arrange({pad + inner - trailing - room, 0, trailing + 2 * room, bounds.height});
}

void ControlBar::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Rectangle bounds = Bounds();
    const int32_t line = BorderWidth(context.theme);
    canvas.FillRectangle({0, 0, bounds.width, bounds.height}, context.theme.surface);
    const int32_t y = m_line == Edge::Bottom ? bounds.height - line : 0;
    canvas.FillRectangle({0, y, bounds.width, line}, context.theme.line);
}

bool ControlBar::StateAffectsPaint() const
{
    return false;
}

} // namespace FeatherOS::UI

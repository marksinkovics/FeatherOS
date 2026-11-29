#include "icon_grid.h"

#include "../../text/utf8.h"
#include "../art.h"
#include "../fade.h"
#include "../fonts.h"
#include "../layout.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyHome = 102;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyKeypadEnter = 96;

std::string_view TrimSpaces(std::string_view text)
{
    while (!text.empty() && text.front() == ' ')
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ')
    {
        text.remove_suffix(1);
    }
    return text;
}

} // namespace

IconGrid::IconGrid()
    : m_selected(None), m_hover(None), m_painted(0), m_columns(1), m_reveal_after_layout(false)
{
    SetRole(Role::IconGrid);
}

size_t IconGrid::Add(Item item)
{
    if (m_items.size() >= MaximumItems)
    {
        return None;
    }
    m_items.push_back(std::move(item));
    if (m_items.size() == 1)
    {
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
    return m_items.size() - 1;
}

size_t IconGrid::AddItem(std::string_view text, GlyphId glyph, Tone tone)
{
    return Add({std::string(text), glyph, std::nullopt, tone});
}

size_t IconGrid::AddAppItem(std::string_view text, AppId app)
{
    return Add({std::string(text), std::nullopt, app, Tone::Accent});
}

void IconGrid::RemoveItem(size_t index)
{
    if (index >= m_items.size())
    {
        return;
    }
    m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(index));
    m_hover = None;
    if (m_items.empty())
    {
        m_selected = None;
    }
    else if (m_selected != None && m_selected > index)
    {
        --m_selected;
    }
    else if (m_selected != None && m_selected == index)
    {
        m_selected = std::min(index, m_items.size() - 1);
    }
    if (m_items.empty())
    {
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
}

void IconGrid::Clear()
{
    if (m_items.empty())
    {
        return;
    }
    m_items.clear();
    m_selected = None;
    m_hover = None;
    FocusableChanged();
    Invalidate();
    InvalidateLayout();
}

size_t IconGrid::ItemCount() const
{
    return m_items.size();
}

const std::string& IconGrid::ItemText(size_t index) const
{
    static const std::string empty;
    return index < m_items.size() ? m_items[index].text : empty;
}

size_t IconGrid::Selected() const
{
    return m_selected;
}

void IconGrid::SetSelected(size_t index)
{
    Select(index < m_items.size() ? index : None);
}

void IconGrid::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

void IconGrid::SetOnActivated(std::function<void(size_t)> callback)
{
    m_on_activated = std::move(callback);
}

uint64_t IconGrid::PaintedCells() const
{
    return m_painted;
}

int32_t IconGrid::CellHeight()
{
    return Saturate(2 * int64_t{CellPaddingY} + IconSize + LabelGap +
                    int64_t{LabelLines} * FontOf(TypeRole::Body).LineHeight());
}

IconGrid::Plan IconGrid::PlanFor(int32_t width)
{
    const int32_t inner = std::max(0, Saturate(int64_t{width} - 2 * Padding));
    const int32_t columns = GridLayout::ColumnCount(inner, MinimumCellWidth, Gap);
    const int64_t shared = std::max<int64_t>(0, int64_t{inner} - int64_t{Gap} * (columns - 1));
    return {columns, shared / columns, shared % columns};
}

int32_t IconGrid::Columns() const
{
    return PlanFor(Bounds().width).columns;
}

Rectangle IconGrid::CellAtPosition(const Plan& plan, size_t index) const
{
    const int64_t row = static_cast<int64_t>(index / static_cast<size_t>(plan.columns));
    const int64_t column = static_cast<int64_t>(index % static_cast<size_t>(plan.columns));
    const int64_t x =
        Padding + column * plan.base + std::min(column, plan.remainder) + column * Gap;
    const int64_t width = plan.base + (column < plan.remainder ? 1 : 0);
    return {Saturate(x), Saturate(Padding + row * (int64_t{CellHeight()} + Gap)), Saturate(width),
            CellHeight()};
}

Rectangle IconGrid::CellRectangle(size_t index) const
{
    if (index >= m_items.size())
    {
        return {0, 0, 0, 0};
    }
    return CellAtPosition(PlanFor(Bounds().width), index);
}

size_t IconGrid::CellAt(Point point) const
{
    const int64_t x = int64_t{point.x} - Padding;
    const int64_t y = int64_t{point.y} - Padding;
    if (x < 0 || y < 0)
    {
        return None;
    }
    const int64_t pitch = int64_t{CellHeight()} + Gap;
    if (y % pitch >= CellHeight())
    {
        return None;
    }
    const Plan plan = PlanFor(Bounds().width);
    int64_t left = 0;
    int64_t column = -1;
    for (int64_t index = 0; index < plan.columns; ++index)
    {
        const int64_t width = plan.base + (index < plan.remainder ? 1 : 0);
        if (x < left + width)
        {
            column = index;
            break;
        }
        if (x < left + width + Gap)
        {
            return None;
        }
        left += width + Gap;
    }
    if (column < 0)
    {
        return None;
    }
    const int64_t index = y / pitch * plan.columns + column;
    return index < static_cast<int64_t>(m_items.size()) ? static_cast<size_t>(index) : None;
}

void IconGrid::SplitLabel(std::string_view text, int32_t width, std::string* first,
                          std::string* second)
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    first->clear();
    second->clear();
    std::string whole(text);
    if (font.MeasureText(whole.c_str()) <= width)
    {
        *first = std::move(whole);
        return;
    }
    int64_t pen = 0;
    size_t at = 0;
    size_t after_space = SIZE_MAX;
    size_t cut = text.size();
    while (at < text.size())
    {
        size_t used = 0;
        const char32_t code_point = Text::DecodeNext(text.data() + at, text.size() - at, &used);
        const int32_t advance = font.Advance(code_point);
        if (pen + advance > width && at > 0 && code_point != U' ')
        {
            cut = after_space != SIZE_MAX ? after_space : at;
            break;
        }
        pen += advance;
        at += used;
        if (code_point == U' ')
        {
            after_space = at;
        }
    }
    first->assign(TrimSpaces(text.substr(0, cut)));
    second->assign(TrimSpaces(text.substr(cut)));
}

Size IconGrid::Measure(int32_t available_width)
{
    const int32_t width =
        available_width != Unbounded ? available_width : 2 * Padding + MinimumCellWidth;
    const int64_t columns = PlanFor(width).columns;
    const int64_t rows = (static_cast<int64_t>(m_items.size()) + columns - 1) / columns;
    const int64_t height =
        2 * int64_t{Padding} + rows * CellHeight() + std::max<int64_t>(0, rows - 1) * Gap;
    return {width, Saturate(height)};
}

void IconGrid::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const int32_t columns = Columns();
    if (columns != m_columns)
    {
        m_columns = columns;
        m_reveal_after_layout = true;
        Invalidate();
    }
    if (m_reveal_after_layout)
    {
        m_reveal_after_layout = false;
        if (m_selected != None && Focused())
        {
            Reveal(CellRectangle(m_selected));
        }
    }
}

bool IconGrid::Focusable() const
{
    return !m_items.empty();
}

bool IconGrid::ShowsFocusRing() const
{
    return true;
}

int32_t IconGrid::FocusRadius() const
{
    return RadiusSmall;
}

bool IconGrid::StateAffectsPaint() const
{
    return false;
}

void IconGrid::InvalidateCell(size_t index)
{
    if (index < m_items.size())
    {
        Invalidate(CellRectangle(index));
    }
}

void IconGrid::SetHover(size_t index)
{
    if (index != m_hover)
    {
        InvalidateCell(m_hover);
        m_hover = index;
        InvalidateCell(m_hover);
    }
}

void IconGrid::Select(size_t index)
{
    if (index == m_selected)
    {
        if (index != None)
        {
            Reveal(CellRectangle(index));
        }
        return;
    }
    const size_t old = m_selected;
    m_selected = index;
    InvalidateCell(old);
    if (index != None)
    {
        InvalidateCell(index);
        Reveal(CellRectangle(index));
    }
}

void IconGrid::Choose(size_t index)
{
    if (index >= m_items.size() || index == m_selected)
    {
        return;
    }
    Select(index);
    if (m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(index);
    }
}

void IconGrid::Activate(size_t index)
{
    if (index < m_items.size() && m_on_activated)
    {
        const std::function<void(size_t)> callback = m_on_activated;
        callback(index);
    }
}

bool IconGrid::OnPointer(const PointerEvent& event)
{
    switch (event.kind)
    {
    case PointerKind::Enter:
    case PointerKind::Move:
        SetHover(CellAt(event.position));
        return false;
    case PointerKind::Leave:
        SetHover(None);
        return false;
    case PointerKind::Press:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        const size_t cell = CellAt(event.position);
        if (cell == None)
        {
            return true;
        }
        Choose(cell);
        if (event.click_count == 2 && m_selected == cell)
        {
            Activate(cell);
        }
        return true;
    }
    default:
        return false;
    }
}

bool IconGrid::OnKey(const KeyEvent& event)
{
    const uint8_t blockers = Mask(Modifier::Control) | Mask(Modifier::Alt) | Mask(Modifier::Super);
    if (m_items.empty() || (event.modifiers & blockers) != 0)
    {
        return false;
    }
    const size_t count = m_items.size();
    const size_t columns = static_cast<size_t>(Columns());
    size_t target;
    switch (event.code)
    {
    case KeyLeft:
        target = m_selected == None ? count - 1 : (m_selected > 0 ? m_selected - 1 : 0);
        break;
    case KeyRight:
        target = m_selected == None ? 0 : std::min(m_selected + 1, count - 1);
        break;
    case KeyUp:
        target = m_selected == None ? count - 1
                                    : (m_selected >= columns ? m_selected - columns : m_selected);
        break;
    case KeyDown:
        if (m_selected == None)
        {
            target = 0;
        }
        else if (m_selected + columns < count)
        {
            target = m_selected + columns;
        }
        else
        {
            const bool below = m_selected / columns < (count - 1) / columns;
            target = below ? count - 1 : m_selected;
        }
        break;
    case KeyHome:
        target = 0;
        break;
    case KeyEnd:
        target = count - 1;
        break;
    case KeyEnter:
    case KeyKeypadEnter:
    {
        const size_t selected = m_selected;
        if (event.action == KeyAction::Press && selected != None)
        {
            Activate(selected);
        }
        return selected != None;
    }
    default:
        return false;
    }
    if (event.action != KeyAction::Release)
    {
        Choose(target);
    }
    return true;
}

void IconGrid::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    if (!Faded(*this))
    {
        PaintGrid(canvas, context.theme);
        return;
    }
    const Rectangle bounds = Bounds();
    PaintFaded(canvas, {0, 0, bounds.width, bounds.height}, DisabledOpacity,
               [&](Graphics::Canvas& scratch) { PaintGrid(scratch, context.theme); });
}

void IconGrid::PaintGrid(Graphics::Canvas& canvas, const Theme& theme)
{
    if (m_items.empty())
    {
        return;
    }
    const Rectangle clip = canvas.Clip();
    const int64_t clip_top = int64_t{clip.y} - canvas.OriginY();
    const int64_t clip_bottom = clip_top + clip.height;
    const Plan plan = PlanFor(Bounds().width);
    const int64_t pitch = int64_t{CellHeight()} + Gap;
    const int64_t rows = (static_cast<int64_t>(m_items.size()) + plan.columns - 1) / plan.columns;
    const int64_t first_row = std::clamp<int64_t>((clip_top - Padding) / pitch, 0, rows);
    const int64_t last_row = std::min<int64_t>(rows - 1, (clip_bottom - 1 - Padding) / pitch);
    for (int64_t row = first_row; row <= last_row; ++row)
    {
        for (int64_t column = 0; column < plan.columns; ++column)
        {
            const size_t index = static_cast<size_t>(row * plan.columns + column);
            if (index >= m_items.size())
            {
                break;
            }
            PaintCell(canvas, theme, CellAtPosition(plan, index), m_items[index],
                      index == m_selected, index == m_hover);
        }
    }
}

void IconGrid::PaintCell(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& cell,
                         const Item& item, bool selected, bool hovered)
{
    const Graphics::Font& font = FontOf(TypeRole::Body);
    ++m_painted;
    if (selected)
    {
        canvas.FillRoundedRectangle(cell, RadiusMedium, theme.accent_soft);
    }
    else if (hovered)
    {
        canvas.FillRoundedRectangle(cell, RadiusMedium, theme.raised);
    }
    const Rectangle icon{cell.x + (cell.width - IconSize) / 2, cell.y + CellPaddingY, IconSize,
                         IconSize};
    if (item.app)
    {
        DrawAppTile(canvas, icon, MakeAppTile(*item.app, theme), TileStyle::Full);
    }
    else if (item.glyph)
    {
        DrawGlyph(canvas, *item.glyph, icon,
                  item.tone == Tone::Accent ? theme.accent : theme.muted);
    }
    const int32_t line = font.LineHeight();
    const int32_t label_width = std::max(0, cell.width - 2 * CellPaddingX);
    std::string lines[2];
    SplitLabel(item.text, label_width, &lines[0], &lines[1]);
    for (int32_t index = 0; index < LabelLines; ++index)
    {
        const std::string& text = lines[index];
        if (text.empty())
        {
            continue;
        }
        const Rectangle area{cell.x + CellPaddingX, icon.y + IconSize + LabelGap + index * line,
                             label_width, line};
        const int32_t width = font.MeasureText(text.c_str());
        if (width <= label_width)
        {
            canvas.DrawText(font, area.x + (label_width - width) / 2, area.y, text.c_str(),
                            theme.text);
        }
        else
        {
            canvas.DrawTextEllipsis(font, area, text.c_str(), theme.text);
        }
    }
}

} // namespace FeatherOS::UI

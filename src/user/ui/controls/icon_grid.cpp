#include "icon_grid.h"

#include "../../text/layout.h"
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
    m_keys.Add();
    if (m_items.size() == 1)
    {
        FocusableChanged();
    }
    Invalidate();
    InvalidateLayout();
    Notify(SemanticEvent::Children);
    return m_items.size() - 1;
}

size_t IconGrid::AddItem(std::string_view text, GlyphId glyph, Tone tone)
{
    return Add({std::string(text), glyph, std::nullopt, tone, std::nullopt});
}

size_t IconGrid::AddAppItem(std::string_view text, AppId app)
{
    return Add({std::string(text), std::nullopt, app, Tone::Accent, std::nullopt});
}

size_t IconGrid::AddTileItem(std::string_view text, GlyphId glyph, uint32_t color)
{
    return Add({std::string(text), glyph, std::nullopt, Tone::Accent, color});
}

void IconGrid::RemoveItem(size_t index)
{
    m_drop_target = None;
    if (index >= m_items.size())
    {
        return;
    }
    m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(index));
    m_keys.Remove(index);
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
    Notify(SemanticEvent::Children);
}

void IconGrid::Clear()
{
    m_drop_target = None;
    if (m_items.empty())
    {
        return;
    }
    m_items.clear();
    m_keys.Clear();
    m_selected = None;
    m_hover = None;
    FocusableChanged();
    Invalidate();
    InvalidateLayout();
    Notify(SemanticEvent::Children);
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

void IconGrid::SetActivateOnClick(bool on)
{
    m_activate_on_click = on;
}

void IconGrid::SetOnActivated(std::function<void(size_t)> callback)
{
    m_on_activated = std::move(callback);
}

uint64_t IconGrid::PaintedCells() const
{
    return m_painted;
}

int32_t IconGrid::CellHeight(int32_t text_scale, int32_t scale)
{
    return Saturate(2 * int64_t{ScalePx(CellPaddingY, scale)} + ScalePx(IconSize, scale) +
                    ScalePx(LabelGap, scale) +
                    int64_t{LabelLines} *
                        FontSetOf(StyleOf(TypeRole::Body, text_scale)).LineHeight());
}

IconGrid::Plan IconGrid::PlanFor(int32_t width) const
{
    const int32_t inner = std::max(0, Saturate(int64_t{width} - int64_t{2} * Px(Padding)));
    const int32_t columns = GridLayout::ColumnCount(inner, Px(MinimumCellWidth), Px(Gap));
    const int64_t shared = std::max<int64_t>(0, int64_t{inner} - int64_t{Px(Gap)} * (columns - 1));
    return {columns, shared / columns, shared % columns};
}

uint32_t IconGrid::KeyAt(size_t index) const
{
    return m_keys.KeyAt(index);
}

size_t IconGrid::IndexOf(uint32_t key) const
{
    const size_t index = m_keys.IndexOf(key);
    return index == SIZE_MAX ? None : index;
}

bool IconGrid::Describe(uint32_t sub, SemanticNode* node) const
{
    if (sub == 0)
    {
        if (!Widget::Describe(0, node))
        {
            return false;
        }
        node->set_size = static_cast<uint32_t>(m_items.size());
        if (m_selected != None)
        {
            node->value = m_items[m_selected].text;
        }
        return true;
    }
    const size_t index = IndexOf(sub);
    if (index == None)
    {
        return false;
    }
    DescribeItem(node, sub, {Id(), 0}, Role::ListItem, m_items[index].text, CellRectangle(index),
                 Mask(Action::Press) | Mask(Action::Select));
    node->states |= index == m_selected ? Mask(State::Selected) : 0;
    node->set_size = static_cast<uint32_t>(m_items.size());
    node->set_index = static_cast<uint32_t>(index + 1);
    return true;
}

size_t IconGrid::SemanticChildren(uint32_t sub, size_t first, NodeId* out, size_t capacity,
                                  size_t* total) const
{
    std::vector<NodeId> nodes;
    if (sub == 0 && !m_items.empty())
    {
        size_t from = 1;
        size_t to = 0;
        Rectangle visible;
        if (VisiblePart(*this, {0, 0, Bounds().width, Bounds().height}, &visible))
        {
            const int64_t pitch = int64_t{CellHeight(TextScale(), Scale())} + Px(Gap);
            const int64_t columns = PlanFor(Bounds().width).columns;
            const int64_t top = std::max<int64_t>(0, (int64_t{visible.y} - Px(Padding)) / pitch);
            const int64_t bottom = std::max<int64_t>(
                0, (int64_t{visible.y} + visible.height - 1 - Px(Padding)) / pitch);
            from = static_cast<size_t>(top * columns);
            to = static_cast<size_t>(
                std::min((bottom + 1) * columns - 1, static_cast<int64_t>(m_items.size()) - 1));
        }
        for (size_t index = from; index <= to && to < m_items.size(); ++index)
        {
            nodes.push_back({Id(), m_keys.KeyAt(index)});
        }
        if (m_selected != None && (m_selected < from || m_selected > to))
        {
            const NodeId selected{Id(), m_keys.KeyAt(m_selected)};
            nodes.insert(m_selected < from ? nodes.begin() : nodes.end(), selected);
        }
    }
    return SliceNodes(nodes, first, out, capacity, total);
}

bool IconGrid::Perform(uint32_t sub, Action action, int32_t value, std::string_view text)
{
    const size_t index = sub == 0 ? None : IndexOf(sub);
    if (index == None)
    {
        return Widget::Perform(sub, action, value, text);
    }
    switch (action)
    {
    case Action::Press:
        Choose(index);
        Activate(index);
        return true;
    case Action::Select:
        Choose(index);
        return true;
    case Action::Reveal:
        Reveal(CellRectangle(index));
        return true;
    default:
        return false;
    }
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
        Px(Padding) + column * plan.base + std::min(column, plan.remainder) + column * Px(Gap);
    const int64_t width = plan.base + (column < plan.remainder ? 1 : 0);
    return {Saturate(x),
            Saturate(Px(Padding) + row * (int64_t{CellHeight(TextScale(), Scale())} + Px(Gap))),
            Saturate(width), CellHeight(TextScale(), Scale())};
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
    const int64_t x = int64_t{point.x} - Px(Padding);
    const int64_t y = int64_t{point.y} - Px(Padding);
    if (x < 0 || y < 0)
    {
        return None;
    }
    const int64_t pitch = int64_t{CellHeight(TextScale(), Scale())} + Px(Gap);
    if (y % pitch >= CellHeight(TextScale(), Scale()))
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
        if (x < left + width + Px(Gap))
        {
            return None;
        }
        left += width + Px(Gap);
    }
    if (column < 0)
    {
        return None;
    }
    const int64_t index = y / pitch * plan.columns + column;
    return index < static_cast<int64_t>(m_items.size()) ? static_cast<size_t>(index) : None;
}

void IconGrid::SplitLabel(std::string_view text, int32_t width, std::string* first,
                          std::string* second, int32_t scale)
{
    const Text::Style style = StyleOf(TypeRole::Body, scale);
    first->clear();
    second->clear();
    std::vector<Text::Cluster> clusters;
    uint64_t work = 0;
    const size_t cut = Text::NextLineStart(text, 0, width, false, FontSetOf(style), style,
                                           Text::Policy::Own, &clusters, &work);
    if (cut == text.size() && Text::TotalAdvance(clusters.data(), clusters.size()) <= width)
    {
        first->assign(text);
        return;
    }
    first->assign(TrimSpaces(text.substr(0, cut)));
    second->assign(TrimSpaces(text.substr(cut)));
}

Size IconGrid::Measure(int32_t available_width)
{
    const int32_t width =
        available_width != Unbounded ? available_width : 2 * Px(Padding) + Px(MinimumCellWidth);
    const int64_t columns = PlanFor(width).columns;
    const int64_t rows = (static_cast<int64_t>(m_items.size()) + columns - 1) / columns;
    const int64_t height = 2 * int64_t{Px(Padding)} + rows * CellHeight(TextScale(), Scale()) +
                           std::max<int64_t>(0, rows - 1) * Px(Gap);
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
    return Px(RadiusSmall);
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

void IconGrid::SetDropTarget(size_t index)
{
    if (index != m_drop_target)
    {
        InvalidateCell(m_drop_target);
        m_drop_target = index;
        InvalidateCell(m_drop_target);
    }
}

size_t IconGrid::DropTarget() const
{
    return m_drop_target;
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
    Notify(SemanticEvent::Selection);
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
        if (m_activate_on_click)
        {
            // No on_changed, which could remove the grid before the activation.
            Select(cell);
            Activate(cell);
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
    const int64_t pitch = int64_t{CellHeight(TextScale(), Scale())} + Px(Gap);
    const int64_t rows = (static_cast<int64_t>(m_items.size()) + plan.columns - 1) / plan.columns;
    const int64_t first_row = std::clamp<int64_t>((clip_top - Px(Padding)) / pitch, 0, rows);
    const int64_t last_row = std::min<int64_t>(rows - 1, (clip_bottom - 1 - Px(Padding)) / pitch);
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
            if (index == m_drop_target)
            {
                canvas.StrokeRoundedRectangle(CellAtPosition(plan, index), Px(RadiusMedium), Px(2),
                                              theme.accent);
            }
        }
    }
}

void IconGrid::PaintCell(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& cell,
                         const Item& item, bool selected, bool hovered)
{
    const Text::Style style = TextStyle(TypeRole::Body);
    ++m_painted;
    if (selected)
    {
        canvas.FillRoundedRectangle(cell, Px(RadiusMedium), theme.accent_soft);
    }
    else if (hovered)
    {
        canvas.FillRoundedRectangle(cell, Px(RadiusMedium), theme.raised);
    }
    const Rectangle icon{cell.x + (cell.width - Px(IconSize)) / 2, cell.y + Px(CellPaddingY),
                         Px(IconSize), Px(IconSize)};
    if (item.app)
    {
        DrawAppTile(canvas, icon, MakeAppTile(*item.app, theme), TileStyle::Full, Scale());
    }
    else if (item.color && item.glyph)
    {
        AppTile tile = MakeAppTile(AppId::Settings, theme);
        tile.glyph = *item.glyph;
        tile.color = 0xFF000000U | *item.color;
        DrawAppTile(canvas, icon, tile, TileStyle::Full, Scale());
    }
    else if (item.glyph)
    {
        DrawGlyph(canvas, *item.glyph, icon,
                  item.tone == Tone::Accent ? theme.accent : theme.muted);
    }
    const int32_t line = FontSetOf(style).LineHeight();
    const int32_t label_width = std::max(0, cell.width - 2 * Px(CellPaddingX));
    std::string lines[2];
    SplitLabel(item.text, label_width, &lines[0], &lines[1], TextScale());
    for (int32_t index = 0; index < LabelLines; ++index)
    {
        const std::string& text = lines[index];
        if (text.empty())
        {
            continue;
        }
        const Rectangle area{cell.x + Px(CellPaddingX),
                             icon.y + Px(IconSize) + Px(LabelGap) + index * line, label_width,
                             line};
        const Text::Layout& whole = m_cache.Lay(text, style);
        const int32_t width = whole.Extent().width;
        if (width <= label_width)
        {
            whole.Draw(canvas, {area.x + (label_width - width) / 2, area.y}, theme.text);
        }
        else
        {
            canvas.DrawLayout(m_cache.Line(text, style, label_width), area, theme.text);
        }
    }
}

} // namespace FeatherOS::UI

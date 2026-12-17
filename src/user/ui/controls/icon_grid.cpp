#include "icon_grid.h"

#include "../../text/layout.h"
#include "../art.h"
#include "../fade.h"
#include "../fonts.h"
#include "../layout.h"

#include <algorithm>
#include <utility>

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
constexpr uint16_t KeyA = 30;
constexpr uint32_t BandAlpha = 0x33;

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
    m_marks.push_back(false);
    m_word_stale = true;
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
    if (m_marks[index])
    {
        --m_mark_count;
    }
    m_marks.erase(m_marks.begin() + static_cast<std::ptrdiff_t>(index));
    m_word_stale = true;
    m_keys.Remove(index);
    m_hover = None;
    m_pending = None;
    m_collapsed_cell = None;
    if (m_anchor == index)
    {
        m_anchor = None;
    }
    else if (m_anchor != None && m_anchor > index)
    {
        --m_anchor;
    }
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
    if (m_multiple && m_selected != None && !m_marks[m_selected])
    {
        if (m_mark_count > 0)
        {
            m_selected = static_cast<size_t>(std::find(m_marks.begin(), m_marks.end(), true) -
                                             m_marks.begin());
        }
        else
        {
            m_marks[m_selected] = true;
            m_mark_count = 1;
        }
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
    m_marks.clear();
    m_mark_count = 0;
    m_anchor = None;
    m_pending = None;
    m_collapsed_cell = None;
    m_word_stale = true;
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

void IconGrid::SetMultipleSelection(bool on)
{
    m_multiple = on;
    std::vector<bool> marks(m_items.size(), false);
    if (m_selected != None)
    {
        marks[m_selected] = true;
    }
    ApplyMarks(std::move(marks), m_selected);
}

bool IconGrid::IsSelected(size_t index) const
{
    return m_multiple ? index < m_marks.size() && m_marks[index]
                      : index == m_selected && index != None;
}

size_t IconGrid::SelectedCount() const
{
    return m_multiple ? m_mark_count : (m_selected != None ? 1 : 0);
}

std::vector<size_t> IconGrid::SelectedItems() const
{
    std::vector<size_t> items;
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        if (IsSelected(index))
        {
            items.push_back(index);
        }
    }
    return items;
}

void IconGrid::SetSelectedItems(const std::vector<size_t>& items, size_t lead)
{
    if (!m_multiple)
    {
        SetSelected(lead);
        return;
    }
    std::vector<bool> marks(m_items.size(), false);
    for (const size_t index : items)
    {
        if (index < marks.size())
        {
            marks[index] = true;
        }
    }
    m_anchor = lead < marks.size() && marks[lead] ? lead : None;
    ApplyMarks(std::move(marks), lead);
    if (m_selected != None)
    {
        Reveal(CellRectangle(m_selected));
    }
}

Rectangle IconGrid::Band() const
{
    return m_banding ? m_band : Rectangle{0, 0, 0, 0};
}

std::vector<bool> IconGrid::Range(size_t from, size_t to) const
{
    std::vector<bool> marks(m_items.size(), false);
    for (size_t index = std::min(from, to); index <= std::max(from, to) && index < marks.size();
         ++index)
    {
        marks[index] = true;
    }
    return marks;
}

bool IconGrid::ApplyMarks(std::vector<bool> marks, size_t lead)
{
    size_t count = 0;
    bool changed = false;
    for (size_t index = 0; index < marks.size(); ++index)
    {
        count += marks[index] ? 1 : 0;
        if (marks[index] != m_marks[index])
        {
            InvalidateCell(index);
            changed = true;
        }
    }
    if (count == 0)
    {
        lead = None;
    }
    else if (lead >= marks.size() || !marks[lead])
    {
        lead = static_cast<size_t>(std::find(marks.begin(), marks.end(), true) - marks.begin());
    }
    m_marks = std::move(marks);
    m_mark_count = count;
    if (lead != m_selected)
    {
        m_selected = lead;
        changed = true;
    }
    if (changed)
    {
        if (m_selected != None)
        {
            Reveal(CellRectangle(m_selected));
        }
        Notify(SemanticEvent::Selection);
    }
    return changed;
}

void IconGrid::ChooseMarks(std::vector<bool> marks, size_t lead)
{
    if (ApplyMarks(std::move(marks), lead) && m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(m_selected);
    }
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

int32_t IconGrid::CellHeight(int32_t text_scale, int32_t scale, int32_t icon_size)
{
    return Saturate(2 * int64_t{ScalePx(CellPaddingY, scale)} + ScalePx(icon_size, scale) +
                    ScalePx(LabelGap, scale) +
                    int64_t{LabelLines} *
                        FontSetOf(StyleOf(TypeRole::Body, text_scale)).LineHeight());
}

void IconGrid::SetIconSize(int32_t design_px)
{
    design_px = std::clamp(design_px, 16, MaximumIconSize);
    if (design_px != m_icon_size)
    {
        m_icon_size = design_px;
        m_word_stale = true;
        InvalidateLayout();
        Invalidate();
    }
}

int32_t IconGrid::IconSizeDesign() const
{
    return m_icon_size;
}

void IconGrid::SetWholeWords(bool on)
{
    if (on != m_whole_words)
    {
        m_whole_words = on;
        m_word_stale = true;
        InvalidateLayout();
    }
}

int32_t IconGrid::MinimumCell() const
{
    const int32_t floor = Px(std::max(MinimumCellWidth, m_icon_size + 2 * IconPadding));
    if (!m_whole_words)
    {
        return floor;
    }
    if (m_word_stale || m_word_text_scale != TextScale() || m_word_scale != Scale())
    {
        const Text::Style style = TextStyle(TypeRole::Body);
        int32_t widest = 0;
        for (const Item& item : m_items)
        {
            std::string_view rest = item.text;
            while (!rest.empty())
            {
                const size_t end = std::min(rest.find(' '), rest.size());
                if (end > 0)
                {
                    widest = std::max(widest, m_cache.Width(rest.substr(0, end), style));
                }
                rest.remove_prefix(std::min(end + 1, rest.size()));
            }
        }
        m_word_width = widest;
        m_word_text_scale = TextScale();
        m_word_scale = Scale();
        m_word_stale = false;
    }
    return std::max(floor, Saturate(int64_t{m_word_width} + 2 * int64_t{Px(CellPaddingX)}));
}

IconGrid::Plan IconGrid::PlanFor(int32_t width) const
{
    const int32_t inner = std::max(0, Saturate(int64_t{width} - int64_t{2} * Px(Padding)));
    const int32_t columns = GridLayout::ColumnCount(inner, MinimumCell(), Px(Gap));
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
    node->states |= IsSelected(index) ? Mask(State::Selected) : 0;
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
            const int64_t pitch = int64_t{CellHeight(TextScale(), Scale(), m_icon_size)} + Px(Gap);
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
            Saturate(Px(Padding) +
                     row * (int64_t{CellHeight(TextScale(), Scale(), m_icon_size)} + Px(Gap))),
            Saturate(width), CellHeight(TextScale(), Scale(), m_icon_size)};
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
    const int64_t pitch = int64_t{CellHeight(TextScale(), Scale(), m_icon_size)} + Px(Gap);
    if (y % pitch >= CellHeight(TextScale(), Scale(), m_icon_size))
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
        available_width != Unbounded ? available_width : 2 * Px(Padding) + MinimumCell();
    const int64_t columns = PlanFor(width).columns;
    const int64_t rows = (static_cast<int64_t>(m_items.size()) + columns - 1) / columns;
    const int64_t height = 2 * int64_t{Px(Padding)} +
                           rows * CellHeight(TextScale(), Scale(), m_icon_size) +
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
    if (m_multiple)
    {
        m_anchor = index;
        ApplyMarks(index == None ? std::vector<bool>(m_items.size(), false) : Range(index, index),
                   index);
        if (index != None)
        {
            Reveal(CellRectangle(index));
        }
        return;
    }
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
    if (index >= m_items.size() || (index == m_selected && SelectedCount() == 1))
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
        if (m_pending != None)
        {
            const int64_t dx = int64_t{event.position.x} - m_press.x;
            const int64_t dy = int64_t{event.position.y} - m_press.y;
            if (dx * dx + dy * dy > int64_t{Px(4)} * Px(4))
            {
                m_pending = None;
            }
        }
        if (m_banding)
        {
            MoveBand(event.position);
        }
        return false;
    case PointerKind::Leave:
        SetHover(None);
        return false;
    case PointerKind::Release:
        EndBand();
        if (const size_t pending = std::exchange(m_pending, None); pending != None)
        {
            m_collapsed_from = m_marks;
            m_collapsed_cell = pending;
            m_anchor = pending;
            ChooseMarks(Range(pending, pending), pending);
        }
        return false;
    case PointerKind::Cancel:
        EndBand();
        m_pending = None;
        return false;
    case PointerKind::Press:
    {
        if (event.button != Button::Left)
        {
            return false;
        }
        const size_t cell = CellAt(event.position);
        if (m_multiple && !m_activate_on_click)
        {
            return PressMultiple(event, cell);
        }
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

bool IconGrid::PressMultiple(const PointerEvent& event, size_t cell)
{
    EndBand();
    m_pending = None;
    m_press = event.position;
    const size_t collapsed = std::exchange(m_collapsed_cell, None);
    const bool toggle = (event.modifiers & (Mask(Modifier::Super) | Mask(Modifier::Control))) != 0;
    const bool shift = (event.modifiers & Mask(Modifier::Shift)) != 0;
    if (cell == None)
    {
        if (!toggle && !shift)
        {
            m_anchor = None;
            ChooseMarks(std::vector<bool>(m_items.size(), false), None);
        }
        m_banding = true;
        m_band_modifiers = toggle ? Mask(Modifier::Super) : (shift ? Mask(Modifier::Shift) : 0);
        m_band_base = m_marks;
        m_band = {event.position.x, event.position.y, 0, 0};
        return true;
    }
    if (toggle)
    {
        std::vector<bool> marks = m_marks;
        marks[cell] = !marks[cell];
        m_anchor = cell;
        const size_t lead = marks[cell] ? cell : m_selected;
        ChooseMarks(std::move(marks), lead);
        return true;
    }
    if (shift)
    {
        if (m_anchor == None)
        {
            m_anchor = m_selected != None ? m_selected : cell;
        }
        ChooseMarks(Range(m_anchor, cell), cell);
        return true;
    }
    if (event.click_count == 2 && collapsed == cell && m_collapsed_from.size() == m_items.size())
    {
        ChooseMarks(std::move(m_collapsed_from), cell);
        Activate(cell);
        return true;
    }
    if (m_marks[cell] && m_mark_count > 1)
    {
        m_pending = cell;
        if (event.click_count == 2)
        {
            m_pending = None;
            Activate(cell);
        }
        return true;
    }
    Choose(cell);
    if (event.click_count == 2 && m_selected == cell)
    {
        Activate(cell);
    }
    return true;
}

void IconGrid::MoveBand(Point point)
{
    const int32_t left = std::min(point.x, m_press.x);
    const int32_t top = std::min(point.y, m_press.y);
    const Rectangle band{left, top, std::max(point.x, m_press.x) - left,
                         std::max(point.y, m_press.y) - top};
    Invalidate(m_band);
    m_band = band;
    Invalidate(m_band);
    std::vector<bool> marks =
        m_band_modifiers != 0 ? m_band_base : std::vector<bool>(m_items.size(), false);
    size_t touched = None;
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        const Rectangle cell = CellRectangle(index);
        if (cell.x < band.x + band.width && band.x < cell.x + cell.width &&
            cell.y < band.y + band.height && band.y < cell.y + cell.height)
        {
            marks[index] = m_band_modifiers == Mask(Modifier::Super) ? !m_band_base[index] : true;
            touched = index;
        }
    }
    const size_t lead = m_selected != None && marks[m_selected] ? m_selected : touched;
    m_anchor = lead;
    ChooseMarks(std::move(marks), lead);
}

void IconGrid::EndBand()
{
    if (m_banding)
    {
        m_banding = false;
        m_band_base.clear();
        Invalidate(m_band);
    }
}

bool IconGrid::OnKey(const KeyEvent& event)
{
    if (m_multiple && !m_items.empty())
    {
        const uint8_t held = event.modifiers & (Mask(Modifier::Control) | Mask(Modifier::Alt) |
                                                Mask(Modifier::Super) | Mask(Modifier::Shift));
        if (event.code == KeyA && held == Mask(Modifier::Super))
        {
            if (event.action == KeyAction::Press)
            {
                m_anchor = m_selected != None ? m_selected : 0;
                ChooseMarks(std::vector<bool>(m_items.size(), true), m_anchor);
            }
            return true;
        }
        if (event.code == KeyEscape && held == 0 && m_mark_count > 0)
        {
            if (event.action == KeyAction::Press)
            {
                m_anchor = None;
                ChooseMarks(std::vector<bool>(m_items.size(), false), None);
            }
            return true;
        }
    }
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
    if (event.action == KeyAction::Release)
    {
        return true;
    }
    if (m_multiple && (event.modifiers & Mask(Modifier::Shift)) != 0)
    {
        if (m_anchor == None)
        {
            m_anchor = m_selected != None ? m_selected : target;
        }
        ChooseMarks(Range(m_anchor, target), target);
        return true;
    }
    Choose(target);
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
    const int64_t pitch = int64_t{CellHeight(TextScale(), Scale(), m_icon_size)} + Px(Gap);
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
            PaintCell(canvas, theme, CellAtPosition(plan, index), m_items[index], IsSelected(index),
                      index == m_hover);
            if (index == m_drop_target)
            {
                canvas.StrokeRoundedRectangle(CellAtPosition(plan, index), Px(RadiusMedium), Px(2),
                                              theme.accent);
            }
        }
    }
    if (m_banding && m_band.width > 0 && m_band.height > 0)
    {
        canvas.FillRectangle(m_band, Graphics::WithAlpha(theme.accent, BandAlpha));
        canvas.StrokeRoundedRectangle(m_band, 0, Px(1), theme.accent);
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
    const Rectangle icon{cell.x + (cell.width - Px(m_icon_size)) / 2, cell.y + Px(CellPaddingY),
                         Px(m_icon_size), Px(m_icon_size)};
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
                             icon.y + Px(m_icon_size) + Px(LabelGap) + index * line, label_width,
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

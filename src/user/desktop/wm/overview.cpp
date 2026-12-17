#include "user/desktop/wm/overview.h"

#include "user/ui/geometry.h"

#include <algorithm>

namespace FeatherOS::Desktop::Wm
{

namespace
{

int32_t RoundedDivide(int64_t numerator, int64_t denominator)
{
    return UI::Saturate((2 * numerator + denominator) / (2 * denominator));
}

bool Inside(const Rectangle& rectangle, int32_t x, int32_t y)
{
    return x >= rectangle.x && y >= rectangle.y &&
           static_cast<int64_t>(x) < static_cast<int64_t>(rectangle.x) + rectangle.width &&
           static_cast<int64_t>(y) < static_cast<int64_t>(rectangle.y) + rectangle.height;
}

} // namespace

Rectangle OverviewClosePlace(const Rectangle& item, int32_t scale)
{
    return {UI::Saturate(static_cast<int64_t>(item.x) + item.width - Px(OverviewItemBorder, scale) -
                         Px(OverviewCloseSize, scale) + Px(OverviewCloseOverhang, scale)),
            UI::Saturate(static_cast<int64_t>(item.y) + Px(OverviewItemBorder, scale) -
                         Px(OverviewCloseOverhang, scale)),
            Px(OverviewCloseSize, scale), Px(OverviewCloseSize, scale)};
}

int32_t OverviewPlan::MaximumStripScroll() const
{
    return std::max(0, strip_content - (strip.width - 2 * Px(OverviewStripSide, scale)));
}

OverviewPlan PlanOverview(const OverviewConfig& config, size_t windows, int32_t strip_scroll)
{
    const int32_t scale = config.scale;
    OverviewPlan plan;
    const int32_t width = std::max(config.output.width, 0);
    const int32_t height = std::max(config.output.height, 0);
    const int32_t top = std::clamp(config.top, 0, height);
    plan.scale = scale;
    plan.panel = {0, top, width, height - top};
    if (width == 0 || plan.panel.height == 0)
    {
        return plan;
    }
    plan.mini_height = std::max(
        1, RoundedDivide(static_cast<int64_t>(Px(OverviewMiniWidth, scale)) * height, width));
    const int32_t strip_height = Px(OverviewStripTop, scale) + plan.mini_height +
                                 Px(OverviewMiniGap, scale) + Px(OverviewMiniLabelHeight, scale) +
                                 Px(OverviewStripBottom, scale);
    plan.strip = {0, 0, width, std::min(strip_height, plan.panel.height)};
    plan.hint = {0, std::max(plan.strip.height, plan.panel.height - Px(OverviewHintHeight, scale)),
                 width,
                 std::min(Px(OverviewHintHeight, scale), plan.panel.height - plan.strip.height)};
    plan.main = {0, plan.strip.height, width, plan.hint.y - plan.strip.height};

    const int32_t add_width =
        RoundedDivide(static_cast<int64_t>(plan.mini_height) * OverviewAddPerMille, 1000);
    const uint32_t workspaces = std::clamp<uint32_t>(config.workspaces, 1, 9);
    int64_t total = 0;
    for (uint32_t index = 0; index <= workspaces; ++index)
    {
        const bool add = index == workspaces;
        if (add && workspaces >= 9)
        {
            break;
        }
        OverviewColumn column;
        column.workspace = add ? 0 : index + 1;
        const int32_t mini_width = add ? add_width : Px(OverviewMiniWidth, scale);
        const int32_t column_width = std::max(mini_width, add ? config.add_label_width : 0);
        column.mini = {(column_width - mini_width) / 2, Px(OverviewStripTop, scale), mini_width,
                       plan.mini_height};
        column.label = {0,
                        Px(OverviewStripTop, scale) + plan.mini_height + Px(OverviewMiniGap, scale),
                        column_width, Px(OverviewMiniLabelHeight, scale)};
        total += column_width + (plan.columns.empty() ? 0 : Px(OverviewStripGap, scale));
        plan.columns.push_back(column);
    }
    plan.strip_content = UI::Saturate(total);
    const int32_t available = width - 2 * Px(OverviewStripSide, scale);
    int32_t left = Px(OverviewStripSide, scale);
    if (plan.strip_content <= available)
    {
        left += (available - plan.strip_content) / 2;
    }
    else
    {
        left -= std::clamp(strip_scroll, 0, plan.MaximumStripScroll());
    }
    for (OverviewColumn& column : plan.columns)
    {
        const int32_t column_width = column.label.width;
        column.mini.x += left;
        column.label.x += left;
        left =
            UI::Saturate(static_cast<int64_t>(left) + column_width + Px(OverviewStripGap, scale));
    }

    const int64_t area_width = std::max<int64_t>(width - 2 * Px(OverviewMainPadding, scale), 1);
    const int64_t area_height =
        std::max<int64_t>(plan.main.height - 2 * Px(OverviewMainPadding, scale), 1);
    plan.area_width = UI::Saturate(area_width);
    plan.area_height = UI::Saturate(area_height);
    if (windows == 0)
    {
        return plan;
    }
    const int64_t count = static_cast<int64_t>(windows);
    int64_t columns = 1;
    while (columns < count && columns * columns * area_height * width < count * area_width * height)
    {
        ++columns;
    }
    const int64_t rows = (count + columns - 1) / columns;
    plan.grid_columns = static_cast<int>(columns);
    plan.grid_rows = static_cast<int>(rows);
    const int64_t thumb_width = (area_width - (columns - 1) * Px(OverviewGridGap, scale) -
                                 Px(OverviewItemExtraWidth, scale) * columns) /
                                columns;
    const int64_t thumb_height = (area_height - (rows - 1) * Px(OverviewGridGap, scale) -
                                  Px(OverviewItemExtraHeight, scale) * rows) /
                                 rows;
    plan.box = {
        std::max<int32_t>(Px(OverviewMinimumThumbWidth, scale), UI::Saturate(thumb_width)),
        std::max<int32_t>(Px(OverviewMinimumThumbHeight, scale), UI::Saturate(thumb_height))};
    return plan;
}

void Overview::Open()
{
    m_open = true;
}

void Overview::Close()
{
    m_open = false;
    m_config = OverviewConfig();
    m_windows.clear();
    m_plan = OverviewPlan();
    m_configured = false;
    m_places.clear();
    m_placed = false;
    m_block = 0;
    m_scroll = 0;
    m_strip_scroll = 0;
    m_hover = OverviewTarget();
    m_focus = OverviewTarget();
    m_revealed_current = 0;
    m_reveal_strip_focus = false;
    m_reveal_strip_end = false;
    m_reveal_grid_focus = false;
    EndDrag();
}

bool Overview::IsOpen() const
{
    return m_open;
}

void Overview::Configure(const OverviewConfig& config)
{
    m_config = config;
    m_configured = true;
    m_plan = PlanOverview(m_config, m_windows.size(), m_strip_scroll);
    m_strip_scroll = std::clamp(m_strip_scroll, 0, m_plan.MaximumStripScroll());
    m_placed = false;
    Prune(m_windows);
    RevealStrip();
}

void Overview::SetWindows(const std::vector<uint32_t>& windows)
{
    const std::vector<uint32_t> before = m_windows;
    m_windows = windows;
    if (m_configured)
    {
        m_plan = PlanOverview(m_config, m_windows.size(), m_strip_scroll);
    }
    m_placed = false;
    Prune(before);
}

const OverviewConfig& Overview::Config() const
{
    return m_config;
}

const std::vector<uint32_t>& Overview::Windows() const
{
    return m_windows;
}

bool Overview::Contains(uint32_t window) const
{
    return std::find(m_windows.begin(), m_windows.end(), window) != m_windows.end();
}

const OverviewPlan& Overview::Plan() const
{
    return m_plan;
}

Size Overview::ThumbnailBox() const
{
    return m_plan.box;
}

void Overview::Place(const std::vector<OverviewItemSize>& sizes)
{
    const int32_t scale = m_config.scale;
    m_places.clear();
    m_placed = false;
    m_block = 0;
    if (!m_open || !m_configured || sizes.size() != m_windows.size())
    {
        return;
    }
    const int32_t label_limit = std::min(Px(OverviewLabelMaximum, scale), m_plan.box.width);
    struct Row
    {
        size_t first;
        size_t count;
        int64_t width;
        int32_t height;
    };
    std::vector<int32_t> widths;
    std::vector<int32_t> heights;
    for (const OverviewItemSize& size : sizes)
    {
        const int32_t label = std::clamp(size.label_width, 0, label_limit);
        const int32_t thumb_width = std::max(size.thumbnail.width, 0);
        const int32_t thumb_height = std::max(size.thumbnail.height, 0);
        widths.push_back(UI::Saturate(std::max(thumb_width, label) +
                                      static_cast<int64_t>(Px(OverviewItemExtraWidth, scale))));
        heights.push_back(UI::Saturate(
            static_cast<int64_t>(thumb_height) +
            int64_t{2} * (Px(OverviewItemBorder, scale) + Px(OverviewItemPadding, scale)) +
            Px(OverviewItemGap, scale) + Px(OverviewLabelHeight, scale)));
    }
    std::vector<Row> rows;
    for (size_t index = 0; index < sizes.size(); ++index)
    {
        const bool fits =
            !rows.empty() &&
            rows.back().width + Px(OverviewGridGap, scale) + widths[index] <= m_plan.area_width;
        if (!fits)
        {
            rows.push_back({index, 0, 0, 0});
        }
        Row& row = rows.back();
        row.width += (row.count == 0 ? 0 : Px(OverviewGridGap, scale)) + widths[index];
        row.height = std::max(row.height, heights[index]);
        ++row.count;
    }
    int64_t block = 0;
    for (const Row& row : rows)
    {
        block += row.height + (block == 0 ? 0 : Px(OverviewGridGap, scale));
    }
    m_block = UI::Saturate(block);
    m_scroll = std::clamp(m_scroll, 0, MaximumScroll());
    const int64_t room = m_plan.area_height;
    // A block that does not fit starts at the top, so that the first row is never under the
    // strip; scrolling shows the rest.
    int64_t y = m_plan.main.y + Px(OverviewMainPadding, scale);
    if (block <= room)
    {
        y += (room - block) / 2;
    }
    else
    {
        y -= m_scroll;
    }
    for (const Row& row : rows)
    {
        int64_t x = m_plan.main.x + Px(OverviewMainPadding, scale) +
                    std::max<int64_t>((m_plan.area_width - row.width) / 2, 0);
        for (size_t index = row.first; index < row.first + row.count; ++index)
        {
            const OverviewItemSize& size = sizes[index];
            const int32_t label = std::clamp(size.label_width, 0, label_limit);
            const int32_t thumb_width = std::max(size.thumbnail.width, 0);
            const int32_t thumb_height = std::max(size.thumbnail.height, 0);
            OverviewItemPlace place;
            place.item = {UI::Saturate(x), UI::Saturate(y), widths[index], row.height};
            place.ring = {place.item.x, place.item.y, widths[index], heights[index]};
            const int32_t inner = widths[index] - Px(OverviewItemExtraWidth, scale);
            place.thumbnail = {
                UI::Saturate(x + (Px(OverviewItemBorder, scale) + Px(OverviewItemPadding, scale)) +
                             (inner - thumb_width) / 2),
                UI::Saturate(y + (Px(OverviewItemBorder, scale) + Px(OverviewItemPadding, scale))),
                thumb_width, thumb_height};
            place.label = {
                UI::Saturate(x + (Px(OverviewItemBorder, scale) + Px(OverviewItemPadding, scale)) +
                             (inner - label) / 2),
                UI::Saturate(static_cast<int64_t>(place.thumbnail.y) + thumb_height +
                             Px(OverviewItemGap, scale)),
                label, Px(OverviewLabelHeight, scale)};
            m_places.push_back(place);
            x += static_cast<int64_t>(widths[index]) + Px(OverviewGridGap, scale);
        }
        y += static_cast<int64_t>(row.height) + Px(OverviewGridGap, scale);
    }
    RevealGrid();
    m_placed = true;
}

bool Overview::Placed() const
{
    return m_placed;
}

OverviewItemPlace Overview::ItemPlace(size_t index) const
{
    return m_placed && index < m_places.size() ? m_places[index] : OverviewItemPlace();
}

size_t Overview::ItemCount() const
{
    return m_places.size();
}

int Overview::ItemAt(int32_t x, int32_t y) const
{
    if (!m_placed || !Inside(m_plan.main, x, y))
    {
        return -1;
    }
    for (size_t index = 0; index < m_places.size(); ++index)
    {
        if (Inside(m_places[index].ring, x, y))
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int Overview::ColumnAt(int32_t x, int32_t y) const
{
    if (!Inside(m_plan.strip, x, y))
    {
        return -1;
    }
    for (size_t index = 0; index < m_plan.columns.size(); ++index)
    {
        const OverviewColumn& column = m_plan.columns[index];
        const Rectangle bounds{column.label.x, column.mini.y, column.label.width,
                               column.label.y + column.label.height - column.mini.y};
        if (Inside(bounds, x, y))
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

OverviewTarget Overview::TargetAt(int32_t x, int32_t y) const
{
    const int32_t scale = m_config.scale;
    if (m_config.workspaces > 1)
    {
        for (const OverviewColumn& column : m_plan.columns)
        {
            const Rectangle place = OverviewClosePlace(column.mini, scale);
            const int64_t dx =
                2 * (static_cast<int64_t>(x) - place.x) + 1 - Px(OverviewCloseSize, scale);
            const int64_t dy =
                2 * (static_cast<int64_t>(y) - place.y) + 1 - Px(OverviewCloseSize, scale);
            if (column.workspace != 0 && Inside(place, x, y) &&
                dx * dx + dy * dy <= static_cast<int64_t>(Px(OverviewCloseSize, scale)) *
                                         Px(OverviewCloseSize, scale))
            {
                return {OverviewKind::Remove, column.workspace};
            }
        }
    }
    const int column = ColumnAt(x, y);
    if (column >= 0)
    {
        const uint32_t workspace = m_plan.columns[static_cast<size_t>(column)].workspace;
        return {workspace == 0 ? OverviewKind::Add : OverviewKind::Space, workspace};
    }
    if (!m_placed || !Inside(m_plan.main, x, y))
    {
        return {};
    }
    for (size_t index = 0; index < m_places.size(); ++index)
    {
        const Rectangle close = OverviewClosePlace(m_places[index].ring, scale);
        // Pixel centres against the circle that is the button.
        const int64_t dx =
            2 * (static_cast<int64_t>(x) - close.x) + 1 - Px(OverviewCloseSize, scale);
        const int64_t dy =
            2 * (static_cast<int64_t>(y) - close.y) + 1 - Px(OverviewCloseSize, scale);
        if (Inside(close, x, y) &&
            dx * dx + dy * dy <=
                static_cast<int64_t>(Px(OverviewCloseSize, scale)) * Px(OverviewCloseSize, scale))
        {
            return {OverviewKind::Close, m_windows[index]};
        }
    }
    const int item = ItemAt(x, y);
    return item >= 0 ? OverviewTarget{OverviewKind::Window, m_windows[static_cast<size_t>(item)]}
                     : OverviewTarget();
}

bool Overview::Valid(const OverviewTarget& target) const
{
    switch (target.kind)
    {
    case OverviewKind::None:
        return true;
    case OverviewKind::Space:
        return target.id >= 1 && target.id <= std::clamp<uint32_t>(m_config.workspaces, 1, 9);
    case OverviewKind::Add:
        return m_config.workspaces < 9;
    case OverviewKind::Remove:
        return m_config.workspaces > 1 && target.id >= 1 &&
               target.id <= std::clamp<uint32_t>(m_config.workspaces, 1, 9);
    case OverviewKind::Window:
    case OverviewKind::Close:
        return Contains(target.id);
    }
    return false;
}

void Overview::Prune(const std::vector<uint32_t>& before)
{
    if (!Valid(m_hover))
    {
        m_hover = OverviewTarget();
    }
    if (m_drag_window != 0 && !Contains(m_drag_window))
    {
        EndDrag();
    }
    if (m_drag_window != 0)
    {
        MoveDrag(m_drag_x, m_drag_y);
    }
    if (Valid(m_focus))
    {
        return;
    }
    const auto gone = std::find(before.begin(), before.end(), m_focus.id);
    const bool was_window = m_focus.kind == OverviewKind::Window;
    m_focus = OverviewTarget();
    if (was_window && !m_windows.empty() && gone != before.end())
    {
        const size_t index =
            std::min(static_cast<size_t>(gone - before.begin()), m_windows.size() - 1);
        m_focus = {OverviewKind::Window, m_windows[index]};
        m_reveal_grid_focus = true;
    }
}

const OverviewTarget& Overview::Hover() const
{
    return m_hover;
}

void Overview::SetHover(const OverviewTarget& target)
{
    m_hover = Valid(target) ? target : OverviewTarget();
}

const OverviewTarget& Overview::Focus() const
{
    return m_focus;
}

void Overview::SetFocus(const OverviewTarget& target)
{
    m_focus =
        target.kind != OverviewKind::Close && target.kind != OverviewKind::Remove && Valid(target)
            ? target
            : OverviewTarget();
}

std::vector<OverviewTarget> Overview::FocusOrder() const
{
    std::vector<OverviewTarget> order;
    order.reserve(m_plan.columns.size() + m_windows.size());
    for (const OverviewColumn& column : m_plan.columns)
    {
        order.push_back(
            {column.workspace == 0 ? OverviewKind::Add : OverviewKind::Space, column.workspace});
    }
    for (const uint32_t window : m_windows)
    {
        order.push_back({OverviewKind::Window, window});
    }
    return order;
}

void Overview::StepFocus(bool back)
{
    const std::vector<OverviewTarget> order = FocusOrder();
    if (order.empty())
    {
        return;
    }
    const auto found = std::find(order.begin(), order.end(), m_focus);
    const size_t count = order.size();
    size_t next = back ? count - 1 : 0;
    if (found != order.end())
    {
        const size_t index = static_cast<size_t>(found - order.begin());
        next = back ? (index + count - 1) % count : (index + 1) % count;
    }
    m_focus = order[next];
    m_reveal_strip_focus = m_focus.kind != OverviewKind::Window;
    m_reveal_grid_focus = m_focus.kind == OverviewKind::Window;
}

void Overview::RevealStripEnd()
{
    m_reveal_strip_end = true;
}

void Overview::RevealStrip()
{
    const int32_t scale = m_config.scale;
    const std::vector<OverviewColumn>& columns = m_plan.columns;
    const auto find = [&](uint32_t workspace)
    {
        for (size_t index = 0; index < columns.size(); ++index)
        {
            if (columns[index].workspace == workspace)
            {
                return static_cast<int>(index);
            }
        }
        return -1;
    };
    int first = -1;
    int last = -1;
    if (m_config.current != m_revealed_current)
    {
        m_revealed_current = m_config.current;
        first = last = find(m_config.current);
    }
    if (m_reveal_strip_end && !columns.empty())
    {
        last = static_cast<int>(columns.size()) - 1;
        first = columns.size() >= 2 && columns.back().workspace == 0 ? last - 1 : last;
    }
    if (m_reveal_strip_focus &&
        (m_focus.kind == OverviewKind::Space || m_focus.kind == OverviewKind::Add))
    {
        first = last = find(m_focus.kind == OverviewKind::Add ? 0 : m_focus.id);
    }
    m_reveal_strip_end = false;
    m_reveal_strip_focus = false;
    if (first < 0 || last < 0 || m_plan.MaximumStripScroll() == 0)
    {
        return;
    }
    // The columns lie at 12 - scroll when the strip scrolls, so adding the scroll back gives
    // their place at scroll 0.
    const int64_t scroll = m_strip_scroll;
    const OverviewColumn& from = columns[static_cast<size_t>(first)];
    const OverviewColumn& to = columns[static_cast<size_t>(last)];
    const int64_t left = from.label.x + scroll;
    const int64_t right = static_cast<int64_t>(to.label.x) + to.label.width + scroll;
    const int64_t low = Px(OverviewStripSide, scale);
    const int64_t high = static_cast<int64_t>(m_plan.strip.width) - Px(OverviewStripSide, scale);
    int64_t wanted = scroll;
    if (right - left > high - low || left - scroll < low)
    {
        wanted = left - low;
    }
    else if (right - scroll > high)
    {
        wanted = right - high;
    }
    if (wanted != scroll)
    {
        m_strip_scroll = std::clamp<int32_t>(UI::Saturate(wanted), 0, m_plan.MaximumStripScroll());
        m_plan = PlanOverview(m_config, m_windows.size(), m_strip_scroll);
    }
}

void Overview::RevealGrid()
{
    const int32_t scale = m_config.scale;
    const bool wanted = m_reveal_grid_focus;
    m_reveal_grid_focus = false;
    if (!wanted || m_focus.kind != OverviewKind::Window || m_block <= m_plan.area_height)
    {
        return;
    }
    const auto found = std::find(m_windows.begin(), m_windows.end(), m_focus.id);
    if (found == m_windows.end() || m_places.size() != m_windows.size())
    {
        return;
    }
    OverviewItemPlace& place = m_places[static_cast<size_t>(found - m_windows.begin())];
    const int64_t scroll = m_scroll;
    const int64_t top = static_cast<int64_t>(place.item.y) + scroll -
                        (m_plan.main.y + Px(OverviewMainPadding, scale));
    const int64_t height = place.item.height;
    int64_t target = scroll;
    if (height > m_plan.area_height || top < scroll)
    {
        target = top;
    }
    else if (top + height > scroll + m_plan.area_height)
    {
        target = top + height - m_plan.area_height;
    }
    target = std::clamp<int64_t>(target, 0, MaximumScroll());
    const int32_t delta = UI::Saturate(scroll - target);
    if (delta == 0)
    {
        return;
    }
    m_scroll = static_cast<int32_t>(target);
    for (OverviewItemPlace& each : m_places)
    {
        each.item.y = UI::Saturate(static_cast<int64_t>(each.item.y) + delta);
        each.ring.y = UI::Saturate(static_cast<int64_t>(each.ring.y) + delta);
        each.thumbnail.y = UI::Saturate(static_cast<int64_t>(each.thumbnail.y) + delta);
        each.label.y = UI::Saturate(static_cast<int64_t>(each.label.y) + delta);
    }
}

bool Overview::BeginDrag(uint32_t window, int32_t x, int32_t y)
{
    if (!m_open || !Contains(window))
    {
        return false;
    }
    m_drag_window = window;
    MoveDrag(x, y);
    return true;
}

void Overview::MoveDrag(int32_t x, int32_t y)
{
    if (m_drag_window == 0)
    {
        return;
    }
    m_drag_x = x;
    m_drag_y = y;
    const OverviewTarget under = TargetAt(x, y);
    m_drop = under.kind == OverviewKind::Space ? under.id : 0;
}

void Overview::EndDrag()
{
    m_drag_window = 0;
    m_drag_x = 0;
    m_drag_y = 0;
    m_drop = 0;
}

bool Overview::Dragging() const
{
    return m_drag_window != 0;
}

uint32_t Overview::DragWindow() const
{
    return m_drag_window;
}

int32_t Overview::DragX() const
{
    return m_drag_x;
}

int32_t Overview::DragY() const
{
    return m_drag_y;
}

uint32_t Overview::DropWorkspace() const
{
    return m_drop;
}

int32_t Overview::Scroll() const
{
    return m_scroll;
}

int32_t Overview::MaximumScroll() const
{
    return std::max(0, m_block - m_plan.area_height);
}

void Overview::SetScroll(int32_t scroll)
{
    m_scroll = std::clamp(scroll, 0, MaximumScroll());
}

int32_t Overview::StripScroll() const
{
    return m_strip_scroll;
}

void Overview::SetStripScroll(int32_t scroll)
{
    m_strip_scroll = std::clamp(scroll, 0, m_plan.MaximumStripScroll());
    if (m_configured)
    {
        m_plan = PlanOverview(m_config, m_windows.size(), m_strip_scroll);
    }
}

} // namespace FeatherOS::Desktop::Wm

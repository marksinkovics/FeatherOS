#include "user/desktop/wm/switcher.h"

#include "user/ui/geometry.h"

#include <algorithm>

namespace FeatherOS::Desktop::Wm
{

namespace
{

int32_t ItemInset(int32_t scale)
{
    return Px(SwitcherItemBorder, scale) + Px(SwitcherItemPadding, scale);
}

// Border, padding, thumbnail, gap, label, padding, border.
int32_t ItemExtraHeight(int32_t scale)
{
    return 2 * ItemInset(scale) + Px(SwitcherItemGap, scale) + Px(SwitcherLabelHeight, scale);
}

int32_t BoxInset(int32_t scale)
{
    return Px(SwitcherBorder, scale) + Px(SwitcherPadding, scale);
}

} // namespace

void Switcher::SetScale(int32_t scale)
{
    m_scale = scale;
}

int32_t Switcher::Scale() const
{
    return m_scale;
}

bool Switcher::Open(const std::vector<uint32_t>& windows, bool back, bool held)
{
    Close();
    if (windows.empty())
    {
        return false;
    }
    m_open = true;
    m_held = held;
    m_windows = windows;
    const int count = static_cast<int>(m_windows.size());
    m_selected = back ? count - 1 : 1 % count;
    return true;
}

void Switcher::Close()
{
    m_open = false;
    m_held = false;
    m_windows.clear();
    m_selected = 0;
    m_sizes.clear();
    m_widths.clear();
    m_placed = false;
    m_box = {0, 0, 0, 0};
    m_scroll = 0;
    m_content = 0;
    m_item_height = 0;
}

bool Switcher::IsOpen() const
{
    return m_open;
}

bool Switcher::Held() const
{
    return m_open && m_held;
}

const std::vector<uint32_t>& Switcher::Windows() const
{
    return m_windows;
}

int Switcher::Selected() const
{
    return m_open ? m_selected : -1;
}

uint32_t Switcher::SelectedWindow() const
{
    return m_open ? m_windows[static_cast<size_t>(m_selected)] : 0;
}

void Switcher::Step(bool back)
{
    if (!m_open)
    {
        return;
    }
    const int count = static_cast<int>(m_windows.size());
    m_selected = (m_selected + (back ? -1 : 1) + count) % count;
    Reveal();
}

bool Switcher::Select(int index)
{
    if (!m_open || index < 0 || index >= static_cast<int>(m_windows.size()))
    {
        return false;
    }
    m_selected = index;
    Reveal();
    return true;
}

bool Switcher::Remove(uint32_t window)
{
    if (!m_open)
    {
        return false;
    }
    const auto found = std::find(m_windows.begin(), m_windows.end(), window);
    if (found == m_windows.end())
    {
        return false;
    }
    const int index = static_cast<int>(found - m_windows.begin());
    m_windows.erase(found);
    if (m_windows.empty())
    {
        Close();
        return true;
    }
    if (index < m_selected)
    {
        --m_selected;
    }
    else if (index == m_selected && m_selected >= static_cast<int>(m_windows.size()))
    {
        m_selected = 0;
    }
    m_placed = false;
    return true;
}

void Switcher::Place(const std::vector<SwitcherItemSize>& sizes, Size output)
{
    if (!m_open || sizes.size() != m_windows.size())
    {
        return;
    }
    m_sizes = sizes;
    m_output = output;
    m_widths.clear();
    int64_t total = int64_t{2} * Px(SwitcherPadding, m_scale);
    int64_t tallest = 0;
    for (const SwitcherItemSize& size : m_sizes)
    {
        const int64_t thumb_width = std::max(size.thumbnail.width, 0);
        const int64_t thumb_height = std::max(size.thumbnail.height, 0);
        const int64_t label = std::max(size.label_width, 0);
        const int64_t width =
            std::max<int64_t>(Px(SwitcherItemMinimumWidth, m_scale),
                              std::max(thumb_width, label) + int64_t{2} * ItemInset(m_scale));
        m_widths.push_back(static_cast<int32_t>(std::min<int64_t>(width, 1 << 20)));
        total += m_widths.back();
        tallest = std::max(tallest, thumb_height);
    }
    total +=
        static_cast<int64_t>(Px(SwitcherGap, m_scale)) * (static_cast<int64_t>(m_sizes.size()) - 1);
    m_content = UI::Saturate(total);
    m_item_height = UI::Saturate(std::min<int64_t>(tallest, 1 << 20) + ItemExtraHeight(m_scale));
    const int64_t natural = total + int64_t{2} * Px(SwitcherBorder, m_scale);
    const int64_t allowed =
        std::max<int64_t>(output.width - 2 * Px(SwitcherOutputMargin, m_scale), 1);
    const int32_t width = UI::Saturate(std::min(natural, allowed));
    const int32_t height =
        UI::Saturate(static_cast<int64_t>(m_item_height) + int64_t{2} * BoxInset(m_scale));
    m_box = {(output.width - width) / 2, (output.height - height) / 2, width, height};
    m_placed = true;
    m_scroll = std::clamp(m_scroll, 0, MaximumScroll());
    Reveal();
}

bool Switcher::Placed() const
{
    return m_placed;
}

Rectangle Switcher::Box() const
{
    return m_placed ? m_box : Rectangle{0, 0, 0, 0};
}

int32_t Switcher::Scroll() const
{
    return m_scroll;
}

int32_t Switcher::MaximumScroll() const
{
    if (!m_placed)
    {
        return 0;
    }
    return std::max(0, m_content - (m_box.width - 2 * Px(SwitcherBorder, m_scale)));
}

void Switcher::SetScroll(int32_t scroll)
{
    m_scroll = std::clamp(scroll, 0, MaximumScroll());
}

int32_t Switcher::ItemLeft(size_t index) const
{
    int64_t left = Px(SwitcherPadding, m_scale);
    for (size_t before = 0; before < index; ++before)
    {
        left += m_widths[before] + Px(SwitcherGap, m_scale);
    }
    return UI::Saturate(left);
}

// An item scrolls into view by the least; the first and the last bring the padding with them.
void Switcher::Reveal()
{
    if (!m_placed)
    {
        return;
    }
    const size_t index = static_cast<size_t>(m_selected);
    const int32_t inner = m_box.width - 2 * Px(SwitcherBorder, m_scale);
    const int32_t left = index == 0 ? 0 : ItemLeft(index);
    const int32_t right =
        index + 1 == m_widths.size() ? m_content : ItemLeft(index) + m_widths[index];
    if (left < m_scroll)
    {
        m_scroll = left;
    }
    else if (right > m_scroll + inner)
    {
        m_scroll = right - inner;
    }
    m_scroll = std::clamp(m_scroll, 0, MaximumScroll());
}

SwitcherItemPlace Switcher::ItemPlace(size_t index) const
{
    SwitcherItemPlace place;
    if (!m_placed || index >= m_widths.size())
    {
        return place;
    }
    const int32_t width = m_widths[index];
    const SwitcherItemSize& size = m_sizes[index];
    const int32_t x = UI::Saturate(static_cast<int64_t>(Px(SwitcherBorder, m_scale)) +
                                   ItemLeft(index) - m_scroll);
    const int32_t y = BoxInset(m_scale);
    place.item = {x, y, width, m_item_height};
    const int32_t inner = width - 2 * ItemInset(m_scale);
    const int32_t thumb_width = std::max(size.thumbnail.width, 0);
    const int32_t thumb_height = std::max(size.thumbnail.height, 0);
    const int32_t label_width = std::max(size.label_width, 0);
    const int32_t label_y =
        y + m_item_height - ItemInset(m_scale) - Px(SwitcherLabelHeight, m_scale);
    place.label = {x + ItemInset(m_scale) + (inner - label_width) / 2, label_y, label_width,
                   Px(SwitcherLabelHeight, m_scale)};
    place.thumbnail = {x + ItemInset(m_scale) + (inner - thumb_width) / 2,
                       label_y - Px(SwitcherItemGap, m_scale) - thumb_height, thumb_width,
                       thumb_height};
    return place;
}

int Switcher::ItemAt(int32_t x, int32_t y) const
{
    if (!m_placed || x < Px(SwitcherBorder, m_scale) || y < Px(SwitcherBorder, m_scale) ||
        x >= m_box.width - Px(SwitcherBorder, m_scale) ||
        y >= m_box.height - Px(SwitcherBorder, m_scale))
    {
        return -1;
    }
    for (size_t index = 0; index < m_widths.size(); ++index)
    {
        const Rectangle item = ItemPlace(index).item;
        if (x >= item.x && x < item.x + item.width && y >= item.y && y < item.y + item.height)
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

} // namespace FeatherOS::Desktop::Wm

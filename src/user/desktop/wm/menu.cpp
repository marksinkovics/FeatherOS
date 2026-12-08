#include "user/desktop/wm/menu.h"

#include <algorithm>

namespace FeatherOS::Desktop::Wm
{

namespace
{

MenuItem Action(MenuAction action, const char* text, const char* shortcut,
                MenuIcon icon = MenuIcon::None)
{
    MenuItem item;
    item.action = action;
    item.icon = icon;
    item.text = text;
    item.shortcut = shortcut;
    return item;
}

MenuItem Snap(Zone zone, const char* text, const char* shortcut, MenuIcon icon = MenuIcon::None)
{
    MenuItem item = Action(MenuAction::Snap, text, shortcut, icon);
    item.zone = zone;
    return item;
}

MenuItem Separator()
{
    MenuItem item;
    item.kind = MenuItem::Kind::Separator;
    return item;
}

MenuItem Header(const char* text)
{
    MenuItem item;
    item.kind = MenuItem::Kind::Header;
    item.text = text;
    return item;
}

int32_t HeightOf(const MenuItem& item, int32_t scale)
{
    switch (item.kind)
    {
    case MenuItem::Kind::Separator:
        return Px(MenuSeparatorHeight, scale);
    case MenuItem::Kind::Header:
        return Px(MenuHeaderHeight, scale);
    case MenuItem::Kind::Action:
        break;
    }
    return Px(MenuRowHeight, scale);
}

} // namespace

std::vector<MenuItem> Menu::WindowItems(const MenuContext& context)
{
    std::vector<MenuItem> items;
    items.push_back(Action(MenuAction::Minimize, "Minimize", "Super+M", MenuIcon::Minimize));
    items.push_back(Snap(Zone::Max, context.zone == Zone::Max ? "Restore" : "Maximize",
                         "Super+\xE2\x86\x91", MenuIcon::Maximize));
    items.push_back(Separator());
    items.push_back(Header("Snap to"));
    items.push_back(Snap(Zone::Left, "Left half", "Super+\xE2\x86\x90"));
    items.push_back(Snap(Zone::Right, "Right half", "Super+\xE2\x86\x92"));
    items.push_back(Snap(Zone::TopLeft, "Top left", ""));
    items.push_back(Snap(Zone::TopRight, "Top right", ""));
    items.push_back(Snap(Zone::BottomLeft, "Bottom left", ""));
    items.push_back(Snap(Zone::BottomRight, "Bottom right", ""));
    items.push_back(Separator());
    items.push_back(Header("Move to"));
    const uint32_t count = std::min<uint32_t>(std::max<uint32_t>(context.workspace_count, 1), 9);
    for (uint32_t number = 1; number <= count; ++number)
    {
        MenuItem item = Action(MenuAction::MoveToWorkspace, "", "");
        item.text = "Workspace " + std::to_string(number);
        item.shortcut = "Super+Shift+" + std::to_string(number);
        item.workspace = number;
        item.check = true;
        item.checked = context.workspace == number;
        items.push_back(std::move(item));
    }
    items.push_back(Separator());
    items.push_back(Action(MenuAction::Close, "Close", "Super+W", MenuIcon::Close));
    if (context.unresponsive)
    {
        items.push_back(Action(MenuAction::ForceQuit, "Force Quit", ""));
    }
    return items;
}

void Menu::Open(uint32_t window, const MenuContext& context, bool keyboard, Size output)
{
    m_open = window != 0;
    m_window = window;
    m_items = m_open ? WindowItems(context) : std::vector<MenuItem>();
    m_output = output;
    m_selected = -1;
    m_scroll = 0;
    if (m_open && keyboard)
    {
        First();
    }
}

void Menu::Close()
{
    m_open = false;
    m_window = 0;
    m_items.clear();
    m_selected = -1;
    m_scroll = 0;
}

bool Menu::IsOpen() const
{
    return m_open;
}

uint32_t Menu::Window() const
{
    return m_window;
}

const std::vector<MenuItem>& Menu::Items() const
{
    return m_items;
}

bool Menu::HasForceQuit() const
{
    for (const MenuItem& item : m_items)
    {
        if (item.action == MenuAction::ForceQuit)
        {
            return true;
        }
    }
    return false;
}

int32_t Menu::Inset() const
{
    return Px(MenuBorder, m_scale) + Px(MenuPadding, m_scale);
}

void Menu::SetScale(int32_t scale)
{
    m_scale = scale;
}

int32_t Menu::Scale() const
{
    return m_scale;
}

int32_t Menu::FullHeight() const
{
    int64_t rows = 0;
    for (const MenuItem& item : m_items)
    {
        rows += HeightOf(item, m_scale);
    }
    return static_cast<int32_t>(rows + int64_t{2} * Inset());
}

int32_t Menu::ShownHeight() const
{
    // A tiny output still shows one row's worth.
    const int32_t limit = std::max<int32_t>(m_output.height - Px(MenuOutputReserve, m_scale),
                                            2 * Inset() + Px(MenuRowHeight, m_scale));
    return std::min(FullHeight(), limit);
}

int32_t Menu::ItemTop(size_t index) const
{
    int32_t top = 0;
    for (size_t at = 0; at < index && at < m_items.size(); ++at)
    {
        top += HeightOf(m_items[at], m_scale);
    }
    return top;
}

int32_t Menu::ItemHeight(size_t index) const
{
    return index < m_items.size() ? HeightOf(m_items[index], m_scale) : 0;
}

int32_t Menu::Scroll() const
{
    return m_scroll;
}

void Menu::SetScroll(int32_t scroll)
{
    const int32_t inside = ShownHeight() - 2 * Inset();
    const int32_t total = FullHeight() - 2 * Inset();
    m_scroll = std::clamp(scroll, 0, std::max(0, total - inside));
}

Rectangle Menu::Place(const Rectangle& anchor, int32_t width, int32_t reserved_top) const
{
    const int64_t shown = ShownHeight();
    const int64_t margin = Px(MenuOutputMargin, m_scale);
    int64_t x = anchor.x;
    int64_t y =
        static_cast<int64_t>(anchor.y) + std::max(anchor.height, 0) + Px(MenuAnchorGap, m_scale);
    const int64_t far_x = static_cast<int64_t>(m_output.width) - width - margin;
    const int64_t far_y = static_cast<int64_t>(m_output.height) - shown - margin;
    x = std::max<int64_t>(margin, std::min(x, far_x));
    y = std::max<int64_t>(static_cast<int64_t>(reserved_top) + Px(MenuTopMargin, m_scale),
                          std::min(y, far_y));
    return {static_cast<int32_t>(x), static_cast<int32_t>(y), width, static_cast<int32_t>(shown)};
}

int Menu::ItemAt(int32_t y) const
{
    const int32_t inset = Inset();
    const int32_t inner = y - inset + m_scroll;
    if (y < inset || y >= ShownHeight() - inset || inner < 0)
    {
        return -1;
    }
    int32_t top = 0;
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        const int32_t height = HeightOf(m_items[index], m_scale);
        if (inner < top + height)
        {
            return m_items[index].kind == MenuItem::Kind::Action ? static_cast<int>(index) : -1;
        }
        top += height;
    }
    return -1;
}

int Menu::Selected() const
{
    return m_selected;
}

bool Menu::Select(int index)
{
    if (index < 0)
    {
        m_selected = -1;
        return true;
    }
    if (static_cast<size_t>(index) >= m_items.size() ||
        m_items[static_cast<size_t>(index)].kind != MenuItem::Kind::Action)
    {
        return false;
    }
    m_selected = index;
    Scrolled();
    return true;
}

void Menu::Next()
{
    const int count = static_cast<int>(m_items.size());
    for (int step = 1; step <= count; ++step)
    {
        const int index = (m_selected + step + count) % count;
        if (Select(index))
        {
            return;
        }
    }
}

void Menu::Previous()
{
    const int count = static_cast<int>(m_items.size());
    for (int step = 1; step <= count; ++step)
    {
        const int index = ((m_selected < 0 ? 0 : m_selected) - step + 2 * count) % count;
        if (Select(index))
        {
            return;
        }
    }
}

void Menu::First()
{
    for (size_t index = 0; index < m_items.size(); ++index)
    {
        if (Select(static_cast<int>(index)))
        {
            return;
        }
    }
}

void Menu::Last()
{
    for (size_t index = m_items.size(); index > 0; --index)
    {
        if (Select(static_cast<int>(index - 1)))
        {
            return;
        }
    }
}

MenuChoice Menu::Choice() const
{
    return ChoiceOf(m_selected);
}

MenuChoice Menu::ChoiceOf(int index) const
{
    if (index < 0 || static_cast<size_t>(index) >= m_items.size() ||
        m_items[static_cast<size_t>(index)].kind != MenuItem::Kind::Action)
    {
        return {};
    }
    const MenuItem& item = m_items[static_cast<size_t>(index)];
    return {item.action, item.zone, item.workspace};
}

void Menu::Scrolled()
{
    const int32_t inside = ShownHeight() - 2 * Inset();
    const int32_t total = FullHeight() - 2 * Inset();
    if (m_selected < 0 || total <= inside)
    {
        m_scroll = 0;
        return;
    }
    const int32_t top = ItemTop(static_cast<size_t>(m_selected));
    const int32_t bottom = top + ItemHeight(static_cast<size_t>(m_selected));
    if (top < m_scroll)
    {
        m_scroll = top;
    }
    else if (bottom > m_scroll + inside)
    {
        m_scroll = bottom - inside;
    }
    m_scroll = std::clamp(m_scroll, 0, total - inside);
}

} // namespace FeatherOS::Desktop::Wm

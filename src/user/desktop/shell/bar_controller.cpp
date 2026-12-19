#include "user/desktop/shell/bar_controller.h"

#include "user/desktop/shell/bar_menus.h"

#include <utility>

namespace FeatherOS::Desktop::Shell
{

BarController::BarController(const BarModel& model, Hooks hooks)
    : m_tracking(model), m_model(model), m_hooks(std::move(hooks))
{
}

BarView::Callbacks BarController::Callbacks()
{
    BarView::Callbacks callbacks;
    callbacks.open = [this](size_t item) { Track(m_tracking.Press(item)); };
    callbacks.hover = [this](size_t item) { Track(m_tracking.Hover(item)); };
    callbacks.move = [this](int delta) { Track(m_tracking.Move(delta)); };
    callbacks.enter = [this] { Track(m_tracking.Enter(), true); };
    callbacks.leave = [this] { Track(m_tracking.Leave()); };
    return callbacks;
}

void BarController::Attach(UI::Window& window, BarView& view)
{
    m_window = &window;
    m_view = &view;
    window.SetOnMenuClosed([this] { MenuClosed(); });
}

BarMode BarController::Mode() const
{
    return m_tracking.Mode();
}

size_t BarController::Item() const
{
    return m_tracking.Item();
}

size_t BarController::MenuItem() const
{
    return m_menu_item;
}

void BarController::Focus()
{
    Track(m_tracking.Focus());
}

void BarController::ToggleFeather()
{
    Track(m_tracking.ToggleFeather(), true);
}

void BarController::Release()
{
    Track(m_tracking.Leave() || m_tracking.MenuClosed());
}

void BarController::Refresh()
{
    Track(m_tracking.Reconcile());
}

void BarController::Track(bool changed, bool by_key)
{
    if (changed)
    {
        m_by_key = by_key;
        Apply();
        m_by_key = false;
    }
}

void BarController::Apply()
{
    if (m_window == nullptr)
    {
        return;
    }
    const BarMode mode = m_tracking.Mode();
    const size_t item = m_tracking.Item();
    const bool feather = mode == BarMode::Open && OpensPopover(item);
    if (m_feather_open && !feather)
    {
        CloseFeather();
    }
    if (feather)
    {
        if (m_window->MenuOpen())
        {
            m_replacing = true;
            m_window->CloseMenu();
            m_replacing = false;
        }
        if (!m_feather_open)
        {
            m_feather_open = m_hooks.open_feather();
            m_menu_item = m_feather_open ? item : NoBarItem;
            if (!m_feather_open)
            {
                m_tracking.MenuClosed();
            }
        }
    }
    else if (mode == BarMode::Open)
    {
        if (!m_window->MenuOpen() || m_menu_item != item)
        {
            OpenMenu(item);
        }
    }
    else if (m_window->MenuOpen())
    {
        m_replacing = true;
        m_window->CloseMenu();
        m_replacing = false;
        m_menu_item = NoBarItem;
    }
    // The popup carries the keyboard of an open menu; only an item without one needs ShellFocus.
    const bool keyboard = m_tracking.Mode() == BarMode::Focused;
    if (keyboard != m_keyboard)
    {
        m_keyboard = keyboard;
        if (m_hooks.keyboard)
        {
            m_hooks.keyboard(keyboard);
        }
        if (keyboard)
        {
            m_window->SetFocus(m_view);
        }
    }
    m_view->SetTracking(m_tracking.Mode(), m_tracking.Item());
    if (m_hooks.say)
    {
        m_hooks.say(mode == BarMode::Idle ? "bar tracking idle"
                                          : std::string("bar tracking ") +
                                                (mode == BarMode::Focused ? "focused" : "open") +
                                                " item " + std::to_string(item));
    }
}

bool BarController::OpensPopover(size_t item) const
{
    return m_hooks.open_feather && item < m_model.Items().size() &&
           m_model.Items()[item].kind == BarItemKind::Feather;
}

void BarController::CloseFeather()
{
    m_feather_open = false;
    m_menu_item = NoBarItem;
    if (m_hooks.close_feather)
    {
        m_replacing = true;
        m_hooks.close_feather();
        m_replacing = false;
    }
}

void BarController::FeatherClosed()
{
    if (m_replacing || !m_feather_open)
    {
        return;
    }
    m_feather_open = false;
    m_menu_item = NoBarItem;
    Track(m_tracking.MenuClosed());
}

void BarController::Edge(bool right)
{
    Track(m_tracking.Edge(right), true);
}

void BarController::OpenMenu(size_t item)
{
    const BarMenu* menu = m_model.MenuOf(item);
    UI::Widget* anchor = m_view->TileOf(item);
    if (menu == nullptr || anchor == nullptr)
    {
        m_tracking.MenuClosed();
        return;
    }
    UI::MenuModel model = MakeBarMenu(
        *menu,
        [this](const BarRow& row)
        {
            if (m_hooks.choose)
            {
                m_hooks.choose(row);
            }
        },
        [this](bool right) { Track(m_tracking.Edge(right), true); });
    m_replacing = true;
    const bool opened = m_window->OpenMenu(std::move(model), *anchor);
    m_replacing = false;
    if (!opened)
    {
        m_menu_item = NoBarItem;
        m_tracking.MenuClosed();
        return;
    }
    m_menu_item = item;
    if (m_by_key)
    {
        if (UI::Menu* opened = m_window->OpenedMenu())
        {
            opened->MoveNext();
        }
    }
    if (m_hooks.say)
    {
        m_hooks.say("bar menu open item " + std::to_string(item) + " rows " +
                    std::to_string(menu->rows.size()));
    }
}

void BarController::MenuClosed()
{
    if (m_replacing)
    {
        return;
    }
    m_menu_item = NoBarItem;
    if (m_hooks.say)
    {
        m_hooks.say("bar menu closed");
    }
    Track(m_tracking.MenuClosed());
}

} // namespace FeatherOS::Desktop::Shell

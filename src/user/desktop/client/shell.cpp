#include "user/desktop/client/shell.h"

namespace FeatherOS::Desktop
{

void TasksListener::OnTaskApp(uint32_t, const Wire::TaskApp&) {}
void TasksListener::OnTaskAppGone(uint32_t) {}
void ShellListener::OnShellState(const Wire::ShellState&) {}
void ShellListener::OnShellWindow(uint32_t, const Wire::ShellWindow&) {}
void ShellListener::OnShellWindowGone(uint32_t) {}
void ShellListener::OnShellApp(uint32_t, const Wire::ShellApp&) {}
void ShellListener::OnShellAppGone(uint32_t) {}
void ShellListener::OnShellHint(uint32_t, uint32_t) {}
void ShellListener::OnAppMenuBegin(uint32_t, const Wire::MenuBegin&) {}
void ShellListener::OnAppMenuItem(uint32_t, const Wire::MenuItem&) {}
void ShellListener::OnAppMenuEnd(uint32_t, const Wire::MenuEnd&) {}
void ShellListener::OnAppMenuState(uint32_t, const Wire::MenuState&) {}
void ShellListener::OnNotification(uint32_t, const Wire::Notify&) {}
void ShellListener::OnAppSetting(uint32_t, const Wire::SettingSet&) {}
void ShellListener::OnShortcut(uint32_t, uint32_t) {}
void ShellListener::OnBackgroundPress(const Wire::BackgroundPress&) {}

bool DeliverShellEvent(const Wire::Message& message, ShellListener* listener)
{
    using Wire::Opcode;
    const Wire::Body& body = message.body;
    switch (message.opcode)
    {
    case Opcode::ShellState:
        if (listener != nullptr)
        {
            listener->OnShellState(body.shell_state);
        }
        return true;
    case Opcode::ShellWindow:
        if (listener != nullptr)
        {
            listener->OnShellWindow(message.object, body.shell_window);
        }
        return true;
    case Opcode::ShellWindowGone:
        if (listener != nullptr)
        {
            listener->OnShellWindowGone(message.object);
        }
        return true;
    case Opcode::ShellApp:
        if (listener != nullptr)
        {
            listener->OnShellApp(message.object, body.shell_app);
        }
        return true;
    case Opcode::ShellAppGone:
        if (listener != nullptr)
        {
            listener->OnShellAppGone(message.object);
        }
        return true;
    case Opcode::ShellHint:
        if (listener != nullptr)
        {
            listener->OnShellHint(body.shell_hint.kind, body.shell_hint.value);
        }
        return true;
    case Opcode::AppMenuBegin:
        if (listener != nullptr)
        {
            listener->OnAppMenuBegin(message.object, body.menu_begin);
        }
        return true;
    case Opcode::AppMenuItem:
        if (listener != nullptr)
        {
            listener->OnAppMenuItem(message.object, body.menu_item);
        }
        return true;
    case Opcode::AppMenuEnd:
        if (listener != nullptr)
        {
            listener->OnAppMenuEnd(message.object, body.menu_end);
        }
        return true;
    case Opcode::AppMenuState:
        if (listener != nullptr)
        {
            listener->OnAppMenuState(message.object, body.menu_state);
        }
        return true;
    case Opcode::Notification:
        if (listener != nullptr)
        {
            listener->OnNotification(message.object, body.notify);
        }
        return true;
    case Opcode::AppSetting:
        if (listener != nullptr && Wire::ValidSetting(body.setting_set))
        {
            listener->OnAppSetting(message.object, body.setting_set);
        }
        return true;
    case Opcode::Shortcut:
        if (listener != nullptr)
        {
            listener->OnShortcut(body.shortcut.id, body.shortcut.time);
        }
        return true;
    case Opcode::BackgroundPress:
        if (listener != nullptr)
        {
            listener->OnBackgroundPress(body.background_press);
        }
        return true;
    default:
        return false;
    }
}

void ShellMirror::OnShellState(const Wire::ShellState& body)
{
    ++messages;
    has_state = true;
    state = body;
}

void ShellMirror::OnShellWindow(uint32_t window, const Wire::ShellWindow& body)
{
    ++messages;
    windows[window] = body;
}

void ShellMirror::OnShellWindowGone(uint32_t window)
{
    ++messages;
    windows.erase(window);
}

void ShellMirror::OnShellApp(uint32_t app, const Wire::ShellApp& body)
{
    ++messages;
    apps[app] = body;
}

void ShellMirror::OnShellAppGone(uint32_t app)
{
    ++messages;
    apps.erase(app);
    menus.erase(app);
    m_receiving.erase(app);
}

void ShellMirror::OnShellHint(uint32_t kind, uint32_t value)
{
    ++messages;
    Heard heard = {{kind, value}, false, {}};
    const auto found = apps.find(value);
    if (kind == Wire::HintAppEndedBadly && found != apps.end())
    {
        heard.app_known = true;
        heard.app = found->second;
    }
    hints.push_back(heard);
}

void ShellMirror::OnAppMenuBegin(uint32_t app, const Wire::MenuBegin& body)
{
    ++messages;
    if (body.count > Wire::MaxMenuItems)
    {
        ++menu_errors;
        m_receiving.erase(app);
        return;
    }
    Receiving& receiving = m_receiving[app];
    receiving.serial = body.serial;
    receiving.count = body.count;
    receiving.items.clear();
}

void ShellMirror::OnAppMenuItem(uint32_t app, const Wire::MenuItem& body)
{
    ++messages;
    const auto found = m_receiving.find(app);
    if (found == m_receiving.end() || found->second.serial != body.serial ||
        found->second.items.size() >= found->second.count ||
        body.index != found->second.items.size())
    {
        ++menu_errors;
        m_receiving.erase(app);
        return;
    }
    found->second.items.push_back(body);
}

void ShellMirror::OnAppMenuEnd(uint32_t app, const Wire::MenuEnd& body)
{
    ++messages;
    const auto found = m_receiving.find(app);
    if (found == m_receiving.end() || found->second.serial != body.serial ||
        found->second.items.size() != found->second.count)
    {
        ++menu_errors;
        m_receiving.erase(app);
        return;
    }
    Menu& menu = menus[app];
    menu.serial = body.serial;
    menu.items.swap(found->second.items);
    m_receiving.erase(found);
    ++menu_swaps;
}

void ShellMirror::OnAppMenuState(uint32_t app, const Wire::MenuState& body)
{
    ++messages;
    const auto found = menus.find(app);
    if (found == menus.end() || found->second.serial != body.serial)
    {
        ++menu_errors;
        return;
    }
    for (Wire::MenuItem& item : found->second.items)
    {
        if (item.id == body.id && item.kind != Wire::MenuKindSeparator)
        {
            item.flags = body.flags;
            return;
        }
    }
}

void ShellMirror::OnNotification(uint32_t app, const Wire::Notify& body)
{
    ++messages;
    notices.push_back({app, body});
}

void ShellMirror::OnAppSetting(uint32_t app, const Wire::SettingSet& body)
{
    ++messages;
    settings.push_back({app, body});
}

void ShellMirror::OnShortcut(uint32_t id, uint32_t time_ms)
{
    ++messages;
    presses.push_back({id, time_ms});
}

bool ShellMirror::Apply(const Wire::Message& message)
{
    return DeliverShellEvent(message, this);
}

} // namespace FeatherOS::Desktop

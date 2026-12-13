#include "user/desktop/shell/dialogs.h"

#include "user/desktop/session/session_wire.h"
#include "user/desktop/shell/bar_menus.h"
#include "user/desktop/shell/trash_state.h"
#include "user/text/foreign.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/dialog.h"

#include <string.h>

#include <algorithm>
#include <memory>
#include <string_view>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr int32_t ListWidth = 340;
constexpr int32_t ListHeight = 190;

struct Words
{
    const char* title;
    const char* body;
    const char* action;
    const char* name;
};

Words WordsOf(uint32_t kind)
{
    if (kind == Session::EndRestart)
    {
        return {"Restart FeatherOS?", "Open apps are closed and the computer starts again.",
                "Restart", "restart"};
    }
    if (kind == Session::EndShutDown)
    {
        return {"Shut down FeatherOS?", "Open apps are closed and the computer turns off.",
                "Shut Down", "shutdown"};
    }
    return {"Log out?", "Open apps are closed and the session ends.", "Log Out", "logout"};
}

} // namespace

std::string AppLabel(const Wire::ShellApp& app, const Session::Registry& registry)
{
    const std::string_view id(app.app_id, strnlen(app.app_id, sizeof(app.app_id)));
    if ((app.flags & Wire::ShellAppLaunched) != 0)
    {
        if (const Session::AppEntry* entry = registry.Find(id); entry != nullptr)
        {
            return MenuText(
                Text::Foreign(entry->short_name.empty() ? entry->name : entry->short_name));
        }
    }
    return id.empty() ? std::string("App") : MenuText(Text::Foreign(id));
}

std::vector<ForceQuitEntry> ForceQuitEntries(const ShellMirror& mirror,
                                             const Session::Registry& registry)
{
    std::vector<ForceQuitEntry> entries;
    entries.reserve(mirror.apps.size());
    for (const auto& [number, app] : mirror.apps)
    {
        const std::string id(app.app_id, strnlen(app.app_id, sizeof(app.app_id)));
        const bool windowless =
            std::none_of(mirror.windows.begin(), mirror.windows.end(),
                         [number](const auto& window) { return window.second.app == number; });
        if ((app.flags & Wire::ShellAppLaunched) != 0 && windowless &&
            Session::ListedOnlyWithWindows(registry, id))
        {
            continue;
        }
        entries.push_back(
            {number, AppLabel(app, registry), (app.flags & Wire::ShellAppUnresponsive) != 0});
    }
    std::stable_sort(entries.begin(), entries.end(),
                     [](const ForceQuitEntry& a, const ForceQuitEntry& b)
                     { return a.name < b.name; });
    return entries;
}

std::string ForceQuitRowText(const ForceQuitEntry& entry)
{
    return entry.unresponsive ? entry.name + " (Not Responding)" : entry.name;
}

ShellDialogs::ShellDialogs(const ShellMirror& mirror, const Session::Registry& registry,
                           Hooks hooks)
    : m_mirror(mirror), m_registry(registry), m_hooks(std::move(hooks))
{
}

bool ShellDialogs::Open() const
{
    return m_window != nullptr;
}

bool ShellDialogs::ForceQuitOpen() const
{
    return m_list != nullptr;
}

void ShellDialogs::Say(const std::string& line) const
{
    if (m_hooks.say)
    {
        m_hooks.say(line);
    }
}

bool ShellDialogs::Begin(UI::Window*& window)
{
    if (m_window != nullptr || !m_hooks.open)
    {
        return false;
    }
    window = m_hooks.open();
    if (window == nullptr)
    {
        Say("cannot open the dialog layer");
        return false;
    }
    m_window = window;
    return true;
}

void ShellDialogs::Done()
{
    UI::Window* window = m_window;
    m_window = nullptr;
    m_list = nullptr;
    m_force = nullptr;
    m_entries.clear();
    Say("dialog closed");
    if (window != nullptr && m_hooks.close)
    {
        m_hooks.close(window);
    }
}

bool ShellDialogs::About()
{
    UI::Window* window = nullptr;
    if (!Begin(window))
    {
        return false;
    }
    Say("dialog open about");
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"OK", UI::ButtonKind::Primary, [this] { Done(); }});
    window->ShowAlert("About FeatherOS", "A small operating system for x86-64 and AArch64.",
                      std::move(buttons), UI::AlertType::Info);
    return true;
}

bool ShellDialogs::Shortcuts()
{
    UI::Window* window = nullptr;
    if (!Begin(window))
    {
        return false;
    }
    Say("dialog open shortcuts");
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"OK", UI::ButtonKind::Primary, [this] { Done(); }});
    window->ShowAlert("Keyboard shortcuts",
                      "Super+Space  Quill command center\n"
                      "Super+Shift+Space  Feather menu\n"
                      "Super+Left, Right, Up  Snap or maximize\n"
                      "Ctrl+1 to 9  Workspace\n"
                      "Super+M  Minimize\n"
                      "Super+W  Close\n"
                      "Super+Q  Quit the app\n"
                      "Super+H  Hide the app\n"
                      "Super+Tab  Switch window\n"
                      "Super+O  Workspace overview\n"
                      "Super+F2, Super+F3  Menu bar, dock\n"
                      "Super+Alt+Esc  Force Quit",
                      std::move(buttons), UI::AlertType::Info);
    return true;
}

void ShellDialogs::SetRefuser(uint32_t app)
{
    m_refuser = app;
}

bool ShellDialogs::Confirm(uint32_t kind)
{
    UI::Window* window = nullptr;
    if (kind != Session::EndRestart && kind != Session::EndShutDown && kind != Session::EndLogOut)
    {
        return false;
    }
    if (!Begin(window))
    {
        return false;
    }
    const Words words = WordsOf(kind);
    Say(std::string("dialog open confirm ") + words.name);
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, [this, name = std::string(words.name)]
                       {
                           Say("dialog cancel " + name);
                           Done();
                       }});
    const auto confirm = [this](uint32_t sent, const std::string& name)
    {
        Say("dialog confirm " + name);
        Done();
        if (m_hooks.end_session)
        {
            m_hooks.end_session(sent);
        }
    };
    std::string body = words.body;
    const auto refuser = m_mirror.apps.find(m_refuser);
    const bool refused = refuser != m_mirror.apps.end();
    buttons.push_back({words.action,
                       refused ? UI::ButtonKind::Primary : UI::ButtonKind::Destructive,
                       [confirm, kind, name = std::string(words.name)] { confirm(kind, name); }});
    if (refused)
    {
        body += " " + AppLabel(refuser->second, m_registry) +
                " has unsaved work and cancelled the last attempt.";
        buttons.push_back({std::string(words.action) + " Anyway", UI::ButtonKind::Destructive,
                           [confirm, kind, name = std::string(words.name)]
                           { confirm(kind | Session::EndAnyway, name + " anyway"); }});
    }
    window->ShowDialog(words.title, body, std::move(buttons),
                       [this, name = std::string(words.name)]
                       {
                           Say("dialog cancel " + name);
                           Done();
                       });
    return true;
}

bool ShellDialogs::ConfirmEmptyTrash()
{
    UI::Window* window = nullptr;
    if (!Begin(window))
    {
        return false;
    }
    Say("dialog open confirm emptytrash");
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, [this]
                       {
                           Say("dialog cancel emptytrash");
                           Done();
                       }});
    buttons.push_back({"Empty Trash", UI::ButtonKind::Destructive, [this]
                       {
                           Say("dialog confirm emptytrash");
                           Done();
                           if (m_hooks.empty_trash)
                           {
                               m_hooks.empty_trash();
                           }
                       }});
    window->ShowDialog(TrashEmptyTitle, TrashEmptyBody, std::move(buttons),
                       [this]
                       {
                           Say("dialog cancel emptytrash");
                           Done();
                       });
    return true;
}

bool ShellDialogs::ForceQuitList()
{
    UI::Window* window = nullptr;
    if (!Begin(window))
    {
        return false;
    }
    Say("dialog open force quit");
    auto list = std::make_unique<UI::ListView>(*window);
    list->SetLabel("Applications");
    m_list = list.get();
    list->SetOnChanged([this](size_t) { UpdateForceButton(); });
    // A list without a row takes no focus, so it is filled before the dialog gives it any.
    Refresh();
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Applications");
    scroll->SetScrollAxes(false, true);
    scroll->SetFocusable(false);
    scroll->SetContent(std::move(list));

    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, [this]
                       {
                           Say("dialog cancel force quit");
                           Done();
                       }});
    buttons.push_back({"Force Quit", UI::ButtonKind::Destructive, [this]
                       {
                           const uint32_t app = m_pending;
                           Say("dialog force quit " + std::to_string(app));
                           Done();
                           if (app != 0 && m_hooks.force_quit)
                           {
                               m_hooks.force_quit(app);
                           }
                       }});
    UI::DialogContent content;
    content.widget = std::move(scroll);
    content.size = {ListWidth, ListHeight};
    content.focus = m_list;
    // The action runs after the list is gone, so the choice is read before the dialog closes.
    content.allowed = [this](size_t index)
    {
        const size_t row = m_list != nullptr ? m_list->Selected() : UI::ListView::None;
        m_pending = index == 1 && row < m_entries.size() && m_entries[row].unresponsive
                        ? m_entries[row].app
                        : 0;
        return true;
    };
    content.opened = [this](UI::DialogBox& box)
    {
        m_force = &box.ButtonAt(1);
        UpdateForceButton();
    };
    window->ShowContentDialog("Force Quit Applications", std::move(content), std::move(buttons),
                              [this]
                              {
                                  Say("dialog cancel force quit");
                                  Done();
                              });
    return true;
}

void ShellDialogs::Refresh()
{
    if (m_list == nullptr)
    {
        return;
    }
    uint32_t selected = 0;
    if (const size_t row = m_list->Selected(); row < m_entries.size())
    {
        selected = m_entries[row].app;
    }
    m_entries = ForceQuitEntries(m_mirror, m_registry);
    m_list->Clear();
    size_t again = UI::ListView::None;
    for (size_t i = 0; i < m_entries.size(); ++i)
    {
        m_list->AddItem(ForceQuitRowText(m_entries[i]));
        if (selected != 0 && m_entries[i].app == selected)
        {
            again = i;
        }
    }
    m_list->SetSelected(again);
    UpdateForceButton();
}

void ShellDialogs::UpdateForceButton()
{
    if (m_force == nullptr || m_list == nullptr)
    {
        return;
    }
    const size_t row = m_list->Selected();
    const bool enabled = row < m_entries.size() && m_entries[row].unresponsive;
    if (m_force->Enabled() != enabled)
    {
        m_force->SetEnabled(enabled);
        Say(enabled ? "dialog force quit enabled" : "dialog force quit disabled");
    }
}

} // namespace FeatherOS::Desktop::Shell

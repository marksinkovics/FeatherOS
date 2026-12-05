#include "user/desktop/shell/commands.h"

#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

using Glyph = UI::GlyphId;

constexpr std::string_view FamilyNames[ThemeFamilyCount] = {
    "Dusk and Airy",
    "Paper and Ink",
    "Ember and Terracotta",
    "High contrast",
};

bool Always(const CommandContext& /*context*/)
{
    return true;
}

bool Never(const CommandContext& /*context*/)
{
    return false;
}

// D18: Lock and Sleep exist from M43.
constexpr std::string_view NotYet = "Not available yet";

class Builder
{
public:
    explicit Builder(std::vector<Command>* list) : m_list(list) {}

    Command& Add(std::string_view id, std::string name, std::string description, Glyph glyph,
                 std::string keys, void (*run)(Actions&, uint32_t argument), uint32_t argument = 0)
    {
        Command command;
        command.id = id;
        command.name = std::move(name);
        command.description = std::move(description);
        command.glyph = glyph;
        command.keys = std::move(keys);
        command.argument = argument;
        command.available = Always;
        command.run = run;
        m_list->push_back(std::move(command));
        return m_list->back();
    }

private:
    std::vector<Command>* m_list;
};

std::string Items(uint32_t count)
{
    return count == 1 ? std::string("1 item") : std::to_string(count) + " items";
}

void AddWindowCommands(Builder& add, const CommandContext& context)
{
    const std::string& app = context.focused_name;
    if (context.focused_snap != Snap::Left)
    {
        add.Add("window.snap_left", "Snap Window Left", app, Glyph::Back, "tile half",
                [](Actions& actions, uint32_t) { actions.SnapFocused(Snap::Left); });
    }
    if (context.focused_snap != Snap::Right)
    {
        add.Add("window.snap_right", "Snap Window Right", app, Glyph::Back, "tile half",
                [](Actions& actions, uint32_t) { actions.SnapFocused(Snap::Right); });
    }
    if (context.focused_snap != Snap::Maximized)
    {
        add.Add("window.maximize", "Maximize Window", app, Glyph::Max, "full zoom",
                [](Actions& actions, uint32_t) { actions.SnapFocused(Snap::Maximized); });
    }
    if (context.focused_snap != Snap::None)
    {
        add.Add("window.restore", "Restore Window", app, Glyph::Restore, "unsnap",
                [](Actions& actions, uint32_t) { actions.SnapFocused(Snap::None); });
    }
    add.Add("window.minimize", "Minimize Window", app, Glyph::Min, "hide",
            [](Actions& actions, uint32_t) { actions.MinimizeFocused(); });
    add.Add("window.close", "Close Window", app, Glyph::Close, "quit exit",
            [](Actions& actions, uint32_t) { actions.CloseFocused(); });
    const uint32_t count =
        context.workspace_count < MaxWorkspaces ? context.workspace_count : MaxWorkspaces;
    for (uint32_t workspace = 1; workspace <= count; ++workspace)
    {
        if (workspace != context.focused_workspace)
        {
            add.Add(
                "window.move_to_workspace", "Move Window to Workspace " + std::to_string(workspace),
                app, Glyph::Grid, "send", [](Actions& actions, uint32_t argument)
                { actions.MoveFocusedToWorkspace(argument); }, workspace);
        }
    }
}

void AddAppearanceCommands(Builder& add, const CommandContext& context)
{
    for (uint32_t family = 0; family < ThemeFamilyCount; ++family)
    {
        if (family != context.theme_family)
        {
            add.Add(
                "theme.family", "Theme: " + std::string(FamilyNames[family]), "Appearance",
                Glyph::Wall, "color colour", [](Actions& actions, uint32_t argument)
                { actions.SetThemeFamily(argument); }, family);
        }
    }
    if (context.theme_mode != ThemeMode::Dark)
    {
        add.Add(
            "theme.mode", "Mode: Dark", "Appearance", Glyph::Moon,
            "dark light night day appearance", [](Actions& actions, uint32_t)
            { actions.SetThemeMode(ThemeMode::Dark); }, static_cast<uint32_t>(ThemeMode::Dark));
    }
    if (context.theme_mode != ThemeMode::Light)
    {
        add.Add(
            "theme.mode", "Mode: Light", "Appearance", Glyph::Wall,
            "dark light night day appearance", [](Actions& actions, uint32_t)
            { actions.SetThemeMode(ThemeMode::Light); }, static_cast<uint32_t>(ThemeMode::Light));
    }
}

} // namespace

std::vector<Command> QCommands(const CommandContext& context)
{
    std::vector<Command> list;
    Builder add(&list);
    if (context.has_focus)
    {
        AddWindowCommands(add, context);
    }
    const uint32_t count =
        context.workspace_count < MaxWorkspaces ? context.workspace_count : MaxWorkspaces;
    for (uint32_t workspace = 1; workspace <= count; ++workspace)
    {
        if (workspace != context.workspace)
        {
            add.Add(
                "workspace.go", "Go to Workspace " + std::to_string(workspace), "Switch workspace",
                Glyph::Grid, "desktop space", [](Actions& actions, uint32_t argument)
                { actions.GoToWorkspace(argument); }, workspace);
        }
    }
    add.Add("desktop.show", "Show Desktop", "Minimize this workspace", Glyph::Monitor, "hide all",
            [](Actions& actions, uint32_t) { actions.ShowDesktop(); });
    AddAppearanceCommands(add, context);
    add.Add("overview.open", "Workspace Overview", "All workspaces and windows", Glyph::Grid,
            "expose mission control spaces",
            [](Actions& actions, uint32_t) { actions.OpenOverview(); });
    add.Add("window.switch", "Switch Window", "Super+Tab", Glyph::Restore, "alt tab",
            [](Actions& actions, uint32_t) { actions.SwitchWindow(); });
    add.Add("trash.empty", "Empty Trash…", Items(context.trash_items), Glyph::Trash, "delete bin",
            [](Actions& actions, uint32_t) { actions.EmptyTrash(); })
        .confirms = true;
    add.Add(
        "window.buttons",
        std::string("Window Buttons: ") + (context.window_buttons_left ? "Right" : "Left"),
        "Appearance", Glyph::Max, "title bar controls", [](Actions& actions, uint32_t argument)
        { actions.SetWindowButtonsLeft(argument != 0); }, context.window_buttons_left ? 0 : 1);
    add.Add(
        "motion.toggle", std::string("Animations: ") + (context.motion ? "Off" : "On"),
        "Appearance", Glyph::Sliders, "motion reduce", [](Actions& actions, uint32_t argument)
        { actions.SetMotion(argument != 0); }, context.motion ? 0 : 1);
    add.Add("panels.customize", "Customize Panels", "Menu bar and dock", Glyph::Dock,
            "edit plugins", [](Actions& actions, uint32_t) { actions.CustomizePanels(); });
    add.Add("help.shortcuts", "Keyboard Shortcuts", "Help", Glyph::Key, "keys hotkeys",
            [](Actions& actions, uint32_t) { actions.ShowShortcuts(); });
    add.Add("system.about", "About FeatherOS", "System", Glyph::Info, "version",
            [](Actions& actions, uint32_t) { actions.ShowAbout(); });
    Command& lock = add.Add("session.lock", "Lock Screen", "System", Glyph::Lock, "secure",
                            [](Actions& actions, uint32_t) { actions.LockScreen(); });
    lock.available = Never;
    lock.unavailable_reason = NotYet;
    Command& sleep = add.Add("session.sleep", "Sleep", "System", Glyph::Moon, "suspend",
                             [](Actions& actions, uint32_t) { actions.Sleep(); });
    sleep.available = Never;
    sleep.unavailable_reason = NotYet;
    add.Add("session.logout", "Log Out…", "Asks first", Glyph::Logout, "sign out",
            [](Actions& actions, uint32_t) { actions.LogOut(); })
        .confirms = true;
    add.Add("session.restart", "Restart…", "Asks first", Glyph::Restart, "reboot",
            [](Actions& actions, uint32_t) { actions.Restart(); })
        .confirms = true;
    add.Add("session.shutdown", "Shut Down…", "Asks first", Glyph::Power, "poweroff turn off",
            [](Actions& actions, uint32_t) { actions.ShutDown(); })
        .confirms = true;
    return list;
}

bool IsAvailable(const Command& command, const CommandContext& context)
{
    return command.run != nullptr && (command.available == nullptr || command.available(context));
}

bool RunCommand(const Command& command, const CommandContext& context, Actions& actions)
{
    if (!IsAvailable(command, context))
    {
        return false;
    }
    command.run(actions, command.argument);
    return true;
}

bool RunCommandById(std::string_view id, uint32_t argument, const CommandContext& context,
                    Actions& actions)
{
    for (const Command& command : QCommands(context))
    {
        if (command.id == id && command.argument == argument)
        {
            return RunCommand(command, context, actions);
        }
    }
    return false;
}

} // namespace FeatherOS::Desktop::Shell

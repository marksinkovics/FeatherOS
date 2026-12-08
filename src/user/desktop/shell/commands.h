#ifndef FEATHEROS_USER_DESKTOP_SHELL_COMMANDS_H
#define FEATHEROS_USER_DESKTOP_SHELL_COMMANDS_H

#include "user/ui/glyph_ids.h"

#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

enum class Snap : uint8_t
{
    None,
    Left,
    Right,
    Maximized,
};

enum class ThemeMode : uint8_t
{
    Dark,
    Light,
};

constexpr uint32_t ThemeFamilyCount = 4;
constexpr uint32_t MaxWorkspaces = 9;

// What `qCommands` reads of the prototype's state. The shell's model fills it; until then the
// tests do.
struct CommandContext
{
    bool has_focus = false;
    std::string focused_name;
    Snap focused_snap = Snap::None;
    uint32_t focused_workspace = 1;
    uint32_t workspace = 1;
    uint32_t workspace_count = 4;
    uint32_t theme_family = 0;
    ThemeMode theme_mode = ThemeMode::Dark;
    bool motion = true;
    bool window_buttons_left = true;
    uint32_t trash_items = 0;
};

// What a command does. The shell implements it once, so a command runs the same code from Quill,
// a menu, a shortcut or the dock (I16).
class Actions
{
public:
    virtual ~Actions() = default;
    virtual void SnapFocused(Snap snap) = 0;
    virtual void MinimizeFocused() = 0;
    virtual void CloseFocused() = 0;
    virtual void MoveFocusedToWorkspace(uint32_t workspace) = 0;
    virtual void GoToWorkspace(uint32_t workspace) = 0;
    virtual void ShowDesktop() = 0;
    virtual void SetThemeFamily(uint32_t family) = 0;
    virtual void SetThemeMode(ThemeMode mode) = 0;
    virtual void OpenOverview() = 0;
    virtual void SwitchWindow() = 0;
    virtual void EmptyTrash() = 0;
    virtual void SetWindowButtonsLeft(bool left) = 0;
    virtual void SetMotion(bool on) = 0;
    virtual void CustomizePanels() = 0;
    virtual void ShowShortcuts() = 0;
    virtual void ShowAbout() = 0;
    virtual void LockScreen() = 0;
    virtual void Sleep() = 0;
    virtual void LogOut() = 0;
    virtual void Restart() = 0;
    virtual void ShutDown() = 0;

protected:
    Actions() = default;
    Actions(const Actions&) = default;
    Actions& operator=(const Actions&) = default;
};

// Design 1.8. `id` and `argument` name a command for the bar's menus, the shortcuts and the dock:
// one id has one instance per workspace, theme and so on, told apart by `argument`.
struct Command
{
    std::string_view id;
    std::string name;
    std::string description;
    UI::GlyphId glyph = UI::GlyphId::Folder;
    std::string keys;
    bool confirms = false;
    uint32_t argument = 0;
    bool (*available)(const CommandContext&) = nullptr;
    void (*run)(Actions&, uint32_t argument) = nullptr;
    std::string_view unavailable_reason;
};

// The prototype's qCommands in its order, less Compare Themes, Rendering and Mode: Auto, for the
// state in `context`.
std::vector<Command> QCommands(const CommandContext& context);

bool IsAvailable(const Command& command, const CommandContext& context);

// False, and nothing runs, for a command that is not available.
bool RunCommand(const Command& command, const CommandContext& context, Actions& actions);

bool RunCommandById(std::string_view id, uint32_t argument, const CommandContext& context,
                    Actions& actions);

} // namespace FeatherOS::Desktop::Shell

#endif

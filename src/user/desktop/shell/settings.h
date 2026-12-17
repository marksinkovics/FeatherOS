#ifndef FEATHEROS_USER_DESKTOP_SHELL_SETTINGS_H
#define FEATHEROS_USER_DESKTOP_SHELL_SETTINGS_H

#include "user/desktop/wire/messages.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/screenshot/note.h"
#include "user/ui/document.h"

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// The settings file (M42 1.12, D11): `key=value` lines, read with bounds and written whole.
constexpr size_t SettingsFileLimit = 16 * 1024;
constexpr size_t MaxSettingsKeys = 128;
constexpr size_t MaxSettingsLine = 1024;
constexpr size_t MaxSettingsProblems = 8;
constexpr uint32_t SettingsPointerSize = 24;

constexpr int64_t SettingsWriteDelayMs = 1000;
constexpr int64_t SettingsBusyRetryMs = 5000;

// What the power button does on the desktop.
enum class PowerButton : uint8_t
{
    Ask,
    ShutDown,
    Nothing,
};

struct Settings
{
    uint32_t theme_family = 0; // dusk paper ember hc
    bool theme_light = false; // the look in force; with `theme_auto` the shell sets it by the clock
    bool theme_auto = false;
    uint32_t accent = 0; // default blue teal green amber coral pink violet
    bool motion = true;
    bool buttons_left = true;
    bool wallpaper_ridges = true;
    uint32_t workspaces = 4;
    std::vector<std::string> dock_items;
    uint32_t dock_position = 0; // bottom left right
    bool dock_autohide = false;
    // The bar's status items, left to right.
    std::vector<std::string> bar_items = {"quill",   "workspaces", "cpu",           "battery",
                                          "network", "volume",     "notifications", "clock"};
    uint32_t dock_size = 44;
    // The sound card's master, set again at every login.
    uint32_t sound_volume = 100;
    bool sound_muted = false;
    bool dnd = false;
    uint32_t notify_seconds = 5;
    bool scroll_natural = true;
    uint32_t pointer_speed = Wire::DefaultPointerSpeed;
    uint32_t pointer_size = SettingsPointerSize;
    bool swap_buttons = false;
    uint32_t keyboard_layout = 0; // Keymap::Layout*
    uint32_t repeat_delay = Wire::DefaultRepeatDelayMs;
    uint32_t repeat_rate = Wire::DefaultRepeatRate;
    Screenshot::Folder screenshot_folder = Screenshot::Folder::Screenshots;
    // The desk's icons and its right-click menu (M42 1.13).
    bool desktop_icons = true;
    bool desktop_menu = true;
    uint32_t lock_idle_minutes = 0; // off, 1, 5, 15, 30
    bool snap_windows = true;       // wm.snap: a title drag to an edge snaps; the keys always do
    bool wrap_workspaces = false;
    bool clock_24h = true;
    bool battery_percent = true; // bar.battery_percent: the charge as text beside the icon
    PowerButton power_button = PowerButton::Ask; // power.button
    uint32_t screen_off_minutes = 0;             // power.screen_off: off, 5, 10, 15

    // Every other line, in order: the keys that do nothing yet (`favorites`, ...)
    // and the ones a later version wrote. Written back as they were.
    std::vector<std::pair<std::string, std::string>> others;
};

// The prototype's nine.
const std::vector<std::string>& DefaultDockItems();
// The defaults, with the dock's items as given (the --pin option); empty gives the nine.
Settings DefaultSettings(const std::vector<std::string>& dock_items = {});

// Starts from `defaults`: a key that is missing keeps its value there, and a value that is not
// valid is the default and one entry of `problems` (at most MaxSettingsProblems; the text is
// ours, never the file's). At most MaxSettingsKeys keys count, the first of a repeated key wins.
Settings ParseSettings(std::string_view bytes, const Settings& defaults,
                       std::vector<std::string>* problems);

// Known keys in the table's order, then `others`.
std::string FormatSettings(const Settings& settings);

// The shell's answer to a Settings client's text (M44 1.6, D23): `key=value` sets and `key` asks,
// and the answer is `key=value` as the file would write it, or `key=` for an unknown key or a
// value that is not valid, which leaves `settings` as it was. An empty value is `-`, so that it
// never reads as that refusal (only `dock.items` can be empty). `changed` is whether a value moved;
// the caller applies it and hands `settings` to the saver only then (I16).
std::string SettingAnswer(std::string_view text, Settings* settings, bool* changed);

// Turns a status item of `bar.items` on or off: the same list customize mode edits, a new item
// placed in the order of the items' names.
void SetBarItem(Settings* settings, std::string_view name, bool on);

// The `key=value` of each known key whose value differs, for the shell's own changes (the bar's
// Do Not Disturb, the dock's pins): the Settings clients are told as for their own asks.
std::vector<std::string> ChangedSettings(const Settings& before, const Settings& after);

Wire::SetLook LookOf(const Settings& settings);
// What a screenshot notice's "Show" opens: the folder of the last screenshot launch, else the
// setting's (I18). Empty when `home` is not an absolute path.
std::string ScreenshotShowFolder(std::string_view home, const Settings& settings,
                                 std::optional<Screenshot::Folder> launched);
// The saved file a NoticeShowFile notice names: `folder`, a slash and the notice's body (the text
// after its first line), only when the body is a screenshot's base name. Empty otherwise, and for
// an empty `folder`; the sender is not trusted, so a name with a '/' or odd bytes gives nothing.
std::string ScreenshotShowFile(std::string_view folder, std::string_view text);
// ThemeId's number of a family and mode.
uint32_t ThemeNumber(uint32_t family, bool light);

struct LoadedSettings
{
    Settings settings;
    std::vector<std::string> problems;
    bool file_found = false;
};

class SettingsFile
{
public:
    SettingsFile(UI::DocumentFiles& files, std::string path);

    // A missing file is the defaults without a problem; one that cannot be read, or is longer than
    // SettingsFileLimit, is the defaults and one problem.
    LoadedSettings Load(const Settings& defaults);
    // Makes the folder (0700) when it is missing, then a temporary beside the file and a rename
    // (I22): at every step the file is the old one or the new one.
    UI::Document::Error Write(const Settings& settings);

    const std::string& Path() const;

private:
    UI::DocumentFiles& m_files;
    std::string m_path;
};

// When to write (M42 1.12): 1 s after the last change, again after 5 s when someone reads the file
// (Busy), and one message when the disk is read-only or full, after which the values hold in
// memory until the next change.
class SettingsSaver
{
public:
    enum class Result : uint8_t
    {
        Idle, // nothing was due
        Saved,
        Retry,  // Busy: due again in SettingsBusyRetryMs
        Failed, // `message` says why
    };

    explicit SettingsSaver(SettingsFile& file);

    void Changed(const Settings& settings, int64_t now_ms);
    bool Pending() const;
    // Milliseconds until Poll has work, 0 when due; -1 with none.
    int64_t NextDelay(int64_t now_ms) const;
    Result Poll(int64_t now_ms, std::string* message);

private:
    SettingsFile& m_file;
    Settings m_settings;
    bool m_dirty = false;
    int64_t m_due = 0;
};

// SettingAnswer, and the saver told of the new values only when one moved: a refused value never
// reaches the file (I16). `saver` may be null (no settings file).
std::string ApplySetting(std::string_view text, Settings* settings, SettingsSaver* saver,
                         int64_t now_ms, bool* changed);

} // namespace FeatherOS::Desktop::Shell

#endif

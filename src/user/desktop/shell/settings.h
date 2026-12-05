#ifndef FEATHEROS_USER_DESKTOP_SHELL_SETTINGS_H
#define FEATHEROS_USER_DESKTOP_SHELL_SETTINGS_H

#include "user/desktop/wire/messages.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/document.h"

#include <stddef.h>
#include <stdint.h>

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

struct Settings
{
    uint32_t theme_family = 0; // dusk paper ember hc
    bool theme_light = false;
    uint32_t accent = 0; // default blue teal green amber coral pink violet
    bool motion = true;
    bool buttons_left = true;
    bool wallpaper_ridges = true;
    uint32_t workspaces = 4;
    std::vector<std::string> dock_items;
    uint32_t dock_size = 44;
    bool dnd = false;
    uint32_t notify_seconds = 5;

    // Every other line, in order: the keys that do nothing yet (`dock.position`, `favorites`, ...)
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

Wire::SetLook LookOf(const Settings& settings);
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

} // namespace FeatherOS::Desktop::Shell

#endif

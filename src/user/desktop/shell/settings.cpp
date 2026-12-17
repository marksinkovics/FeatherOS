#include "user/desktop/shell/settings.h"

#include "user/keymap/keymap.h"

#include "user/desktop/session/registry.h"
#include "user/desktop/shell/dock_model.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <set>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr const char* Families[] = {"dusk", "paper", "ember", "hc"};
constexpr const char* Accents[] = {"default", "blue",  "teal", "green",
                                   "amber",   "coral", "pink", "violet"};
constexpr const char* DockPositionNames[] = {"bottom", "left", "right"};
constexpr size_t MaxKeyLength = 64;
constexpr uint32_t FolderMode = 0700;

bool KeyChar(char letter)
{
    return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') || letter == '.' ||
           letter == '-' || letter == '_';
}

bool ValidKey(std::string_view key)
{
    return !key.empty() && key.size() <= MaxKeyLength &&
           std::all_of(key.begin(), key.end(), KeyChar);
}

bool PlainValue(std::string_view value)
{
    return std::none_of(value.begin(), value.end(),
                        [](char letter)
                        {
                            const auto byte = static_cast<unsigned char>(letter);
                            return byte < 0x20 || byte == 0x7F;
                        });
}

bool Number(std::string_view text, uint32_t low, uint32_t high, uint32_t* value)
{
    if (text.empty() || text.size() > 4)
    {
        return false;
    }
    uint32_t result = 0;
    for (const char letter : text)
    {
        if (letter < '0' || letter > '9')
        {
            return false;
        }
        result = result * 10 + static_cast<uint32_t>(letter - '0');
    }
    if (result < low || result > high)
    {
        return false;
    }
    *value = result;
    return true;
}

bool Switch(std::string_view text, bool* value)
{
    if (text == "on")
    {
        *value = true;
        return true;
    }
    if (text == "off")
    {
        *value = false;
        return true;
    }
    return false;
}

template <size_t N>
bool Choice(std::string_view text, const char* const (&names)[N], uint32_t* index)
{
    for (size_t i = 0; i < N; ++i)
    {
        if (text == names[i])
        {
            *index = static_cast<uint32_t>(i);
            return true;
        }
    }
    return false;
}

// "-" is the list with no items in an answer, so that it never equals the refusal `key=`; a lone
// app named "-" cannot be pinned.
bool Items(std::string_view text, std::vector<std::string>* items)
{
    std::vector<std::string> found;
    size_t start = 0;
    if (text == "-")
    {
        text = {};
    }
    while (!text.empty() && start <= text.size())
    {
        const size_t comma = std::min(text.find(',', start), text.size());
        const std::string id(text.substr(start, comma - start));
        if (!Session::ValidAppId(id) || found.size() >= MaxPinned ||
            std::find(found.begin(), found.end(), id) != found.end())
        {
            return false;
        }
        found.push_back(id);
        start = comma + 1;
    }
    *items = std::move(found);
    return true;
}

// The order a status item is placed in when a setting turns it on.
constexpr std::string_view StatusOrder[] = {"quill",   "workspaces", "cpu",           "battery",
                                            "network", "volume",     "notifications", "clock"};

// The switches of the Menu Bar pane: a key that is on while its name is in `bar.items`.
struct BarSwitch
{
    std::string_view key;
    std::string_view name;
};

constexpr BarSwitch BarSwitches[] = {{"bar.battery", "battery"},
                                     {"bar.sound", "volume"},
                                     {"bar.cpu", "cpu"},
                                     {"bar.network", "network"},
                                     {"bar.workspaces", "workspaces"},
                                     {"bar.notifications", "notifications"},
                                     {"bar.clock", "clock"}};

const BarSwitch* FindBarSwitch(std::string_view key)
{
    const BarSwitch* found = std::find_if(std::begin(BarSwitches), std::end(BarSwitches),
                                          [key](const BarSwitch& item) { return item.key == key; });
    return found == std::end(BarSwitches) ? nullptr : found;
}

bool StatusNames(std::string_view text, std::vector<std::string>* items)
{
    const auto& Known = StatusOrder;
    std::vector<std::string> found;
    size_t start = 0;
    if (text == "-")
    {
        text = {};
    }
    while (!text.empty() && start <= text.size())
    {
        const size_t comma = std::min(text.find(',', start), text.size());
        const std::string name(text.substr(start, comma - start));
        if (std::find(std::begin(Known), std::end(Known), name) == std::end(Known) ||
            std::find(found.begin(), found.end(), name) != found.end())
        {
            return false;
        }
        found.push_back(name);
        start = comma + 1;
    }
    *items = std::move(found);
    return true;
}

// False when the key is not one the shell acts on; `bad` when it is and the value is not valid.
bool ApplyKnown(std::string_view key, std::string_view value, Settings* settings, bool* bad)
{
    bool ok = true;
    uint32_t number = 0;
    if (key == "theme.family")
    {
        ok = Choice(value, Families, &settings->theme_family);
    }
    else if (key == "theme.mode")
    {
        ok = value == "dark" || value == "light" || value == "auto";
        if (ok)
        {
            settings->theme_auto = value == "auto";
            settings->theme_light = settings->theme_auto ? settings->theme_light : value == "light";
        }
    }
    else if (key == "theme.accent")
    {
        ok = Choice(value, Accents, &settings->accent);
    }
    else if (key == "motion")
    {
        ok = Switch(value, &settings->motion);
    }
    else if (key == "window.buttons")
    {
        ok = value == "left" || value == "right";
        settings->buttons_left = ok ? value == "left" : settings->buttons_left;
    }
    else if (key == "wallpaper")
    {
        ok = value == "ridges" || value == "plain";
        settings->wallpaper_ridges = ok ? value == "ridges" : settings->wallpaper_ridges;
    }
    else if (key == "workspaces.count")
    {
        ok = Number(value, 1, Wire::MaxWorkspaces, &number);
        settings->workspaces = ok ? number : settings->workspaces;
    }
    else if (key == "dock.items")
    {
        ok = Items(value, &settings->dock_items);
    }
    else if (key == "sound.volume")
    {
        ok = Number(value, 0, 100, &number);
        settings->sound_volume = ok ? number : settings->sound_volume;
    }
    else if (key == "sound.muted")
    {
        ok = Switch(value, &settings->sound_muted);
    }
    else if (key == "bar.items")
    {
        ok = StatusNames(value, &settings->bar_items);
    }
    else if (const BarSwitch* item = FindBarSwitch(key))
    {
        bool on = false;
        ok = Switch(value, &on);
        if (ok)
        {
            SetBarItem(settings, item->name, on);
        }
    }
    else if (key == "dock.position")
    {
        ok = Choice(value, DockPositionNames, &settings->dock_position);
    }
    else if (key == "dock.autohide")
    {
        ok = Switch(value, &settings->dock_autohide);
    }
    else if (key == "dock.size")
    {
        ok = Number(value, static_cast<uint32_t>(DockSizeMin), static_cast<uint32_t>(DockSizeMax),
                    &number);
        settings->dock_size = ok ? number : settings->dock_size;
    }
    else if (key == "notify.dnd")
    {
        ok = Switch(value, &settings->dnd);
    }
    else if (key == "notify.seconds")
    {
        ok = Number(value, 0, 10, &number) && (number == 0 || number == 5 || number == 10);
        settings->notify_seconds = ok ? number : settings->notify_seconds;
    }
    else if (key == "mouse.scroll")
    {
        ok = value == "natural" || value == "traditional";
        settings->scroll_natural = ok ? value == "natural" : settings->scroll_natural;
    }
    else if (key == "mouse.speed")
    {
        ok = Number(value, Wire::MinPointerSpeed, Wire::MaxPointerSpeed, &number);
        settings->pointer_speed = ok ? number : settings->pointer_speed;
    }
    else if (key == "mouse.primary")
    {
        ok = value == "left" || value == "right";
        settings->swap_buttons = ok ? value == "right" : settings->swap_buttons;
    }
    else if (key == "mouse.size")
    {
        ok = Number(value, 24, 48, &number) && (number == 24 || number == 32 || number == 48);
        settings->pointer_size = ok ? number : settings->pointer_size;
    }
    else if (key == "keyboard.layout")
    {
        uint8_t layout = 0;
        ok = Keymap::FindLayout(value.data(), value.size(), &layout);
        settings->keyboard_layout = ok ? layout : settings->keyboard_layout;
    }
    else if (key == "keyboard.repeat_delay")
    {
        ok = Number(value, Wire::MinRepeatDelayMs, Wire::MaxRepeatDelayMs, &number) &&
             number % 10 == 0;
        settings->repeat_delay = ok ? number : settings->repeat_delay;
    }
    else if (key == "keyboard.repeat_rate")
    {
        ok = Number(value, Wire::MinRepeatRate, Wire::MaxRepeatRate, &number);
        settings->repeat_rate = ok ? number : settings->repeat_rate;
    }
    else if (key == "screenshot.folder")
    {
        ok = Screenshot::FolderNamed(value, &settings->screenshot_folder);
    }
    else if (key == "desktop.icons")
    {
        ok = Switch(value, &settings->desktop_icons);
    }
    else if (key == "desktop.menu")
    {
        ok = Switch(value, &settings->desktop_menu);
    }
    else if (key == "lock.idle")
    {
        ok = value == "off" || (Number(value, 1, 30, &number) &&
                                (number == 1 || number == 5 || number == 15 || number == 30));
        settings->lock_idle_minutes =
            ok ? (value == "off" ? 0 : number) : settings->lock_idle_minutes;
    }
    else if (key == "power.button")
    {
        ok = value == "ask" || value == "shutdown" || value == "nothing";
        settings->power_button = !ok                  ? settings->power_button
                                 : value == "ask"     ? PowerButton::Ask
                                 : value == "nothing" ? PowerButton::Nothing
                                                      : PowerButton::ShutDown;
    }
    else if (key == "power.screen_off")
    {
        ok = value == "off" ||
             (Number(value, 5, 15, &number) && (number == 5 || number == 10 || number == 15));
        settings->screen_off_minutes =
            ok ? (value == "off" ? 0 : number) : settings->screen_off_minutes;
    }
    else if (key == "wm.snap")
    {
        ok = Switch(value, &settings->snap_windows);
    }
    else if (key == "workspaces.wrap")
    {
        ok = Switch(value, &settings->wrap_workspaces);
    }
    else if (key == "clock.24h")
    {
        ok = Switch(value, &settings->clock_24h);
    }
    else if (key == "bar.battery_percent")
    {
        ok = Switch(value, &settings->battery_percent);
    }
    else
    {
        return false;
    }
    *bad = !ok;
    return true;
}

void Problem(std::vector<std::string>* problems, const std::string& text)
{
    if (problems != nullptr && problems->size() < MaxSettingsProblems)
    {
        problems->push_back(text);
    }
}

std::string_view BaseFolder(const std::string& path)
{
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos)
    {
        return ".";
    }
    return slash == 0 ? std::string_view("/") : std::string_view(path).substr(0, slash);
}

} // namespace

const std::vector<std::string>& DefaultDockItems()
{
    static const std::vector<std::string> items = {"files",    "terminal",    "notes",
                                                   "calc",     "featherfall", "wickdeep",
                                                   "settings", "tasks",       "elements"};
    return items;
}

Settings DefaultSettings(const std::vector<std::string>& dock_items)
{
    Settings settings;
    settings.dock_items = dock_items.empty() ? DefaultDockItems() : dock_items;
    return settings;
}

Settings ParseSettings(std::string_view bytes, const Settings& defaults,
                       std::vector<std::string>* problems)
{
    Settings settings = defaults;
    settings.others.clear();
    std::set<std::string> seen;
    size_t position = 0;
    bool too_many = false;
    while (position < bytes.size() && !too_many)
    {
        const size_t newline = std::min(bytes.find('\n', position), bytes.size());
        std::string_view line = bytes.substr(position, newline - position);
        position = newline + 1;
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        const size_t equals = line.find('=');
        if (line.size() > MaxSettingsLine || equals == std::string_view::npos ||
            !ValidKey(line.substr(0, equals)) || !PlainValue(line.substr(equals + 1)))
        {
            Problem(problems, "A line of the settings file is not valid and was skipped.");
            continue;
        }
        const std::string key(line.substr(0, equals));
        const std::string_view value = line.substr(equals + 1);
        if (seen.count(key) != 0)
        {
            continue;
        }
        if (seen.size() >= MaxSettingsKeys)
        {
            Problem(problems, "The settings file has too many keys; the rest were skipped.");
            too_many = true;
            continue;
        }
        seen.insert(key);
        bool bad = false;
        if (!ApplyKnown(key, value, &settings, &bad))
        {
            settings.others.emplace_back(key, std::string(value));
        }
        else if (bad)
        {
            Problem(problems, "The setting " + key + " is not valid; its default is used.");
        }
    }
    return settings;
}

namespace
{

constexpr const char* KnownKeys[] = {
    "theme.family",         "theme.mode",        "theme.accent",     "motion",
    "window.buttons",       "wallpaper",         "workspaces.count", "dock.items",
    "dock.position",        "dock.size",         "dock.autohide",    "bar.items",
    "notify.dnd",           "notify.seconds",    "mouse.scroll",     "mouse.speed",
    "mouse.primary",        "mouse.size",        "keyboard.layout",  "keyboard.repeat_delay",
    "keyboard.repeat_rate", "screenshot.folder", "lock.idle",        "desktop.icons",
    "desktop.menu",         "sound.volume",      "sound.muted",      "wm.snap",
    "workspaces.wrap",      "clock.24h",         "power.button",     "power.screen_off",
    "bar.battery_percent"};

// The value as the file writes it; false for a key the shell has no field for.
bool ValueOf(const Settings& settings, std::string_view key, std::string* value)
{
    const auto onoff = [](bool on) { return std::string(on ? "on" : "off"); };
    if (key == "theme.family")
    {
        *value = Families[std::min<size_t>(settings.theme_family, 3)];
    }
    else if (key == "theme.mode")
    {
        *value = settings.theme_auto ? "auto" : settings.theme_light ? "light" : "dark";
    }
    else if (key == "theme.accent")
    {
        *value = Accents[std::min<size_t>(settings.accent, 7)];
    }
    else if (key == "motion")
    {
        *value = onoff(settings.motion);
    }
    else if (key == "window.buttons")
    {
        *value = settings.buttons_left ? "left" : "right";
    }
    else if (key == "wallpaper")
    {
        *value = settings.wallpaper_ridges ? "ridges" : "plain";
    }
    else if (key == "workspaces.count")
    {
        *value = std::to_string(settings.workspaces);
    }
    else if (key == "dock.items")
    {
        value->clear();
        for (const std::string& id : settings.dock_items)
        {
            *value += (value->empty() ? "" : ",") + id;
        }
    }
    else if (key == "bar.items")
    {
        value->clear();
        for (const std::string& name : settings.bar_items)
        {
            *value += (value->empty() ? "" : ",") + name;
        }
    }
    else if (const BarSwitch* item = FindBarSwitch(key))
    {
        *value = onoff(std::find(settings.bar_items.begin(), settings.bar_items.end(),
                                 item->name) != settings.bar_items.end());
    }
    else if (key == "dock.position")
    {
        *value = DockPositionNames[std::min<size_t>(settings.dock_position, 2)];
    }
    else if (key == "dock.autohide")
    {
        *value = onoff(settings.dock_autohide);
    }
    else if (key == "dock.size")
    {
        *value = std::to_string(settings.dock_size);
    }
    else if (key == "notify.dnd")
    {
        *value = onoff(settings.dnd);
    }
    else if (key == "notify.seconds")
    {
        *value = std::to_string(settings.notify_seconds);
    }
    else if (key == "mouse.scroll")
    {
        *value = settings.scroll_natural ? "natural" : "traditional";
    }
    else if (key == "mouse.speed")
    {
        *value = std::to_string(settings.pointer_speed);
    }
    else if (key == "mouse.primary")
    {
        *value = settings.swap_buttons ? "right" : "left";
    }
    else if (key == "mouse.size")
    {
        *value = std::to_string(settings.pointer_size);
    }
    else if (key == "keyboard.layout")
    {
        *value = Keymap::LayoutName(static_cast<uint8_t>(settings.keyboard_layout));
    }
    else if (key == "keyboard.repeat_delay")
    {
        *value = std::to_string(settings.repeat_delay);
    }
    else if (key == "keyboard.repeat_rate")
    {
        *value = std::to_string(settings.repeat_rate);
    }
    else if (key == "screenshot.folder")
    {
        *value = Screenshot::FolderName(settings.screenshot_folder);
    }
    else if (key == "sound.volume")
    {
        *value = std::to_string(settings.sound_volume);
    }
    else if (key == "sound.muted")
    {
        *value = onoff(settings.sound_muted);
    }
    else if (key == "desktop.icons")
    {
        *value = onoff(settings.desktop_icons);
    }
    else if (key == "desktop.menu")
    {
        *value = onoff(settings.desktop_menu);
    }
    else if (key == "wm.snap")
    {
        *value = onoff(settings.snap_windows);
    }
    else if (key == "workspaces.wrap")
    {
        *value = onoff(settings.wrap_workspaces);
    }
    else if (key == "clock.24h")
    {
        *value = onoff(settings.clock_24h);
    }
    else if (key == "bar.battery_percent")
    {
        *value = onoff(settings.battery_percent);
    }
    else if (key == "power.button")
    {
        *value = settings.power_button == PowerButton::Ask       ? "ask"
                 : settings.power_button == PowerButton::Nothing ? "nothing"
                                                                 : "shutdown";
    }
    else if (key == "power.screen_off")
    {
        *value =
            settings.screen_off_minutes == 0 ? "off" : std::to_string(settings.screen_off_minutes);
    }
    else if (key == "lock.idle")
    {
        *value =
            settings.lock_idle_minutes == 0 ? "off" : std::to_string(settings.lock_idle_minutes);
    }
    else
    {
        return false;
    }
    return true;
}

bool FitsAnswer(const std::string& text)
{
    Wire::SettingValue body = {};
    if (text.size() >= Wire::SettingTextLength)
    {
        return false;
    }
    Wire::CopyString(body.text, Wire::SettingTextLength, text.c_str());
    return Wire::ValidSettingValue(body);
}

// `key=value` as the wire takes it, or `key=` when the value would not pass, so that an answer the
// compositor refuses never ends the shell's connection.
std::string AnswerText(const std::string& key, const std::string& value)
{
    const std::string text = key + "=" + (value.empty() ? "-" : value);
    return FitsAnswer(text) ? text : key + "=";
}

} // namespace

std::string FormatSettings(const Settings& settings)
{
    std::string text;
    for (const char* key : KnownKeys)
    {
        std::string value;
        ValueOf(settings, key, &value);
        text += key;
        text += '=';
        text += value;
        text += '\n';
    }
    // What was read fits SettingsFileLimit, but the known keys may have been missing: the keys that
    // do not fit are left out, so that what is written can always be read again.
    size_t count = std::size(KnownKeys);
    for (const auto& [key, value] : settings.others)
    {
        const size_t size = key.size() + 1 + value.size() + 1;
        if (text.size() + size > SettingsFileLimit || count >= MaxSettingsKeys)
        {
            break;
        }
        text += key;
        text += '=';
        text += value;
        text += '\n';
        ++count;
    }
    return text;
}

std::string SettingAnswer(std::string_view text, Settings* settings, bool* changed)
{
    *changed = false;
    const size_t equals = text.find('=');
    const std::string_view key = text.substr(0, equals);
    std::string refused = std::string(key) + "=";
    std::string value;
    if (!ValidKey(key) || !ValueOf(*settings, key, &value))
    {
        return refused;
    }
    if (equals != std::string_view::npos)
    {
        // A copy takes the value, so that a refused one leaves nothing behind.
        Settings next = *settings;
        bool bad = false;
        if (!PlainValue(text.substr(equals + 1)) ||
            !ApplyKnown(key, text.substr(equals + 1), &next, &bad) || bad)
        {
            return refused;
        }
        std::string after;
        ValueOf(next, key, &after);
        *changed = after != value;
        *settings = std::move(next);
        value = std::move(after);
    }
    return AnswerText(std::string(key), value);
}

void SetBarItem(Settings* settings, std::string_view name, bool on)
{
    std::vector<std::string>& items = settings->bar_items;
    const auto at = std::find(items.begin(), items.end(), name);
    if (!on)
    {
        if (at != items.end())
        {
            items.erase(at);
        }
        return;
    }
    if (at != items.end())
    {
        return;
    }
    const auto order = std::find(std::begin(StatusOrder), std::end(StatusOrder), name);
    if (order == std::end(StatusOrder))
    {
        return;
    }
    // Before the first listed item that follows it in the order, else last.
    auto place = items.end();
    for (auto later = order + 1; later != std::end(StatusOrder) && place == items.end(); ++later)
    {
        place = std::find(items.begin(), items.end(), *later);
    }
    items.insert(place, std::string(name));
}

std::vector<std::string> ChangedSettings(const Settings& before, const Settings& after)
{
    std::vector<std::string> texts;
    std::vector<std::string_view> keys(std::begin(KnownKeys), std::end(KnownKeys));
    for (const BarSwitch& item : BarSwitches)
    {
        keys.push_back(item.key);
    }
    for (const std::string_view key : keys)
    {
        std::string was;
        std::string now;
        ValueOf(before, key, &was);
        ValueOf(after, key, &now);
        if (was != now)
        {
            // A change that does not fit is left out: `key=` would read as a refusal.
            const std::string text = std::string(key) + "=" + (now.empty() ? "-" : now);
            if (FitsAnswer(text))
            {
                texts.push_back(text);
            }
        }
    }
    return texts;
}

std::string ApplySetting(std::string_view text, Settings* settings, SettingsSaver* saver,
                         int64_t now_ms, bool* changed)
{
    std::string answer = SettingAnswer(text, settings, changed);
    if (*changed && saver != nullptr)
    {
        saver->Changed(*settings, now_ms);
    }
    return answer;
}

uint32_t ThemeNumber(uint32_t family, bool light)
{
    return family * 2 + (light ? 1U : 0U);
}

Wire::SetLook LookOf(const Settings& settings)
{
    Wire::SetLook look = {};
    look.theme = ThemeNumber(settings.theme_family, settings.theme_light);
    look.accent = settings.accent;
    look.flags = (settings.motion ? 0U : Wire::LookReduceMotion) |
                 (settings.buttons_left ? 0U : Wire::LookButtonsRight) |
                 (settings.wallpaper_ridges ? 0U : Wire::LookPlainWallpaper) |
                 (settings.scroll_natural ? 0U : Wire::LookScrollTraditional) |
                 (settings.keyboard_layout << Wire::LookLayoutShift) |
                 ((settings.repeat_delay / 10) << Wire::LookRepeatDelayShift) |
                 (settings.repeat_rate << Wire::LookRepeatRateShift) |
                 (settings.swap_buttons ? Wire::LookSwapButtons : 0U) |
                 (settings.snap_windows ? 0U : Wire::LookNoSnapping) |
                 (settings.wrap_workspaces ? Wire::LookWrapWorkspaces : 0U) |
                 ((settings.screen_off_minutes / 5) << Wire::LookScreenOffShift);
    look.workspace_count = settings.workspaces;
    look.pointer_size = settings.pointer_size;
    look.pointer_speed = settings.pointer_speed;
    look.idle_seconds = settings.lock_idle_minutes * 60;
    return look;
}

std::string ScreenshotShowFolder(std::string_view home, const Settings& settings,
                                 std::optional<Screenshot::Folder> launched)
{
    return Screenshot::FolderPath(home, launched.value_or(settings.screenshot_folder));
}

std::string ScreenshotShowFile(std::string_view folder, std::string_view text)
{
    const size_t newline = text.find('\n');
    if (folder.empty() || newline == std::string_view::npos)
    {
        return {};
    }
    const std::string_view name = text.substr(newline + 1);
    if (!Screenshot::IsScreenshotName(name))
    {
        return {};
    }
    std::string path(folder);
    path += '/';
    path += name;
    return path;
}

SettingsFile::SettingsFile(UI::DocumentFiles& files, std::string path)
    : m_files(files), m_path(std::move(path))
{
}

const std::string& SettingsFile::Path() const
{
    return m_path;
}

LoadedSettings SettingsFile::Load(const Settings& defaults)
{
    LoadedSettings loaded;
    loaded.settings = defaults;
    loaded.settings.others.clear();
    const std::unique_ptr<UI::Document> document =
        UI::DocumentFactory::FromPath(m_files, m_path, false);
    std::string bytes;
    const UI::Document::Error error = document->Read(&bytes, SettingsFileLimit);
    if (error == UI::Document::Error::NotFound)
    {
        return loaded;
    }
    if (error != UI::Document::Error::None)
    {
        Problem(&loaded.problems,
                error == UI::Document::Error::TooLarge
                    ? "The settings file is too large; the defaults are used."
                    : "The settings file could not be read; the defaults are used.");
        return loaded;
    }
    loaded.file_found = true;
    loaded.settings = ParseSettings(bytes, defaults, &loaded.problems);
    return loaded;
}

UI::Document::Error SettingsFile::Write(const Settings& settings)
{
    const std::string folder(BaseFolder(m_path));
    UI::FileStatus status;
    if (m_files.Stat(folder, true, &status) == UI::FileError::NotFound)
    {
        const UI::FileError made = m_files.MakeDirectory(folder, FolderMode);
        if (made != UI::FileError::None && made != UI::FileError::Exists)
        {
            return UI::ToDocumentError(made);
        }
    }
    const std::unique_ptr<UI::Document> document =
        UI::DocumentFactory::FromPath(m_files, m_path, false);
    return document->Save(FormatSettings(settings));
}

SettingsSaver::SettingsSaver(SettingsFile& file) : m_file(file) {}

void SettingsSaver::Changed(const Settings& settings, int64_t now_ms)
{
    m_settings = settings;
    m_dirty = true;
    m_due = now_ms + SettingsWriteDelayMs;
}

bool SettingsSaver::Pending() const
{
    return m_dirty;
}

int64_t SettingsSaver::NextDelay(int64_t now_ms) const
{
    if (!m_dirty)
    {
        return -1;
    }
    return std::max<int64_t>(m_due - now_ms, 0);
}

SettingsSaver::Result SettingsSaver::Poll(int64_t now_ms, std::string* message)
{
    if (!m_dirty || now_ms < m_due)
    {
        return Result::Idle;
    }
    const UI::Document::Error error = m_file.Write(m_settings);
    if (error == UI::Document::Error::None)
    {
        m_dirty = false;
        return Result::Saved;
    }
    if (error == UI::Document::Error::Busy)
    {
        m_due = now_ms + SettingsBusyRetryMs;
        return Result::Retry;
    }
    m_dirty = false;
    *message = std::string("The settings could not be saved. ") + UI::DescribeDocumentError(error);
    return Result::Failed;
}

} // namespace FeatherOS::Desktop::Shell

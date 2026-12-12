#include "panes.h"

namespace FeatherOS::Desktop::SettingsPanes
{

namespace
{

constexpr Option Families[] = {
    {"dusk", "Dusk"}, {"paper", "Paper"}, {"ember", "Ember"}, {"hc", "High Contrast"}};
constexpr Option Modes[] = {{"dark", "Dark"}, {"light", "Light"}, {"auto", "Auto"}};
constexpr Option Accents[] = {{"default", "Default"}, {"blue", "Blue"},    {"teal", "Teal"},
                              {"green", "Green"},     {"amber", "Amber"},  {"coral", "Coral"},
                              {"pink", "Pink"},       {"violet", "Violet"}};
constexpr Option Buttons[] = {{"left", "Left"}, {"right", "Right"}};

constexpr Row AppearanceRows[] = {
    {"family",
     "Theme",
     "The colours of windows and the shell",
     Control::Choice,
     "theme.family",
     Families,
     {}},
    {"mode",
     "Mode",
     "Dark or light; Auto is light from 07:00 to 19:00",
     Control::Choice,
     "theme.mode",
     Modes,
     {}},
    {"accent",
     "Accent colour",
     "The colour of selections and buttons",
     Control::Choice,
     "theme.accent",
     Accents,
     {}},
    {"motion", "Animations", "Windows and menus move", Control::Switch, "motion", {}, {}},
    {"buttons",
     "Window buttons",
     "Which side of the title bar",
     Control::Choice,
     "window.buttons",
     Buttons,
     {}},
};

constexpr Option Wallpapers[] = {{"ridges", "Ridges"}, {"plain", "Plain"}};
constexpr Option DockPositions[] = {{"bottom", "Bottom"}, {"left", "Left"}, {"right", "Right"}};
constexpr Option DockSizes[] = {
    {"32", "Small"}, {"44", "Medium"}, {"56", "Large"}, {"64", "Largest"}};
constexpr Option WorkspaceCounts[] = {{"1", "1"}, {"2", "2"}, {"3", "3"}, {"4", "4"}, {"5", "5"},
                                      {"6", "6"}, {"7", "7"}, {"8", "8"}, {"9", "9"}};
constexpr Option BannerTimes[] = {{"5", "5 seconds"}, {"10", "10 seconds"}, {"0", "Until closed"}};

constexpr Option LockTimes[] = {{"off", "Never"},
                                {"1", "After 1 minute"},
                                {"5", "After 5 minutes"},
                                {"15", "After 15 minutes"},
                                {"30", "After 30 minutes"}};

constexpr Option ScrollDirections[] = {{"natural", "Natural"}, {"traditional", "Traditional"}};
constexpr Option PointerSpeeds[] = {
    {"50", "Slowest"}, {"75", "Slow"}, {"100", "Normal"}, {"150", "Fast"}, {"200", "Fastest"}};

constexpr Row MouseRows[] = {
    {"scroll",
     "Scrolling direction",
     "Natural moves the content with the fingers",
     Control::Choice,
     "mouse.scroll",
     ScrollDirections,
     {}},
    {"speed",
     "Pointer speed",
     "For the touchpad and mice",
     Control::Choice,
     "mouse.speed",
     PointerSpeeds,
     {}},
};

constexpr Option KeyboardLayouts[] = {{"us", "US"}, {"gb", "UK"}, {"hu", "Hungarian"}};
constexpr Option RepeatDelays[] = {
    {"250", "Short"}, {"500", "Normal"}, {"800", "Long"}, {"1200", "Longest"}};
constexpr Option RepeatRates[] = {
    {"10", "Slow"}, {"25", "Normal"}, {"40", "Fast"}, {"60", "Fastest"}};

constexpr Row KeyboardRows[] = {
    {"layout",
     "Layout",
     "What the keys type; a password is typed on it too",
     Control::Choice,
     "keyboard.layout",
     KeyboardLayouts,
     {}},
    {"delay",
     "Delay until repeat",
     "How long a key is held before it repeats",
     Control::Choice,
     "keyboard.repeat_delay",
     RepeatDelays,
     {}},
    {"rate",
     "Key repeat",
     "How fast a held key repeats",
     Control::Choice,
     "keyboard.repeat_rate",
     RepeatRates,
     {}},
};

constexpr Option ScreenshotFolders[] = {{"screenshots", "Screenshots"},
                                        {"pictures", "Pictures"},
                                        {"documents", "Documents"},
                                        {"home", "Home"}};

// A row without a key the shell answers is listed disabled, not left out (I20).
constexpr Row DesktopRows[] = {
    {"wallpaper",
     "Wallpaper",
     "The picture behind the windows",
     Control::Choice,
     "wallpaper",
     Wallpapers,
     {}},
    {"screenshots",
     "Screenshots",
     "Where screenshots are saved",
     Control::Choice,
     "screenshot.folder",
     ScreenshotFolders,
     {}},
    {"icons", "Icons", "Show the desktop's icons", Control::Switch, {}, {}, NotAvailableYet},
    {"rootmenu",
     "Menu on click",
     "Open a menu on the desktop",
     Control::Switch,
     {},
     {},
     NotAvailableYet},
};

constexpr Row DockRows[] = {
    {"position",
     "Position",
     "Which edge of the screen",
     Control::Choice,
     "dock.position",
     DockPositions,
     {}},
    {"size", "Size", "How large the icons are", Control::Choice, "dock.size", DockSizes, {}},
    {"hide",
     "Hide automatically",
     "Show the dock at the screen's edge",
     Control::Switch,
     {},
     {},
     NotAvailableYet},
};

constexpr Row MenuBarRows[] = {
    {"workspaces",
     "Workspaces",
     "Show the workspace pills",
     Control::Switch,
     {},
     {},
     NotAvailableYet},
    {"notices",
     "Notifications",
     "Show the notification bell",
     Control::Switch,
     {},
     {},
     NotAvailableYet},
    {"clock", "Clock", "Show the time", Control::Switch, {}, {}, NotAvailableYet},
};

constexpr Row WorkspaceRows[] = {
    {"count",
     "Workspaces",
     "How many desks there are",
     Control::Choice,
     "workspaces.count",
     WorkspaceCounts,
     {}},
    {"snap", "Snap windows", "Fit a window to an edge", Control::Switch, {}, {}, NotAvailableYet},
    {"wrap",
     "Wrap around",
     "Go from the last desk to the first",
     Control::Switch,
     {},
     {},
     NotAvailableYet},
};

constexpr Row NotifyRows[] = {
    {"dnd", "Do Not Disturb", "No banners appear", Control::Switch, "notify.dnd", {}, {}},
    {"seconds",
     "Banner time",
     "How long a banner stays",
     Control::Choice,
     "notify.seconds",
     BannerTimes,
     {}},
    {"lock",
     "Show on the lock screen",
     "Banners while locked",
     Control::Switch,
     {},
     {},
     NotAvailableYet},
    {"idle",
     "Lock when idle",
     "After no key, press or movement",
     Control::Choice,
     "lock.idle",
     LockTimes,
     {}},
};

constexpr Row DateTimeRows[] = {
    {"clock24",
     "24-hour clock",
     "Show the time as 00:00 to 23:59",
     Control::Switch,
     {},
     {},
     NotAvailableYet},
};

constexpr std::string_view NoSound = "FeatherOS has no sound driver";
constexpr std::string_view NoPower = "FeatherOS has no battery or sleep support";

constexpr std::string_view NoDiskChanges = "Mounting and ejecting are not available yet";
constexpr std::string_view NoZoneChanges = "Change the zone with sudo timezone NAME in Terminal";
constexpr std::string_view NoNetworkChanges = "Changing the addresses is not available yet";

constexpr Pane Table[] = {
    {"appearance", "Appearance", Group::Personal, AppearanceRows, {}},
    {"desktop", "Desktop", Group::Personal, DesktopRows, {}},
    {"dockset", "Dock", Group::Personal, DockRows, {}},
    {"menubar", "Menu Bar", Group::Personal, MenuBarRows, {}},
    {"workspaces", "Workspaces", Group::Personal, WorkspaceRows, {}},
    {"notify", "Notifications", Group::Personal, NotifyRows, {}},
    {"display", "Display", Group::Hardware, {}, "Set when the computer starts", Info::Display},
    {"keyboard", "Keyboard", Group::Hardware, KeyboardRows, {}},
    {"mouse", "Mouse", Group::Hardware, MouseRows, {}},
    {"sound", "Sound", Group::Hardware, {}, NoSound},
    {"power", "Power", Group::Hardware, {}, NoPower},
    {"disks", "Disks", Group::Hardware, {}, NoDiskChanges, Info::Disks},
    {"network", "Network", Group::Network, {}, NoNetworkChanges, Info::Network},
    {"sharing", "Sharing", Group::Network, {}, NotAvailableYet},
    {"users", "Users", Group::System, {}, NotAvailableYet},
    {"datetime", "Date & Time", Group::System, DateTimeRows, NoZoneChanges, Info::DateTime},
    {"services", "Services", Group::System, {}, NotAvailableYet},
    {"about", "About", Group::System, {}, {}, Info::About},
};

} // namespace

std::span<const Pane> Panes()
{
    return Table;
}

const Pane* FindPane(std::string_view id)
{
    for (const Pane& pane : Table)
    {
        if (pane.id == id)
        {
            return &pane;
        }
    }
    return nullptr;
}

std::string_view GroupName(Group group)
{
    constexpr std::string_view Names[GroupCount] = {"Personal", "Hardware", "Network", "System"};
    return Names[static_cast<size_t>(group)];
}

} // namespace FeatherOS::Desktop::SettingsPanes

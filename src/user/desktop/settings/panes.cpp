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

constexpr Option PowerButtonActions[] = {
    {"ask", "Ask"}, {"shutdown", "Shut down"}, {"nothing", "Do nothing"}};
constexpr Option ScreenOffTimes[] = {{"off", "Never"},
                                     {"5", "After 5 minutes"},
                                     {"10", "After 10 minutes"},
                                     {"15", "After 15 minutes"}};

constexpr Option ScrollDirections[] = {{"natural", "Natural"}, {"traditional", "Traditional"}};
constexpr Option PointerSpeeds[] = {
    {"50", "Slowest"}, {"75", "Slow"}, {"100", "Normal"}, {"150", "Fast"}, {"200", "Fastest"}};

constexpr Option PrimaryButtons[] = {{"left", "Left"}, {"right", "Right"}};
constexpr Option PointerSizes[] = {{"24", "Normal"}, {"32", "Large"}, {"48", "Largest"}};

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
    {"primary",
     "Primary button",
     "Choose Right for the left hand",
     Control::Choice,
     "mouse.primary",
     PrimaryButtons,
     {}},
    {"size",
     "Pointer size",
     "How large the pointer is drawn",
     Control::Choice,
     "mouse.size",
     PointerSizes,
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
     "dock.autohide",
     {},
     {}},
};

constexpr Row MenuBarRows[] = {
    {"workspaces",
     "Workspaces",
     "Show the workspace pills",
     Control::Switch,
     "bar.workspaces",
     {},
     {}},
    {"notices",
     "Notifications",
     "Show the notification bell",
     Control::Switch,
     "bar.notifications",
     {},
     {}},
    {"clock", "Clock", "Show the time", Control::Switch, "bar.clock", {}, {}},
    {"clock24",
     "24-hour clock",
     "Show 13:00 rather than 1:00 PM",
     Control::Switch,
     "clock.24h",
     {},
     {}},
    {"bar_battery",
     "Battery",
     "Show the charge in the menu bar",
     Control::Switch,
     "bar.battery",
     {},
     {}},
    {"bar_battery_percent",
     "Battery percentage",
     "Show the percentage beside the battery icon",
     Control::Switch,
     "bar.battery_percent",
     {},
     {}},
    {"bar_sound", "Sound", "Show the volume in the menu bar", Control::Switch, "bar.sound", {}, {}},
    {"bar_cpu",
     "CPU",
     "Show the processor load in the menu bar",
     Control::Switch,
     "bar.cpu",
     {},
     {}},
    {"bar_network",
     "Network",
     "Show the network in the menu bar",
     Control::Switch,
     "bar.network",
     {},
     {}},
};

constexpr Row WorkspaceRows[] = {
    {"count",
     "Workspaces",
     "How many desks there are",
     Control::Choice,
     "workspaces.count",
     WorkspaceCounts,
     {}},
    {"snap", "Snap windows", "Fit a window dragged to an edge", Control::Switch, "wm.snap", {}, {}},
    {"wrap",
     "Wrap around",
     "Go from the last desk to the first",
     Control::Switch,
     "workspaces.wrap",
     {},
     {}},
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

constexpr Row PowerRows[] = {
    {"button",
     "When the power button is pressed",
     "What the desktop does",
     Control::Choice,
     "power.button",
     PowerButtonActions,
     {}},
    {"screenoff",
     "Turn off the screen when idle",
     "After no key, press or movement",
     Control::Choice,
     "power.screen_off",
     ScreenOffTimes,
     {}},
};

constexpr std::string_view NoPower = "FeatherOS has no battery or sleep support";

constexpr std::string_view NoDiskChanges = "Mounting is not available yet";
constexpr std::string_view NoNetworkChanges = "A fixed address is not available yet";
constexpr std::string_view PrivacySentence =
    "A folder or access added applies when the app next starts. Taking one away ends the app.";
constexpr std::string_view NoServiceChanges =
    "A switch starts or stops a service and sets whether it starts with the computer. "
    "Needs an administrator's password.";

// "testsound" is the Settings program's own: it plays a tone and needs no administrator.
constexpr Row SoundRows[] = {
    {"volume", "Volume", "The loudness of everything", Control::Slider, "sound.volume", {}, {}},
    {"muted", "Mute", "No sound until turned off", Control::Switch, "sound.muted", {}, {}},
    {"test", "Test sound", "Plays a short tone", Control::Action, {}, {}, {}, "testsound"},
};

constexpr Row NetworkRows[] = {
    {"dhcp",
     "DHCP",
     "Gets the address and the gateway from the network. Needs an administrator's password.",
     Control::Switch,
     {},
     {},
     {},
     "dhcp"},
    {"dns",
     "DNS server",
     "Empty uses the server DHCP gave. Needs an administrator's password.",
     Control::Entry,
     {},
     {},
     {},
     "dns"},
};

constexpr Row SharingRows[] = {
    {"httpd",
     "Web server",
     "Serves /srv/www on port 80. Needs an administrator's password.",
     Control::Switch,
     {},
     {},
     {},
     "httpd"},
    {"remote", "Remote shell", "Log in from another computer", Control::Switch, {}, {}, "Planned"},
};

constexpr Row UsersRows[] = {
    {"password",
     "Change Password",
     "Asks for your current password.",
     Control::Action,
     {},
     {},
     {},
     "password"},
    {"autologin",
     "Automatic login",
     "Logs you in without the login screen, from the next start. Needs an administrator's "
     "password.",
     Control::Switch,
     {},
     {},
     {},
     "autologin"},
    {"adduser", "Add a user", {}, Control::Action, {}, {}, "Use sudo useradd in Terminal"},
};

constexpr Row DateTimeRows[] = {
    {"ntp",
     "Set automatically",
     "Asks pool.ntp.org every hour. Needs an administrator's password.",
     Control::Switch,
     {},
     {},
     {},
     "ntp"},
    {"timezone",
     "Change the time zone",
     "Search by city or region. Needs an administrator's password.",
     Control::Zone,
     {},
     {},
     {},
     "timezone"},
};

constexpr Option InterfaceScaleOptions[] = {
    {"100", "100%"}, {"125", "125%"}, {"150", "150%"}, {"200", "200%"}};

constexpr Row DisplayScaleRows[] = {
    {"scale",
     "Change the interface scale",
     "Used after a restart. Needs an administrator's password.",
     Control::Choice,
     {},
     InterfaceScaleOptions,
     {},
     "scale"},
    {"resolution",
     "Resolution",
     "Applies at once; goes back after 15 seconds unless you keep it.",
     Control::Mode,
     {},
     {},
     {},
     "resolution"},
};

constexpr Pane Table[] = {
    {"appearance",
     "Appearance",
     Group::Personal,
     AppearanceRows,
     {},
     Info::None,
     UI::GlyphId::Palette},
    {"desktop", "Desktop", Group::Personal, DesktopRows, {}, Info::None, UI::GlyphId::Wall},
    {"dockset", "Dock", Group::Personal, DockRows, {}, Info::None, UI::GlyphId::Dock},
    {"menubar", "Menu Bar", Group::Personal, MenuBarRows, {}, Info::None, UI::GlyphId::Barx},
    {"workspaces", "Workspaces", Group::Personal, WorkspaceRows, {}, Info::None, UI::GlyphId::Grid},
    {"notify", "Notifications", Group::Personal, NotifyRows, {}, Info::None, UI::GlyphId::Bell},
    {"display", "Display", Group::Hardware, DisplayScaleRows, "Set when the computer starts",
     Info::Display, UI::GlyphId::Monitor},
    {"keyboard", "Keyboard", Group::Hardware, KeyboardRows, {}, Info::None, UI::GlyphId::Key},
    {"mouse", "Mouse", Group::Hardware, MouseRows, {}, Info::None, UI::GlyphId::Mouse},
    {"sound", "Sound", Group::Hardware, SoundRows, {}, Info::Sound, UI::GlyphId::Sound},
    {"power", "Power", Group::Hardware, PowerRows, NoPower, Info::None, UI::GlyphId::Batt},
    {"disks", "Disks", Group::Hardware, {}, NoDiskChanges, Info::Disks, UI::GlyphId::Disk},
    {"network", "Network", Group::Network, NetworkRows, NoNetworkChanges, Info::Network,
     UI::GlyphId::Net},
    {"sharing", "Sharing", Group::Network, SharingRows, {}, Info::None, UI::GlyphId::Share},
    {"users", "Users", Group::System, UsersRows, {}, Info::Users, UI::GlyphId::User},
    {"privacy", "Privacy", Group::System, {}, PrivacySentence, Info::Privacy, UI::GlyphId::Lock},
    {"datetime",
     "Date & Time",
     Group::System,
     DateTimeRows,
     {},
     Info::DateTime,
     UI::GlyphId::Clock},
    {"services",
     "Services",
     Group::System,
     {},
     NoServiceChanges,
     Info::Services,
     UI::GlyphId::Gear},
    {"about", "About", Group::System, {}, {}, Info::About, UI::GlyphId::Info},
};

} // namespace

uint32_t TileColor(Group group)
{
    switch (group)
    {
    case Group::Personal:
        return 0x3D78B0;
    case Group::Hardware:
        return 0x555D68;
    case Group::Network:
        return 0x3A7D5C;
    case Group::System:
        return 0xA86A3C;
    }
    return 0x555D68;
}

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

bool UsesDropdown(const Row& row)
{
    if (row.options.size() > MaximumSegments)
    {
        return true;
    }
    for (const Option& option : row.options)
    {
        if (option.label.size() > MaximumSegmentChars)
        {
            return true;
        }
    }
    return false;
}

std::string_view GroupName(Group group)
{
    constexpr std::string_view Names[GroupCount] = {"Personal", "Hardware", "Network", "System"};
    return Names[static_cast<size_t>(group)];
}

} // namespace FeatherOS::Desktop::SettingsPanes

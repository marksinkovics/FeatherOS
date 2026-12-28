#ifndef FEATHEROS_USER_DESKTOP_SHELL_SHELL_APP_H
#define FEATHEROS_USER_DESKTOP_SHELL_SHELL_APP_H

#include "user/desktop/client/connection.h"
#include "user/desktop/client/shell.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_client.h"
#include "user/desktop/shell/capture_overlay.h"
#include "user/desktop/shell/bar_controller.h"
#include "user/desktop/shell/bar_model.h"
#include "user/desktop/shell/bar_view.h"
#include "user/desktop/shell/commands.h"
#include "user/desktop/shell/customize.h"
#include "user/desktop/shell/dialogs.h"
#include "user/desktop/shell/dock_model.h"
#include "user/desktop/shell/dock_view.h"
#include "user/desktop/shell/icons_view.h"
#include "user/desktop/shell/disk_watch.h"
#include "user/desktop/shell/notices.h"
#include "user/desktop/shell/feather_popover.h"
#include "user/desktop/shell/popover.h"
#include "user/desktop/shell/quill_view.h"
#include "user/desktop/shell/settings.h"
#include "user/desktop/shell/toast_layer.h"
#include "user/desktop/shell/trash_state.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/application.h"

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Shell
{

// What the shell asks of `desktop`, for a test to answer in its place.
class DesktopRequests
{
public:
    virtual ~DesktopRequests() = default;
    virtual Session::AskError Launch(const char* app_id, const Session::LaunchWith& with,
                                     Session::Answer* answer) = 0;
    virtual Session::AskError EndSession(uint32_t kind, Session::Answer* answer) = 0;

protected:
    DesktopRequests() = default;
    DesktopRequests(const DesktopRequests&) = default;
    DesktopRequests& operator=(const DesktopRequests&) = default;
};

struct ShellOptions
{
    // One line per state change on standard output (M42 plan, A1f).
    bool log = false;
    // The dock at the bottom (M42 1.7): a layer that reserves the bottom of the work area.
    bool dock = false;
    // The desk's icons and its right-click menu (M42 1.13), unless the settings turn them off.
    bool icons = false;
    // The folder of .app files the dock names its items from. `pinned` and `dock_size` are the
    // defaults of `dock.items` and `dock.size`: the settings file wins.
    std::string apps = "/system/apps";
    std::vector<std::string> pinned;
    int32_t dock_size = DockSizeDefault;
    // The default of `dock.position`.
    DockPosition dock_position = DockPosition::Bottom;
    // The default of `dock.autohide`.
    bool dock_autohide = false;
    // The settings file (M42 1.12); empty is $HOME/.config/desktop.conf, and with no $HOME none is
    // read or written.
    std::string settings_path;
    // The CPU and network items' sources; unset, the items show nothing known.
    std::function<bool(CpuSample*)> read_cpu;
    std::function<NetworkState()> read_network;
    std::function<BatteryState()> read_battery;
    // The sound card's master; unset, there is none.
    std::function<SoundState()> read_sound;
    std::function<bool(uint32_t volume, bool muted)> write_sound;
    // The status the bar shows, fixed so that a picture can be reproduced: the clock's time
    // ("YYYY-MM-DD HH:MM", UTC; empty for the system's), the CPU load in percent (-1 for the
    // system's), the network's address. The bar has no CPU or network item (M42 scope).
    std::string clock;
    int cpu = -1;
    std::string net;
    // A fixed battery for a picture (`--battery`), read through ParseBatteryFixed.
    std::optional<BatteryState> battery;
    // A test hook: a press on the bar ends the shell as a crash does.
    bool die_on_press = false;
    // A test hook: Super+F9 stops the shell (a hang), Super+F10 kills the compositor, Super+F11
    // kills the shell.
    bool test_keys = false;
    // For host tests: with no `desktop` requests go to the session's socket, and an empty
    // `disk_stats` reads no disk statistics.
    DesktopRequests* desktop = nullptr;
    std::string disk_stats = "/proc/fsstat";
    std::string mounts = "/proc/mounts";
    // Where init's crash helper leaves the name of the report it saved; empty reads none.
    std::string crash_saved = "/tmp/crash-saved";
};

// The ids of the keys the shell registers (M42 1.4).
constexpr uint32_t ShortcutQuitApp = 1;
constexpr uint32_t ShortcutHideApp = 2;
constexpr uint32_t ShortcutFocusDock = 3;
constexpr uint32_t DockHideDelayMs = 400;
// M42 1.7: how often the CPU item samples, and the network item reads, closed and with its popover.
constexpr uint32_t CpuPollMilliseconds = 1200;
constexpr uint32_t NetworkPollMilliseconds = 60000;
constexpr uint32_t BatteryPollMilliseconds = 3000;
constexpr uint32_t NetworkOpenMilliseconds = 5000;
constexpr uint32_t ShortcutFocusBar = 4;
constexpr uint32_t ShortcutFeather = 5;
constexpr uint32_t ShortcutForceQuit = 6;
constexpr uint32_t ShortcutQuill = 7;
constexpr uint32_t ShortcutSettings = 8;
constexpr uint32_t ShortcutScreenshot = 9;
constexpr uint32_t ShortcutSelection = 10;
constexpr uint32_t ShortcutTestHang = 100;
constexpr uint32_t ShortcutTestKillCompositor = 101;
constexpr uint32_t ShortcutTestDie = 102;

// The desktop's shell as a process (M42 1.5, 1.7): a client with the Shell role that attaches,
// keeps a layer for the bar (A2a) and, with ShellOptions::dock, the dock's (A3b),
// and says what the compositor tells it.
class ShellApp final : public ShellListener, private DockActions, private Actions
{
public:
    ShellApp(UI::Application& application, Connection& connection, const ShellOptions& options);

    // Attaches and opens the layers; false when one cannot be made.
    bool Start();

    void OnShellState(const Wire::ShellState& state) override;
    void OnShellWindow(uint32_t window, const Wire::ShellWindow& body) override;
    void OnShellWindowGone(uint32_t window) override;
    void OnShellApp(uint32_t app, const Wire::ShellApp& body) override;
    void OnShellAppGone(uint32_t app) override;
    void OnShellHint(uint32_t kind, uint32_t value) override;
    void OnAppMenuBegin(uint32_t app, const Wire::MenuBegin& body) override;
    void OnAppMenuItem(uint32_t app, const Wire::MenuItem& body) override;
    void OnAppMenuEnd(uint32_t app, const Wire::MenuEnd& body) override;
    void OnAppMenuState(uint32_t app, const Wire::MenuState& body) override;
    void OnNotification(uint32_t app, const Wire::Notify& body) override;
    void OnAppSetting(uint32_t app, const Wire::SettingSet& body) override;
    void OnShortcut(uint32_t id, uint32_t time_ms) override;
    void OnBackgroundPress(const Wire::BackgroundPress& body) override;

private:
    bool OpenBar();
    // The interface scale of the output, fixed for the compositor's run.
    int32_t Scale() const;
    void RefreshBar();
    void LogBar();
    void ClockDue();
    void ArmClock();
    void ArmPower();
    void PowerDue();
    // Runs the CPU and network timers while their items are on the bar.
    void ArmStatus();
    void SampleCpu();
    void ReadBattery();
    void ReadNetwork();
    void ToggleNetwork();
    void ApplySound();
    void ReadSound();
    void ToggleVolume();
    void ChangeSound(uint32_t volume, bool muted);
    // Sets the look by the clock when the mode is auto; true when it moved.
    bool SyncAutoMode();
    void SetLocked(bool locked);
    void LoadSettings();
    void SettingsChanged();
    void ApplyAskedSettings(const Settings& before);
    DockPosition DockPlace() const;
    Wire::SetLayer DockPlacement(UI::Size buffer) const;
    void PlaceDock();
    void ApplyAutoHide();
    void RevealDock();
    void ArmDockHide();
    void CancelDockHide();
    // The longest side of the dock's box on this screen, from the position.
    int32_t DockRoom() const;
    void ScheduleSave();
    void SaveDue();
    void PostOwn(const std::string& text);
    void NoticesChanged();
    void NoticesDue();
    void ActOnNotice(uint64_t serial);
    void PostQuit(const Wire::ShellApp& app);
    void ReadDisk();
    void ShowDetails(uint64_t serial);
    std::string SavedCrashReport() const;
    void WatchDisk();
    void UnwatchDisk();
    void ToggleNotices();
    void ToggleCalendar();
    bool OpenFeather();
    void RunFeatherSide(size_t index);
    void NoteFeatherRecent(std::string_view id);
    // Seconds since 1970 of the bar's clock: the fixed one, else the system's.
    int64_t ClockSeconds() const;
    void SetDnd(bool on);
    bool OpenDock();
    void RefreshDock();
    void OpenIcons();
    void CloseIcons();
    void ShowRootMenu(UI::Point at);
    void OpenDeskIcon(DeskIcon icon);
    void RunRootAction(RootAction action);
    void LogDock();
    void ShowWorkspaceMenu(size_t item);
    void ShowDockMenu(size_t item, UI::Point at, bool keyboard);
    void FocusDock();
    void LeaveDock();
    void FocusDesk();
    void LeaveDesk();
    void ChooseBarRow(const BarRow& row);
    // The rows that ask first, About, Force Quit… and the rest of the Feather menu land here.
    UI::Window* OpenDialogLayer();
    void EndSession(uint32_t kind);
    void RunBarCommand(const BarRow& row);
    void Say(const char* format, ...) __attribute__((format(printf, 2, 3)));
    void ToggleQuill();
    void KillCompositor();
    void OpenQuill();
    void RefreshQuill();
    void RunQuillItem(const Item& item, bool alternate);
    CommandContext Context() const;
    uint32_t TargetWindow() const;
    void ApplyLook();
    void ApplyBarItems();
    void BarItemsChanged();
    void EndCustomize();
    std::vector<EditApp> EditApps() const;
    void RefreshEditBar();
    void ReadTrash();
    void DropOnDock(size_t item, const UI::DropData& data);
    void DropOnTrash(const UI::DropData& data);
    void DropOnHome(const UI::DropData& data);
    void PollTrash();
    void PollZone();
    void RunTrashEmpty();
    void TrashChildDue();
    void NoteRecent(std::string_view id);
    // The note is the Shell role's: for Settings the pane to open.
    void LaunchWithNote(std::string_view id, std::string_view note);
    void LaunchWithRequest(std::string_view id, const Session::LaunchWith& with);
    // The viewer opens the file; Files shows its folder when it is gone or not a regular file.
    void ShowScreenshot(const std::string& path);
    // `selection` is the note without its place: `screen`, `rect ...` or `window ...`.
    void TakeScreenshot(std::string selection);

    void Launch(std::string_view id) override;
    void Activate(uint32_t window) override;
    void Minimize(uint32_t window) override;
    void OpenWindow(uint32_t app) override;
    void Quit(uint32_t app) override;
    void ForceQuit(uint32_t app) override;
    void HideApp(uint32_t app) override;
    void PinsChanged(const std::vector<std::string>& pinned) override;
    void Notify(const std::string& text) override;
    void OpenTrash() override;
    void EmptyTrash() override;
    void SnapFocused(Snap snap) override;
    void MinimizeFocused() override;
    void CloseFocused() override;
    void MoveFocusedToWorkspace(uint32_t workspace) override;
    void GoToWorkspace(uint32_t workspace) override;
    void RemoveWorkspace(uint32_t workspace);
    void ShowDesktop() override;
    void SetThemeFamily(uint32_t family) override;
    void SetThemeMode(ThemeMode mode) override;
    void OpenOverview() override;
    void SwitchWindow() override;
    void SetWindowButtonsLeft(bool left) override;
    void SetMotion(bool on) override;
    void CustomizePanels() override;
    void ShowShortcuts() override;
    void ShowAbout() override;
    void LockScreen() override;
    void Sleep() override;
    void LogOut() override;
    void Restart() override;
    void ShutDown() override;

    // The toolkit's clock, which the notice, saver and dock times share with the timers.
    int64_t Now();

    UI::Application& m_application;
    Connection& m_connection;
    ShellOptions m_options;

    ShellMirror m_mirror;
    Session::Registry m_registry;
    DockModel m_dock;
    Settings m_settings;
    // Where the last screenshot launch saves; none before the first.
    std::optional<Screenshot::Folder> m_screenshot_folder;
    // What the Settings clients were last told: the next change of the shell's own is the
    // difference.
    Settings m_announced;
    std::unique_ptr<SettingsFile> m_settings_file;
    std::unique_ptr<SettingsSaver> m_saver;
    NoticeModel m_notices;
    ToastLayer m_toasts;
    NoticePopover m_popover;
    ClockPopover m_calendar;
    NetworkPopover m_network;
    VolumePopover m_volume;
    NetworkState m_network_state;
    CpuSample m_cpu_sample;
    uint32_t m_cpu_timer = 0;
    uint32_t m_battery_timer = 0;
    uint32_t m_network_timer = 0;
    uint32_t m_network_interval = 0;
    EditBar m_edit;
    bool m_editing = false;
    FeatherPopover m_feather;
    std::vector<BarRow> m_feather_rows;
    uint32_t m_notice_timer = 0;
    QuitHistory m_quits;
    // Of the app whose quit hint comes next.
    uint32_t m_end_status = 0;
    // Notices of an app that crashed; Details then names the saved crash report, if any.
    std::vector<uint64_t> m_crash_notices;
    // The Session::End kind asked for last, for the words of a cancelled one.
    uint32_t m_end_asked = 0;
    DiskWatch m_disk;
    uint32_t m_disk_timer = 0;
    uint32_t m_clock_timer = 0;
    uint32_t m_power_timer = 0;
    unsigned long m_power_presses = 0;
    bool m_locked = false;
    UI::Window* m_bar_window = nullptr;
    BarModel m_bar;
    BarView* m_bar_view = nullptr;
    UI::LayerHost* m_bar_host = nullptr;
    BarController m_menus;
    ShellDialogs m_dialogs;
    std::string m_bar_log;
    int64_t m_fixed_clock = -1; // seconds since 1970, or -1 for the system's clock
    uint32_t m_save_timer = 0;
    UI::Window* m_dock_window = nullptr;
    UI::LayerHost* m_dock_host = nullptr;
    DockView* m_dock_view = nullptr;
    std::vector<DockIconRect> m_icons;
    UI::Size m_dock_buffer{0, 0};
    bool m_dock_inside = false;
    bool m_dock_tucked = false; // the layer is placed as the strip at the edge
    uint32_t m_dock_hide_timer = 0;
    DockPosition m_dock_placed = DockPosition::Bottom;
    std::string m_dock_log;
    UI::Window* m_icons_window = nullptr;
    DeskIconsView* m_icons_view = nullptr;
    UI::LayerHost* m_icons_host = nullptr;
    QuillPanel m_quill;
    CaptureOverlay m_capture;
    std::vector<Command> m_quill_commands;
    std::vector<std::string> m_recent;
    uint32_t m_quill_window = 0;
    bool m_quill_running = false;
    TrashContents m_trash = TrashContents::Unknown;
    int m_trash_child = 0;
    uint32_t m_trash_timer = 0;
};

} // namespace FeatherOS::Desktop::Shell

#endif

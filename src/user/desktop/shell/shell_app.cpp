#include "user/ui/scale.h"
#include "user/apps/files/host_files.h"
#include "user/ui/error_text.h"
#include "user/desktop/shell/shell_app.h"

#include "libc/fsstat_table.h"
#include "user/desktop/session/directory_source.h"
#include "user/desktop/session/session_client.h"
#include "user/desktop/shell/bar_menus.h"
#include "user/desktop/shell/drops.h"
#include "user/desktop/shell/feather_model.h"
#include "user/desktop/shell/quill_state.h"
#include "user/desktop/shell/status.h"
#include "user/desktop/trash/system_files.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/power_button.h"
#include "user/process_table.h"
#include "user/text/foreign.h"
#include "user/ui/layer_host.h"
#include "user/ui/menu.h"

#include <fcntl.h>
#include <stdarg.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <limits.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

constexpr uint32_t ScreenshotDelayMs = 20;

// Text of another process on a line that a test splits at its newlines.
std::string Plain(const char* text)
{
    std::string result(text);
    for (char& byte : result)
    {
        if (static_cast<unsigned char>(byte) < 0x20 || byte == 0x7F)
        {
            byte = '?';
        }
    }
    return result;
}

int64_t SystemMilliseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_REALTIME, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

PopupSide TipSide(DockPosition position)
{
    return position == DockPosition::Left    ? PopupSide::Right
           : position == DockPosition::Right ? PopupSide::Left
                                             : PopupSide::Above;
}

} // namespace

ShellApp::ShellApp(UI::Application& application, Connection& connection,
                   const ShellOptions& options)
    : m_application(application), m_connection(connection), m_options(options),
      m_toasts({[this](const Wire::SetLayer& placement, UI::Size size)
                { return m_application.OpenLayer(placement, size); },
                [this](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
                {
                    UI::LayerHost* host = m_application.LayerOf(window);
                    return host != nullptr && host->Resize(size, placement);
                },
                [this](UI::Window* window) { m_application.Close(window); },
                [this](uint64_t serial)
                {
                    const auto& toasts = m_notices.Toasts();
                    for (size_t index = 0; index < toasts.size(); ++index)
                    {
                        if (toasts[index].serial == serial)
                        {
                            m_notices.DismissToast(index);
                            break;
                        }
                    }
                    NoticesChanged();
                },
                [this](uint64_t serial)
                {
                    const auto& toasts = m_notices.Toasts();
                    for (size_t index = 0; index < toasts.size(); ++index)
                    {
                        if (toasts[index].serial != serial)
                        {
                            continue;
                        }
                        const NoticePress press = m_notices.Press(index, Now());
                        if (press.handled)
                        {
                            Say("toast pressed app %u id %u", press.app, press.id);
                            if (press.activate)
                            {
                                m_connection.ShellAct(Wire::ActionNotifyActivated, 0, press.app,
                                                      press.id);
                            }
                            NoticesChanged();
                        }
                        break;
                    }
                },
                [this](uint64_t serial) { ActOnNotice(serial); },
                [this](uint64_t serial) { ShowDetails(serial); }}),
      m_popover({[this](const Wire::SetLayer& placement, UI::Size size)
                 { return m_application.OpenLayer(placement, size); },
                 [this](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
                 {
                     UI::LayerHost* host = m_application.LayerOf(window);
                     return host != nullptr && host->Resize(size, placement);
                 },
                 [this](UI::Window* window) { m_application.Close(window); },
                 [this](uint64_t serial)
                 {
                     m_notices.Remove(serial);
                     NoticesChanged();
                 },
                 [this]
                 {
                     m_notices.Clear();
                     NoticesChanged();
                 },
                 [this](bool on) { SetDnd(on); }, [this] { Say("notices popover closed"); },
                 [this](uint64_t serial) { ActOnNotice(serial); },
                 [this](uint64_t serial) { ShowDetails(serial); }}),
      m_calendar({[this](const Wire::SetLayer& placement, UI::Size size)
                  { return m_application.OpenLayer(placement, size); },
                  [this](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
                  {
                      UI::LayerHost* host = m_application.LayerOf(window);
                      return host != nullptr && host->Resize(size, placement);
                  },
                  [this](UI::Window* window) { m_application.Close(window); },
                  [this] { Say("calendar popover closed"); }}),
      m_network({[this](const Wire::SetLayer& placement, UI::Size size)
                 { return m_application.OpenLayer(placement, size); },
                 [this](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
                 {
                     UI::LayerHost* host = m_application.LayerOf(window);
                     return host != nullptr && host->Resize(size, placement);
                 },
                 [this](UI::Window* window) { m_application.Close(window); },
                 [this]
                 {
                     Say("network popover closed");
                     ArmStatus();
                 },
                 [this]
                 {
                     m_network.Close();
                     LaunchWithNote("settings", "network");
                 }}),
      m_volume({[this](const Wire::SetLayer& placement, UI::Size size)
                { return m_application.OpenLayer(placement, size); }, [this](UI::Window* window)
                { m_application.Close(window); }, [this] { Say("sound popover closed"); },
                [this]
                {
                    m_volume.Close();
                    LaunchWithNote("settings", "sound");
                },
                [this](uint32_t volume, bool muted) { ChangeSound(volume, muted); }}),
      m_edit({[this](const Wire::SetLayer& placement, UI::Size size)
              { return m_application.OpenLayer(placement, size); },
              [this](UI::Window* window, const Wire::SetLayer& placement, UI::Size size)
              {
                  UI::LayerHost* host = m_application.LayerOf(window);
                  return host != nullptr && host->Resize(size, placement);
              },
              [this](UI::Window* window) { m_application.Close(window); },
              [this] { EndCustomize(); },
              [this](BarItemKind kind)
              {
                  std::vector<BarItemKind> status = m_bar.Status();
                  status.push_back(kind);
                  m_bar.SetStatus(status);
                  BarItemsChanged();
              },
              [this](const std::string& id)
              {
                  m_dock.Pin(id, *this);
                  RefreshEditBar();
              }}),
      m_feather({[this](const Wire::SetLayer& placement, UI::Size size)
                 { return m_application.OpenLayer(placement, size); }, [this](UI::Window* window)
                 { m_application.Close(window); }, [this](size_t index) { RunFeatherSide(index); },
                 [this](const FeatherEntry& entry)
                 {
                     Say("feather chose %s %s", entry.pane ? "pane" : "app",
                         Plain(entry.id.c_str()).c_str());
                     if (entry.pane)
                     {
                         LaunchWithNote("settings", entry.id);
                     }
                     else
                     {
                         Launch(entry.id);
                     }
                 },
                 [this]
                 {
                     Say("feather popover closed");
                     m_menus.FeatherClosed();
                 },
                 [this](const std::string& line) { Say("%s", Plain(line.c_str()).c_str()); },
                 [this](bool right) { m_menus.Edge(right); }}),
      m_menus(m_bar, {[this](const BarRow& row) { ChooseBarRow(row); },
                      [this](bool on)
                      {
                          if (on)
                          {
                              LeaveDock();
                              LeaveDesk();
                          }
                          if (m_bar_host != nullptr)
                          {
                              m_bar_host->SetShellFocus(on);
                          }
                      },
                      [this](const std::string& line) { Say("%s", line.c_str()); },
                      [this] { return OpenFeather(); }, [this] { m_feather.Close(); }}),
      m_dialogs(m_mirror, m_registry,
                {[this] { return OpenDialogLayer(); }, [this](UI::Window* window)
                 { m_application.Close(window); }, [this](uint32_t kind) { EndSession(kind); },
                 [this](uint32_t app) { ForceQuit(app); }, [this] { RunTrashEmpty(); },
                 [this](const std::string& line) { Say("%s", line.c_str()); }}),
      m_quill({[this](const Wire::SetLayer& placement, UI::Size size)
               { return m_application.OpenLayer(placement, size); }, [this](UI::Window* window)
               { m_application.Close(window); }, [this](const Item& item, bool alternate)
               { RunQuillItem(item, alternate); }, [this] { m_quill_window = 0; },
               [this](const std::string& line) { Say("%s", line.c_str()); }}),
      m_capture(m_mirror.windows,
                {[this] { return OpenDialogLayer(); },
                 [this](UI::Window* window) { m_application.Close(window); },
                 [this](const std::string& selection) { TakeScreenshot(selection); },
                 [this](const std::string& line) { Say("%s", line.c_str()); }})
{
}

void ShellApp::Say(const char* format, ...)
{
    if (!m_options.log)
    {
        return;
    }
    fputs("shell: ", stdout);
    va_list arguments;
    va_start(arguments, format);
    vprintf(format, arguments);
    va_end(arguments);
    putchar('\n');
    fflush(stdout);
}

int64_t ShellApp::Now()
{
    return static_cast<int64_t>(m_application.NowMs());
}

int32_t ShellApp::Scale() const
{
    return UI::SupportedScale(static_cast<int32_t>(m_connection.OutputScale()));
}

bool ShellApp::Start()
{
    Say("started pid %d", static_cast<int>(getpid()));
    m_application.SetShellListener(this);
    if (!m_connection.ShellAttach())
    {
        Say("cannot attach");
        return false;
    }
    Say("attached");
    if (!m_options.clock.empty() || m_options.cpu >= 0 || !m_options.net.empty())
    {
        Say("status clock \"%s\" cpu %d net %s", m_options.clock.c_str(), m_options.cpu,
            m_options.net.c_str());
    }
    if (m_options.cpu >= 0)
    {
        m_bar.SetCpu(m_options.cpu);
    }
    if (m_options.battery)
    {
        m_bar.SetBattery(*m_options.battery);
    }
    else
    {
        ReadBattery();
    }
    if (!m_options.net.empty())
    {
        m_network_state = {true, true, m_options.net, {}, {}, {}};
        m_bar.SetNetworkUp(true);
    }
    if (!m_options.clock.empty() && !ParseClock(m_options.clock, &m_fixed_clock))
    {
        Say("the clock \"%s\" is not YYYY-MM-DD HH:MM", m_options.clock.c_str());
        m_fixed_clock = -1;
    }
    Session::DirectorySource source(m_options.apps);
    m_registry.Load(source);
    m_toasts.SetScale(Scale());
    m_popover.SetScale(Scale());
    m_calendar.SetScale(Scale());
    m_network.SetScale(Scale());
    m_volume.SetScale(Scale());
    m_edit.SetScale(Scale());
    m_feather.SetScale(Scale());
    m_quill.SetScale(Scale());
    // One change, before the first layer maps (M42 1.12).
    LoadSettings();
    if (!OpenBar() || (m_options.dock && !OpenDock()))
    {
        return false;
    }
    OpenIcons();
    NoticesChanged();
    WatchDisk();
    return true;
}

void ShellApp::LoadSettings()
{
    m_settings = DefaultSettings(m_options.pinned);
    m_settings.dock_size = static_cast<uint32_t>(m_options.dock_size);
    m_settings.dock_position = static_cast<uint32_t>(m_options.dock_position);
    m_settings.dock_autohide = m_options.dock_autohide;
    m_announced = m_settings;
    std::string path = m_options.settings_path;
    const char* home = getenv("HOME");
    if (path.empty() && home != nullptr && home[0] != '\0')
    {
        path = std::string(home) + "/.config/desktop.conf";
    }
    if (!path.empty())
    {
        m_settings_file = std::make_unique<SettingsFile>(UI::SystemDocumentFiles(), path);
        m_saver = std::make_unique<SettingsSaver>(*m_settings_file);
        LoadedSettings loaded = m_settings_file->Load(m_settings);
        m_settings = std::move(loaded.settings);
        m_announced = m_settings;
        Say("settings %s", loaded.file_found ? "read" : "none");
        const int64_t now = Now();
        for (const std::string& problem : loaded.problems)
        {
            Say("settings problem \"%s\"", problem.c_str());
            m_notices.PostOwn(problem, now);
        }
    }
    ApplyBarItems();
    m_notices.SetSeconds(m_settings.notify_seconds);
    m_notices.SetDnd(m_settings.dnd);
    ApplySound();
    m_bar.SetTwelveHour(!m_settings.clock_24h);
    m_bar.SetBatteryPercent(m_settings.battery_percent);
    m_calendar.SetTwelveHour(!m_settings.clock_24h);
    SyncAutoMode();
    m_connection.SetLook(LookOf(m_settings));
    Say("look theme %u accent %u flags %u workspaces %u dnd %s seconds %u",
        ThemeNumber(m_settings.theme_family, m_settings.theme_light), m_settings.accent,
        LookOf(m_settings).flags, m_settings.workspaces, m_settings.dnd ? "on" : "off",
        m_settings.notify_seconds);
}

void ShellApp::SettingsChanged()
{
    for (const std::string& text : ChangedSettings(m_announced, m_settings))
    {
        m_connection.SettingValue(0, text.c_str());
    }
    m_announced = m_settings;
    if (m_saver == nullptr)
    {
        return;
    }
    m_saver->Changed(m_settings, Now());
    ScheduleSave();
}

void ShellApp::OnAppSetting(uint32_t app, const Wire::SettingSet& body)
{
    const Settings before = m_settings;
    bool changed = false;
    // The battery switch is there only with a battery.
    const std::string_view text = body.text;
    const bool no_battery = !m_bar.Battery().present && text.substr(0, 11) == "bar.battery";
    const std::string answer =
        no_battery ? std::string(text.substr(0, text.find('='))) + "="
                   : ApplySetting(body.text, &m_settings, m_saver.get(), Now(), &changed);
    Say("setting %u \"%s\" -> \"%s\"", app, Plain(body.text).c_str(),
        Plain(answer.c_str()).c_str());
    m_announced = m_settings;
    SyncAutoMode();
    if (changed)
    {
        ApplyAskedSettings(before);
        ScheduleSave();
    }
    m_connection.SettingValue(body.serial, answer.c_str());
}

namespace
{

bool SameLook(const Wire::SetLook& a, const Wire::SetLook& b)
{
    return a.theme == b.theme && a.accent == b.accent && a.flags == b.flags &&
           a.workspace_count == b.workspace_count && a.pointer_size == b.pointer_size &&
           a.pointer_speed == b.pointer_speed && a.idle_seconds == b.idle_seconds;
}

} // namespace

void ShellApp::ApplyAskedSettings(const Settings& before)
{
    if (before.bar_items != m_settings.bar_items)
    {
        ApplyBarItems();
        RefreshBar();
        RefreshEditBar();
    }
    if (!SameLook(LookOf(before), LookOf(m_settings)))
    {
        m_connection.SetLook(LookOf(m_settings));
    }
    if (before.desktop_icons != m_settings.desktop_icons)
    {
        OpenIcons();
    }
    if (before.notify_seconds != m_settings.notify_seconds)
    {
        m_notices.SetSeconds(m_settings.notify_seconds);
    }
    if (before.dnd != m_settings.dnd)
    {
        m_notices.SetDnd(m_settings.dnd);
        NoticesChanged();
    }
    if (before.dock_items != m_settings.dock_items || before.dock_size != m_settings.dock_size ||
        before.dock_position != m_settings.dock_position)
    {
        m_dock.SetPinned(m_settings.dock_items);
        m_dock.SetPosition(DockPlace());
        m_dock.SetGeometry(static_cast<int32_t>(m_settings.dock_size), DockRoom(), Scale());
        RefreshDock();
    }
    if (before.dock_autohide != m_settings.dock_autohide)
    {
        ApplyAutoHide();
    }
    if (before.sound_volume != m_settings.sound_volume ||
        before.sound_muted != m_settings.sound_muted)
    {
        ApplySound();
    }
    if (before.clock_24h != m_settings.clock_24h)
    {
        m_bar.SetTwelveHour(!m_settings.clock_24h);
        m_calendar.SetTwelveHour(!m_settings.clock_24h);
        RefreshBar();
        m_calendar.Refresh(ClockSeconds());
    }
    if (before.battery_percent != m_settings.battery_percent)
    {
        m_bar.SetBatteryPercent(m_settings.battery_percent);
        RefreshBar();
    }
}

Wire::SetLayer ShellApp::DockPlacement(UI::Size buffer) const
{
    const Wire::SetLayer placement = DockView::Placement(m_dock.Size(), Scale(), m_dock.Position());
    return m_settings.dock_autohide
               ? DockView::AutoHidePlacement(placement, buffer, m_dock_tucked, Scale())
               : placement;
}

void ShellApp::PlaceDock()
{
    if (m_dock_host != nullptr)
    {
        m_dock_host->Place(DockPlacement(m_dock_buffer), true);
    }
}

// Turning it on hides the dock at once, unless the pointer is on it.
void ShellApp::ApplyAutoHide()
{
    if (m_dock_view == nullptr)
    {
        return;
    }
    CancelDockHide();
    m_dock_tucked = false;
    PlaceDock();
    m_dock_view->SlideTo(false, false);
    Say("dock autohide %s", m_settings.dock_autohide ? "on" : "off");
    ArmDockHide();
}

void ShellApp::RevealDock()
{
    if (m_dock_view == nullptr || !m_settings.dock_autohide)
    {
        return;
    }
    CancelDockHide();
    const bool was_out = m_dock_view->SlidOut();
    if (m_dock_tucked)
    {
        m_dock_tucked = false;
        PlaceDock();
    }
    if (was_out)
    {
        m_dock_view->SlideTo(false);
    }
}

void ShellApp::ArmDockHide()
{
    if (m_dock_view == nullptr || !m_settings.dock_autohide || m_dock_hide_timer != 0 ||
        m_dock_view->SlidOut())
    {
        return;
    }
    m_dock_hide_timer = m_dock_window->AddRepeating(DockHideDelayMs,
                                                    [this]
                                                    {
                                                        // A menu, the keyboard and customize mode
                                                        // hold it; look again later.
                                                        if (m_dock_window->MenuOpen() ||
                                                            m_dock.KeyboardFocused() || m_editing)
                                                        {
                                                            return;
                                                        }
                                                        const bool inside = m_dock_inside;
                                                        CancelDockHide();
                                                        if (!inside)
                                                        {
                                                            m_dock_view->SlideTo(true);
                                                        }
                                                    });
}

void ShellApp::CancelDockHide()
{
    if (m_dock_hide_timer != 0)
    {
        m_dock_window->CancelTimer(m_dock_hide_timer);
        m_dock_hide_timer = 0;
    }
}

DockPosition ShellApp::DockPlace() const
{
    return m_settings.dock_position <= static_cast<uint32_t>(DockPosition::Right)
               ? static_cast<DockPosition>(m_settings.dock_position)
               : DockPosition::Bottom;
}

int32_t ShellApp::DockRoom() const
{
    return IsVertical(DockPlace())
               ? DockAvailableVertical(static_cast<int32_t>(m_connection.OutputHeight()), BarHeight,
                                       Scale())
               : DockAvailable(static_cast<int32_t>(m_connection.OutputWidth()), Scale());
}

void ShellApp::ScheduleSave()
{
    if (m_bar_window == nullptr || m_saver == nullptr)
    {
        return;
    }
    if (m_save_timer != 0)
    {
        m_bar_window->CancelTimer(m_save_timer);
        m_save_timer = 0;
    }
    const int64_t delay = m_saver->NextDelay(Now());
    if (delay >= 0)
    {
        m_save_timer = m_bar_window->AddTimer(static_cast<uint32_t>(delay), [this] { SaveDue(); });
    }
}

void ShellApp::SaveDue()
{
    m_save_timer = 0;
    const int64_t now = Now();
    std::string message;
    switch (m_saver->Poll(now, &message))
    {
    case SettingsSaver::Result::Saved:
        Say("settings saved");
        break;
    case SettingsSaver::Result::Retry:
        Say("settings busy");
        break;
    case SettingsSaver::Result::Failed:
        Say("settings failed \"%s\"", message.c_str());
        PostOwn(message);
        break;
    case SettingsSaver::Result::Idle:
        break;
    }
    ScheduleSave();
}

void ShellApp::PostOwn(const std::string& text)
{
    const int64_t now = Now();
    m_notices.Advance(now);
    m_notices.PostOwn(text, now);
    NoticesChanged();
}

void ShellApp::NoticesChanged()
{
    const int64_t now = Now();
    m_toasts.Sync(m_notices);
    m_popover.Refresh(m_notices, now);
    Say("notices %zu toasts %zu", m_notices.Notices().size(), m_notices.Toasts().size());
    if (m_bar_window == nullptr)
    {
        return;
    }
    if (m_notice_timer != 0)
    {
        m_bar_window->CancelTimer(m_notice_timer);
        m_notice_timer = 0;
    }
    int64_t deadline = 0;
    if (!m_locked && m_notices.NextDeadline(&deadline))
    {
        const int64_t delay = std::max<int64_t>(deadline - now, 1);
        m_notice_timer =
            m_bar_window->AddTimer(static_cast<uint32_t>(delay), [this] { NoticesDue(); });
    }
}

void ShellApp::NoticesDue()
{
    m_notice_timer = 0;
    m_notices.Advance(Now());
    NoticesChanged();
}

void ShellApp::ActOnNotice(uint64_t serial)
{
    const NoticeAnswer answer = m_notices.Act(serial, Now());
    if (answer.action == NoticeAction::None)
    {
        return;
    }
    Say("notice action %s %s", NoticeActionText(answer.action),
        Plain(answer.target.c_str()).c_str());
    NoticesChanged();
    switch (answer.action)
    {
    case NoticeAction::Reopen:
        Launch(answer.target);
        break;
    case NoticeAction::OpenTrash:
        OpenTrash();
        break;
    case NoticeAction::OpenFiles:
        Launch("files");
        break;
    case NoticeAction::ShowScreenshots:
        LaunchWithNote("files", answer.target);
        break;
    case NoticeAction::ShowScreenshot:
        ShowScreenshot(answer.target);
        break;
    case NoticeAction::Restart:
        Restart();
        break;
    case NoticeAction::None:
        break;
    }
}

std::string ShellApp::SavedCrashReport() const
{
    if (m_options.crash_saved.empty())
    {
        return {};
    }
    FILE* file = fopen(m_options.crash_saved.c_str(), "r");
    if (file == nullptr)
    {
        return {};
    }
    char name[48] = "";
    const bool read = fgets(name, sizeof(name), file) != nullptr;
    fclose(file);
    std::string text = read ? name : "";
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back();
    }
    const bool valid = text.rfind("crash-", 0) == 0 && text.find('/') == std::string::npos;
    return valid ? text : std::string();
}

void ShellApp::ShowDetails(uint64_t serial)
{
    const auto crashed = std::find(m_crash_notices.begin(), m_crash_notices.end(), serial);
    if (crashed != m_crash_notices.end())
    {
        m_crash_notices.erase(crashed);
        const std::string saved = SavedCrashReport();
        if (!saved.empty())
        {
            m_notices.AppendDetails(serial, "Crash report saved: " + saved + " on FEATHERLOG");
        }
    }
    if (!m_notices.Expand(serial, Now()))
    {
        return;
    }
    const Notice& card = m_notices.Notices().front();
    Say("quit details \"%s\"", Plain(std::string(card.body.Bytes()).c_str()).c_str());
    NoticesChanged();
}

void ShellApp::PostQuit(const Wire::ShellApp& app)
{
    const int64_t now = Now();
    const std::string name = AppLabel(app, m_registry);
    const std::string id(app.app_id, strnlen(app.app_id, sizeof(app.app_id)));
    const bool known = m_registry.Find(id) != nullptr;
    const bool repeated = !id.empty() && m_quits.Ended(id, now);
    const std::string text =
        repeated ? KeepsQuittingText(name) : HintNoticeText(Wire::HintAppEndedBadly, 0, name);
    const NoticeAction action = known && !repeated ? NoticeAction::Reopen : NoticeAction::None;
    Say("quit notice \"%s\"%s", Plain(text.c_str()).c_str(),
        action == NoticeAction::Reopen ? " reopen" : "");
    m_notices.Advance(now);
    const time_t seconds = static_cast<time_t>(ClockSeconds());
    struct tm local = {};
    char when[8] = "";
    if (localtime_r(&seconds, &local) != nullptr)
    {
        strftime(when, sizeof(when), "%H:%M", &local);
    }
    const size_t times = id.empty() ? 1 : m_quits.Count(id);
    const std::string details =
        (m_end_status != 0 ? UI::EndText(m_end_status) + ". " : std::string()) + "At " + when +
        ", " + std::to_string(times) + (times == 1 ? " time" : " times") + " in this session";
    const bool crashed = m_end_status == 132 || m_end_status == 134 || m_end_status == 135 ||
                         m_end_status == 136 || m_end_status == 139;
    m_end_status = 0;
    m_notices.PostSticky(text, action, id, now, details);
    if (crashed && !m_notices.Notices().empty())
    {
        if (m_crash_notices.size() >= MaxNotices)
        {
            m_crash_notices.erase(m_crash_notices.begin());
        }
        m_crash_notices.push_back(m_notices.Notices().front().serial);
    }
    NoticesChanged();
}

void ShellApp::ReadDisk()
{
    FILE* file = fopen(m_options.disk_stats.c_str(), "r");
    if (file == nullptr)
    {
        return;
    }
    std::string text(LibC::Fsstat::MaximumTextSize, '\0');
    text.resize(fread(text.data(), 1, text.size(), file));
    fclose(file);
    const char* home = getenv("HOME");
    char resolved[PATH_MAX];
    if (home == nullptr || realpath(home, resolved) == nullptr)
    {
        resolved[0] = '\0';
    }
    std::string mounts(LibC::Fsstat::MaximumTextSize, '\0');
    size_t mounts_size = 0;
    if (FILE* table = fopen(m_options.mounts.c_str(), "r"); table != nullptr)
    {
        mounts_size = fread(mounts.data(), 1, mounts.size(), table);
        fclose(table);
    }
    mounts.resize(mounts_size);
    const std::vector<DiskNotice> notices = m_disk.Read(text, mounts, resolved);
    if (notices.empty())
    {
        return;
    }
    ReadTrash();
    const int64_t now = Now();
    m_notices.Advance(now);
    for (const DiskNotice& notice : notices)
    {
        Say("disk notice \"%s\"", Plain(notice.text.c_str()).c_str());
        NoticeAction action = NoticeAction::None;
        if (notice.restart)
        {
            action = NoticeAction::Restart;
        }
        else if (notice.text.find('\n') == std::string::npos)
        {
            action =
                m_trash == TrashContents::Full ? NoticeAction::OpenTrash : NoticeAction::OpenFiles;
        }
        m_notices.PostSticky(notice.text, action, {}, now);
    }
    NoticesChanged();
}

// A reading every DiskWatchMs while the session is unlocked (D16, M45 D23).
void ShellApp::WatchDisk()
{
    if (m_bar_window == nullptr || m_disk_timer != 0 || m_locked)
    {
        return;
    }
    ReadDisk();
    m_disk_timer = m_bar_window->AddRepeating(DiskWatchMs, [this] { ReadDisk(); });
}

void ShellApp::UnwatchDisk()
{
    if (m_bar_window != nullptr && m_disk_timer != 0)
    {
        m_bar_window->CancelTimer(m_disk_timer);
    }
    m_disk_timer = 0;
}

void ShellApp::ToggleNotices()
{
    m_feather.Close();
    if (m_popover.IsOpen())
    {
        m_popover.Close();
        return;
    }
    int32_t right = static_cast<int32_t>(m_connection.OutputWidth());
    for (const BarItem& item : m_bar.Items())
    {
        if (item.kind == BarItemKind::Notifications)
        {
            right = item.rect.x + item.rect.width;
        }
    }
    m_popover.Open(m_notices, Now(), static_cast<int32_t>(m_connection.OutputWidth()), right);
    Say("notices popover %s", m_popover.IsOpen() ? "open" : "not opened");
}

int64_t ShellApp::ClockSeconds() const
{
    return m_fixed_clock >= 0 ? m_fixed_clock : SystemMilliseconds() / 1000;
}

bool ShellApp::OpenFeather()
{
    if (m_feather.IsOpen())
    {
        return true;
    }
    if (m_dialogs.Open())
    {
        return false;
    }
    m_popover.Close();
    m_calendar.Close();
    m_network.Close();
    m_volume.Close();
    m_quill.Close();
    int32_t left = 0;
    for (const BarItem& item : m_bar.Items())
    {
        if (item.kind == BarItemKind::Feather)
        {
            left = item.rect.x;
        }
    }

    // The prototype's order; each row is the registry's command, so that the dialogs and the
    // reasons are the old menu's.
    const auto find = [this](std::string_view command)
    {
        for (const BarRow& row : m_bar.FeatherMenu().rows)
        {
            if (row.command == command)
            {
                return row;
            }
        }
        BarRow none;
        none.command = command;
        return none;
    };
    struct Wanted
    {
        std::string_view command;
        UI::GlyphId glyph;
    };
    const Wanted order[] = {{"system.about", UI::GlyphId::Info},
                            {"feather.quill", UI::GlyphId::Search},
                            {BarCommandOpenSettings, UI::GlyphId::Sliders},
                            {"feather.tasks", UI::GlyphId::Pulse},
                            {BarCommandForceQuitList, UI::GlyphId::Warning},
                            {},
                            {"session.lock", UI::GlyphId::Lock},
                            {"session.logout", UI::GlyphId::Logout},
                            {},
                            {"session.sleep", UI::GlyphId::Moon},
                            {"session.restart", UI::GlyphId::Restart},
                            {"session.shutdown", UI::GlyphId::Power}};
    m_feather_rows.clear();
    std::vector<FeatherSide> side;
    for (const Wanted& wanted : order)
    {
        FeatherSide entry;
        BarRow row;
        if (wanted.command.empty())
        {
            entry.separator = true;
        }
        else if (wanted.command == "feather.quill")
        {
            row.command = wanted.command;
            entry.label = "Quill Command Center";
        }
        else if (wanted.command == "feather.tasks")
        {
            row.command = wanted.command;
            entry.label = "Task Manager";
            entry.enabled = m_registry.Find("tasks") != nullptr;
            entry.reason = std::string(FeatherNeedsSettings);
        }
        else
        {
            row = find(wanted.command);
            entry.label = MenuText(row.label);
            entry.enabled = row.enabled;
            entry.reason = std::string(row.reason);
        }
        entry.glyph = wanted.glyph;
        side.push_back(std::move(entry));
        m_feather_rows.push_back(std::move(row));
    }

    FeatherSource source;
    source.registry = &m_registry;
    source.panes = SettingsCandidates();
    source.favorites = ReadIdList(m_settings, "favorites", DefaultFavorites(), MaxFavorites);
    source.recent = ReadIdList(m_settings, "recent", {}, MaxFeatherRecent);
    source.settings_installed = m_registry.Find("settings") != nullptr;
    m_feather.Open(std::move(source), std::move(side), "FeatherOS", left);
    Say("feather popover %s", m_feather.IsOpen() ? "open" : "not opened");
    return m_feather.IsOpen();
}

void ShellApp::RunFeatherSide(size_t index)
{
    if (index >= m_feather_rows.size())
    {
        return;
    }
    const BarRow row = m_feather_rows[index];
    if (row.command == "feather.quill")
    {
        OpenQuill();
    }
    else if (row.command == "feather.tasks")
    {
        Launch("tasks");
    }
    else
    {
        ChooseBarRow(row);
    }
}

void ShellApp::NoteFeatherRecent(std::string_view id)
{
    std::vector<std::string> list = ReadIdList(m_settings, "recent", {}, MaxFeatherRecent);
    if (PushRecent(&list, id, MaxFeatherRecent))
    {
        WriteIdList(&m_settings, "recent", list);
        SettingsChanged();
    }
}

void ShellApp::ToggleCalendar()
{
    m_feather.Close();
    m_network.Close();
    m_volume.Close();
    if (m_calendar.IsOpen())
    {
        m_calendar.Close();
        return;
    }
    int32_t right = static_cast<int32_t>(m_connection.OutputWidth());
    for (const BarItem& item : m_bar.Items())
    {
        if (item.kind == BarItemKind::Clock)
        {
            right = item.rect.x + item.rect.width;
        }
    }
    m_calendar.Open(ClockSeconds(), static_cast<int32_t>(m_connection.OutputWidth()), right);
    Say("calendar popover %s", m_calendar.IsOpen() ? "open" : "not opened");
}

void ShellApp::ToggleNetwork()
{
    m_feather.Close();
    m_calendar.Close();
    if (m_network.IsOpen())
    {
        m_network.Close();
        return;
    }
    int32_t right = static_cast<int32_t>(m_connection.OutputWidth());
    for (const BarItem& item : m_bar.Items())
    {
        if (item.kind == BarItemKind::Network)
        {
            right = item.rect.x + item.rect.width;
        }
    }
    ReadNetwork();
    m_network.Open(m_network_state, static_cast<int32_t>(m_connection.OutputWidth()), right);
    Say("network popover %s", m_network.IsOpen() ? "open" : "not opened");
    ArmStatus();
}

void ShellApp::ArmStatus()
{
    if (m_bar_window == nullptr)
    {
        return;
    }
    const auto on_bar = [this](BarItemKind kind)
    {
        const std::vector<BarItemKind>& status = m_bar.Status();
        return !m_locked && std::find(status.begin(), status.end(), kind) != status.end();
    };
    const bool cpu = m_options.cpu < 0 && m_options.read_cpu && on_bar(BarItemKind::Cpu);
    if (cpu && m_cpu_timer == 0)
    {
        m_options.read_cpu(&m_cpu_sample);
        m_cpu_timer = m_bar_window->AddRepeating(CpuPollMilliseconds, [this] { SampleCpu(); });
    }
    else if (!cpu && m_cpu_timer != 0)
    {
        m_bar_window->CancelTimer(m_cpu_timer);
        m_cpu_timer = 0;
        m_bar.SetCpu(-1);
    }
    const bool battery =
        !m_options.battery && m_options.read_battery && on_bar(BarItemKind::Battery);
    if (battery && m_battery_timer == 0)
    {
        m_battery_timer =
            m_bar_window->AddRepeating(BatteryPollMilliseconds, [this] { ReadBattery(); });
        ReadBattery();
    }
    else if (!battery && m_battery_timer != 0)
    {
        m_bar_window->CancelTimer(m_battery_timer);
        m_battery_timer = 0;
    }
    const bool network =
        m_options.net.empty() && m_options.read_network && on_bar(BarItemKind::Network);
    const uint32_t interval =
        !network ? 0 : (m_network.IsOpen() ? NetworkOpenMilliseconds : NetworkPollMilliseconds);
    if (interval == m_network_interval)
    {
        return;
    }
    if (m_network_timer != 0)
    {
        m_bar_window->CancelTimer(m_network_timer);
        m_network_timer = 0;
    }
    else
    {
        ReadNetwork();
    }
    m_network_interval = interval;
    if (interval != 0)
    {
        m_network_timer = m_bar_window->AddRepeating(interval, [this] { ReadNetwork(); });
    }
}

void ShellApp::SampleCpu()
{
    CpuSample now;
    if (!m_options.read_cpu(&now))
    {
        return;
    }
    const int percent = CpuPercent(m_cpu_sample, now);
    m_cpu_sample = now;
    const std::string shown(m_bar.CpuLabel().Bytes());
    m_bar.SetCpu(percent);
    if (m_bar.CpuLabel().Bytes() != shown && m_bar_view != nullptr)
    {
        m_bar_view->Rebuild();
    }
}

void ShellApp::ReadBattery()
{
    if (m_options.battery || !m_options.read_battery)
    {
        return;
    }
    const BatteryState state = m_options.read_battery();
    if (state == m_bar.Battery())
    {
        return;
    }
    const bool appeared = state.present != m_bar.Battery().present ||
                          BatteryCueOf(state) != BatteryCueOf(m_bar.Battery());
    m_bar.SetBattery(state);
    if (appeared && m_bar_view != nullptr)
    {
        RefreshBar();
    }
    else if (m_bar_view != nullptr)
    {
        m_bar_view->Rebuild();
    }
}

void ShellApp::ReadNetwork()
{
    if (!m_options.net.empty() || !m_options.read_network)
    {
        return;
    }
    const NetworkState state = m_options.read_network();
    if (state == m_network_state)
    {
        return;
    }
    m_network_state = state;
    m_bar.SetNetworkUp(state.up);
    if (m_bar_view != nullptr)
    {
        m_bar_view->Rebuild();
    }
    m_network.Refresh(state);
}

void ShellApp::ApplySound()
{
    if (m_options.write_sound &&
        m_options.write_sound(m_settings.sound_volume, m_settings.sound_muted))
    {
        Say("sound volume %u muted %s", m_settings.sound_volume,
            m_settings.sound_muted ? "on" : "off");
    }
    ReadSound();
}

void ShellApp::ReadSound()
{
    const SoundState state = m_options.read_sound ? m_options.read_sound() : SoundState{};
    if (state == m_bar.Sound())
    {
        return;
    }
    m_bar.SetSound(state);
    if (m_bar_view != nullptr)
    {
        m_bar_view->Rebuild();
    }
}

void ShellApp::ChangeSound(uint32_t volume, bool muted)
{
    m_settings.sound_volume = volume;
    m_settings.sound_muted = muted;
    ApplySound();
    SettingsChanged();
}

void ShellApp::ToggleVolume()
{
    m_feather.Close();
    m_calendar.Close();
    if (m_volume.IsOpen())
    {
        m_volume.Close();
        return;
    }
    int32_t right = static_cast<int32_t>(m_connection.OutputWidth());
    for (const BarItem& item : m_bar.Items())
    {
        if (item.kind == BarItemKind::Volume)
        {
            right = item.rect.x + item.rect.width;
        }
    }
    ReadSound();
    m_volume.Open(m_bar.Sound(), static_cast<int32_t>(m_connection.OutputWidth()), right);
    Say("sound popover %s", m_volume.IsOpen() ? "open" : "not opened");
}

void ShellApp::SetDnd(bool on)
{
    m_settings.dnd = on;
    m_notices.SetDnd(on);
    Say("do not disturb %s", on ? "on" : "off");
    SettingsChanged();
    NoticesChanged();
}

bool ShellApp::OpenBar()
{
    const uint32_t width = m_connection.OutputWidth();
    if (width == 0)
    {
        Say("no output");
        return false;
    }
    const UI::Size size{static_cast<int32_t>(width), UI::ScalePx(BarHeight, Scale())};
    // XRGB as guirender's offscreen surface: a premultiplied buffer rounds edges differently.
    UI::Window* window =
        m_application.OpenLayer(BarView::Placement(Scale()), size, Graphics::PixelFormat::Xrgb);
    if (window == nullptr)
    {
        Say("cannot open the bar");
        return false;
    }
    window->SetTooltipsWithoutFocus(true);
    m_bar_window = window;
    m_bar_host = m_application.LayerOf(window);
    BarView::Callbacks callbacks = m_menus.Callbacks();
    callbacks.open = [this, open = callbacks.open](size_t item)
    {
        const bool bell =
            item < m_bar.Items().size() && m_bar.Items()[item].kind == BarItemKind::Notifications;
        const bool clock =
            item < m_bar.Items().size() && m_bar.Items()[item].kind == BarItemKind::Clock;
        const bool network =
            item < m_bar.Items().size() && m_bar.Items()[item].kind == BarItemKind::Network;
        const bool sound =
            item < m_bar.Items().size() && m_bar.Items()[item].kind == BarItemKind::Volume;
        const bool quill =
            item < m_bar.Items().size() && m_bar.Items()[item].kind == BarItemKind::Quill;
        const bool workspaces =
            item < m_bar.Items().size() && m_bar.Items()[item].kind == BarItemKind::Workspaces;
        if (quill)
        {
            m_menus.Release();
            ToggleQuill();
            return;
        }
        if (item < m_bar.Items().size() && m_bar.Items()[item].kind == BarItemKind::Feather)
        {
            open(item);
            return;
        }
        m_feather.Close();
        if (!bell)
        {
            m_popover.Close();
        }
        if (!clock)
        {
            m_calendar.Close();
        }
        if (!network)
        {
            m_network.Close();
        }
        if (!sound)
        {
            m_volume.Close();
        }
        open(item);
        if (sound)
        {
            ToggleVolume();
        }
        if (bell)
        {
            ToggleNotices();
        }
        if (clock)
        {
            ToggleCalendar();
        }
        if (network)
        {
            ToggleNetwork();
        }
        if (workspaces)
        {
            OpenOverview();
        }
    };
    callbacks.secondary = [this](size_t item) { ShowWorkspaceMenu(item); };
    callbacks.remove = [this](size_t item)
    {
        if (item < m_bar.Items().size())
        {
            const BarItemKind kind = m_bar.Items()[item].kind;
            std::vector<BarItemKind> status = m_bar.Status();
            status.erase(std::remove(status.begin(), status.end(), kind), status.end());
            m_bar.SetStatus(status);
            BarItemsChanged();
        }
    };
    callbacks.drop = [this](size_t item, int32_t x)
    {
        if (item < m_bar.Items().size())
        {
            m_bar.SetStatus(m_bar.StatusDropped(m_bar.Items()[item].kind, x));
            BarItemsChanged();
        }
    };
    callbacks.press = [this]
    {
        if (m_options.die_on_press)
        {
            kill(getpid(), SIGKILL);
        }
    };
    auto view = std::make_unique<BarView>(m_bar, std::move(callbacks));
    m_bar_view = view.get();
    window->GetRoot().SetContent(std::move(view));
    m_menus.Attach(*window, *m_bar_view);
    for (const auto& key :
         {std::pair{ShortcutFocusBar, std::pair{uint32_t{60}, uint32_t{0}}},
          std::pair{ShortcutFeather, std::pair{uint32_t{57}, uint32_t{Wire::ModShift}}},
          std::pair{ShortcutForceQuit, std::pair{uint32_t{1}, uint32_t{Wire::ModAlt}}},
          std::pair{ShortcutQuill, std::pair{uint32_t{57}, uint32_t{0}}},
          std::pair{ShortcutSettings, std::pair{uint32_t{51}, uint32_t{0}}}})
    {
        if (!m_connection.RegisterShortcut(key.first, key.second.first, key.second.second, 0))
        {
            Say("cannot register the key %u", key.first);
        }
    }
    for (const auto& key :
         {std::pair{ShortcutScreenshot, uint32_t{4}}, std::pair{ShortcutSelection, uint32_t{5}}})
    {
        if (!m_connection.RegisterShortcut(key.first, key.second, Wire::ModShift,
                                           Wire::ShortcutInDialog))
        {
            Say("cannot register the key %u", key.first);
        }
    }
    if (m_options.test_keys)
    {
        for (const auto& key : {std::pair{ShortcutTestHang, uint32_t{67}},
                                std::pair{ShortcutTestKillCompositor, uint32_t{68}},
                                std::pair{ShortcutTestDie, uint32_t{87}}})
        {
            if (!m_connection.RegisterShortcut(key.first, key.second, 0, 0))
            {
                Say("cannot register the key %u", key.first);
            }
        }
    }
    m_application.HostOf(window)->SetFrameObserver(
        [this, size, first = true](int64_t, int64_t) mutable
        {
            if (first)
            {
                first = false;
                Say("bar mapped %dx%d exclusive %d top", size.width, size.height, size.height);
            }
        });
    RefreshBar();
    ArmClock();
    ArmPower();
    return true;
}

// I18: the clock is the only reason the bar wakes by itself, once a minute.
void ShellApp::ClockDue()
{
    m_clock_timer = 0;
    if (SyncAutoMode())
    {
        m_connection.SetLook(LookOf(m_settings));
    }
    m_calendar.Refresh(ClockSeconds());
    RefreshBar();
    ArmClock();
}

bool ShellApp::SyncAutoMode()
{
    if (!m_settings.theme_auto)
    {
        return false;
    }
    const bool light = AutoModeLight(ZoneSeconds(ClockSeconds()));
    if (light == m_settings.theme_light)
    {
        return false;
    }
    m_settings.theme_light = light;
    m_announced.theme_light = light;
    Say("auto mode %s", light ? "light" : "dark");
    return true;
}

void ShellApp::ArmClock()
{
    if (m_bar_window != nullptr && m_fixed_clock < 0 && m_clock_timer == 0 && !m_locked)
    {
        m_clock_timer = m_bar_window->AddTimer(
            static_cast<uint32_t>(ClockTimerMilliseconds(SystemMilliseconds())),
            [this] { ClockDue(); });
    }
}

// The session only reaches here with a button that reports presses; init asks nothing of a
// desktop, so the press opens the same confirmation as the menu item.
void ShellApp::ArmPower()
{
    if (m_bar_window == nullptr || m_power_timer != 0 || m_locked)
    {
        return;
    }
    if (m_power_presses == 0 && !User::ReadPowerButton(&m_power_presses))
    {
        return;
    }
    m_power_timer = m_bar_window->AddTimer(1000, [this] { PowerDue(); });
}

void ShellApp::PowerDue()
{
    m_power_timer = 0;
    unsigned long presses = 0;
    if (User::ReadPowerButton(&presses) && presses > m_power_presses)
    {
        m_power_presses = presses;
        Say("power button");
        if (m_settings.power_button == PowerButton::Ask)
        {
            ShutDown();
        }
        else if (m_settings.power_button == PowerButton::ShutDown)
        {
            EndSession(Session::EndShutDown);
        }
    }
    ArmPower();
}

// D16: nothing behind the lock wakes the machine.
void ShellApp::SetLocked(bool locked)
{
    if (locked == m_locked || m_bar_window == nullptr)
    {
        return;
    }
    m_locked = locked;
    Say(locked ? "locked" : "unlocked");
    if (locked)
    {
        EndCustomize();
    }
    if (!locked)
    {
        ClockDue();
        NoticesDue();
        WatchDisk();
        User::ReadPowerButton(&m_power_presses);
        ArmPower();
        return;
    }
    m_capture.Close();
    UnwatchDisk();
    if (m_clock_timer != 0)
    {
        m_bar_window->CancelTimer(m_clock_timer);
        m_clock_timer = 0;
    }
    if (m_notice_timer != 0)
    {
        m_bar_window->CancelTimer(m_notice_timer);
        m_notice_timer = 0;
    }
    if (m_power_timer != 0)
    {
        m_bar_window->CancelTimer(m_power_timer);
        m_power_timer = 0;
    }
}

void ShellApp::RefreshBar()
{
    if (m_bar_view == nullptr)
    {
        return;
    }
    m_bar.Update(m_mirror, m_registry);
    m_bar.SetClock(ClockSeconds());
    const int32_t scale = Scale();
    m_bar.Arrange(static_cast<int32_t>(m_connection.OutputWidth()), BarView::MeasureAt(scale),
                  scale);
    m_bar_view->Rebuild();
    m_menus.Refresh();
    LogBar();
    ArmStatus();
}

void ShellApp::LogBar()
{
    if (!m_options.log)
    {
        return;
    }
    std::string text = "bar items " + std::to_string(m_bar.Items().size()) + " left out " +
                       std::to_string(m_bar.LeftOut());
    for (const BarItem& item : m_bar.Items())
    {
        if (!item.shown)
        {
            continue;
        }
        std::string name;
        switch (item.kind)
        {
        case BarItemKind::Feather:
            name = "feather";
            break;
        case BarItemKind::AppName:
            name = "app \"" + Plain(std::string(m_bar.AppMenu().title.Bytes()).c_str()) + "\"";
            break;
        case BarItemKind::Title:
            name = "title " + std::to_string(item.menu + 1) + " \"" +
                   Plain(std::string(m_bar.Menus()[item.menu].title.Bytes()).c_str()) + "\"";
            break;
        case BarItemKind::Overflow:
            name = "overflow";
            break;
        case BarItemKind::Quill:
            name = "quill";
            break;
        case BarItemKind::Workspaces:
            name = "workspaces";
            break;
        case BarItemKind::Cpu:
            name = "cpu";
            break;
        case BarItemKind::Battery:
            name = "battery";
            break;
        case BarItemKind::Network:
            name = "network";
            break;
        case BarItemKind::Volume:
            name = "sound";
            break;
        case BarItemKind::Notifications:
            name = "notifications";
            break;
        case BarItemKind::Clock:
            name = "clock \"" + std::string(m_bar.ClockLabel().Bytes()) + "\"";
            break;
        }
        text += "\nshell: bar item " + name + " at " + std::to_string(item.rect.x) + ',' +
                std::to_string(item.rect.y) + ' ' + std::to_string(item.rect.width) + 'x' +
                std::to_string(item.rect.height);
    }
    if (text != m_bar_log)
    {
        m_bar_log = text;
        Say("%s", text.c_str());
    }
}

bool ShellApp::OpenDock()
{
    m_dock.SetPinned(m_settings.dock_items);
    m_dock.SetTrash(true);
    m_dock.SetPosition(DockPlace());
    m_dock.SetGeometry(static_cast<int32_t>(m_settings.dock_size), DockRoom(), Scale());
    m_dock.Update(m_mirror, m_registry, Now());

    DockView::Callbacks callbacks;
    callbacks.click = [this](size_t item) { m_dock.Click(item, *this); };
    callbacks.menu = [this](size_t item, UI::Point at) { ShowDockMenu(item, at, false); };
    callbacks.move = [this](int delta)
    {
        m_dock.Move(delta);
        Say("dock focus item %zu", m_dock.KeyboardItem());
        m_dock_view->Invalidate();
    };
    callbacks.enter = [this] { m_dock.Enter(*this); };
    callbacks.keyboard_menu = [this]
    {
        if (m_dock.KeyboardFocused())
        {
            const UI::Rectangle rect = m_dock_view->ItemRect(m_dock.KeyboardItem());
            ShowDockMenu(m_dock.KeyboardItem(), {rect.x, rect.y}, true);
        }
    };
    callbacks.leave = [this] { LeaveDock(); };
    callbacks.remove = [this](size_t item)
    {
        m_dock.Unpin(item, *this);
        RefreshEditBar();
    };
    callbacks.drop = [this](size_t item, UI::Point at)
    {
        m_dock.MovePin(item, IsVertical(m_dock.Position()) ? at.y : at.x, *this);
        RefreshEditBar();
    };
    callbacks.files = [this](size_t item, const UI::DropData& data) { DropOnDock(item, data); };
    callbacks.slid = [this](bool hidden)
    {
        if (hidden && !m_dock_tucked)
        {
            m_dock_tucked = true;
            PlaceDock();
        }
        Say("dock %s", hidden ? "hidden" : "shown");
    };
    auto view = std::make_unique<DockView>(m_dock, std::move(callbacks));
    m_dock_view = view.get();
    m_dock_view->Rebuild();

    const UI::Size size = DockView::BufferSize(m_dock.Layout(), Scale(), m_dock.Position());
    m_dock_buffer = size;
    m_dock_placed = m_dock.Position();
    m_dock_tucked = m_settings.dock_autohide;
    m_dock_window = m_application.OpenLayer(DockPlacement(size), size);
    if (m_dock_window == nullptr)
    {
        Say("cannot open the dock");
        return false;
    }
    m_dock_host = m_application.LayerOf(m_dock_window);
    m_dock_window->SetTooltipsWithoutFocus(true);
    m_dock_window->SetTooltipSide(TipSide(m_dock.Position()));
    m_dock_window->GetRoot().SetContent(std::move(view));
    if (m_dock_tucked)
    {
        m_dock_view->SlideTo(true, false);
    }
    m_dock_window->SetOnPointerCrossing(
        [this](bool inside)
        {
            m_dock_inside = inside;
            if (inside)
            {
                RevealDock();
            }
            else
            {
                ArmDockHide();
            }
        });
    m_dock_window->AddRepeating(1000,
                                [this]
                                {
                                    for (const DockItem& item : m_dock.Items())
                                    {
                                        if (item.starting)
                                        {
                                            RefreshDock();
                                            return;
                                        }
                                    }
                                });
    m_dock_window->AddRepeating(TrashPollMilliseconds,
                                [this]
                                {
                                    PollTrash();
                                    PollZone();
                                });
    for (const auto& key :
         {std::pair{ShortcutQuitApp, uint32_t{16}}, std::pair{ShortcutHideApp, uint32_t{35}},
          std::pair{ShortcutFocusDock, uint32_t{61}}})
    {
        if (!m_connection.RegisterShortcut(key.first, key.second, 0, 0))
        {
            Say("cannot register the key %u", key.first);
        }
    }
    m_application.HostOf(m_dock_window)
        ->SetFrameObserver(
            [this, first = true](int64_t, int64_t) mutable
            {
                if (first)
                {
                    first = false;
                    static const char* const names[] = {"bottom", "left", "right"};
                    Say("dock mapped %dx%d exclusive %u %s", m_dock_buffer.width,
                        m_dock_buffer.height, DockPlacement(m_dock_buffer).exclusive,
                        names[static_cast<size_t>(m_dock.Position())]);
                }
            });
    ReadTrash();
    return true;
}

void ShellApp::RefreshDock()
{
    if (m_dock_view == nullptr)
    {
        return;
    }
    m_dock.Update(m_mirror, m_registry, Now());
    const UI::Size size = DockView::BufferSize(m_dock.Layout(), Scale(), m_dock.Position());
    if ((!(size == m_dock_buffer) || m_dock.Position() != m_dock_placed) &&
        m_dock_host->Resize(size, DockPlacement(size)))
    {
        m_dock_buffer = size;
        m_dock_placed = m_dock.Position();
        m_dock_window->SetTooltipSide(TipSide(m_dock.Position()));
        m_dock_window->Resized();
    }
    m_dock_view->Rebuild();
    const std::vector<DockIconRect> icons =
        m_dock.IconRects(static_cast<int32_t>(m_connection.OutputWidth()),
                         static_cast<int32_t>(m_connection.OutputHeight()));
    for (const DockIconRect& icon : icons)
    {
        const auto known = std::find_if(m_icons.begin(), m_icons.end(),
                                        [&](const DockIconRect& old)
                                        {
                                            return old.app == icon.app &&
                                                   old.rect.x == icon.rect.x &&
                                                   old.rect.y == icon.rect.y &&
                                                   old.rect.width == icon.rect.width &&
                                                   old.rect.height == icon.rect.height;
                                        });
        if (known == m_icons.end())
        {
            m_connection.SetIconRect(icon.app, icon.rect.x, icon.rect.y, icon.rect.width,
                                     icon.rect.height);
        }
    }
    m_icons = icons;
    LogDock();
}

void ShellApp::LogDock()
{
    if (!m_options.log)
    {
        return;
    }
    const DockLayout& layout = m_dock.Layout();
    const DockRect box = m_dock.BoxOn(static_cast<int32_t>(m_connection.OutputWidth()),
                                      static_cast<int32_t>(m_connection.OutputHeight()));
    const int32_t left = box.x;
    const int32_t top = box.y;
    static const char* const dots[] = {"none", "running", "focused", "minimized"};
    std::string text;
    char line[160];
    snprintf(line, sizeof(line), "dock items %zu left out %zu box %d,%d %dx%d", layout.slots.size(),
             layout.left_out, left, top, layout.width, layout.height);
    text += line;
    for (const DockSlot& slot : layout.slots)
    {
        const DockItem& item = m_dock.Items()[slot.item];
        if (item.kind == DockKind::Separator)
        {
            snprintf(line, sizeof(line), "\nshell: dock separator");
        }
        else
        {
            snprintf(line, sizeof(line), "\nshell: dock item %s at %d,%d %dx%d dot %s%s%s%s",
                     Plain(item.id.c_str()).c_str(), left + slot.rect.x, top + slot.rect.y,
                     slot.rect.width, slot.rect.height, dots[static_cast<size_t>(item.dot)],
                     item.pinned ? " pinned" : "", item.starting ? " starting" : "",
                     item.unresponsive ? " unresponsive" : "");
        }
        text += line;
    }
    if (text != m_dock_log)
    {
        m_dock_log = text;
        Say("%s", text.c_str());
    }
}

void ShellApp::ShowDockMenu(size_t item, UI::Point at, bool keyboard)
{
    const std::vector<DockMenuItem> rows = keyboard ? m_dock.KeyboardMenu() : m_dock.Menu(item);
    if (rows.empty())
    {
        return;
    }
    Say("dock menu item %zu rows %zu", item, rows.size());
    m_dock_window->OpenMenuAt(
        MakeDockMenu(rows, [this, item](size_t row) { m_dock.Choose(item, row, *this); }), at);
}

void ShellApp::ShowWorkspaceMenu(size_t item)
{
    if (item >= m_bar.Items().size() || m_bar.Items()[item].kind != BarItemKind::Workspaces)
    {
        return;
    }
    m_menus.Release();
    m_feather.Close();
    m_popover.Close();
    m_calendar.Close();
    m_network.Close();
    m_volume.Close();
    UI::Widget* anchor = m_bar_view->TileOf(item);
    const BarMenu menu = m_bar.WorkspaceMenu();
    if (anchor != nullptr && m_bar_window->OpenMenu(MakeBarMenu(
                                                        menu, [this](const BarRow& row)
                                                        { ChooseBarRow(row); }, [](bool) {}),
                                                    *anchor))
    {
        Say("bar workspaces menu rows %zu", menu.rows.size());
    }
}

void ShellApp::OpenIcons()
{
    const bool wanted = m_options.icons && m_settings.desktop_icons &&
                        DeskIconsFit(static_cast<int32_t>(m_connection.OutputWidth()), Scale());
    if (!wanted)
    {
        CloseIcons();
        return;
    }
    if (m_icons_window != nullptr)
    {
        return;
    }
    PollTrash();
    DeskIconsView::Callbacks callbacks;
    callbacks.open = [this](DeskIcon icon)
    {
        // Given back first, so that the app's window gets the keyboard.
        LeaveDesk();
        OpenDeskIcon(icon);
    };
    callbacks.select = [this] { FocusDesk(); };
    callbacks.leave = [this]
    {
        if (m_icons_host != nullptr)
        {
            m_icons_host->SetShellFocus(false);
        }
        Say("desk focus left");
    };
    callbacks.drag = [this](DeskIcon icon) -> std::optional<UI::DragData>
    {
        const char* home = getenv("HOME");
        if (icon != DeskIcon::Home || home == nullptr || home[0] != '/')
        {
            return std::nullopt;
        }
        Say("desk drag %s", DeskIconName(icon));
        return FolderDrag(home);
    };
    callbacks.trash = [this](const UI::DropData& data) { DropOnTrash(data); };
    callbacks.home = [this](const UI::DropData& data) { DropOnHome(data); };
    auto view = std::make_unique<DeskIconsView>(std::move(callbacks));
    view->SetTrashFull(m_trash == TrashContents::Full);
    m_icons_window = m_application.OpenLayer(DeskIconsView::Placement(Scale()),
                                             DeskIconsView::BufferSize(Scale()));
    if (m_icons_window == nullptr)
    {
        Say("cannot open the desk icons");
        return;
    }
    m_icons_view = view.get();
    m_icons_host = m_application.LayerOf(m_icons_window);
    m_icons_window->SetTooltipsWithoutFocus(true);
    // The dock polls too; without one the icon would never change.
    m_icons_window->AddRepeating(TrashPollMilliseconds,
                                 [this]
                                 {
                                     PollTrash();
                                     PollZone();
                                 });
    m_icons_window->GetRoot().SetContent(std::move(view));
    const UI::Size size = DeskIconsView::BufferSize(Scale());
    Say("desk icons %zu box %d,%d %dx%d", DeskIconCount,
        static_cast<int32_t>(m_connection.OutputWidth()) - UI::ScalePx(DeskIconsMargin, Scale()) -
            size.width,
        UI::ScalePx(DeskIconsTop, Scale()), size.width, size.height);
    if (m_icons_view->TrashFull())
    {
        Say("desk trash full 1");
    }
}

void ShellApp::CloseIcons()
{
    if (m_icons_window == nullptr)
    {
        return;
    }
    UI::Window* window = m_icons_window;
    m_icons_window = nullptr;
    m_icons_view = nullptr;
    m_icons_host = nullptr;
    m_application.Close(window);
    Say("desk icons 0");
}

void ShellApp::FocusDesk()
{
    const std::optional<DeskIcon> selected =
        m_icons_view != nullptr ? m_icons_view->Selected() : std::nullopt;
    if (m_icons_host == nullptr || !selected.has_value())
    {
        return;
    }
    m_menus.Release();
    // The root menu would keep the keys: a press on the shell's own layer does not dismiss it.
    if (m_bar_window != nullptr && m_bar_window->MenuOpen())
    {
        m_bar_window->CloseMenu();
    }
    m_icons_host->SetShellFocus(true);
    m_icons_window->SetFocus(m_icons_view);
    Say("desk icon %s selected", DeskIconName(*selected));
}

void ShellApp::LeaveDesk()
{
    if (m_icons_view != nullptr)
    {
        m_icons_view->Leave();
    }
}

void ShellApp::OnBackgroundPress(const Wire::BackgroundPress& body)
{
    Say("background press %d,%d button %u", body.x, body.y, body.button);
    // BTN_RIGHT
    if (body.button == 0x111 && m_options.icons && m_settings.desktop_menu && !m_locked)
    {
        ShowRootMenu({body.x, body.y});
    }
}

void ShellApp::ShowRootMenu(UI::Point at)
{
    if (m_bar_window == nullptr)
    {
        return;
    }
    const std::vector<RootRow> rows = RootMenuRows(m_registry);
    Say("root menu rows %zu", rows.size());
    m_bar_window->OpenMenuAt(
        MakeRootMenu(rows, [this](RootAction action) { RunRootAction(action); }), at);
}

void ShellApp::RunRootAction(RootAction action)
{
    switch (action)
    {
    case RootAction::Terminal:
        Launch("terminal");
        break;
    case RootAction::Files:
        OpenDeskIcon(DeskIcon::Home);
        break;
    case RootAction::Settings:
        Launch("settings");
        break;
    case RootAction::Tasks:
        Launch("tasks");
        break;
    case RootAction::ShowDesktop:
        ShowDesktop();
        break;
    case RootAction::LogOut:
        LogOut();
        break;
    }
}

void ShellApp::OpenDeskIcon(DeskIcon icon)
{
    Say("desk icon %s opened", DeskIconName(icon));
    const char* home = getenv("HOME");
    switch (icon)
    {
    case DeskIcon::Home:
        if (home != nullptr && home[0] == '/')
        {
            LaunchWithNote("files", home);
        }
        else
        {
            Launch("files");
        }
        break;
    case DeskIcon::System:
        Launch("settings");
        break;
    case DeskIcon::Trash:
        OpenTrash();
        break;
    }
}

void ShellApp::FocusDock()
{
    if (m_dock_view == nullptr || !m_dock.FocusDock())
    {
        return;
    }
    m_menus.Release();
    RevealDock();
    m_dock_host->SetShellFocus(true);
    m_dock_window->SetFocus(m_dock_view);
    Say("dock focus item %zu", m_dock.KeyboardItem());
    m_dock_view->Invalidate();
}

void ShellApp::LeaveDock()
{
    if (!m_dock.KeyboardFocused())
    {
        return;
    }
    m_dock.LeaveDock();
    m_dock_host->SetShellFocus(false);
    ArmDockHide();
    Say("dock focus left");
    m_dock_view->Invalidate();
}

void ShellApp::ChooseBarRow(const BarRow& row)
{
    const std::string command(row.command);
    Say("bar chose %s %u", Plain(command.c_str()).c_str(), row.argument);
    const uint32_t app = m_bar.FocusedApp();
    const uint32_t window = m_mirror.state.focused_window;
    if (row.command == BarCommandAppItem)
    {
        const auto list = m_mirror.menus.find(app);
        if (list != m_mirror.menus.end())
        {
            m_connection.AppMenuChoose(app, list->second.serial, row.argument);
        }
    }
    else if (row.command == BarCommandAppHide)
    {
        HideApp(app);
    }
    else if (row.command == BarCommandAppQuit)
    {
        Quit(app);
    }
    else if (row.command == BarCommandAppForceQuit)
    {
        ForceQuit(app);
    }
    else if (row.command == BarCommandNewWindow)
    {
        OpenWindow(app);
    }
    else if (row.command == "window.minimize")
    {
        Minimize(window);
    }
    else if (row.command == "window.close")
    {
        m_connection.ShellAct(Wire::ActionClose, window, 0, 0);
    }
    else if (row.command == "desktop.show")
    {
        m_connection.ShellAct(Wire::ActionShowDesktop, 0, 0, 0);
    }
    else if (row.command == BarCommandOpenSettings)
    {
        Launch("settings");
    }
    else if (row.command == BarCommandWorkspaceSettings)
    {
        LaunchWithNote("settings", "workspaces");
    }
    else if (row.command == "workspace.go")
    {
        GoToWorkspace(row.argument);
    }
    else if (row.command == "workspace.remove")
    {
        RemoveWorkspace(row.argument);
    }
    else
    {
        RunBarCommand(row);
    }
}

UI::Window* ShellApp::OpenDialogLayer()
{
    const uint32_t width = m_connection.OutputWidth();
    const uint32_t height = m_connection.OutputHeight();
    if (width == 0 || height == 0)
    {
        return nullptr;
    }
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerModal;
    placement.edges = 15;
    placement.keyboard = Wire::KeyboardWhileMapped;
    return m_application.OpenLayer(placement,
                                   {static_cast<int32_t>(width), static_cast<int32_t>(height)});
}

void ShellApp::EndSession(uint32_t kind)
{
    m_end_asked = kind & ~Session::EndAnyway;
    Session::Answer answer;
    const Session::AskError error = m_options.desktop != nullptr
                                        ? m_options.desktop->EndSession(kind, &answer)
                                        : Session::AskEndSession(kind, &answer);
    Say("end session %u %s", kind,
        error == Session::AskError::None ? Session::LaunchStatusText(answer.status) : "not asked");
}

void ShellApp::RunBarCommand(const BarRow& row)
{
    if (row.command == "system.about")
    {
        m_menus.Release();
        m_dialogs.About();
    }
    else if (row.command == BarCommandForceQuitList)
    {
        m_menus.Release();
        m_dialogs.ForceQuitList();
    }
    else if (row.command == "session.restart")
    {
        m_dialogs.Confirm(Session::EndRestart);
    }
    else if (row.command == "session.shutdown")
    {
        m_dialogs.Confirm(Session::EndShutDown);
    }
    else if (row.command == "session.logout")
    {
        m_dialogs.Confirm(Session::EndLogOut);
    }
    else if (!RunCommandById(row.command, row.argument, Context(), *this))
    {
        const std::string command(row.command);
        Say("command %s %u not wired", Plain(command.c_str()).c_str(), row.argument);
    }
}

void ShellApp::Launch(std::string_view id)
{
    LaunchWithNote(id, {});
}

void ShellApp::ShowScreenshot(const std::string& path)
{
    const int descriptor = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
    struct stat status;
    if (descriptor >= 0 && fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode))
    {
        Session::LaunchWith with;
        with.documents.push_back({path, descriptor});
        LaunchWithRequest("viewer", with);
        close(descriptor);
        return;
    }
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    LaunchWithNote("files", path.substr(0, path.rfind('/')));
}

void ShellApp::LaunchWithNote(std::string_view id, std::string_view note)
{
    Session::LaunchWith with;
    with.has_note = !note.empty();
    with.note = std::string(note);
    LaunchWithRequest(id, with);
}

void ShellApp::LaunchWithRequest(std::string_view id, const Session::LaunchWith& with)
{
    const std::string name(id);
    Session::Answer answer;
    // A viewer already open would drop the document, so a picture gets its own.
    const Session::AskError error =
        m_options.desktop != nullptr
            ? m_options.desktop->Launch(name.c_str(), with, &answer)
            : Session::AskLaunchWith(name.c_str(), !with.documents.empty(), with, &answer);
    Say("dock launch %s %s", Plain(name.c_str()).c_str(),
        error == Session::AskError::None ? Session::LaunchStatusText(answer.status) : "not asked");
    if (error == Session::AskError::None &&
        (answer.status == Session::LaunchStatus::Started ||
         answer.status == Session::LaunchStatus::AlreadyRunning))
    {
        const Session::AppEntry* entry = m_registry.Find(name);
        if (entry != nullptr && (entry->flags & Session::AppHidden) == 0)
        {
            NoteFeatherRecent(id);
        }
    }
    if (error == Session::AskError::None && answer.status == Session::LaunchStatus::Started)
    {
        const Session::AppEntry* entry = m_registry.Find(name);
        if (entry == nullptr || (entry->flags & Session::AppHidden) == 0)
        {
            m_dock.NoteLaunch(id, Now());
            RefreshDock();
        }
    }
    else if (error != Session::AskError::None ||
             answer.status != Session::LaunchStatus::AlreadyRunning)
    {
        std::string label = name;
        if (const Session::AppEntry* entry = m_registry.Find(name); entry != nullptr)
        {
            label = entry->name;
        }
        PostOwn(LaunchFailedText(Text::Foreign(label).Bytes(),
                                 error == Session::AskError::None
                                     ? Session::LaunchStatusText(answer.status)
                                     : "The desktop did not answer"));
    }
}

void ShellApp::TakeScreenshot(std::string selection)
{
    if (m_bar_window == nullptr)
    {
        return;
    }
    // Not now: a selection layer just closed is unmapped only after the running pass, and the
    // capture must not show it.
    m_bar_window->AddTimer(
        ScreenshotDelayMs,
        [this, selection = std::move(selection)]
        {
            m_screenshot_folder = m_settings.screenshot_folder;
            LaunchWithNote("screenshot",
                           selection + " to=" + Screenshot::FolderName(*m_screenshot_folder));
        });
}

void ShellApp::Activate(uint32_t window)
{
    Say("dock activate window %u", window);
    m_connection.ShellAct(Wire::ActionActivate, window, 0, 0);
}

void ShellApp::Minimize(uint32_t window)
{
    Say("dock minimize window %u", window);
    m_connection.ShellAct(Wire::ActionMinimize, window, 0, 0);
}

void ShellApp::OpenWindow(uint32_t app)
{
    Say("dock open window app %u", app);
    m_connection.ShellAct(Wire::ActionOpenWindow, 0, app, 0);
}

void ShellApp::Quit(uint32_t app)
{
    Say("dock quit app %u", app);
    m_connection.ShellAct(Wire::ActionQuit, 0, app, 0);
}

void ShellApp::ForceQuit(uint32_t app)
{
    Say("dock force quit app %u", app);
    m_connection.ShellAct(Wire::ActionForceQuit, 0, app, 0);
}

void ShellApp::HideApp(uint32_t app)
{
    Say("dock hide app %u", app);
    m_connection.ShellAct(Wire::ActionHideApp, 0, app, 0);
}

void ShellApp::PinsChanged(const std::vector<std::string>& pinned)
{
    std::string list;
    for (const std::string& id : pinned)
    {
        list += (list.empty() ? "" : ",") + id;
    }
    Say("dock pins %s", Plain(list.c_str()).c_str());
    m_settings.dock_items = pinned;
    SettingsChanged();
    RefreshDock();
}

void ShellApp::Notify(const std::string& text)
{
    Say("dock notice \"%s\"", Plain(text.c_str()).c_str());
    PostOwn(text);
}

void ShellApp::OnShellState(const Wire::ShellState& body)
{
    const uint32_t focused = m_mirror.state.focused_window;
    m_mirror.OnShellState(body);
    if (body.focused_window != focused)
    {
        LeaveDesk();
    }
    SetLocked((body.flags & Wire::ShellLocked) != 0);
    RefreshDock();
    RefreshBar();
    Say("state workspace %u of %u focused window %u app %u flags %u", body.workspace,
        body.workspace_count, body.focused_window, body.focused_app, body.flags);
}

void ShellApp::OnShellWindow(uint32_t window, const Wire::ShellWindow& body)
{
    m_mirror.OnShellWindow(window, body);
    m_capture.Refresh();
    RefreshDock();
    RefreshBar();
    RefreshQuill();
    Say("window %u app %u flags %u workspace %u zone %u order %u \"%s\"", window, body.app,
        body.flags, body.workspace, body.zone, body.order, Plain(body.title).c_str());
}

void ShellApp::OnShellWindowGone(uint32_t window)
{
    m_mirror.OnShellWindowGone(window);
    m_capture.Refresh();
    RefreshDock();
    RefreshBar();
    RefreshQuill();
    Say("window %u gone", window);
}

void ShellApp::OnShellApp(uint32_t app, const Wire::ShellApp& body)
{
    m_mirror.OnShellApp(app, body);
    m_dialogs.Refresh();
    RefreshDock();
    RefreshBar();
    Say("app %u %s flags %u windows %u", app, Plain(body.app_id).c_str(), body.flags, body.windows);
}

void ShellApp::OnShellAppGone(uint32_t app)
{
    m_mirror.OnShellAppGone(app);
    m_dialogs.Refresh();
    RefreshDock();
    RefreshBar();
    Say("app %u gone", app);
}

void ShellApp::OnShellHint(uint32_t kind, uint32_t value)
{
    m_mirror.OnShellHint(kind, value);
    Say("hint %u %u", kind, value);
    if (kind == Wire::HintAppStatus)
    {
        m_end_status = value;
        return;
    }
    if (kind == Wire::HintAppEndedBadly)
    {
        if (!m_mirror.hints.empty() && m_mirror.hints.back().app_known)
        {
            PostQuit(m_mirror.hints.back().app);
        }
        return;
    }
    if (kind == Wire::HintQuitRefused)
    {
        m_dialogs.SetRefuser(value);
        const auto app = m_mirror.apps.find(value);
        if (app != m_mirror.apps.end())
        {
            const std::string text =
                QuitRefusedText(AppLabel(app->second, m_registry), m_end_asked);
            Say("quit refused \"%s\"", Plain(text.c_str()).c_str());
            PostOwn(text);
        }
        return;
    }
    const std::string text = HintNoticeText(kind, value, {});
    if (!text.empty())
    {
        PostOwn(text);
    }
}

void ShellApp::OnAppMenuBegin(uint32_t app, const Wire::MenuBegin& body)
{
    m_mirror.OnAppMenuBegin(app, body);
}

void ShellApp::OnAppMenuItem(uint32_t app, const Wire::MenuItem& body)
{
    m_mirror.OnAppMenuItem(app, body);
}

void ShellApp::OnAppMenuEnd(uint32_t app, const Wire::MenuEnd& body)
{
    m_mirror.OnAppMenuEnd(app, body);
    Say("menu %u serial %u", app, body.serial);
    RefreshBar();
}

void ShellApp::OnAppMenuState(uint32_t app, const Wire::MenuState& body)
{
    m_mirror.OnAppMenuState(app, body);
    Say("menu-state %u serial %u id %u flags %u", app, body.serial, body.id, body.flags);
    RefreshBar();
}

void ShellApp::OnNotification(uint32_t app, const Wire::Notify& body)
{
    Say("notice %u %u \"%s\"", app, body.id, Plain(body.text).c_str());
    const int64_t now = Now();
    m_notices.Advance(now);
    if ((body.flags & Wire::NoticeShowFolder) != 0)
    {
        const char* home = getenv("HOME");
        const std::string folder =
            ScreenshotShowFolder(home != nullptr ? home : "", m_settings, m_screenshot_folder);
        const std::string file =
            (body.flags & Wire::NoticeShowFile) != 0
                ? ScreenshotShowFile(
                      folder, std::string_view(body.text, strnlen(body.text, sizeof(body.text))))
                : std::string();
        if (file.empty())
        {
            m_notices.Post(app, body, now, NoticeAction::ShowScreenshots, folder);
        }
        else
        {
            m_notices.Post(app, body, now, NoticeAction::ShowScreenshot, file);
        }
    }
    else
    {
        m_notices.Post(app, body, now);
    }
    NoticesChanged();
}

void ShellApp::OnShortcut(uint32_t id, uint32_t)
{
    Say("shortcut %u", id);
    switch (id)
    {
    case ShortcutQuitApp:
        m_dock.QuitFocused(*this);
        break;
    case ShortcutHideApp:
        m_dock.HideFocused(*this);
        break;
    case ShortcutFocusDock:
        FocusDock();
        break;
    case ShortcutFocusBar:
        m_menus.Focus();
        break;
    case ShortcutFeather:
        m_menus.ToggleFeather();
        break;
    case ShortcutForceQuit:
        m_menus.Release();
        m_dialogs.ForceQuitList();
        break;
    case ShortcutQuill:
        ToggleQuill();
        break;
    case ShortcutSettings:
        Launch("settings");
        break;
    case ShortcutScreenshot:
        m_capture.Close();
        TakeScreenshot("screen");
        break;
    case ShortcutSelection:
        m_capture.Open({static_cast<int32_t>(m_connection.OutputWidth()),
                        static_cast<int32_t>(m_connection.OutputHeight())});
        break;
    case ShortcutTestHang:
        kill(getpid(), SIGSTOP);
        break;
    case ShortcutTestKillCompositor:
        KillCompositor();
        break;
    case ShortcutTestDie:
        kill(getpid(), SIGKILL);
        break;
    default:
        break;
    }
}

CommandContext ShellApp::Context() const
{
    CommandContext context;
    context.workspace = m_mirror.state.workspace;
    context.workspace_count = m_mirror.state.workspace_count;
    context.theme_family = m_settings.theme_family;
    context.theme_mode = m_settings.theme_light ? ThemeMode::Light : ThemeMode::Dark;
    context.motion = m_settings.motion;
    context.window_buttons_left = m_settings.buttons_left;
    context.trash_items = m_trash == TrashContents::Full ? 1 : 0;
    const uint32_t window = TargetWindow();
    const auto found = m_mirror.windows.find(window);
    if (window != 0 && found != m_mirror.windows.end())
    {
        context.has_focus = true;
        context.focused_workspace = found->second.workspace;
        switch (found->second.zone)
        {
        case 1:
            context.focused_snap = Snap::Maximized;
            break;
        case 2:
            context.focused_snap = Snap::Left;
            break;
        case 3:
            context.focused_snap = Snap::Right;
            break;
        default:
            break;
        }
        const auto app = m_mirror.apps.find(found->second.app);
        context.focused_name =
            app != m_mirror.apps.end() ? AppLabel(app->second, m_registry) : std::string("App");
    }
    return context;
}

uint32_t ShellApp::TargetWindow() const
{
    return m_quill_running ? m_quill_window : m_mirror.state.focused_window;
}

void ShellApp::KillCompositor()
{
    User::ProcessInfo table[User::MaximumListedProcesses];
    const size_t count = User::ReadProcessTable(table, User::MaximumListedProcesses);
    for (size_t index = 0; index < count; ++index)
    {
        if (strcmp(table[index].name, "compositor") == 0 &&
            table[index].parent == static_cast<unsigned long long>(getppid()))
        {
            kill(static_cast<pid_t>(table[index].pid), SIGKILL);
        }
    }
}

void ShellApp::ToggleQuill()
{
    if (m_quill.IsOpen())
    {
        m_quill.Close();
        return;
    }
    OpenQuill();
}

void ShellApp::OpenQuill()
{
    if (m_dialogs.Open() || m_connection.OutputWidth() == 0)
    {
        return;
    }
    m_menus.Release();
    m_popover.Close();
    m_calendar.Close();
    m_network.Close();
    m_volume.Close();
    m_feather.Close();
    m_quill_window = m_mirror.state.focused_window;
    QuillSources sources = BuildQuillSources(m_mirror, m_registry, Context(),
                                             m_trash == TrashContents::Full, m_recent);
    m_quill_commands = std::move(sources.commands);
    m_quill.Open(sources.pools, "",
                 {static_cast<int32_t>(m_connection.OutputWidth()),
                  static_cast<int32_t>(m_connection.OutputHeight())});
}

void ShellApp::RefreshQuill()
{
    if (!m_quill.IsOpen())
    {
        return;
    }
    QuillSources sources = BuildQuillSources(m_mirror, m_registry, Context(),
                                             m_trash == TrashContents::Full, m_recent);
    m_quill_commands = std::move(sources.commands);
    m_quill.Refresh(sources.pools);
}

void ShellApp::NoteRecent(std::string_view id)
{
    const std::string name(id);
    m_recent.erase(std::remove(m_recent.begin(), m_recent.end(), name), m_recent.end());
    m_recent.insert(m_recent.begin(), name);
    constexpr size_t MaxRecent = 8;
    if (m_recent.size() > MaxRecent)
    {
        m_recent.resize(MaxRecent);
    }
}

void ShellApp::RunQuillItem(const Item& item, bool alternate)
{
    if (!item.enabled)
    {
        return;
    }
    const Pools& pools = m_quill.State().GetPools();
    const auto pick = [&](const std::vector<Candidate>& pool) -> const Candidate*
    {
        return item.source >= 0 && static_cast<size_t>(item.source) < pool.size()
                   ? &pool[static_cast<size_t>(item.source)]
                   : nullptr;
    };
    m_quill_running = true;
    switch (item.kind)
    {
    case ItemKind::Window:
        if (const Candidate* window = pick(pools.windows); window != nullptr)
        {
            const uint32_t id = static_cast<uint32_t>(strtoul(window->id.c_str(), nullptr, 10));
            m_connection.ShellAct(alternate ? Wire::ActionClose : Wire::ActionActivate, id, 0, 0);
        }
        break;
    case ItemKind::App:
        if (const Candidate* app = pick(pools.apps); app != nullptr)
        {
            Launch(app->id);
            NoteRecent(app->id);
        }
        break;
    case ItemKind::Command:
        if (item.source >= 0 && static_cast<size_t>(item.source) < m_quill_commands.size())
        {
            RunCommand(m_quill_commands[static_cast<size_t>(item.source)], Context(), *this);
        }
        break;
    case ItemKind::Setting:
        if (const Candidate* pane = pick(pools.settings); pane != nullptr)
        {
            LaunchWithNote("settings", pane->id);
        }
        else
        {
            Launch("settings");
        }
        break;
    case ItemKind::Run:
        LaunchWithNote("terminal", item.name);
        break;
    default:
        break;
    }
    m_quill_running = false;
}

void ShellApp::ApplyLook()
{
    m_connection.SetLook(LookOf(m_settings));
    SettingsChanged();
}

void ShellApp::SnapFocused(Snap snap)
{
    uint32_t zone = 0;
    switch (snap)
    {
    case Snap::Left:
        zone = 2;
        break;
    case Snap::Right:
        zone = 3;
        break;
    case Snap::Maximized:
        zone = 1;
        break;
    case Snap::None:
        break;
    }
    m_connection.ShellAct(Wire::ActionSnap, TargetWindow(), 0, zone);
}

void ShellApp::MinimizeFocused()
{
    m_connection.ShellAct(Wire::ActionMinimize, TargetWindow(), 0, 0);
}

void ShellApp::CloseFocused()
{
    m_connection.ShellAct(Wire::ActionClose, TargetWindow(), 0, 0);
}

void ShellApp::MoveFocusedToWorkspace(uint32_t workspace)
{
    m_connection.ShellAct(Wire::ActionMoveToWorkspace, TargetWindow(), 0, workspace);
}

void ShellApp::RemoveWorkspace(uint32_t workspace)
{
    const uint32_t count = m_bar.WorkspaceCount();
    if (count <= 1 || workspace < 1 || workspace > count)
    {
        return;
    }
    m_connection.ShellAct(Wire::ActionRemoveWorkspace, 0, 0, workspace);
    m_settings.workspaces = count - 1;
    Say("workspace %u removed", workspace);
    SettingsChanged();
}

void ShellApp::GoToWorkspace(uint32_t workspace)
{
    m_connection.ShellAct(Wire::ActionSetWorkspace, 0, 0, workspace);
}

void ShellApp::ShowDesktop()
{
    m_connection.ShellAct(Wire::ActionShowDesktop, 0, 0, 0);
}

void ShellApp::SetThemeFamily(uint32_t family)
{
    m_settings.theme_family = family;
    ApplyLook();
}

void ShellApp::SetThemeMode(ThemeMode mode)
{
    m_settings.theme_auto = false;
    m_settings.theme_light = mode == ThemeMode::Light;
    ApplyLook();
}

void ShellApp::OpenOverview()
{
    m_connection.ShellAct(Wire::ActionOverview, 0, 0, 0);
}

void ShellApp::SwitchWindow()
{
    m_connection.ShellAct(Wire::ActionSwitcher, 0, 0, 0);
}

void ShellApp::SetWindowButtonsLeft(bool left)
{
    m_settings.buttons_left = left;
    ApplyLook();
}

void ShellApp::SetMotion(bool on)
{
    m_settings.motion = on;
    ApplyLook();
}

void ShellApp::CustomizePanels()
{
    if (m_editing || m_bar_view == nullptr || m_locked)
    {
        return;
    }
    m_menus.Release();
    m_popover.Close();
    m_calendar.Close();
    m_network.Close();
    m_volume.Close();
    if (m_quill_window != 0)
    {
        ToggleQuill();
    }
    m_editing = true;
    m_bar_view->SetEditing(true);
    if (m_dock_view != nullptr)
    {
        RevealDock();
        m_dock_view->SetEditing(true);
    }
    m_edit.Open(static_cast<int32_t>(m_connection.OutputWidth()), m_bar.Status(), EditApps());
    Say("customize on");
}

void ShellApp::EndCustomize()
{
    if (!m_editing)
    {
        return;
    }
    m_editing = false;
    m_edit.Close();
    if (m_bar_view != nullptr)
    {
        m_bar_view->SetEditing(false);
    }
    if (m_dock_view != nullptr)
    {
        m_dock_view->SetEditing(false);
        ArmDockHide();
    }
    Say("customize off");
}

void ShellApp::ApplyBarItems()
{
    std::vector<BarItemKind> status;
    for (const std::string& name : m_settings.bar_items)
    {
        if (const std::optional<BarItemKind> kind = BarStatusKind(name))
        {
            status.push_back(*kind);
        }
    }
    m_bar.SetStatus(status);
}

void ShellApp::BarItemsChanged()
{
    std::string list;
    m_settings.bar_items.clear();
    for (const BarItemKind kind : m_bar.Status())
    {
        m_settings.bar_items.push_back(BarStatusName(kind));
        list += (list.empty() ? "" : ",") + std::string(BarStatusName(kind));
    }
    Say("bar items setting %s", list.empty() ? "-" : list.c_str());
    SettingsChanged();
    RefreshBar();
    RefreshEditBar();
}

std::vector<EditApp> ShellApp::EditApps() const
{
    std::vector<EditApp> apps;
    for (const std::string& id : m_dock.Unpinned(m_registry))
    {
        if (const Session::AppEntry* entry = m_registry.Find(id))
        {
            apps.push_back({id, entry->name});
        }
    }
    return apps;
}

void ShellApp::RefreshEditBar()
{
    if (m_editing)
    {
        m_edit.Refresh(m_bar.Status(), EditApps());
    }
}

void ShellApp::ShowShortcuts()
{
    m_menus.Release();
    m_feather.Close();
    m_dialogs.Shortcuts();
}

void ShellApp::ShowAbout()
{
    m_menus.Release();
    m_dialogs.About();
}

void ShellApp::LockScreen()
{
    m_connection.ShellAct(Wire::ActionLock, 0, 0, 0);
}

void ShellApp::Sleep()
{
    PostOwn("Sleep is not available yet");
}

void ShellApp::LogOut()
{
    m_dialogs.Confirm(Session::EndLogOut);
}

void ShellApp::Restart()
{
    m_dialogs.Confirm(Session::EndRestart);
}

void ShellApp::ShutDown()
{
    m_dialogs.Confirm(Session::EndShutDown);
}

void ShellApp::OpenTrash()
{
    const char* home = getenv("HOME");
    if (home == nullptr || home[0] != '/')
    {
        Launch("files");
        return;
    }
    const std::string folder = std::string(home) + "/.trash/files";
    LaunchWithNote("files", folder);
}

void ShellApp::DropOnDock(size_t item, const UI::DropData& data)
{
    if (item >= m_dock.Items().size() || data.restricted)
    {
        return;
    }
    if (m_dock.Items()[item].kind == DockKind::Trash)
    {
        DropOnTrash(data);
        return;
    }
    // Copies: a launch rebuilds the dock's items.
    const std::string id = m_dock.Items()[item].id;
    const std::string app = m_dock.Items()[item].name;
    Session::LaunchWith with;
    std::string failed;
    const Session::AppEntry* entry = m_registry.Find(id);
    const char* home = getenv("HOME");
    const std::string confined_home =
        entry != nullptr && entry->confined && home != nullptr ? home : "";
    const DocumentDrop result = OpenDocuments(data.files, id, &with, &failed, confined_home);
    Say("drop app %s documents %zu result %d", Plain(id.c_str()).c_str(), with.documents.size(),
        static_cast<int>(result));
    if (result == DocumentDrop::Ready)
    {
        LaunchWithRequest(id, with);
        CloseDocuments(with);
        return;
    }
    const std::string reason =
        result == DocumentDrop::Changed ? "It changed since the drag started"
        : result == DocumentDrop::Unreadable
            ? "This file cannot be read"
            : std::string(Text::Foreign(app).Bytes()) + " does not open this file";
    PostOwn(LaunchFailedText(Text::Foreign(failed).Bytes(), reason));
}

void ShellApp::DropOnTrash(const UI::DropData& data)
{
    const char* home = getenv("HOME");
    if (data.restricted || home == nullptr || home[0] != '/')
    {
        return;
    }
    const time_t now = time(nullptr);
    struct tm parts;
    gmtime_r(&now, &parts);
    char date[32];
    snprintf(date, sizeof(date), "%04d-%02d-%02dT%02d:%02d:%02d", parts.tm_year + 1900,
             parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
    Trash::SystemFiles files;
    const FileDrop done = TrashDropped(files, home, data.files, date);
    Say("drop trash %zu of %zu", done.moved, data.files.size());
    if (!done.reason.empty())
    {
        PostOwn(TrashDropFailedText(Text::Foreign(done.failed).Bytes(), done.reason));
    }
    ReadTrash();
}

void ShellApp::DropOnHome(const UI::DropData& data)
{
    const char* home = getenv("HOME");
    if (data.restricted || home == nullptr || home[0] != '/')
    {
        return;
    }
    FilesApp::HostFiles files;
    const FileDrop done = MoveDropped(files, home, data.files);
    Say("drop home %zu of %zu", done.moved, data.files.size());
    if (!done.reason.empty())
    {
        PostOwn(HomeDropFailedText(Text::Foreign(done.failed).Bytes(), done.reason));
    }
}

void ShellApp::EmptyTrash()
{
    if (m_trash == TrashContents::Empty)
    {
        PostOwn(TrashAlreadyEmptyText());
        return;
    }
    m_dialogs.ConfirmEmptyTrash();
}

void ShellApp::ReadTrash()
{
    const char* home = getenv("HOME");
    Trash::SystemFiles files;
    m_trash = ReadTrashContents(files, home != nullptr ? home : "");
    m_dock.SetTrashFull(m_trash == TrashContents::Full);
    if (m_icons_view != nullptr && m_icons_view->TrashFull() != (m_trash == TrashContents::Full))
    {
        Say("desk trash full %d", m_trash == TrashContents::Full ? 1 : 0);
        m_icons_view->SetTrashFull(m_trash == TrashContents::Full);
    }
    RefreshDock();
    RefreshQuill();
}

void ShellApp::PollTrash()
{
    // An unchanged trash must not draw a frame (P4).
    const char* home = getenv("HOME");
    Trash::SystemFiles files;
    if (ReadTrashContents(files, home != nullptr ? home : "") != m_trash)
    {
        ReadTrash();
    }
}

// The trash poll also looks at the zone, so a new one shows in the bar without its own wakeup.
void ShellApp::PollZone()
{
    if (!ReloadZone(ClockSeconds()))
    {
        return;
    }
    Say("time zone changed");
    if (SyncAutoMode())
    {
        m_connection.SetLook(LookOf(m_settings));
    }
    m_calendar.Refresh(ClockSeconds());
    RefreshBar();
}

void ShellApp::RunTrashEmpty()
{
    if (m_trash_child != 0)
    {
        return;
    }
    char program[] = "trash";
    char verb[] = "empty";
    char* arguments[] = {program, verb, nullptr};
    // Only HOME matters to `trash`; the host has no `environ` declaration to pass on.
    const char* home = getenv("HOME");
    std::string home_entry = std::string("HOME=") + (home != nullptr ? home : "");
    char* environment[] = {home_entry.data(), nullptr};
    pid_t child = 0;
    if (posix_spawn(&child, "/system/trash", nullptr, nullptr, arguments, environment) != 0)
    {
        PostOwn(TrashEmptyFailedText());
        return;
    }
    Say("trash empty started pid %d", static_cast<int>(child));
    m_trash_child = static_cast<int>(child);
    m_trash_timer =
        m_bar_window != nullptr ? m_bar_window->AddRepeating(100, [this] { TrashChildDue(); }) : 0;
}

void ShellApp::TrashChildDue()
{
    int status = 0;
    const pid_t done = waitpid(static_cast<pid_t>(m_trash_child), &status, WNOHANG);
    if (done == 0)
    {
        return;
    }
    if (m_bar_window != nullptr && m_trash_timer != 0)
    {
        m_bar_window->CancelTimer(m_trash_timer);
    }
    m_trash_timer = 0;
    m_trash_child = 0;
    const bool ok = done > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    Say("trash empty %s", ok ? "done" : "failed");
    PostOwn(ok ? TrashEmptiedText() : TrashEmptyFailedText());
    ReadTrash();
}

} // namespace FeatherOS::Desktop::Shell

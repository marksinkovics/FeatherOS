#ifndef FEATHEROS_USER_APPS_SETTINGS_VIEW_H
#define FEATHEROS_USER_APPS_SETTINGS_VIEW_H

#include "facts.h"
#include "model.h"
#include "privacy.h"
#include "system_rows.h"

#include "user/desktop/settings/panes.h"
#include "user/desktop/wire/messages.h"
#include "user/init_query.h"
#include "user/ui/admin_dialog.h"
#include "user/ui/admin_runner.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/navigation_stack.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/combo_box.h"
#include "user/ui/controls/segmented.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/slider.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <cerrno>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::SettingsApp
{

constexpr UI::Size WindowSize{640, 500};
constexpr size_t GoMenu = 1;
constexpr size_t BackRow = 1;
// The bar, a title bar and the default dock's zone, in design pixels.
constexpr int32_t WindowReservedHeight = 122;
// WindowSize, lower where the output cannot hold it between the bar and the dock (200% of 1080
// rows); the panes scroll. `output_height` is device pixels, 0 when unknown.
UI::Size WindowSizeFor(int32_t output_height, int32_t scale);
// A read-only pane reads its facts again this often, so a plugged disk shows up.
constexpr uint32_t FactsMs = 2000;

// Where asks go and what time it is; the program sends a SettingSet, a test records.
class Link
{
public:
    virtual ~Link() = default;
    virtual bool Send(const Outgoing& ask) = 0;
    virtual int64_t NowMs() = 0;
    // The system's facts for the read-only panes; empty where the link has none.
    virtual Facts ReadFacts()
    {
        return {};
    }
    // Whether this program may eject a disk itself; without it the administrator is asked.
    virtual bool MayEject()
    {
        return false;
    }
    // Ejects the disk (a name from /proc/partitions); 0 or an errno.
    virtual int Eject(const std::string&)
    {
        return EPERM;
    }
    // Plays the Sound pane's tone.
    virtual void TestSound() {}
    // Asks `desktop` to mount, unmount (a volume's name) or eject (a disk's name), with
    // Session::Removable* as `action`; 0, EPERM for a refusal, or the errno of the failed call.
    virtual int Removable(uint32_t, const std::string&)
    {
        return EPERM;
    }
    // The names the zone list offers.
    virtual std::vector<std::string> ZoneNames()
    {
        return {};
    }
    // The administrator's rows need both; without one of them they are disabled (I10).
    virtual User::Init::Lister* Services()
    {
        return nullptr;
    }
    virtual UI::AdminRunner* Runner()
    {
        return nullptr;
    }
    // The Privacy pane: the confined apps of the registry with /etc/grants/<uid>, and the change
    // sent to `desktop` (true when it answered Started).
    virtual PrivacyState ReadPrivacy()
    {
        return {};
    }
    virtual bool ChangeGrant(const Desktop::Session::GrantChange&)
    {
        return false;
    }
    // A widening asks the user in a guarded window first (folder-grants.md D8); `done` gets
    // whether they allowed it, at once or later.
    // The Display pane's resolution: asks the compositor for the modes (answered to HeardModes),
    // applies one for a trial, answers the trial. False when the request could not be sent.
    virtual bool RequestModes()
    {
        return false;
    }
    virtual bool SetMode(uint32_t /*width*/, uint32_t /*height*/)
    {
        return false;
    }
    virtual bool AnswerMode(bool /*keep*/)
    {
        return false;
    }
    // Asks whether to keep a mode in a window of its own; `done` gets the answer, false when the
    // window is closed. EndConfirmMode closes it without an answer.
    virtual void ConfirmMode(const std::string& /*text*/, const std::function<void(bool)>& done)
    {
        done(false);
    }
    virtual void EndConfirmMode() {}
    virtual void ConfirmGrant(const std::string& /*title*/, const std::string& /*text*/,
                              const std::function<void(bool)>& done)
    {
        done(false);
    }

protected:
    Link() = default;
    Link(const Link&) = default;
    Link& operator=(const Link&) = default;
};

// The window (design M44 1.6): a navigation stack whose root is the grid of the four groups and
// whose pushed screen is a pane with its rows. Rows are at most 560 wide. Changes go out at once; a
// row shows the shell's value, so a refused or unanswered change leaves the old one.
class View
{
public:
    // `finish` ends the window.
    View(UI::Window& window, Model& model, Link& link, std::function<void()> finish);
    View(const View&) = delete;
    View& operator=(const View&) = delete;
    ~View();

    void ShowGrid();
    // False, with the grid shown, for an id that is not in the pane table.
    bool ShowPane(std::string_view id);
    // A pane that is not in the table; it must outlive the view's use of it.
    void ShowPane(const Desktop::SettingsPanes::Pane& pane);
    // The open pane's id, empty on the grid.
    const std::string& PaneId() const;

    void Heard(uint32_t serial, std::string_view text);
    void HeardModes(const Desktop::Wire::Modes& modes);
    void HeardModeResult(const Desktop::Wire::ModeResult& result);
    // Fires on the timer, and may be called at any time: expires and repeats asks, redraws rows.
    void Tick();

    const UI::MenuBarModel& Menus() const;
    // Called when a row of the menus changes, so the application sends them again.
    void SetOnMenusChanged(std::function<void()> callback);

    struct RowView
    {
        const Desktop::SettingsPanes::Row* row = nullptr;
        // A choice is one of these: segments for a few short options, else a drop-down.
        UI::SegmentedControl* choice = nullptr;
        UI::ComboBox* dropdown = nullptr;
        UI::Switch* toggle = nullptr;
        UI::Slider* slider = nullptr;
        UI::PushButton* button = nullptr;
        UI::TextField* entry = nullptr;
        UI::PushButton* apply = nullptr;
        UI::Label* note = nullptr;
        // The zone row's matches, hidden while there are none.
        UI::ListView* list = nullptr;
        UI::Label* count = nullptr;
    };
    const std::vector<RowView>& Rows() const;
    // The facts a read-only pane lists; empty for any other.
    const std::vector<InfoRow>& Info() const;

private:
    void BuildRoot();
    void LeavePane();
    std::unique_ptr<UI::Box> BuildGridBody();
    void FillGrid();
    void OpenFirstMatch();
    void BuildPane(const Desktop::SettingsPanes::Pane& pane, bool animate = false);
    void BuildRow(UI::Widget& box, const Desktop::SettingsPanes::Row& row);
    void BuildAdminRow(UI::Widget& box, const Desktop::SettingsPanes::Row& row);
    void AddChoice(UI::Box& cell, RowView& view, const Desktop::SettingsPanes::Row& row);
    void BuildPrivacy(UI::Widget& page);
    void BuildPrivacyApp(UI::Widget& page, const PrivacyApp& app);
    void SendGrant(const Desktop::Session::GrantChange& change);
    void RequestGrant(const PrivacyApp& app, const Desktop::Session::GrantChange& change);
    std::span<const Desktop::SettingsPanes::Row>
    RowsOf(const Desktop::SettingsPanes::Pane& pane) const;
    std::string ServicesStatus() const;
    std::string ServiceSignature() const;
    bool SyncServices(bool force);
    void OpenPane(const Desktop::SettingsPanes::Pane& pane, bool animate);
    void BuildMenus();
    void Refresh();
    void Change(const RowView& view, std::string_view value);
    void Send(const Outgoing& ask);
    // `again` also asks the rows whose last ask was not answered with a value.
    void AskPane(const Desktop::SettingsPanes::Pane& pane, bool again);
    void EjectDisk(const std::string& disk);
    void DiskEjected(const std::string& note);
    void ChangeMount(uint32_t action, const std::string& volume);
    void Rearm();
    void RearmFacts();
    void RefreshAdmin(size_t index);
    void BuildModeRow(UI::Widget& box, const Desktop::SettingsPanes::Row& row);
    void RefreshMode(size_t index);
    void ApplyMode(size_t index);
    void ShowModes();
    void AskAdmin(size_t index, bool on, std::string_view text);
    void SearchZones(size_t index);
    void ApplyZone(size_t index);
    void AdminEnded(bool succeeded);
    void SystemFrame();
    void ReadSystem();
    void BeginList();
    void PollList();
    void StopList();
    void ListAgain();

    UI::Window& m_window;
    Model& m_model;
    Link& m_link;
    std::function<void()> m_finish;
    UI::MenuBarModel m_menus;
    std::function<void()> m_on_menus_changed;
    std::string m_pane;
    const Desktop::SettingsPanes::Pane* m_current = nullptr;
    std::string m_query;
    UI::TextField* m_search = nullptr;
    UI::Box* m_grid_page = nullptr;
    UI::Box* m_grid_body = nullptr;
    UI::NavigationStack* m_stack = nullptr;
    // The pushed screen of the open pane; a rebuild swaps its content instead of pushing again.
    UI::ScrollView* m_pane_scroll = nullptr;
    std::vector<RowView> m_rows;
    bool m_refreshing = false;
    uint32_t m_timer = 0;
    std::vector<InfoRow> m_info;
    uint32_t m_facts_timer = 0;
    // How the last eject ended, shown on the Disks pane.
    std::string m_disk_note;
    uint32_t m_eject_timer = 0;
    PrivacyState m_privacy;
    // How the last grant change ended, shown on the Privacy pane.
    std::string m_grant_note;
    uint32_t m_grant_timer = 0;

    class Pulse;
    struct AdminRow
    {
        std::string shown;
        bool force = true;
    };
    struct Asked
    {
        std::string admin;
        bool on = false;
    };
    // The Services pane's rows come from init's list: the table lives here, its texts in the deque.
    struct ServiceText
    {
        std::string admin;
        std::string name;
    };
    std::deque<ServiceText> m_service_text;
    std::vector<Desktop::SettingsPanes::Row> m_service_rows;
    std::string m_service_signature;
    Pulse* m_pulse = nullptr;
    std::unique_ptr<UI::AdminDialog> m_dialog;
    std::vector<std::string> m_zones;
    // Kept while the pane is rebuilt for changed facts.
    std::string m_zone_query;
    SystemFacts m_system;
    Desktop::SoundState m_sound;
    std::vector<AdminRow> m_admin_rows;
    bool m_asking = false;
    Asked m_asked;
    uint32_t m_watch_timer = 0;
    bool m_listing = false;
    bool m_listed = false;
    uint32_t m_list_timer = 0;
    uint32_t m_again_timer = 0;
    struct ModeState
    {
        bool known = false;
        bool changeable = false;
        bool trial = false;
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<Desktop::Wire::ModeEntry> modes;
        std::string note;
    };
    ModeState m_mode;
};

} // namespace FeatherOS::SettingsApp

#endif

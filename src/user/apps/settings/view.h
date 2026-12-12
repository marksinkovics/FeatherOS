#ifndef FEATHEROS_USER_APPS_SETTINGS_VIEW_H
#define FEATHEROS_USER_APPS_SETTINGS_VIEW_H

#include "facts.h"
#include "model.h"

#include "user/desktop/settings/panes.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/segmented.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::SettingsApp
{

constexpr UI::Size WindowSize{640, 500};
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

protected:
    Link() = default;
    Link(const Link&) = default;
    Link& operator=(const Link&) = default;
};

// The window (design M44 1.6): the grid of the four groups, and a pane with "All Settings" and its
// rows. Rows are at most 560 wide. Changes go out at once; a row shows the shell's value, so a
// refused or unanswered change leaves the old one.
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
    // The open pane's id, empty on the grid.
    const std::string& PaneId() const;

    void Heard(uint32_t serial, std::string_view text);
    // Fires on the timer, and may be called at any time: expires and repeats asks, redraws rows.
    void Tick();

    const UI::MenuBarModel& Menus() const;

    struct RowView
    {
        const Desktop::SettingsPanes::Row* row = nullptr;
        UI::SegmentedControl* choice = nullptr;
        UI::Switch* toggle = nullptr;
        UI::Label* note = nullptr;
    };
    const std::vector<RowView>& Rows() const;
    // The facts a read-only pane lists; empty for any other.
    const std::vector<InfoRow>& Info() const;

private:
    void BuildGrid();
    std::unique_ptr<UI::Box> BuildGridBody();
    void FillGrid();
    void OpenFirstMatch();
    void BuildPane(const Desktop::SettingsPanes::Pane& pane);
    void BuildRow(UI::Widget& box, const Desktop::SettingsPanes::Row& row);
    void BuildMenus();
    void Refresh();
    void Change(const RowView& view, std::string_view value);
    void Send(const Outgoing& ask);
    void Rearm();
    void RearmFacts();

    UI::Window& m_window;
    Model& m_model;
    Link& m_link;
    std::function<void()> m_finish;
    UI::MenuBarModel m_menus;
    std::string m_pane;
    std::string m_query;
    UI::TextField* m_search = nullptr;
    UI::Box* m_grid_page = nullptr;
    UI::Box* m_grid_body = nullptr;
    std::vector<RowView> m_rows;
    bool m_refreshing = false;
    uint32_t m_timer = 0;
    std::vector<InfoRow> m_info;
    uint32_t m_facts_timer = 0;
};

} // namespace FeatherOS::SettingsApp

#endif

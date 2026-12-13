#ifndef FEATHEROS_USER_APPS_TASKS_VIEW_H
#define FEATHEROS_USER_APPS_TASKS_VIEW_H

#include "user/apps/tasks/end_task.h"
#include "user/apps/tasks/model.h"
#include "user/apps/tasks/sampler.h"
#include "user/apps/tasks/services.h"
#include "user/apps/tasks/system.h"
#include "user/ui/admin_dialog.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/sparkline.h"
#include "user/ui/controls/tab_view.h"
#include "user/ui/controls/table_view.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::TasksApp
{

constexpr UI::Size WindowSize{600, 430};
constexpr size_t MaximumCpuTiles = 16;
// The smallest top of the disk and network graphs, so that a trickle does not fill the graph.
constexpr uint64_t RateFloor = 64 * 1024;

// "12.3" for 123 tenths of a percent.
std::string FormatPercent(uint64_t permille);
// Mebibytes with one decimal and the unit: "12.5 MiB".
std::string FormatMebibytes(uint64_t kilobytes);
// The largest unit from B to GiB that keeps the number under 1024, one decimal above B.
std::string FormatSize(uint64_t bytes);
std::string FormatRate(uint64_t bytes_per_second);

// The Task Manager's window (design M44 1.7): Processes, Performance and Services.
// Files are read only when the window gets a frame (D33, I21).
class View
{
public:
    // `finish` ends the window. `source`, `names` and `system` outlive the view; with no `system`
    // End Task stays disabled and Services is empty and has no controls.
    View(UI::Window& window, Source& source, UserNames names, std::function<void()> finish,
         System* system = nullptr);
    View(const View&) = delete;
    View& operator=(const View&) = delete;
    ~View();

    const UI::MenuBarModel& Menus() const;

    const Model& GetModel() const;
    const Sampler& GetSampler() const;
    UI::TabView& Tabs();
    UI::TableView& Table();
    const std::string& CountText() const;
    const std::string& TotalText() const;

    // The tasks tab's index.
    static constexpr size_t ProcessesTab = 0;
    static constexpr size_t PerformanceTab = 1;
    static constexpr size_t ServicesTab = 2;
    static constexpr uint64_t ServicesPeriodMs = 5000;

    // What the Tasks role says of an app (D35): `id` is its connection's number, `process` the
    // process it runs in. A row of that process shows `name` and "Not responding".
    void SetApp(uint32_t id, uint64_t process, std::string name, bool unresponsive);
    void ForgetApp(uint32_t id);
    // What a click on a row does.
    void Choose(uint64_t pid);
    // The foot's End Task button and the sentence beside it.
    UI::PushButton& EndButton();
    const std::string& NoteText() const;
    // What a click on a service's row does.
    void ChooseService(const std::string& name);
    UI::PushButton& StartButton();
    UI::PushButton& StopButton();
    UI::PushButton& RestartButton();
    const std::string& ServicesReason() const;
    UI::TableView& ServicesTable();

    struct Tile
    {
        std::string name;
        UI::Label* value = nullptr;
        UI::Sparkline* graph = nullptr;
    };
    // The Performance tab's tiles: one per CPU, then Memory, Disk and Network.
    const std::vector<Tile>& Tiles() const;

private:
    class Pulse;
    class Host;

    void Build();
    void BuildMenus();
    void BuildTiles();
    std::unique_ptr<UI::Widget> BuildProcesses();
    std::unique_ptr<UI::Widget> BuildPerformance();
    std::unique_ptr<UI::Widget> BuildServices();
    void RefreshServices();
    void PollServices();
    void CancelServices();
    void ShowServices(const std::vector<ServiceInfo>& services);
    void UpdateServiceButtons();
    void AskService(User::Admin::Action action);
    void Relist();
    const ServiceInfo* SelectedService() const;
    void UpdateEnd();
    void AskEnd();
    void EndConfirmed(uint64_t pid, uint64_t start_ms, const std::string& name);
    void Escalate(uint32_t timer, uint64_t pid, uint64_t start_ms, const std::string& name);
    const Row* SelectedRow() const;
    std::string DisplayName(const Row& row) const;
    bool Unresponsive(const Row& row) const;
    void Frame(uint64_t now_ms);
    void Refresh();
    void RefreshProcesses();
    void RefreshTiles();

    UI::Window& m_window;
    std::function<void()> m_finish;
    System* m_system;
    UI::MenuBarModel m_menus;
    Model m_model;
    std::unique_ptr<Host> m_host;
    std::unique_ptr<Sampler> m_sampler;
    Pulse* m_pulse = nullptr;
    UI::TabView* m_tabs = nullptr;
    UI::TableView* m_table = nullptr;
    UI::Label* m_count = nullptr;
    UI::Label* m_total = nullptr;
    UI::Widget* m_grid = nullptr;
    std::vector<uint64_t> m_row_pids;
    std::vector<Tile> m_tiles;
    size_t m_cpu_tiles = 0;
    UI::PushButton* m_end = nullptr;
    UI::Label* m_note = nullptr;
    UI::PushButton* m_start = nullptr;
    UI::PushButton* m_stop = nullptr;
    UI::PushButton* m_restart = nullptr;
    UI::Label* m_services_reason = nullptr;
    UI::TableView* m_services = nullptr;
    std::unique_ptr<UI::AdminDialog> m_dialog;
    uint32_t m_list_timer = 0;
    uint32_t m_busy_timer = 0;
    uint32_t m_relist_timer = 0;
    bool m_listing = false;
    bool m_list_failed = false;
    bool m_relist = false;
    std::string m_notice;
    std::vector<ServiceInfo> m_service_rows;
    std::optional<uint64_t> m_services_at;
    uint64_t m_frame_ms = 0;
    std::vector<uint32_t> m_kill_timers;
    struct AppEntry
    {
        uint64_t process;
        std::string name;
        bool unresponsive;
    };
    std::map<uint32_t, AppEntry> m_apps;
};

} // namespace FeatherOS::TasksApp

#endif

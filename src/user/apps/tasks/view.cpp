#include "user/apps/tasks/view.h"

#include "user/ui/controls/button.h"

#include "user/ui/controls/scroll_view.h"
#include "user/ui/layout.h"
#include "user/ui/tokens.h"

#include <errno.h>
#include <signal.h>

#include <algorithm>
#include <map>
#include <utility>

namespace FeatherOS::TasksApp
{

namespace
{

constexpr int32_t Margin = 12;
constexpr int32_t Gap = 8;
constexpr int32_t TilePadding = 10;
constexpr int32_t TileGap = 6;
constexpr int32_t TileMinimumWidth = 230;
constexpr int32_t GridGap = 10;
constexpr size_t NameColumn = 0;
constexpr size_t PidColumn = 1;
constexpr size_t UserColumn = 2;
constexpr size_t CpuColumn = 3;
constexpr size_t MemoryColumn = 4;
constexpr size_t StateColumn = 5;
constexpr char NotResponding[] = "Not responding";
constexpr char Waiting[] = "Waiting for the administrator's answer.";
constexpr char ListFailed[] = "init did not answer.";
constexpr uint32_t RelistDelayMs = 2200;
constexpr uint32_t ListPollMs = 50;

std::string Decimal(uint64_t tenths)
{
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
}

uint64_t RoundedTenths(uint64_t value, uint64_t unit)
{
    return (value * 10 + unit / 2) / unit;
}

// A raised box with a border, a group for a reader.
class TileBox final : public UI::Box
{
public:
    TileBox() : Box(Direction::Column)
    {
        SetSpacing(TileGap);
        SetPadding({TilePadding, TilePadding, TilePadding, TilePadding});
        SetRole(UI::Role::Group);
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Rectangle bounds = Bounds();
        const UI::Rectangle box{0, 0, bounds.width, bounds.height};
        canvas.FillRoundedRectangle(box, Px(UI::RadiusSmall), context.theme.raised);
        canvas.StrokeRoundedRectangle(box, Px(UI::RadiusSmall), BorderWidth(context.theme),
                                      context.theme.line);
    }
};

UI::LayoutParams Grows()
{
    UI::LayoutParams params;
    params.stretch = 1;
    return params;
}

} // namespace

std::string FormatPercent(uint64_t permille)
{
    return Decimal(permille);
}

std::string FormatMebibytes(uint64_t kilobytes)
{
    return Decimal(RoundedTenths(kilobytes, 1024)) + " MiB";
}

std::string FormatSize(uint64_t bytes)
{
    if (bytes < 1024)
    {
        return std::to_string(bytes) + " B";
    }
    static constexpr const char* Units[] = {"KiB", "MiB", "GiB"};
    uint64_t unit = 1024;
    size_t index = 0;
    while (index + 1 < 3 && bytes >= unit * 1024 - unit / 20)
    {
        unit *= 1024;
        ++index;
    }
    return Decimal(RoundedTenths(bytes, unit)) + " " + Units[index];
}

std::string FormatRate(uint64_t bytes_per_second)
{
    return FormatSize(bytes_per_second) + "/s";
}

// The tree's root: it is what the frame event reaches (Widget::OnAnimate), and the timer's owner.
class View::Pulse final : public UI::Box
{
public:
    Pulse() : Box(Direction::Column) {}

    void SetOnFrame(std::function<void(uint64_t)> on_frame)
    {
        m_on_frame = std::move(on_frame);
    }

    bool OnAnimate(uint64_t now_ms) override
    {
        if (m_on_frame)
        {
            m_on_frame(now_ms);
        }
        return false;
    }

private:
    std::function<void(uint64_t)> m_on_frame;
};

class View::Host final : public SamplerHost
{
public:
    Host(UI::Window& window, Source& source) : m_window(window), m_source(source) {}

    void Bind(View::Pulse& pulse, Sampler& sampler)
    {
        m_pulse = &pulse;
        m_sampler = &sampler;
    }

    bool Read(Sample* sample) override
    {
        return m_source.Read(sample);
    }

    void After(uint32_t delay_ms) override
    {
        m_window.AddTimer(delay_ms, [this] { m_sampler->Elapsed(); }, m_pulse);
    }

    void RequestFrame() override
    {
        m_pulse->Animate();
    }

private:
    UI::Window& m_window;
    Source& m_source;
    View::Pulse* m_pulse = nullptr;
    Sampler* m_sampler = nullptr;
};

View::View(UI::Window& window, Source& source, UserNames names, std::function<void()> finish,
           System* system)
    : m_window(window), m_finish(std::move(finish)), m_system(system), m_model(std::move(names)),
      m_host(std::make_unique<Host>(window, source)),
      m_sampler(std::make_unique<Sampler>(*m_host, m_model))
{
    // Rows sit in the table in the order they first appeared, which is the order of their IDs.
    m_model.SortBy(Column::Pid, false);
    Build();
    BuildMenus();
}

View::~View()
{
    for (const uint32_t timer : m_kill_timers)
    {
        m_window.CancelTimer(timer);
    }
    for (const uint32_t timer : {m_list_timer, m_busy_timer, m_relist_timer})
    {
        if (timer != 0)
        {
            m_window.CancelTimer(timer);
        }
    }
}

void View::Build()
{
    auto pulse = std::make_unique<Pulse>();
    m_pulse = pulse.get();
    pulse->SetRole(UI::Role::Window);
    pulse->SetLabel("Task Manager");
    auto tabs = std::make_unique<UI::TabView>();
    tabs->SetLayout(Grows());
    m_tabs = tabs.get();
    tabs->AddTab("Processes", BuildProcesses());
    tabs->AddTab("Performance", BuildPerformance());
    tabs->AddTab("Services", BuildServices());
    tabs->SetOnChanged(
        [this](size_t tab)
        {
            if (tab == ServicesTab)
            {
                RefreshServices();
            }
            else
            {
                CancelServices();
            }
        });
    pulse->Add(std::move(tabs));
    m_window.GetRoot().SetContent(std::move(pulse));
    m_host->Bind(*m_pulse, *m_sampler);
    m_pulse->SetOnFrame([this](uint64_t now_ms) { Frame(now_ms); });
    // The first frame reads; nothing is read before it.
    m_host->RequestFrame();
}

std::unique_ptr<UI::Widget> View::BuildProcesses()
{
    auto page = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    page->SetSpacing(Gap);
    page->SetPadding({Margin, Margin, Margin, Margin});
    auto table = std::make_unique<UI::TableView>();
    table->SetLabel("Processes");
    table->AddColumn("Name");
    table->AddColumn("PID", UI::TableView::ColumnKind::Number);
    table->AddColumn("User");
    table->AddColumn("CPU %", UI::TableView::ColumnKind::Number);
    table->AddColumn("Memory", UI::TableView::ColumnKind::Number);
    table->AddColumn("State");
    table->SortBy(CpuColumn, false);
    table->SetLayout(Grows());
    table->SetOnChanged(
        [this](size_t row)
        {
            if (row < m_row_pids.size())
            {
                Choose(m_row_pids[row]);
            }
        });
    m_table = table.get();
    page->Add(std::move(table));
    auto foot = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    foot->SetSpacing(Gap);
    auto count = std::make_unique<UI::Label>("0 processes", UI::TypeRole::Body, UI::Tone::Muted);
    m_count = count.get();
    foot->Add(std::move(count));
    auto note = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    note->SetLayout(Grows());
    m_note = note.get();
    foot->Add(std::move(note));
    auto total = std::make_unique<UI::Label>("CPU 0.0%", UI::TypeRole::Body, UI::Tone::Muted);
    m_total = total.get();
    foot->Add(std::move(total));
    auto end = std::make_unique<UI::PushButton>("End Task", UI::ButtonKind::Destructive);
    end->SetEnabled(false);
    end->SetOnActivated([this] { AskEnd(); });
    m_end = end.get();
    foot->Add(std::move(end));
    page->Add(std::move(foot));
    UpdateEnd();
    return page;
}

std::unique_ptr<UI::Widget> View::BuildServices()
{
    auto page = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    page->SetSpacing(Gap);
    page->SetPadding({Margin, Margin, Margin, Margin});
    auto table = std::make_unique<UI::TableView>();
    table->SetLabel("Services");
    table->AddColumn("Name");
    table->AddColumn("State");
    table->AddColumn("At boot");
    table->SetLayout(Grows());
    table->SetOnChanged([this](size_t) { UpdateServiceButtons(); });
    m_services = table.get();
    page->Add(std::move(table));
    auto foot = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    foot->SetSpacing(Gap);
    auto reason =
        std::make_unique<UI::Label>("Select a service.", UI::TypeRole::Body, UI::Tone::Muted);
    reason->SetLayout(Grows());
    m_services_reason = reason.get();
    foot->Add(std::move(reason));
    const struct
    {
        const char* text;
        UI::PushButton** slot;
        User::Admin::Action action;
    } buttons[] = {{"Start", &m_start, User::Admin::Action::StartService},
                   {"Stop", &m_stop, User::Admin::Action::StopService},
                   {"Restart", &m_restart, User::Admin::Action::RestartService}};
    for (const auto& entry : buttons)
    {
        auto button = std::make_unique<UI::PushButton>(entry.text);
        button->SetEnabled(false);
        const User::Admin::Action action = entry.action;
        button->SetOnActivated([this, action] { AskService(action); });
        *entry.slot = button.get();
        foot->Add(std::move(button));
    }
    page->Add(std::move(foot));
    if (m_system != nullptr && m_system->Runner() != nullptr)
    {
        m_dialog = std::make_unique<UI::AdminDialog>(m_window, *m_system->Runner());
    }
    return page;
}

std::unique_ptr<UI::Widget> View::BuildPerformance()
{
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Performance");
    scroll->SetScrollAxes(false, true);
    scroll->SetLayout(Grows());
    auto grid = std::make_unique<UI::GridLayout>();
    grid->SetMinimumColumnWidth(TileMinimumWidth);
    grid->SetGaps(GridGap, GridGap);
    grid->SetPadding({Margin, Margin, Margin, Margin});
    m_grid = grid.get();
    scroll->SetContent(std::move(grid));
    BuildTiles();
    return scroll;
}

void View::BuildTiles()
{
    while (m_grid->ChildCount() > 0)
    {
        m_grid->Remove(*m_grid->ChildAt(m_grid->ChildCount() - 1));
    }
    m_tiles.clear();
    m_cpu_tiles = std::min(m_model.Cpus(), MaximumCpuTiles);
    std::vector<std::string> names;
    names.reserve(m_cpu_tiles);
    for (size_t cpu = 0; cpu < m_cpu_tiles; ++cpu)
    {
        names.push_back("CPU " + std::to_string(cpu));
    }
    for (const char* name : {"Memory", "Disk", "Network"})
    {
        names.emplace_back(name);
    }
    for (const std::string& name : names)
    {
        auto tile = std::make_unique<TileBox>();
        tile->SetLabel(name);
        auto head = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        auto title = std::make_unique<UI::Label>(name, UI::TypeRole::Body);
        head->Add(std::move(title));
        auto value = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
        UI::Label* shown = value.get();
        head->Add(std::move(value));
        tile->Add(std::move(head));
        auto graph = std::make_unique<UI::Sparkline>();
        graph->SetLabel(name + " history");
        UI::Sparkline* line = graph.get();
        tile->Add(std::move(graph));
        m_grid->Add(std::move(tile));
        m_tiles.push_back({name, shown, line});
    }
}

void View::BuildMenus()
{
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("Close", [this] { m_finish(); }).shortcut = "Super+W";
}

void View::Frame(uint64_t now_ms)
{
    m_frame_ms = now_ms;
    if (m_sampler->Frame(now_ms))
    {
        Refresh();
    }
    if (m_tabs->Selected() == ServicesTab &&
        (m_relist || !m_services_at || now_ms - *m_services_at >= ServicesPeriodMs))
    {
        RefreshServices();
    }
}

void View::RefreshServices()
{
    User::Init::Lister* lister = m_system == nullptr ? nullptr : m_system->Services();
    if (lister == nullptr || m_listing)
    {
        return;
    }
    m_relist = false;
    m_services_at = m_window.NowMs();
    m_listing = true;
    lister->Begin(*m_services_at);
    m_list_timer = m_window.AddRepeating(ListPollMs, [this] { PollServices(); });
}

void View::PollServices()
{
    std::vector<User::Init::Entry> entries;
    const User::Init::ListStatus status = m_system->Services()->Poll(m_window.NowMs(), &entries);
    if (status == User::Init::ListStatus::Pending)
    {
        return;
    }
    m_window.CancelTimer(m_list_timer);
    m_list_timer = 0;
    m_listing = false;
    m_list_failed = status == User::Init::ListStatus::Failed;
    if (!m_list_failed)
    {
        std::vector<ServiceInfo> services;
        services.reserve(entries.size());
        for (const User::Init::Entry& entry : entries)
        {
            services.push_back(ServiceInfoOf(entry));
        }
        ShowServices(services);
    }
    UpdateServiceButtons();
    if (m_relist)
    {
        m_host->RequestFrame();
    }
}

void View::CancelServices()
{
    if (!m_listing)
    {
        return;
    }
    m_window.CancelTimer(m_list_timer);
    m_list_timer = 0;
    m_listing = false;
    m_system->Services()->Cancel();
}

void View::ShowServices(const std::vector<ServiceInfo>& services)
{
    if (services == m_service_rows)
    {
        return;
    }
    const ServiceInfo* kept = SelectedService();
    const std::string selected = kept == nullptr ? std::string() : kept->name;
    while (m_services->RowCount() > 0)
    {
        m_services->RemoveRow(m_services->RowCount() - 1);
    }
    for (const ServiceInfo& service : services)
    {
        m_services->AddRow({service.name, StateWord(service), AtBootWord(service)});
    }
    m_service_rows = services;
    for (size_t row = 0; row < services.size() && !selected.empty(); ++row)
    {
        if (services[row].name == selected)
        {
            m_services->SetSelected(row);
        }
    }
}

const ServiceInfo* View::SelectedService() const
{
    const size_t row = m_services->Selected();
    if (row >= m_services->RowCount())
    {
        return nullptr;
    }
    const std::string& name = m_services->Cell(row, 0);
    for (const ServiceInfo& service : m_service_rows)
    {
        if (service.name == name)
        {
            return &service;
        }
    }
    return nullptr;
}

void View::UpdateServiceButtons()
{
    Buttons buttons = ButtonsFor(SelectedService());
    if (m_list_failed)
    {
        buttons = {false, false, false, ListFailed};
    }
    else if (m_dialog != nullptr && m_dialog->Busy())
    {
        buttons = {false, false, false, Waiting};
    }
    else if (m_dialog == nullptr)
    {
        buttons.start = buttons.stop = buttons.restart = false;
    }
    m_start->SetEnabled(buttons.start);
    m_stop->SetEnabled(buttons.stop);
    m_restart->SetEnabled(buttons.restart);
    m_services_reason->SetText(buttons.reason);
}

void View::AskService(User::Admin::Action action)
{
    const ServiceInfo* service = SelectedService();
    if (m_dialog == nullptr || service == nullptr || service->core || m_list_failed)
    {
        return;
    }
    const bool asked = m_dialog->Ask(action, service->name,
                                     [this](const UI::AdminResult& result)
                                     {
                                         UpdateServiceButtons();
                                         if (result.ok)
                                         {
                                             Relist();
                                         }
                                     });
    if (!asked)
    {
        return;
    }
    UpdateServiceButtons();
    // Cancel and Escape end the request without an answer.
    m_window.CancelTimer(m_busy_timer);
    m_busy_timer = m_window.AddRepeating(ListPollMs,
                                         [this]
                                         {
                                             if (!m_dialog->Busy())
                                             {
                                                 m_window.CancelTimer(m_busy_timer);
                                                 m_busy_timer = 0;
                                                 UpdateServiceButtons();
                                             }
                                         });
}

void View::Relist()
{
    m_relist = true;
    m_host->RequestFrame();
    m_window.CancelTimer(m_relist_timer);
    m_relist_timer = m_window.AddTimer(RelistDelayMs,
                                       [this]
                                       {
                                           m_relist = true;
                                           m_host->RequestFrame();
                                       });
}

const Row* View::SelectedRow() const
{
    const std::optional<size_t> index = m_model.SelectedIndex();
    return index ? &m_model.Rows()[*index] : nullptr;
}

std::string View::DisplayName(const Row& row) const
{
    for (const auto& entry : m_apps)
    {
        if (entry.second.process == row.pid && !entry.second.name.empty())
        {
            return entry.second.name;
        }
    }
    return row.name;
}

bool View::Unresponsive(const Row& row) const
{
    for (const auto& entry : m_apps)
    {
        if (entry.second.process == row.pid && entry.second.unresponsive)
        {
            return true;
        }
    }
    return false;
}

void View::SetApp(uint32_t id, uint64_t process, std::string name, bool unresponsive)
{
    m_apps[id] = {process, std::move(name), unresponsive};
    RefreshProcesses();
}

void View::ForgetApp(uint32_t id)
{
    if (m_apps.erase(id) != 0)
    {
        RefreshProcesses();
    }
}

void View::Choose(uint64_t pid)
{
    m_model.Select(pid);
    m_notice.clear();
    UpdateEnd();
}

void View::UpdateEnd()
{
    const Row* row = SelectedRow();
    EndDecision decision = m_system == nullptr
                               ? EndDecision{false, "Ending programs is not available."}
                               : DecideEnd(row, m_system->UserId());
    m_end->SetEnabled(decision.allowed);
    m_note->SetText(m_notice.empty() ? decision.reason : m_notice);
}

void View::AskEnd()
{
    const Row* row = SelectedRow();
    if (m_system == nullptr || row == nullptr || m_window.DialogOpen() ||
        !DecideEnd(row, m_system->UserId()).allowed)
    {
        return;
    }
    const uint64_t pid = row->pid;
    const uint64_t start = row->start_milliseconds;
    const std::string name = DisplayName(*row);
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"End Task", UI::ButtonKind::Destructive,
                       [this, pid, start, name] { EndConfirmed(pid, start, name); }});
    buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
    m_window.ShowDialog(QuestionTitle(name), QuestionBody(), std::move(buttons), {});
}

void View::EndConfirmed(uint64_t pid, uint64_t start_ms, const std::string& name)
{
    if (pid == InitPid)
    {
        return;
    }
    const int error = m_system->Signal(pid, SIGTERM);
    if (error != 0)
    {
        m_notice = SignalFailure(name, error);
        UpdateEnd();
        return;
    }
    m_notice = Ending(name);
    UpdateEnd();
    auto timer = std::make_shared<uint32_t>(0);
    *timer = m_window.AddTimer(
        KillAfterMs, [this, timer, pid, start_ms, name] { Escalate(*timer, pid, start_ms, name); },
        m_pulse);
    m_kill_timers.push_back(*timer);
}

void View::Escalate(uint32_t timer, uint64_t pid, uint64_t start_ms, const std::string& name)
{
    m_kill_timers.erase(std::remove(m_kill_timers.begin(), m_kill_timers.end(), timer),
                        m_kill_timers.end());
    if (pid == InitPid || !m_system->Running(pid, start_ms))
    {
        return;
    }
    const int error = m_system->Signal(pid, SIGKILL);
    if (error != 0 && error != ESRCH)
    {
        m_notice = SignalFailure(name, error);
        UpdateEnd();
    }
}

void View::Refresh()
{
    if (std::min(m_model.Cpus(), MaximumCpuTiles) != m_cpu_tiles)
    {
        BuildTiles();
    }
    RefreshProcesses();
    RefreshTiles();
}

namespace
{

std::vector<std::string> Cells(const Row& row, const std::string& name, bool unresponsive)
{
    return {name,
            std::to_string(row.pid),
            row.user,
            FormatPercent(row.cpu_permille),
            FormatMebibytes(row.memory_kilobytes),
            unresponsive ? NotResponding : StateWord(row.state)};
}

} // namespace

void View::RefreshProcesses()
{
    const std::vector<Row>& rows = m_model.Rows();
    std::map<uint64_t, const Row*> alive;
    for (const Row& row : rows)
    {
        alive[row.pid] = &row;
    }
    for (size_t index = m_row_pids.size(); index-- > 0;)
    {
        if (alive.find(m_row_pids[index]) == alive.end())
        {
            m_table->RemoveRow(index);
            m_row_pids.erase(m_row_pids.begin() + static_cast<std::ptrdiff_t>(index));
        }
    }
    std::map<uint64_t, size_t> shown;
    for (size_t index = 0; index < m_row_pids.size(); ++index)
    {
        shown[m_row_pids[index]] = index;
    }
    for (const Row& row : rows)
    {
        const std::vector<std::string> cells = Cells(row, DisplayName(row), Unresponsive(row));
        const auto found = shown.find(row.pid);
        if (found == shown.end())
        {
            const size_t added = m_table->AddRow(cells);
            if (added != UI::TableView::None)
            {
                m_row_pids.push_back(row.pid);
                shown[row.pid] = added;
            }
            continue;
        }
        for (size_t column = 0; column < cells.size(); ++column)
        {
            if (m_table->Cell(found->second, column) != cells[column])
            {
                m_table->SetCell(found->second, column, cells[column]);
            }
        }
    }
    const std::optional<uint64_t> selected = m_model.SelectedPid();
    const auto chosen = selected ? shown.find(*selected) : shown.end();
    const size_t want = chosen == shown.end() ? UI::TableView::None : chosen->second;
    if (m_table->Selected() != want)
    {
        m_table->SetSelected(want);
    }
    UpdateEnd();
    m_count->SetText(std::to_string(rows.size()) + (rows.size() == 1 ? " process" : " processes"));
    m_total->SetText("CPU " + FormatPercent(m_model.TotalPermille()) + "%");
}

namespace
{

std::vector<uint64_t> Points(const Ring& ring)
{
    std::vector<uint64_t> values;
    values.reserve(ring.Size());
    for (size_t index = 0; index < ring.Size(); ++index)
    {
        values.push_back(ring.At(index));
    }
    return values;
}

std::vector<uint64_t> Sum(const Ring& first, const Ring& second)
{
    std::vector<uint64_t> values;
    for (size_t index = 0; index < first.Size() && index < second.Size(); ++index)
    {
        values.push_back(first.At(index) + second.At(index));
    }
    return values;
}

uint64_t Last(const Ring& ring)
{
    return ring.Size() == 0 ? 0 : ring.At(ring.Size() - 1);
}

void Show(const View::Tile& tile, const std::vector<uint64_t>& values, const std::string& text)
{
    tile.graph->SetPoints(values.data(), values.size());
    tile.value->SetText(text);
}

} // namespace

void View::RefreshTiles()
{
    for (size_t cpu = 0; cpu < m_cpu_tiles; ++cpu)
    {
        const Ring& ring = m_model.CpuRing(cpu);
        m_tiles[cpu].graph->SetMaximum(1000);
        Show(m_tiles[cpu], Points(ring), FormatPercent(Last(ring)) + "%");
    }
    const Tile& memory = m_tiles[m_cpu_tiles];
    memory.graph->SetMaximum(m_model.MemoryTotalKilobytes());
    Show(memory, Points(m_model.MemoryRing()),
         FormatMebibytes(m_model.MemoryUsedKilobytes()) + " of " +
             FormatMebibytes(m_model.MemoryTotalKilobytes()));
    const Tile& disk = m_tiles[m_cpu_tiles + 1];
    disk.graph->SetAutoMaximum(RateFloor);
    Show(disk, Sum(m_model.DiskReadRing(), m_model.DiskWriteRing()),
         "R " + FormatRate(m_model.CurrentRates().disk_read) + "  W " +
             FormatRate(m_model.CurrentRates().disk_write));
    const Tile& network = m_tiles[m_cpu_tiles + 2];
    network.graph->SetAutoMaximum(RateFloor);
    Show(network, Sum(m_model.NetworkReceiveRing(), m_model.NetworkSendRing()),
         "In " + FormatRate(m_model.CurrentRates().network_receive) + "  Out " +
             FormatRate(m_model.CurrentRates().network_send));
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

const Model& View::GetModel() const
{
    return m_model;
}

const Sampler& View::GetSampler() const
{
    return *m_sampler;
}

UI::TabView& View::Tabs()
{
    return *m_tabs;
}

UI::TableView& View::Table()
{
    return *m_table;
}

const std::string& View::CountText() const
{
    return m_count->Text();
}

const std::string& View::TotalText() const
{
    return m_total->Text();
}

UI::PushButton& View::EndButton()
{
    return *m_end;
}

const std::string& View::NoteText() const
{
    return m_note->Text();
}

void View::ChooseService(const std::string& name)
{
    for (size_t row = 0; row < m_services->RowCount(); ++row)
    {
        if (m_services->Cell(row, 0) == name)
        {
            m_services->SetSelected(row);
        }
    }
    UpdateServiceButtons();
}

UI::PushButton& View::StartButton()
{
    return *m_start;
}

UI::PushButton& View::StopButton()
{
    return *m_stop;
}

UI::PushButton& View::RestartButton()
{
    return *m_restart;
}

const std::string& View::ServicesReason() const
{
    return m_services_reason->Text();
}

UI::TableView& View::ServicesTable()
{
    return *m_services;
}

const std::vector<View::Tile>& View::Tiles() const
{
    return m_tiles;
}

} // namespace FeatherOS::TasksApp

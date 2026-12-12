#include "view.h"

#include "user/ui/controls/button.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/layout.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace FeatherOS::SettingsApp
{

namespace SP = Desktop::SettingsPanes;

namespace
{

constexpr uint16_t KeyW = 17;
constexpr int32_t Margin = 20;
constexpr int32_t PaneMargin = 40;
constexpr int32_t RowGap = 14;
constexpr int32_t MinTimerMs = 50;

UI::GlyphId GlyphFor(std::string_view id)
{
    struct Entry
    {
        std::string_view id;
        UI::GlyphId glyph;
    };
    static constexpr Entry Glyphs[] = {
        {"appearance", UI::GlyphId::Sliders}, {"desktop", UI::GlyphId::Wall},
        {"dockset", UI::GlyphId::Dock},       {"menubar", UI::GlyphId::Barx},
        {"workspaces", UI::GlyphId::Grid},    {"notify", UI::GlyphId::Bell},
        {"display", UI::GlyphId::Monitor},    {"keyboard", UI::GlyphId::Key},
        {"mouse", UI::GlyphId::Mouse},        {"sound", UI::GlyphId::Sound},
        {"power", UI::GlyphId::Batt},         {"disks", UI::GlyphId::Disk},
        {"network", UI::GlyphId::Net},        {"sharing", UI::GlyphId::Wifi},
        {"users", UI::GlyphId::User},         {"datetime", UI::GlyphId::Clock},
        {"services", UI::GlyphId::Gear},      {"about", UI::GlyphId::Info},
    };
    for (const Entry& entry : Glyphs)
    {
        if (entry.id == id)
        {
            return entry.glyph;
        }
    }
    return UI::GlyphId::Gear;
}

std::unique_ptr<UI::Box> Column(int32_t spacing, int32_t margin)
{
    auto box = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    box->SetSpacing(spacing);
    box->SetPadding({margin, margin, margin, margin});
    return box;
}

} // namespace

UI::Size WindowSizeFor(int32_t output_height, int32_t scale)
{
    if (output_height <= 0 || scale <= 0)
    {
        return WindowSize;
    }
    const int32_t room = output_height * 1000 / scale - WindowReservedHeight;
    return {WindowSize.width, std::clamp(room, 1, WindowSize.height)};
}

View::View(UI::Window& window, Model& model, Link& link, std::function<void()> finish)
    : m_window(window), m_model(model), m_link(link), m_finish(std::move(finish))
{
    BuildMenus();
    m_window.AddShortcut(KeyW, UI::Mask(UI::Modifier::Super), [this] { m_finish(); });
    ShowGrid();
}

View::~View()
{
    if (m_timer != 0)
    {
        m_window.CancelTimer(m_timer);
    }
    if (m_facts_timer != 0)
    {
        m_window.CancelTimer(m_facts_timer);
    }
}

void View::BuildMenus()
{
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("Close", [this] { m_finish(); }).shortcut = "Super+W";
    UI::MenuModel* go = m_menus.AddMenu("Go");
    go->AddItem("All Settings", [this] { ShowGrid(); });
}

void View::ShowGrid()
{
    m_pane.clear();
    m_rows.clear();
    m_info.clear();
    RearmFacts();
    BuildGrid();
}

bool View::ShowPane(std::string_view id)
{
    const SP::Pane* pane = SP::FindPane(id);
    if (pane == nullptr)
    {
        ShowGrid();
        return false;
    }
    m_pane = std::string(pane->id);
    m_rows.clear();
    m_info.clear();
    if (pane->info != SP::Info::None)
    {
        m_info = InfoRows(pane->info, m_link.ReadFacts());
    }
    BuildPane(*pane);
    for (const SP::Row& row : pane->rows)
    {
        Outgoing ask;
        if (row.disabled.empty() && !row.key.empty() && !m_model.HasValue(row.key) &&
            m_model.StateOf(row.key) != RowState::Pending &&
            m_model.Ask(row.key, m_link.NowMs(), &ask))
        {
            Send(ask);
        }
    }
    Refresh();
    Rearm();
    RearmFacts();
    return true;
}

const std::string& View::PaneId() const
{
    return m_pane;
}

std::unique_ptr<UI::Box> View::BuildGridBody()
{
    auto body = Column(Margin / 2, 0);
    bool any = false;
    for (size_t group = 0; group < SP::GroupCount; ++group)
    {
        const auto kind = static_cast<SP::Group>(group);
        auto grid = std::make_unique<UI::IconGrid>();
        grid->SetLabel(std::string(SP::GroupName(kind)));
        grid->SetActivateOnClick(true);
        std::vector<std::string> ids;
        for (const SP::Pane& pane : SP::Panes())
        {
            if (pane.group == kind && PaneFound(pane, m_query))
            {
                grid->AddItem(pane.name, GlyphFor(pane.id));
                ids.emplace_back(pane.id);
            }
        }
        if (ids.empty())
        {
            continue;
        }
        any = true;
        grid->SetOnActivated([this, ids = std::move(ids)](size_t index)
                             { ShowPane(ids[std::min(index, ids.size() - 1)]); });
        body->Add(
            std::make_unique<UI::Label>(std::string(SP::GroupName(kind)), UI::TypeRole::Heading));
        body->Add(std::move(grid));
    }
    if (!any)
    {
        auto none = std::make_unique<UI::Label>("No settings match");
        none->SetTone(UI::Tone::Muted);
        body->Add(std::move(none));
    }
    return body;
}

void View::FillGrid()
{
    if (m_grid_page == nullptr)
    {
        return;
    }
    if (m_grid_body != nullptr)
    {
        m_grid_page->Remove(*m_grid_body);
    }
    auto body = BuildGridBody();
    m_grid_body = body.get();
    m_grid_page->Add(std::move(body));
}

void View::OpenFirstMatch()
{
    for (const SP::Pane& pane : SP::Panes())
    {
        if (PaneFound(pane, m_query))
        {
            ShowPane(pane.id);
            return;
        }
    }
}

void View::BuildGrid()
{
    auto page = Column(Margin / 2, Margin);
    page->SetRole(UI::Role::Window);
    page->SetLabel("Settings");
    auto search = std::make_unique<UI::TextField>(m_window);
    search->SetLabel("Search");
    search->SetPlaceholder("Search");
    search->SetText(m_query);
    search->SetOnChanged(
        [this]
        {
            m_query = m_search->Text();
            FillGrid();
        });
    search->SetOnActivated([this] { OpenFirstMatch(); });
    m_search = search.get();
    page->Add(std::move(search));
    m_grid_page = page.get();
    auto body = BuildGridBody();
    m_grid_body = body.get();
    page->Add(std::move(body));
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Panes");
    scroll->SetScrollAxes(false, true);
    scroll->SetContent(std::move(page));
    m_window.GetRoot().SetContent(std::move(scroll));
}

void View::BuildPane(const SP::Pane& pane)
{
    m_search = nullptr;
    m_grid_page = nullptr;
    m_grid_body = nullptr;
    auto page = Column(RowGap, PaneMargin);
    page->SetRole(UI::Role::Window);
    page->SetLabel(std::string(pane.name));
    auto head = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    head->SetSpacing(Margin);
    auto back = std::make_unique<UI::PushButton>("All Settings");
    back->SetOnActivated([this] { ShowGrid(); });
    head->Add(std::move(back));
    head->Add(std::make_unique<UI::Label>(std::string(pane.name), UI::TypeRole::Title));
    page->Add(std::move(head));
    for (const InfoRow& info : m_info)
    {
        if (info.heading)
        {
            page->Add(std::make_unique<UI::Label>(info.label, UI::TypeRole::Heading));
            auto state = std::make_unique<UI::Label>(info.value);
            state->SetTone(UI::Tone::Muted);
            state->SetWrapping(true);
            page->Add(std::move(state));
            continue;
        }
        auto cell = Column(2, 0);
        auto label = std::make_unique<UI::Label>(info.label);
        label->SetTone(UI::Tone::Muted);
        cell->Add(std::move(label));
        auto value = std::make_unique<UI::Label>(info.value);
        value->SetWrapping(true);
        cell->Add(std::move(value));
        page->Add(std::move(cell));
    }
    if (pane.rows.empty() && !pane.sentence.empty())
    {
        auto sentence = std::make_unique<UI::Label>(std::string(pane.sentence));
        sentence->SetTone(UI::Tone::Muted);
        sentence->SetWrapping(true);
        page->Add(std::move(sentence));
    }
    for (const SP::Row& row : pane.rows)
    {
        if (RowShown(pane, row, m_query))
        {
            BuildRow(*page, row);
        }
    }
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel(std::string(pane.name));
    scroll->SetScrollAxes(false, true);
    scroll->SetContent(std::move(page));
    m_window.GetRoot().SetContent(std::move(scroll));
}

void View::BuildRow(UI::Widget& box, const SP::Row& row)
{
    auto cell = Column(4, 0);
    RowView view;
    view.row = &row;
    if (row.control == SP::Control::Switch)
    {
        auto toggle = std::make_unique<UI::Switch>(row.label);
        view.toggle = toggle.get();
        cell->Add(std::move(toggle));
    }
    else
    {
        cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
        auto choice = std::make_unique<UI::SegmentedControl>();
        choice->SetLabel(std::string(row.label));
        for (const SP::Option& option : row.options)
        {
            choice->AddItem(option.label);
        }
        UI::LayoutParams start;
        start.align = UI::Align::Start;
        choice->SetLayout(start);
        view.choice = choice.get();
        cell->Add(std::move(choice));
    }
    auto note = std::make_unique<UI::Label>(std::string(row.hint));
    note->SetTone(UI::Tone::Muted);
    note->SetWrapping(true);
    view.note = note.get();
    cell->Add(std::move(note));
    box.Add(std::move(cell));
    m_rows.push_back(view);
    // The pointers stay valid: m_rows holds pointers, and the Box owns the widgets until the next
    // page replaces both.
    const size_t index = m_rows.size() - 1;
    if (view.choice != nullptr)
    {
        view.choice->SetOnChanged(
            [this, index, &row](size_t selected)
            {
                if (!m_refreshing && selected < row.options.size())
                {
                    Change(m_rows[index], row.options[selected].value);
                }
            });
    }
    else
    {
        view.toggle->SetOnToggled(
            [this, index](bool on)
            {
                if (!m_refreshing)
                {
                    Change(m_rows[index], on ? "on" : "off");
                }
            });
    }
}

void View::Change(const RowView& view, std::string_view value)
{
    Outgoing ask;
    if (m_model.Set(view.row->key, value, m_link.NowMs(), &ask))
    {
        Send(ask);
    }
    Refresh();
    Rearm();
}

void View::Send(const Outgoing& ask)
{
    m_link.Send(ask);
}

void View::Refresh()
{
    m_refreshing = true;
    for (const RowView& view : m_rows)
    {
        const SP::Row& row = *view.row;
        const std::string_view reason = m_model.DisabledReason(row);
        const bool enabled = reason.empty() && m_model.HasValue(row.key);
        const std::string& value = m_model.Value(row.key);
        if (view.choice != nullptr)
        {
            size_t selected = row.options.size();
            for (size_t index = 0; index < row.options.size(); ++index)
            {
                if (row.options[index].value == value)
                {
                    selected = index;
                }
            }
            view.choice->SetSelected(selected);
            view.choice->SetEnabled(enabled);
        }
        else
        {
            view.toggle->SetChecked(value == "on");
            view.toggle->SetEnabled(enabled);
        }
        std::string text(row.hint);
        UI::Tone tone = UI::Tone::Muted;
        const RowState state = m_model.StateOf(row.key);
        if (!reason.empty())
        {
            text = std::string(reason);
        }
        else if (state == RowState::NotApplied)
        {
            text = std::string(Model::NotAppliedText);
            tone = UI::Tone::Warn;
        }
        else if (state == RowState::Refused)
        {
            text = "Not changed";
            tone = UI::Tone::Warn;
        }
        view.note->SetText(text);
        view.note->SetTone(tone);
    }
    m_refreshing = false;
}

void View::Heard(uint32_t serial, std::string_view text)
{
    m_model.Heard(serial, text);
    Refresh();
    Rearm();
}

void View::Tick()
{
    const int64_t now = m_link.NowMs();
    m_model.Expire(now);
    for (const Outgoing& ask : m_model.Retries(now))
    {
        Send(ask);
    }
    Refresh();
    Rearm();
}

void View::Rearm()
{
    if (m_timer != 0)
    {
        m_window.CancelTimer(m_timer);
        m_timer = 0;
    }
    const int64_t next = m_model.NextDeadline();
    if (next < 0)
    {
        return;
    }
    const int64_t wait = std::max<int64_t>(next - m_link.NowMs(), MinTimerMs);
    m_timer = m_window.AddTimer(static_cast<uint32_t>(wait),
                                [this]
                                {
                                    m_timer = 0;
                                    Tick();
                                });
}

void View::RearmFacts()
{
    if (m_facts_timer != 0)
    {
        m_window.CancelTimer(m_facts_timer);
        m_facts_timer = 0;
    }
    const SP::Pane* pane = SP::FindPane(m_pane);
    if (pane == nullptr || pane->info == SP::Info::None)
    {
        return;
    }
    m_facts_timer = m_window.AddTimer(FactsMs,
                                      [this]
                                      {
                                          m_facts_timer = 0;
                                          const SP::Pane* shown = SP::FindPane(m_pane);
                                          if (shown != nullptr &&
                                              InfoRows(shown->info, m_link.ReadFacts()) != m_info)
                                          {
                                              ShowPane(m_pane);
                                          }
                                          else
                                          {
                                              RearmFacts();
                                          }
                                      });
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

const std::vector<View::RowView>& View::Rows() const
{
    return m_rows;
}

const std::vector<InfoRow>& View::Info() const
{
    return m_info;
}

} // namespace FeatherOS::SettingsApp

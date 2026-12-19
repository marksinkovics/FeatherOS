#include "view.h"

#include "user/ui/error_text.h"
#include "user/desktop/session/removable.h"
#include "user/desktop/session/session_wire.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/navigation_stack.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/text_field.h"

#include <cstring>
#include "user/ui/layout.h"
#include "user/zone_list.h"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <utility>

namespace FeatherOS::SettingsApp
{

namespace SP = Desktop::SettingsPanes;

namespace
{

constexpr std::string_view TestSoundAction = "testsound";

constexpr uint16_t KeyW = 17;
constexpr int32_t Margin = 20;
constexpr int32_t PaneMargin = 40;
constexpr int32_t RowGap = 14;
constexpr int32_t MinTimerMs = 50;
constexpr size_t ZoneMatches = 8;
constexpr int32_t DropdownWidth = 200;

std::unique_ptr<UI::Box> Column(int32_t spacing, int32_t margin)
{
    auto box = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    box->SetSpacing(spacing);
    box->SetPadding({margin, margin, margin, margin});
    return box;
}

void OnChoice(const View::RowView& view, std::function<void(size_t)> callback)
{
    if (view.dropdown != nullptr)
    {
        view.dropdown->SetOnChanged(std::move(callback));
    }
    else if (view.choice != nullptr)
    {
        view.choice->SetOnChanged(std::move(callback));
    }
}

void ShowChoice(const View::RowView& view, size_t selected, bool enabled)
{
    if (view.dropdown != nullptr)
    {
        view.dropdown->SetSelected(selected);
        view.dropdown->SetEnabled(enabled);
    }
    else if (view.choice != nullptr)
    {
        view.choice->SetSelected(selected);
        view.choice->SetEnabled(enabled);
    }
}

bool HasAdminRows(const SP::Pane& pane)
{
    return pane.info == SP::Info::Services ||
           std::any_of(pane.rows.begin(), pane.rows.end(),
                       [](const SP::Row& row) { return !row.admin.empty(); });
}

bool ShowsServices(const SP::Pane& pane)
{
    return pane.info == SP::Info::Services ||
           std::any_of(pane.rows.begin(), pane.rows.end(),
                       [](const SP::Row& row) { return !ServiceOf(row.admin).empty(); });
}

constexpr uint32_t ListFollowUpMs = 2200;
constexpr std::string_view CoreReason = "Needed by the system.";

const char* StateWord(User::Init::State state)
{
    switch (state)
    {
    case User::Init::State::Running:
        return "Running";
    case User::Init::State::Stopped:
        return "Stopped";
    case User::Init::State::Finished:
        return "Ran at start";
    case User::Init::State::Failed:
        return "Failed";
    case User::Init::State::Disabled:
        return "Off";
    }
    return "Stopped";
}

bool ListsServices(const SP::Pane* pane)
{
    return pane != nullptr && pane->info == SP::Info::Services;
}

std::string MountNote(bool mount, const std::string& volume, int error, const std::string& point)
{
    switch (error)
    {
    case 0:
        if (mount && !point.empty())
        {
            return volume + " is mounted on " + point;
        }
        return mount ? volume + " is mounted" : volume + " was unmounted";
    case EBUSY:
        return mount ? volume + " is already mounted" : volume + " is in use by another program";
    case EPERM:
        return "The desktop did not allow this";
    default:
        return mount ? volume + " could not be mounted: " +
                           std::string(UI::DescribeError(UI::KindOfErrno(error)).sentence)
                     : volume + " was not unmounted";
    }
}

std::string EjectNote(const std::string& disk, int error)
{
    switch (error)
    {
    case 0:
        return disk + " can be unplugged";
    case EBUSY:
        return disk + " is in use by another program";
    case EIO:
        return "The last changes to " + disk + " could not be written. Do not unplug it yet.";
    default:
        return disk + " was not ejected";
    }
}

} // namespace

// The page's root: a frame reaches it (Widget::OnAnimate) only while the window is drawn, so what
// the system rows read and ask of init waits for one (I6).
class View::Pulse final : public UI::Box
{
public:
    Pulse() : Box(Direction::Column) {}

    void SetOnFrame(std::function<void()> on_frame)
    {
        m_on_frame = std::move(on_frame);
    }

    bool OnAnimate(uint64_t) override
    {
        if (m_on_frame)
        {
            m_on_frame();
        }
        return false;
    }

private:
    std::function<void()> m_on_frame;
};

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
    if (m_link.Runner() != nullptr)
    {
        m_dialog = std::make_unique<UI::AdminDialog>(m_window, *m_link.Runner());
    }
    m_window.AddShortcut(KeyW, UI::Mask(UI::Modifier::Super), [this] { m_finish(); });
    BuildRoot();
}

void View::SetOnMenusChanged(std::function<void()> callback)
{
    m_on_menus_changed = std::move(callback);
}

View::~View()
{
    for (const uint32_t timer :
         {m_timer, m_facts_timer, m_watch_timer, m_eject_timer, m_grant_timer})
    {
        if (timer != 0)
        {
            m_window.CancelTimer(timer);
        }
    }
    StopList();
}

void View::BuildMenus()
{
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("Close", [this] { m_finish(); }).shortcut = "Super+W";
    UI::MenuModel* go = m_menus.AddMenu("Go");
    go->AddItem("All Settings", [this] { m_stack->PopToRoot(); });
}

void View::ShowGrid()
{
    m_stack->PopToRoot(false);
    LeavePane();
}

void View::LeavePane()
{
    m_disk_note.clear();
    m_grant_note.clear();
    m_zone_query.clear();
    m_pane.clear();
    m_current = nullptr;
    m_pulse = nullptr;
    m_pane_scroll = nullptr;
    m_rows.clear();
    m_admin_rows.clear();
    m_info.clear();
    StopList();
    RearmFacts();
}

bool View::ShowPane(std::string_view id)
{
    const SP::Pane* pane = SP::FindPane(id);
    if (pane == nullptr)
    {
        ShowGrid();
        return false;
    }
    ShowPane(*pane);
    return true;
}

void View::ShowPane(const SP::Pane& pane)
{
    m_stack->PopToRoot(false);
    LeavePane();
    OpenPane(pane, false);
}

void View::OpenPane(const SP::Pane& pane, bool animate)
{
    m_pane = std::string(pane.id);
    m_current = &pane;
    m_pulse = nullptr;
    m_rows.clear();
    m_admin_rows.clear();
    m_info.clear();
    StopList();
    m_listed = false;
    const bool admin = HasAdminRows(pane);
    if (pane.info != SP::Info::None || admin)
    {
        const Facts facts = m_link.ReadFacts();
        m_sound = facts.sound;
        if (pane.info != SP::Info::None)
        {
            m_info = InfoRows(pane.info, facts);
        }
        if (pane.info == SP::Info::Privacy)
        {
            m_privacy = m_link.ReadPrivacy();
        }
        if (admin)
        {
            m_system = MakeSystemFacts(facts, false, {});
        }
    }
    SyncServices(true);
    const bool pushing = m_pane_scroll == nullptr;
    BuildPane(pane, animate);
    AskPane(pane, true);
    Refresh();
    // The first row is disabled until its value is answered, which moves the focus off the pane,
    // where Escape would not go back.
    const UI::Widget* focus = m_window.Focus();
    if (pushing && m_pane_scroll != nullptr &&
        (focus == nullptr || !focus->Active() || !focus->Within(*m_pane_scroll)))
    {
        m_window.SetFocus(&m_stack->BackButton());
    }
    Rearm();
    RearmFacts();
    if (m_pulse != nullptr && (admin || ShowsServices(pane)))
    {
        m_pulse->Animate();
    }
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
        grid->SetWholeWords(true);
        std::vector<std::string> ids;
        for (const SP::Pane& pane : SP::Panes())
        {
            if (pane.group == kind && PaneFound(pane, m_query))
            {
                grid->AddTileItem(pane.name, pane.glyph, SP::TileColor(pane.group));
                ids.emplace_back(pane.id);
            }
        }
        if (ids.empty())
        {
            continue;
        }
        any = true;
        grid->SetOnActivated(
            [this, ids = std::move(ids)](size_t index)
            {
                const SP::Pane* pane = SP::FindPane(ids[std::min(index, ids.size() - 1)]);
                if (pane != nullptr)
                {
                    OpenPane(*pane, true);
                }
            });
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
            OpenPane(pane, true);
            return;
        }
    }
}

void View::BuildRoot()
{
    auto page = Column(Margin / 2, Margin);
    page->SetRole(UI::Role::Window);
    page->SetLabel("Settings");
    m_grid_page = page.get();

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

    auto body = BuildGridBody();
    m_grid_body = body.get();
    page->Add(std::move(body));
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Panes");
    scroll->SetScrollAxes(false, true);
    scroll->SetContent(std::move(page));

    auto stack = std::make_unique<UI::NavigationStack>(m_window);
    m_stack = stack.get();
    stack->SetRoot("Settings", std::move(scroll));
    stack->AddBackMenuItem(m_menus.MenuAt(GoMenu));
    stack->SetOnChanged(
        [this](size_t depth)
        {
            if (depth == 1)
            {
                LeavePane();
            }
            m_menus.MenuAt(GoMenu).At(BackRow).enabled = depth > 1;
            if (m_on_menus_changed)
            {
                m_on_menus_changed();
            }
        });
    stack->SetLayout({.stretch = 1});

    auto root = Column(0, 0);
    root->Add(std::move(stack));
    m_window.GetRoot().SetContent(std::move(root));
}

void View::BuildPane(const SP::Pane& pane, bool animate)
{
    auto page = std::make_unique<Pulse>();
    page->SetSpacing(RowGap);
    page->SetPadding({PaneMargin, PaneMargin, PaneMargin, PaneMargin});
    page->SetOnFrame([this] { SystemFrame(); });
    m_pulse = page.get();
    page->SetRole(UI::Role::Window);
    page->SetLabel(std::string(pane.name));
    for (const InfoRow& info : m_info)
    {
        if (info.heading)
        {
            page->Add(std::make_unique<UI::Label>(info.label, UI::TypeRole::Heading));
            auto state = std::make_unique<UI::Label>(info.value);
            state->SetTone(UI::Tone::Muted);
            state->SetWrapping(true);
            page->Add(std::move(state));
            if (!info.eject.empty())
            {
                auto button = std::make_unique<UI::PushButton>("Eject " + info.eject);
                button->SetEnabled(m_link.MayEject() || m_dialog != nullptr);
                button->SetOnActivated([this, disk = info.eject] { EjectDisk(disk); });
                auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                line->Add(std::move(button));
                page->Add(std::move(line));
            }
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
        if (!info.mount.empty() || !info.unmount.empty())
        {
            const bool mount = !info.mount.empty();
            auto button = std::make_unique<UI::PushButton>(mount ? "Mount " + info.mount
                                                                 : "Unmount " + info.unmount);
            button->SetOnActivated(
                [this, mount, volume = mount ? info.mount : info.unmount]
                {
                    ChangeMount(mount ? Desktop::Session::RemovableMount
                                      : Desktop::Session::RemovableUnmount,
                                volume);
                });
            auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
            line->Add(std::move(button));
            page->Add(std::move(line));
        }
    }
    if (pane.info == SP::Info::Disks && !m_disk_note.empty())
    {
        auto note = std::make_unique<UI::Label>(m_disk_note);
        note->SetWrapping(true);
        page->Add(std::move(note));
    }
    if (pane.info == SP::Info::Privacy)
    {
        BuildPrivacy(*page);
    }
    const std::span<const SP::Row> rows = RowsOf(pane);
    if (ListsServices(&pane))
    {
        const std::string status = ServicesStatus();
        if (!status.empty())
        {
            auto line = std::make_unique<UI::Label>(status);
            line->SetTone(UI::Tone::Muted);
            line->SetWrapping(true);
            page->Add(std::move(line));
        }
    }
    if (rows.empty() && !pane.sentence.empty())
    {
        auto sentence = std::make_unique<UI::Label>(std::string(pane.sentence));
        sentence->SetTone(UI::Tone::Muted);
        sentence->SetWrapping(true);
        page->Add(std::move(sentence));
    }
    for (const SP::Row& row : rows)
    {
        if (RowShown(pane, row, m_query))
        {
            BuildRow(*page, row);
        }
    }
    if (!rows.empty() && !pane.sentence.empty())
    {
        auto sentence = std::make_unique<UI::Label>(std::string(pane.sentence));
        sentence->SetTone(UI::Tone::Muted);
        sentence->SetWrapping(true);
        page->Add(std::move(sentence));
    }
    if (m_pane_scroll != nullptr)
    {
        m_pane_scroll->SetContent(std::move(page));
        return;
    }
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel(std::string(pane.name));
    scroll->SetScrollAxes(false, true);
    scroll->SetContent(std::move(page));
    m_pane_scroll = scroll.get();
    m_stack->Push(pane.name, std::move(scroll), animate);
}

// The eject syscall where this program holds the right, else `sudo eject` behind the
// administrator's dialog; there is no other path.
void View::EjectDisk(const std::string& disk)
{
    // The pane may be a second old: only a disk the kernel lists as removable now is named.
    const std::vector<InfoRow> listed = DiskRows(m_link.ReadFacts());
    if (std::none_of(listed.begin(), listed.end(),
                     [&](const InfoRow& row) { return row.eject == disk; }))
    {
        return;
    }
    if (m_link.MayEject())
    {
        if (m_eject_timer != 0)
        {
            return;
        }
        // Not from the button's own callback: the pane is rebuilt.
        m_eject_timer = m_window.AddTimer(0,
                                          [this, disk]
                                          {
                                              m_eject_timer = 0;
                                              DiskEjected(EjectNote(disk, m_link.Eject(disk)));
                                          });
        return;
    }
    // A session's person asks `desktop`; only when it refuses is the administrator asked.
    if (m_link.Removable(Desktop::Session::RemovableEject, disk) == 0)
    {
        DiskEjected(EjectNote(disk, 0));
        return;
    }
    if (m_dialog != nullptr)
    {
        m_dialog->Ask(User::Admin::Action::EjectDisk, disk,
                      [this, disk](const UI::AdminResult& result)
                      {
                          if (result.ok)
                          {
                              DiskEjected(disk + " can be unplugged");
                          }
                      });
    }
}

void View::ChangeMount(uint32_t action, const std::string& volume)
{
    const std::vector<InfoRow> listed = DiskRows(m_link.ReadFacts());
    const bool mount = action == Desktop::Session::RemovableMount;
    if (std::none_of(listed.begin(), listed.end(), [&](const InfoRow& row)
                     { return (mount ? row.mount : row.unmount) == volume; }) ||
        m_eject_timer != 0)
    {
        return;
    }
    // Not from the button's own callback: the pane is rebuilt.
    m_eject_timer = m_window.AddTimer(0,
                                      [this, action, mount, volume]
                                      {
                                          m_eject_timer = 0;
                                          const int error = m_link.Removable(action, volume);
                                          const std::string point =
                                              mount && error == 0
                                                  ? Desktop::Session::MediaPointOf(
                                                        m_link.ReadFacts().mounts, volume)
                                                  : std::string();
                                          DiskEjected(MountNote(mount, volume, error, point));
                                      });
}

void View::DiskEjected(const std::string& note)
{
    m_disk_note = note;
    if (m_current != nullptr && m_current->info == SP::Info::Disks)
    {
        OpenPane(*m_current, false);
    }
}

void View::BuildPrivacy(UI::Widget& page)
{
    if (!m_grant_note.empty())
    {
        auto note = std::make_unique<UI::Label>(m_grant_note);
        note->SetWrapping(true);
        page.Add(std::move(note));
    }
    if (m_privacy.apps.empty())
    {
        auto none = std::make_unique<UI::Label>("No app runs confined.");
        none->SetTone(UI::Tone::Muted);
        page.Add(std::move(none));
    }
    for (const PrivacyApp& app : m_privacy.apps)
    {
        BuildPrivacyApp(page, app);
    }
}

void View::BuildPrivacyApp(UI::Widget& page, const PrivacyApp& app)
{
    namespace S = Desktop::Session;
    page.Add(std::make_unique<UI::Label>(app.name, UI::TypeRole::Heading));
    for (const S::GrantEntry& folder : app.folders)
    {
        auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        line->SetSpacing(Margin / 2);
        auto path = std::make_unique<UI::Label>(folder.path);
        UI::LayoutParams grow;
        grow.stretch = 1;
        path->SetLayout(grow);
        line->Add(std::move(path));
        auto changes = std::make_unique<UI::Switch>("Allow changes");
        changes->SetChecked(folder.changes);
        changes->SetOnToggled(
            [this, app, folder = folder.path](bool on)
            {
                RequestGrant(app,
                             MakeGrantChange(S::GrantChangeKind::SetChanges, app.id, folder, on));
            });
        line->Add(std::move(changes));
        auto remove = std::make_unique<UI::PushButton>("Remove");
        remove->SetLabel("Remove " + folder.path);
        remove->SetOnActivated(
            [this, id = app.id, folder = folder.path]
            { SendGrant(MakeGrantChange(S::GrantChangeKind::RemoveFolder, id, folder)); });
        line->Add(std::move(remove));
        page.Add(std::move(line));
    }
    auto add_line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    add_line->SetSpacing(Margin / 2);
    auto field = std::make_unique<UI::TextField>(m_window);
    field->SetLabel("Folder for " + app.name);
    UI::LayoutParams grow;
    grow.stretch = 1;
    field->SetLayout(grow);
    UI::TextField* const typed = field.get();
    add_line->Add(std::move(field));
    auto add = std::make_unique<UI::PushButton>("Add Folder");
    add->SetLabel("Add Folder for " + app.name);
    add->SetOnActivated(
        [this, app, typed]
        {
            const std::string path(typed->Text());
            if (!MayAddFolder(app, path, m_privacy.home))
            {
                m_grant_note = "That folder cannot be granted: it must be inside your home or "
                               "/media, not Library, and an app holds at most 6.";
                SendGrant({});
                return;
            }
            RequestGrant(app, MakeGrantChange(S::GrantChangeKind::AddFolder, app.id, path));
        });
    add_line->Add(std::move(add));
    page.Add(std::move(add_line));

    page.Add(std::make_unique<UI::Label>("Full Disk Access"));
    auto level = std::make_unique<UI::SegmentedControl>();
    level->SetLabel("Full Disk Access for " + app.name);
    level->AddItem("Off");
    level->AddItem("Read only");
    level->AddItem("Read and write");
    level->SetSelected(static_cast<size_t>(FullLevelOf(app)));
    level->SetOnChanged(
        [this, app](size_t index)
        {
            if (index <= static_cast<size_t>(FullLevel::ReadWrite))
            {
                RequestGrant(app, FullLevelChange(app.id, static_cast<FullLevel>(index)));
            }
        });
    page.Add(std::move(level));
}

void View::RequestGrant(const PrivacyApp& app, const Desktop::Session::GrantChange& change)
{
    namespace S = Desktop::Session;
    if (!WidensGrant(app, change))
    {
        SendGrant(change);
        return;
    }
    const std::string name = "\u201c" + app.name + "\u201d";
    std::string text;
    switch (static_cast<S::GrantChangeKind>(change.kind))
    {
    case S::GrantChangeKind::AddFolder:
        text = "It could read " + std::string(change.path) + " from the next time it starts.";
        break;
    case S::GrantChangeKind::SetChanges:
        text = "It could change and delete files in " + std::string(change.path) +
               " from the next time it starts.";
        break;
    default:
        text = change.changes != 0 ? "It could read, change and delete every file in your home "
                                     "folder and on removable volumes from the next time it "
                                     "starts."
                                   : "It could read every file in your home folder and on "
                                     "removable volumes from the next time it starts.";
        break;
    }
    m_link.ConfirmGrant("Allow " + name + " more access?", text,
                        [this, change](bool allowed)
                        {
                            if (!allowed)
                            {
                                m_grant_note = "Not changed.";
                            }
                            SendGrant(allowed ? change : S::GrantChange{});
                        });
}

void View::SendGrant(const Desktop::Session::GrantChange& change)
{
    if (m_grant_timer != 0)
    {
        return;
    }
    // Not from the control's own callback: the pane is rebuilt. A change with no kind only
    // shows the note.
    m_grant_timer = m_window.AddTimer(
        0,
        [this, change]
        {
            m_grant_timer = 0;
            if (change.kind != 0)
            {
                m_grant_note = m_link.ChangeGrant(change) ? "Saved." : "The change was refused.";
            }
            if (m_current != nullptr && m_current->info == SP::Info::Privacy)
            {
                OpenPane(*m_current, false);
            }
        });
}

void View::AddChoice(UI::Box& cell, RowView& view, const SP::Row& row)
{
    UI::LayoutParams start;
    start.align = UI::Align::Start;
    if (SP::UsesDropdown(row))
    {
        auto dropdown = std::make_unique<UI::ComboBox>(m_window);
        dropdown->SetLabel(std::string(row.label));
        for (const SP::Option& option : row.options)
        {
            dropdown->AddItem(option.label);
        }
        dropdown->SetMinimumWidth(DropdownWidth);
        dropdown->SetLayout(start);
        view.dropdown = dropdown.get();
        cell.Add(std::move(dropdown));
        return;
    }
    auto choice = std::make_unique<UI::SegmentedControl>();
    choice->SetLabel(std::string(row.label));
    for (const SP::Option& option : row.options)
    {
        choice->AddItem(option.label);
    }
    choice->SetLayout(start);
    view.choice = choice.get();
    cell.Add(std::move(choice));
}

void View::BuildAdminRow(UI::Widget& box, const SP::Row& row)
{
    if (row.control == SP::Control::Mode)
    {
        BuildModeRow(box, row);
        return;
    }
    auto cell = Column(4, 0);
    RowView view;
    view.row = &row;
    UI::LayoutParams start;
    start.align = UI::Align::Start;
    if (!row.disabled.empty())
    {
        cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
    }
    else if (row.control == SP::Control::Switch)
    {
        auto toggle = std::make_unique<UI::Switch>(row.label);
        view.toggle = toggle.get();
        cell->Add(std::move(toggle));
    }
    else if (row.control == SP::Control::Choice)
    {
        cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
        AddChoice(*cell, view, row);
    }
    else if (row.control == SP::Control::Zone)
    {
        cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
        auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        line->SetSpacing(Margin / 2);
        auto field = std::make_unique<UI::TextField>(m_window);
        field->SetLabel("Search time zones");
        field->SetPlaceholder("Search time zones");
        field->SetText(m_zone_query);
        UI::LayoutParams grow;
        grow.stretch = 1;
        field->SetLayout(grow);
        view.entry = field.get();
        line->Add(std::move(field));
        auto apply = std::make_unique<UI::PushButton>("Apply");
        view.apply = apply.get();
        line->Add(std::move(apply));
        cell->Add(std::move(line));
        auto list = std::make_unique<UI::ListView>(m_window);
        view.list = list.get();
        cell->Add(std::move(list));
        auto count = std::make_unique<UI::Label>("");
        count->SetTone(UI::Tone::Muted);
        view.count = count.get();
        cell->Add(std::move(count));
    }
    else if (row.control == SP::Control::Action)
    {
        auto button = std::make_unique<UI::PushButton>(std::string(row.label));
        button->SetLayout(start);
        view.button = button.get();
        cell->Add(std::move(button));
    }
    else
    {
        cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
        auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        line->SetSpacing(Margin / 2);
        auto field = std::make_unique<UI::TextField>(m_window);
        field->SetLabel(std::string(row.label));
        UI::LayoutParams grow;
        grow.stretch = 1;
        field->SetLayout(grow);
        view.entry = field.get();
        line->Add(std::move(field));
        auto apply = std::make_unique<UI::PushButton>("Apply");
        view.apply = apply.get();
        line->Add(std::move(apply));
        cell->Add(std::move(line));
    }
    auto note = std::make_unique<UI::Label>(std::string(row.hint));
    note->SetTone(UI::Tone::Muted);
    note->SetWrapping(true);
    view.note = note.get();
    cell->Add(std::move(note));
    box.Add(std::move(cell));
    m_rows.push_back(view);
    m_admin_rows.emplace_back();
    const size_t index = m_rows.size() - 1;
    if (view.choice != nullptr || view.dropdown != nullptr)
    {
        OnChoice(view,
                 [this, index, &row](size_t selected)
                 {
                     if (!m_refreshing && selected < row.options.size())
                     {
                         AskAdmin(index, true, row.options[selected].value);
                     }
                 });
    }
    else if (view.toggle != nullptr)
    {
        view.toggle->SetOnToggled(
            [this, index](bool on)
            {
                if (!m_refreshing)
                {
                    AskAdmin(index, on, {});
                }
            });
    }
    else if (view.button != nullptr)
    {
        view.button->SetOnActivated([this, index] { AskAdmin(index, true, {}); });
    }
    else if (view.list != nullptr)
    {
        view.entry->SetOnChanged(
            [this, index]
            {
                m_zone_query = m_rows[index].entry->Text();
                m_rows[index].entry->SetError({});
                SearchZones(index);
                Refresh();
            });
        view.entry->SetOnActivated([this, index] { ApplyZone(index); });
        view.apply->SetOnActivated([this, index] { ApplyZone(index); });
        view.list->SetOnChanged([this](size_t) { Refresh(); });
        view.list->SetOnActivated([this, index](size_t) { ApplyZone(index); });
        SearchZones(index);
    }
    else if (view.entry != nullptr)
    {
        UI::TextField* field = view.entry;
        const auto apply = [this, index, field] { AskAdmin(index, true, field->Text()); };
        view.apply->SetOnActivated(apply);
        field->SetOnActivated(apply);
        field->SetOnChanged([field] { field->SetError({}); });
    }
}

namespace
{

std::string SizeText(uint32_t width, uint32_t height)
{
    return std::to_string(width) + " x " + std::to_string(height);
}

} // namespace

void View::BuildModeRow(UI::Widget& box, const SP::Row& row)
{
    auto cell = Column(4, 0);
    RowView view;
    view.row = &row;
    cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
    auto line = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    line->SetSpacing(Margin / 2);
    auto dropdown = std::make_unique<UI::ComboBox>(m_window);
    dropdown->SetLabel(std::string(row.label));
    dropdown->SetMinimumWidth(DropdownWidth);
    size_t selected = m_mode.modes.size();
    for (size_t at = 0; at < m_mode.modes.size(); ++at)
    {
        dropdown->AddItem(SizeText(m_mode.modes[at].width, m_mode.modes[at].height));
        if (m_mode.modes[at].width == m_mode.width && m_mode.modes[at].height == m_mode.height)
        {
            selected = at;
        }
    }
    if (selected == m_mode.modes.size() && m_mode.known)
    {
        dropdown->AddItem(SizeText(m_mode.width, m_mode.height));
    }
    dropdown->SetSelected(selected);
    view.dropdown = dropdown.get();
    line->Add(std::move(dropdown));
    auto apply = std::make_unique<UI::PushButton>("Apply");
    view.apply = apply.get();
    line->Add(std::move(apply));
    cell->Add(std::move(line));
    auto note = std::make_unique<UI::Label>(std::string(row.hint));
    note->SetTone(UI::Tone::Muted);
    note->SetWrapping(true);
    view.note = note.get();
    cell->Add(std::move(note));
    box.Add(std::move(cell));
    m_rows.push_back(view);
    m_admin_rows.emplace_back();
    const size_t index = m_rows.size() - 1;
    view.apply->SetOnActivated([this, index] { ApplyMode(index); });
    view.dropdown->SetOnChanged([this](size_t) { Refresh(); });
    if (!m_mode.known)
    {
        m_link.RequestModes();
    }
}

void View::RefreshMode(size_t index)
{
    const RowView& view = m_rows[index];
    const bool usable = m_mode.known && m_mode.changeable && m_mode.modes.size() > 1;
    const size_t chosen = view.dropdown->Selected();
    const bool differs =
        chosen < m_mode.modes.size() && (m_mode.modes[chosen].width != m_mode.width ||
                                         m_mode.modes[chosen].height != m_mode.height);
    view.dropdown->SetEnabled(usable && !m_mode.trial);
    view.apply->SetEnabled(usable && !m_mode.trial && differs);
    std::string text(view.row->hint);
    if (!m_mode.known)
    {
        text = "Reading the display's modes.";
    }
    else if (!usable)
    {
        text = "This display has one resolution.";
    }
    else if (m_mode.trial)
    {
        text = "Waiting for your answer.";
    }
    else if (!m_mode.note.empty())
    {
        text = m_mode.note;
    }
    view.note->SetText(text);
    view.note->SetTone(UI::Tone::Muted);
}

void View::ApplyMode(size_t index)
{
    const size_t chosen = m_rows[index].dropdown->Selected();
    if (m_mode.trial || chosen >= m_mode.modes.size())
    {
        return;
    }
    m_mode.note.clear();
    if (!m_link.SetMode(m_mode.modes[chosen].width, m_mode.modes[chosen].height))
    {
        m_mode.note = "The compositor did not take the request.";
    }
    Refresh();
}

void View::HeardModes(const Desktop::Wire::Modes& modes)
{
    m_mode.known = true;
    m_mode.changeable = (modes.flags & Desktop::Wire::ModesChangeable) != 0;
    m_mode.trial = (modes.flags & Desktop::Wire::ModesTrial) != 0;
    m_mode.width = modes.width;
    m_mode.height = modes.height;
    m_mode.modes.assign(modes.modes, modes.modes + std::min<uint32_t>(modes.count, 16));
    ShowModes();
}

void View::ShowModes()
{
    if (m_current != nullptr &&
        std::any_of(m_current->rows.begin(), m_current->rows.end(),
                    [](const SP::Row& row) { return row.control == SP::Control::Mode; }))
    {
        OpenPane(*m_current, false);
    }
}

void View::HeardModeResult(const Desktop::Wire::ModeResult& result)
{
    namespace W = Desktop::Wire;
    const std::string size = SizeText(result.width, result.height);
    switch (result.status)
    {
    case W::ModeTrial:
        m_mode.trial = true;
        m_mode.width = result.width;
        m_mode.height = result.height;
        ShowModes();
        m_link.ConfirmMode("Keep " + size + "? It goes back in " +
                               std::to_string(result.timeout_ms / 1000) + " seconds.",
                           [this](bool keep)
                           {
                               if (m_mode.trial)
                               {
                                   m_link.AnswerMode(keep);
                               }
                           });
        return;
    case W::ModeKept:
        m_link.EndConfirmMode();
        m_mode.trial = false;
        m_mode.width = result.width;
        m_mode.height = result.height;
        m_mode.note = "Using " + size + ".";
        break;
    case W::ModeReverted:
        m_link.EndConfirmMode();
        m_mode.trial = false;
        m_mode.width = result.width;
        m_mode.height = result.height;
        m_mode.note = "Went back to " + size + ".";
        break;
    case W::ModeRefused:
        m_mode.note = "This display cannot use that resolution.";
        break;
    case W::ModeBusy:
        m_mode.note = "Another change is waiting for an answer.";
        break;
    default:
        m_link.EndConfirmMode();
        m_mode.trial = false;
        m_mode.note = "The display did not change.";
        break;
    }
    ShowModes();
}

void View::BuildRow(UI::Widget& box, const SP::Row& row)
{
    if (!row.admin.empty())
    {
        BuildAdminRow(box, row);
        return;
    }
    auto cell = Column(4, 0);
    RowView view;
    view.row = &row;
    if (row.control == SP::Control::Switch)
    {
        auto toggle = std::make_unique<UI::Switch>(row.label);
        view.toggle = toggle.get();
        cell->Add(std::move(toggle));
    }
    else if (row.control == SP::Control::Action)
    {
        auto button = std::make_unique<UI::PushButton>(std::string(row.label));
        UI::LayoutParams start;
        start.align = UI::Align::Start;
        button->SetLayout(start);
        view.button = button.get();
        cell->Add(std::move(button));
    }
    else if (row.control == SP::Control::Slider)
    {
        cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
        auto slider = std::make_unique<UI::Slider>();
        slider->SetLabel(std::string(row.label));
        slider->SetRange(0, 100);
        slider->SetStep(5);
        UI::LayoutParams start;
        start.align = UI::Align::Start;
        slider->SetLayout(start);
        view.slider = slider.get();
        cell->Add(std::move(slider));
    }
    else
    {
        cell->Add(std::make_unique<UI::Label>(std::string(row.label)));
        AddChoice(*cell, view, row);
    }
    auto note = std::make_unique<UI::Label>(std::string(row.hint));
    note->SetTone(UI::Tone::Muted);
    note->SetWrapping(true);
    view.note = note.get();
    cell->Add(std::move(note));
    box.Add(std::move(cell));
    m_rows.push_back(view);
    m_admin_rows.emplace_back();
    // The pointers stay valid: m_rows holds pointers, and the Box owns the widgets until the next
    // page replaces both.
    const size_t index = m_rows.size() - 1;
    if (view.choice != nullptr || view.dropdown != nullptr)
    {
        OnChoice(view,
                 [this, index, &row](size_t selected)
                 {
                     if (!m_refreshing && selected < row.options.size())
                     {
                         Change(m_rows[index], row.options[selected].value);
                     }
                 });
    }
    else if (view.slider != nullptr)
    {
        view.slider->SetOnChanged(
            [this, index](int32_t value)
            {
                if (!m_refreshing)
                {
                    Change(m_rows[index], std::to_string(value));
                }
            });
    }
    else if (view.toggle != nullptr)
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
    for (size_t at = 0; at < m_rows.size(); ++at)
    {
        const RowView& view = m_rows[at];
        const SP::Row& row = *view.row;
        if (!row.admin.empty())
        {
            RefreshAdmin(at);
            continue;
        }
        std::string_view reason = m_model.DisabledReason(row);
        if (m_current != nullptr && m_current->info == SP::Info::Sound && !m_sound.present)
        {
            reason = m_sound.reason;
        }
        const bool enabled = reason.empty() && m_model.HasValue(row.key);
        const std::string& value = m_model.Value(row.key);
        if (view.choice != nullptr || view.dropdown != nullptr)
        {
            size_t selected = row.options.size();
            for (size_t index = 0; index < row.options.size(); ++index)
            {
                if (row.options[index].value == value)
                {
                    selected = index;
                }
            }
            ShowChoice(view, selected, enabled);
        }
        else if (view.button != nullptr)
        {
            view.button->SetEnabled(false);
        }
        else if (view.slider != nullptr)
        {
            // While an answer is due the thumb stays where the person put it.
            if (m_model.HasValue(row.key) && m_model.StateOf(row.key) != RowState::Pending)
            {
                view.slider->SetValue(
                    static_cast<int32_t>(std::strtol(value.c_str(), nullptr, 10)));
            }
            view.slider->SetEnabled(enabled);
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
    // A pane with more keys than may wait at once: the answer made room for the next.
    if (const SP::Pane* pane = SP::FindPane(m_pane))
    {
        AskPane(*pane, false);
    }
    Refresh();
    Rearm();
}

void View::AskPane(const SP::Pane& pane, bool again)
{
    for (const SP::Row& row : pane.rows)
    {
        if (!row.disabled.empty() || row.key.empty() || m_model.HasValue(row.key))
        {
            continue;
        }
        const RowState state = m_model.StateOf(row.key);
        Outgoing ask;
        if (state != RowState::Pending && (again || state == RowState::Idle) &&
            m_model.Ask(row.key, m_link.NowMs(), &ask))
        {
            Send(ask);
        }
    }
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
    if (m_current == nullptr || (m_current->info == SP::Info::None && !HasAdminRows(*m_current)))
    {
        return;
    }
    m_facts_timer = m_window.AddTimer(FactsMs,
                                      [this]
                                      {
                                          m_facts_timer = 0;
                                          const SP::Pane* shown = m_current;
                                          if (shown == nullptr)
                                          {
                                              return;
                                          }
                                          if (shown->info != SP::Info::None &&
                                              InfoRows(shown->info, m_link.ReadFacts()) != m_info)
                                          {
                                              OpenPane(*shown, false);
                                              return;
                                          }
                                          if (m_pulse != nullptr && HasAdminRows(*shown))
                                          {
                                              m_pulse->Animate();
                                          }
                                          RearmFacts();
                                      });
}

void View::ReadSystem()
{
    const bool known = m_system.services_known;
    std::vector<User::Init::Entry> services = std::move(m_system.services);
    m_system = MakeSystemFacts(m_link.ReadFacts(), known, std::move(services));
}

void View::SystemFrame()
{
    if (m_current == nullptr || !HasAdminRows(*m_current))
    {
        return;
    }
    ReadSystem();
    if (ShowsServices(*m_current) && !m_listing)
    {
        BeginList();
    }
    Refresh();
}

void View::BeginList()
{
    User::Init::Lister* lister = m_link.Services();
    if (lister == nullptr)
    {
        return;
    }
    StopList();
    lister->Begin(static_cast<uint64_t>(m_link.NowMs()));
    m_listing = true;
    m_list_timer = m_window.AddRepeating(UI::AdminDialog::PollMs, [this] { PollList(); });
}

void View::PollList()
{
    User::Init::Lister* lister = m_link.Services();
    if (!m_listing || lister == nullptr)
    {
        StopList();
        return;
    }
    std::vector<User::Init::Entry> entries;
    const User::Init::ListStatus status =
        lister->Poll(static_cast<uint64_t>(m_link.NowMs()), &entries);
    if (status == User::Init::ListStatus::Pending)
    {
        return;
    }
    const bool done = status == User::Init::ListStatus::Done;
    m_window.CancelTimer(m_list_timer);
    m_list_timer = 0;
    m_listing = false;
    m_listed = true;
    m_system.services_known = done;
    m_system.services = done ? std::move(entries) : std::vector<User::Init::Entry>();
    if (ListsServices(m_current) && SyncServices(false))
    {
        BuildPane(*m_current);
        m_pulse->Animate();
    }
    Refresh();
}

void View::StopList()
{
    if (m_list_timer != 0)
    {
        m_window.CancelTimer(m_list_timer);
        m_list_timer = 0;
    }
    if (m_again_timer != 0)
    {
        m_window.CancelTimer(m_again_timer);
        m_again_timer = 0;
    }
    if (m_listing)
    {
        m_listing = false;
        if (User::Init::Lister* lister = m_link.Services())
        {
            lister->Cancel();
        }
    }
}

// After a change init is asked at once, and again once a stopped service has had its grace.
void View::ListAgain()
{
    if (m_current == nullptr || !ShowsServices(*m_current))
    {
        return;
    }
    BeginList();
    m_again_timer = m_window.AddTimer(ListFollowUpMs,
                                      [this]
                                      {
                                          m_again_timer = 0;
                                          if (m_current != nullptr && ShowsServices(*m_current))
                                          {
                                              BeginList();
                                          }
                                      });
}

void View::RefreshAdmin(size_t index)
{
    const RowView& view = m_rows[index];
    const SP::Row& row = *view.row;
    if (row.control == SP::Control::Mode)
    {
        RefreshMode(index);
        return;
    }
    AdminRow& state = m_admin_rows[index];
    if (row.admin == TestSoundAction)
    {
        view.button->SetEnabled(m_sound.present);
        view.note->SetText(m_sound.present ? std::string(row.hint) : m_sound.reason);
        view.note->SetTone(m_sound.present ? UI::Tone::Muted : UI::Tone::Warn);
        return;
    }
    const RowShow show = RowValue(row.admin, m_system);
    const bool asked = m_asking && m_asked.admin == row.admin;
    const bool pending = !ServiceOf(row.admin).empty() && !m_listed && m_link.Services() != nullptr;
    std::string reason = show.reason;
    if (m_dialog == nullptr || (!ServiceOf(row.admin).empty() && m_link.Services() == nullptr))
    {
        reason = "The administrator's actions are not available here.";
    }
    else if (pending)
    {
        reason.clear();
    }
    const bool busy = m_dialog != nullptr && m_dialog->Busy();
    const bool enabled = reason.empty() && !pending && !busy && show.known;
    if (view.toggle != nullptr)
    {
        view.toggle->SetChecked(asked ? m_asked.on : show.value == "on");
        view.toggle->SetEnabled(enabled);
    }
    if (view.button != nullptr)
    {
        view.button->SetEnabled(enabled);
    }
    if (view.choice != nullptr || view.dropdown != nullptr)
    {
        size_t selected = row.options.size();
        for (size_t option = 0; option < row.options.size(); ++option)
        {
            if (row.options[option].value == show.value)
            {
                selected = option;
            }
        }
        ShowChoice(view, selected, enabled);
    }
    if (view.list != nullptr)
    {
        view.entry->SetEnabled(enabled);
        view.list->SetEnabled(enabled);
        view.apply->SetEnabled(enabled && (view.list->Selected() != UI::ListView::None ||
                                           view.list->ItemCount() == 1));
    }
    else if (view.entry != nullptr)
    {
        if (!asked && (state.force || state.shown != show.value))
        {
            view.entry->SetText(show.value);
            state.shown = show.value;
            state.force = false;
        }
        view.entry->SetEnabled(enabled);
        view.apply->SetEnabled(enabled);
    }
    std::string text(row.hint);
    bool core = false;
    if (ListsServices(m_current))
    {
        const User::Init::Entry* entry = FindService(m_system, ServiceOf(row.admin));
        text = entry != nullptr ? StateWord(entry->state) : "";
        core = entry != nullptr && (entry->flags & User::Init::FlagCore) != 0;
        if (!reason.empty() && !text.empty())
        {
            text += ". ";
        }
    }
    if (!reason.empty())
    {
        text = ListsServices(m_current) ? text + reason : reason;
    }
    else if (!show.note.empty())
    {
        text += (text.empty() ? "" : " ") + show.note;
    }
    view.note->SetText(text);
    view.note->SetTone(reason.empty() || core ? UI::Tone::Muted : UI::Tone::Warn);
}

std::span<const SP::Row> View::RowsOf(const SP::Pane& pane) const
{
    return pane.info == SP::Info::Services ? std::span<const SP::Row>(m_service_rows) : pane.rows;
}

std::string View::ServicesStatus() const
{
    if (m_link.Services() == nullptr)
    {
        return "The administrator's actions are not available here.";
    }
    if (!m_listed)
    {
        return "Reading the list of services.";
    }
    if (!m_system.services_known)
    {
        return "init did not answer.";
    }
    return m_service_rows.empty() ? "There are no services." : "";
}

std::string View::ServiceSignature() const
{
    std::string signature;
    if (m_listed && m_system.services_known)
    {
        for (const User::Init::Entry& entry : m_system.services)
        {
            signature += std::string_view(entry.name);
            signature += (entry.flags & User::Init::FlagCore) != 0 ? "*\n" : "\n";
        }
    }
    return signature + '|' + std::to_string(m_link.Services() != nullptr) +
           std::to_string(m_listed) + std::to_string(m_system.services_known);
}

// True when the page has to be built again: the rows change only with the names and the core flags,
// not with a state.
bool View::SyncServices(bool force)
{
    if (!ListsServices(m_current))
    {
        return false;
    }
    const std::string signature = ServiceSignature();
    if (!force && signature == m_service_signature)
    {
        return false;
    }
    m_service_signature = signature;
    m_rows.clear();
    m_admin_rows.clear();
    m_service_rows.clear();
    m_service_text.clear();
    if (m_listed && m_system.services_known)
    {
        for (const User::Init::Entry& entry : m_system.services)
        {
            const std::string_view name(entry.name);
            if (!User::Admin::ValidValue(User::Admin::ValueKind::ServiceName, name))
            {
                continue;
            }
            const ServiceText& text = m_service_text.emplace_back(
                ServiceText{"service:" + std::string(name), std::string(name)});
            SP::Row row;
            row.id = text.name;
            row.label = text.name;
            row.admin = text.admin;
            if ((entry.flags & User::Init::FlagCore) != 0)
            {
                row.disabled = CoreReason;
            }
            m_service_rows.push_back(row);
        }
    }
    return true;
}

void View::AskAdmin(size_t index, bool on, std::string_view text)
{
    if (index < m_rows.size() && m_rows[index].row->admin == TestSoundAction)
    {
        m_link.TestSound();
        return;
    }
    if (m_refreshing || index >= m_rows.size() || m_dialog == nullptr || m_dialog->Busy())
    {
        Refresh();
        return;
    }
    const RowView& view = m_rows[index];
    const std::string_view admin = view.row->admin;
    const RowShow show = RowValue(admin, m_system);
    if (!show.known || !show.reason.empty() || (!ServiceOf(admin).empty() && !m_listed) ||
        (!ServiceOf(admin).empty() && m_link.Services() == nullptr))
    {
        Refresh();
        return;
    }
    const RowAsk ask = RowRequest(admin, on, admin == "autologin" ? m_system.person : text);
    if (!ask.ok)
    {
        if (view.entry != nullptr)
        {
            view.entry->SetError(ask.error);
        }
        Refresh();
        return;
    }
    if (!User::Admin::AvailabilityOf(ask.action, m_system.root).allowed)
    {
        Refresh();
        return;
    }
    m_asked = {std::string(admin), on};
    m_asking = true;
    if (!m_dialog->Ask(ask.action, ask.value,
                       [this](const UI::AdminResult& result) { AdminEnded(result.ok); }))
    {
        m_asking = false;
        Refresh();
        return;
    }
    if (m_watch_timer == 0)
    {
        m_watch_timer = m_window.AddRepeating(UI::AdminDialog::PollMs,
                                              [this]
                                              {
                                                  if (!m_dialog->Busy())
                                                  {
                                                      AdminEnded(false);
                                                  }
                                              });
    }
    Refresh();
}

void View::SearchZones(size_t index)
{
    const RowView& view = m_rows[index];
    // Read at the first search: the pane opens without waiting for it.
    if (m_zones.empty() && !m_zone_query.empty())
    {
        m_zones = m_link.ZoneNames();
    }
    size_t total = 0;
    const std::vector<std::string> matches =
        User::Zones::MatchZones(m_zones, m_zone_query, ZoneMatches, &total);
    view.list->Clear();
    for (const std::string& name : matches)
    {
        view.list->AddItem(name);
    }
    view.list->SetVisible(!matches.empty());
    std::string text;
    if (total == 0 && !m_zone_query.empty())
    {
        text = "No time zone matches.";
    }
    else if (total > matches.size())
    {
        text = std::to_string(total - matches.size()) + " more. Type more to narrow the list.";
    }
    view.count->SetVisible(!text.empty());
    view.count->SetText(text);
}

// The selected zone, else the only match: nothing typed reaches the command line.
void View::ApplyZone(size_t index)
{
    const UI::ListView& list = *m_rows[index].list;
    size_t chosen = list.Selected();
    if (chosen == UI::ListView::None && list.ItemCount() == 1)
    {
        chosen = 0;
    }
    if (chosen != UI::ListView::None)
    {
        // A copy: the ask may change the list.
        const std::string name = list.ItemText(chosen);
        AskAdmin(index, true, name);
    }
}

// A Cancel does not call the dialog's `done`, so the watch timer ends the request the same way.
void View::AdminEnded(bool succeeded)
{
    if (m_watch_timer != 0)
    {
        m_window.CancelTimer(m_watch_timer);
        m_watch_timer = 0;
    }
    if (!m_asking)
    {
        return;
    }
    m_asking = false;
    for (AdminRow& row : m_admin_rows)
    {
        row.force = true;
    }
    if (m_current != nullptr && HasAdminRows(*m_current))
    {
        ReadSystem();
    }
    if (succeeded)
    {
        m_zone_query.clear();
        for (size_t index = 0; index < m_rows.size(); ++index)
        {
            if (m_rows[index].list != nullptr)
            {
                m_rows[index].entry->SetText({});
                SearchZones(index);
            }
        }
        ListAgain();
    }
    else if (m_current != nullptr && ShowsServices(*m_current))
    {
        BeginList();
    }
    Refresh();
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

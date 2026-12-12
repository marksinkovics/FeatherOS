#include "user/apps/files/view.h"

#include "user/apps/files/format.h"
#include "user/apps/files/open_with.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/dialog.h"
#include "user/ui/event.h"
#include "user/ui/file_dialog.h"
#include "user/ui/layout.h"
#include "user/ui/semantic.h"

#include <memory>
#include <utility>

namespace FeatherOS::FilesApp
{

namespace
{

constexpr uint16_t KeyO = 24;
constexpr uint16_t KeyLeftBracket = 26;
constexpr uint16_t KeyRightBracket = 27;
constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyR = 19;
constexpr uint16_t KeyN = 49;
constexpr uint16_t KeyPeriod = 52;
constexpr uint16_t KeyF2 = 60;
constexpr uint16_t KeyF6 = 64;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDelete = 111;
constexpr uint32_t StepDelayMs = 1;
constexpr uint32_t EmptyPollMs = 100;
constexpr int32_t Margin = 8;
constexpr size_t PathDisplayBytes = 4 * UI::FileDialogNameBytes;

uint8_t Super()
{
    return UI::Mask(UI::Modifier::Super);
}

uint8_t SuperShift()
{
    return static_cast<uint8_t>(Super() | UI::Mask(UI::Modifier::Shift));
}

std::string Join(const std::string& folder, const std::string& name)
{
    return folder == "/" ? "/" + name : folder + "/" + name;
}

UI::GlyphId PlaceGlyph(PlaceKind kind)
{
    switch (kind)
    {
    case PlaceKind::Home:
        return UI::GlyphId::Home;
    case PlaceKind::System:
        return UI::GlyphId::Gear;
    case PlaceKind::Programs:
        return UI::GlyphId::Term;
    case PlaceKind::Temporary:
        return UI::GlyphId::Folder;
    case PlaceKind::Trash:
        return UI::GlyphId::Trash;
    case PlaceKind::Root:
    case PlaceKind::Volume:
        break;
    }
    return UI::GlyphId::Disk;
}

const char* Cause(Desktop::Trash::Error error)
{
    switch (error)
    {
    case Desktop::Trash::Error::Denied:
        return "You may not open this folder";
    case Desktop::Trash::Error::NotFound:
        return "This folder is gone";
    default:
        return "This folder cannot be read";
    }
}

// The grid that selects the cell a right click is on (or none) before the window's menu opens.
class FileGrid final : public UI::IconGrid
{
public:
    std::function<void(size_t)> on_context;

    void OnContextMenu(UI::Point point, bool from_keyboard) override
    {
        if (!from_keyboard)
        {
            const size_t cell = CellAt(point);
            SetSelected(cell);
            if (on_context)
            {
                on_context(cell);
            }
        }
        UI::Widget::OnContextMenu(point, from_keyboard);
    }
};

class ContentBox final : public UI::Box
{
public:
    ContentBox() : UI::Box(UI::Box::Direction::Column) {}

    std::function<void(UI::Point)> on_context;
    std::function<bool(const UI::KeyEvent&)> on_key;

    void OnContextMenu(UI::Point point, bool) override
    {
        if (on_context)
        {
            on_context(point);
        }
    }

    bool OnKey(const UI::KeyEvent& event) override
    {
        return on_key && on_key(event);
    }
};

} // namespace

View::View(UI::Window& window, Model& model, Operations& operations, Services& services,
           std::string home, std::function<void()> finish)
    : m_window(window), m_model(model), m_operations(operations), m_services(services),
      m_home(std::move(home)), m_finish(std::move(finish))
{
    m_places = BuildPlaces(m_home, m_services.Mounts());
    Build();
    BuildMenus();
    m_window.SetOnActive(
        [this](bool gained)
        {
            if (gained && m_started && !Reading())
            {
                Reload();
            }
        });
}

View::~View()
{
    m_window.SetOnActive({});
    StopTimer();
    if (m_empty_timer != 0)
    {
        m_window.CancelTimer(m_empty_timer);
    }
    if (m_places_timer != 0)
    {
        m_window.CancelTimer(m_places_timer);
    }
}

void View::Build()
{
    auto content = std::make_unique<ContentBox>();
    content->SetRole(UI::Role::Window);
    content->SetLabel("Files");
    content->SetSpacing(Margin);
    content->SetPadding({Margin, Margin, Margin, Margin});
    content->on_context = [this](UI::Point point) { ContextMenu(point); };
    content->on_key = [this](const UI::KeyEvent& event) { return Key(event); };
    m_content = content.get();

    UI::LayoutParams grows;
    grows.stretch = 1;

    auto head = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    head->SetSpacing(Margin);
    auto back = std::make_unique<UI::PushButton>("Back", UI::ButtonKind::Quiet);
    back->SetOnActivated([this] { GoBack(); });
    m_back = back.get();
    head->Add(std::move(back));
    auto forward = std::make_unique<UI::PushButton>("Forward", UI::ButtonKind::Quiet);
    forward->SetOnActivated([this] { GoForward(); });
    m_forward = forward.get();
    head->Add(std::move(forward));
    auto up = std::make_unique<UI::PushButton>("Up", UI::ButtonKind::Quiet);
    up->SetOnActivated([this] { GoUp(); });
    head->Add(std::move(up));
    auto path = std::make_unique<UI::TextField>(m_window);
    path->SetLabel("Path");
    path->SetLayout(grows);
    path->SetOnActivated([this] { Navigate(m_path->Text()); });
    m_path = path.get();
    head->Add(std::move(path));
    auto empty = std::make_unique<UI::PushButton>("Empty Trash", UI::ButtonKind::Destructive);
    empty->SetOnActivated([this] { AskEmptyTrash(); });
    empty->SetVisible(false);
    m_empty = empty.get();
    head->Add(std::move(empty));
    content->Add(std::move(head));

    auto body = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    body->SetSpacing(Margin);
    auto list = std::make_unique<UI::ListView>(m_window);
    list->SetLabel("Places");
    for (const Place& place : m_places)
    {
        list->AddItem(UI::DisplayFileName(RowText(place)), PlaceGlyph(place.kind));
    }
    list->SetOnChanged([this](size_t index) { Chosen(index); });
    m_list = list.get();
    auto places = std::make_unique<UI::ScrollView>();
    places->SetLabel("Places");
    places->SetScrollAxes(false, true);
    places->SetFocusable(false);
    places->SetPreferredSize({PlacesWidth, 0});
    places->SetContent(std::move(list));
    places->SetLayout(grows);
    auto side = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    side->SetSpacing(Margin);
    side->Add(std::move(places));
    auto volume = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    volume->SetWrapping(true);
    volume->SetVisible(false);
    m_volume = volume.get();
    side->Add(std::move(volume));
    body->Add(std::move(side));

    auto grid = std::make_unique<FileGrid>();
    grid->SetLabel("Files");
    grid->SetOnChanged(
        [this](size_t index)
        {
            if (index < m_model.Count())
            {
                m_model.Select(m_model.At(index).name);
            }
            else
            {
                m_model.ClearSelection();
            }
        });
    grid->on_context = [this](size_t cell)
    {
        if (cell < m_model.Count())
        {
            m_model.Select(m_model.At(cell).name);
        }
        else
        {
            m_model.ClearSelection();
        }
    };
    grid->SetOnActivated([this](size_t index) { Open(index); });
    m_grid = grid.get();
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Folder");
    scroll->SetScrollAxes(false, true);
    scroll->SetFocusable(false);
    scroll->SetContent(std::move(grid));
    scroll->SetLayout(grows);
    body->Add(std::move(scroll));
    body->SetLayout(grows);
    content->Add(std::move(body));

    auto status = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    m_status = status.get();
    content->Add(std::move(status));
    m_window.GetRoot().SetContent(std::move(content));

    struct Shortcut
    {
        uint16_t code;
        uint8_t modifiers;
        void (View::*action)();
    };
    const Shortcut shortcuts[] = {
        {KeyO, Super(), &View::OpenSelected},         {KeyR, Super(), &View::Reload},
        {KeyN, SuperShift(), &View::NewFolder},       {KeyBackspace, Super(), &View::TrashSelected},
        {KeyPeriod, SuperShift(), &View::ShowHidden}, {KeyUp, Super(), &View::GoUp},
        {KeyLeftBracket, Super(), &View::GoBack},     {KeyRightBracket, Super(), &View::GoForward},
    };
    for (const Shortcut& shortcut : shortcuts)
    {
        m_window.AddShortcut(shortcut.code, shortcut.modifiers,
                             [this, action = shortcut.action]
                             {
                                 if (!m_window.DialogOpen() && !Typing())
                                 {
                                     (this->*action)();
                                 }
                             });
    }
    m_window.AddShortcut(KeyN, Super(), [this] { m_services.NewWindow(); });
}

void View::BuildMenus()
{
    m_menus = UI::MenuBarModel();
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("New Window", [this] { m_services.NewWindow(); }).shortcut = "Super+N";
    file->AddItem("New Folder", [this] { NewFolder(); }).shortcut = "Super+Shift+N";
    file->AddItem("Open", [this] { OpenSelected(); }).shortcut = "Super+O";
    file->AddItem("Open With Notes", [this] { OpenWith(NotesApp); });
    file->AddItem("Open With Viewer", [this] { OpenWith(ViewerApp); });
    file->AddItem("Rename", [this] { RenameSelected(); }).shortcut = "F2";
    file->AddItem("Move to Trash", [this] { TrashSelected(); }).shortcut = "Delete";
    file->AddItem("Put Back", [this] { PutBackSelected(); });
    file->AddItem("Empty Trash", [this] { AskEmptyTrash(); });
    file->AddSeparator();
    file->AddItem("Close", [this] { m_finish(); }).shortcut = "Super+W";
    UI::MenuModel* view = m_menus.AddMenu("View");
    view->AddItem("Show Hidden Files", [this] { ShowHidden(); }).shortcut = "Super+Shift+.";
    view->AddItem("Reload", [this] { Reload(); }).shortcut = "Super+R";
    UI::MenuModel* go = m_menus.AddMenu("Go");
    go->AddItem("Back", [this] { GoBack(); }).shortcut = "Super+[";
    go->AddItem("Forward", [this] { GoForward(); }).shortcut = "Super+]";
    go->AddItem("Up", [this] { GoUp(); }).shortcut = "Super+Up";
    go->AddSeparator();
    for (const Place& place : m_places)
    {
        const std::string path = place.path;
        go->AddItem(UI::DisplayFileName(place.label), [this, path] { GoTo(path); });
    }
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

void View::SetOnMenusChanged(std::function<void()> callback)
{
    m_on_menus_changed = std::move(callback);
}

void View::SetOnListed(std::function<void(const Model&)> callback)
{
    m_on_listed = std::move(callback);
}

bool View::Reading() const
{
    return m_timer != 0;
}

const std::string& View::Message() const
{
    return m_message;
}

const std::vector<Place>& View::Places() const
{
    return m_places;
}

const std::string& View::VolumeText() const
{
    return m_volume->Text();
}

UI::IconGrid& View::Grid()
{
    return *m_grid;
}

UI::ListView& View::PlaceList()
{
    return *m_list;
}

UI::TextField& View::PathField()
{
    return *m_path;
}

bool View::Emptying() const
{
    return m_empty_timer != 0;
}

void View::Start(const std::string& folder)
{
    const bool wanted = !folder.empty() && Desktop::Trash::NormalAbsolutePath(folder);
    m_started = true;
    if (m_places_timer == 0)
    {
        m_places_timer =
            m_window.AddRepeating(PlacesPollMs, [this] { RefreshPlaces(); }, m_content);
    }
    m_started_from_note = wanted && folder != m_home;
    m_model.GoTo(wanted ? folder : m_home);
    Begin();
    m_window.SetFocus(m_grid);
}

void View::GoBack()
{
    if (m_model.Back())
    {
        Begin();
    }
}

void View::GoForward()
{
    if (m_model.Forward())
    {
        Begin();
    }
}

void View::GoUp()
{
    if (m_model.Up())
    {
        Begin();
    }
}

void View::GoTo(const std::string& path)
{
    m_model.GoTo(path);
    Begin();
}

void View::Reload()
{
    m_model.Reload();
    Begin();
}

void View::Navigate(const std::string& typed)
{
    std::string path = typed;
    if (path.empty())
    {
        return;
    }
    if (path[0] != '/')
    {
        path = Join(m_model.Path(), path);
    }
    while (path.size() > 1 && path.back() == '/')
    {
        path.pop_back();
    }
    GoTo(path);
}

void View::StopTimer()
{
    if (m_timer != 0)
    {
        m_window.CancelTimer(m_timer);
        m_timer = 0;
    }
}

void View::Begin()
{
    StopTimer();
    RefreshPlaces();
    m_message = m_model.State() == Listing::Reading ? "Reading the folder..." : "";
    Refill();
    Refresh();
    if (m_model.State() == Listing::Reading)
    {
        m_timer = m_window.AddRepeating(StepDelayMs, [this] { Step(); }, m_content);
    }
    else
    {
        Settled();
    }
}

void View::Step()
{
    const Listing state = m_model.Step();
    Refill();
    if (state != Listing::Reading)
    {
        StopTimer();
        Settled();
    }
}

void View::Refill()
{
    m_grid->Clear();
    for (size_t index = 0; index < m_model.Count(); ++index)
    {
        const Item& item = m_model.At(index);
        UI::GlyphId glyph = UI::GlyphId::File;
        if (item.is_folder)
        {
            glyph = UI::GlyphId::Folder;
        }
        else if (item.info.kind == Desktop::Trash::NodeKind::Link)
        {
            glyph = UI::GlyphId::Arrow;
        }
        m_grid->AddItem(UI::DisplayFileName(item.name), glyph,
                        item.hidden ? UI::IconGrid::Tone::Muted : UI::IconGrid::Tone::Accent);
    }
    const int64_t selected = m_model.SelectedIndex();
    if (selected >= 0)
    {
        m_grid->SetSelected(static_cast<size_t>(selected));
    }
}

void View::Settled()
{
    if (m_model.State() == Listing::Failed && m_started_from_note)
    {
        m_started_from_note = false;
        m_model.GoTo(m_home);
        Begin();
        return;
    }
    m_started_from_note = false;
    if (m_model.State() == Listing::Failed)
    {
        m_message = Cause(m_model.Cause());
    }
    else if (m_model.More())
    {
        m_message = "This folder has more names than are shown";
    }
    else if (m_model.Count() == 0)
    {
        m_message = m_model.InTrash() ? "The Trash is empty" : "This folder is empty";
    }
    else
    {
        m_message.clear();
    }
    Refresh();
    if (!m_focused)
    {
        m_focused = m_window.SetFocus(m_grid);
    }
    if (m_on_listed)
    {
        m_on_listed(m_model);
    }
}

void View::Refresh()
{
    m_status->SetText(m_message);
    m_path->SetText(UI::DisplayFileName(m_model.Path(), PathDisplayBytes));
    m_back->SetEnabled(m_model.CanBack());
    m_forward->SetEnabled(m_model.CanForward());
    m_empty->SetVisible(m_model.InTrash());
    SelectPlace();
}

void View::RefreshPlaces()
{
    std::vector<Place> places = BuildPlaces(m_home, m_services.Mounts());
    if (places != m_places)
    {
        m_places = std::move(places);
        m_list->Clear();
        for (const Place& place : m_places)
        {
            m_list->AddItem(UI::DisplayFileName(RowText(place)), PlaceGlyph(place.kind));
        }
        BuildMenus();
        if (m_on_menus_changed)
        {
            m_on_menus_changed();
        }
        SelectPlace();
    }
    ShowVolume();
}

void View::ShowVolume()
{
    const Place* volume = VolumeOf(m_places, m_model.Path());
    std::string text;
    if (volume != nullptr)
    {
        uint64_t free_bytes = 0;
        const bool known = m_services.FreeSpace(volume->path, &free_bytes);
        text = VolumeDetail(*volume, known ? &free_bytes : nullptr);
    }
    m_volume->SetText(text);
    m_volume->SetVisible(volume != nullptr);
}

void View::SelectPlace()
{
    size_t found = UI::ListView::None;
    for (size_t index = 0; index < m_places.size(); ++index)
    {
        if (m_places[index].path == m_model.Path())
        {
            found = index;
            break;
        }
    }
    m_list->SetSelected(found);
}

void View::Chosen(size_t index)
{
    if (index < m_places.size())
    {
        GoTo(m_places[index].path);
    }
}

void View::Alert(const char* title, const char* sentence)
{
    m_window.ShowAlert(title, sentence, {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}},
                       UI::AlertType::Error);
}

void View::OpenSelected()
{
    const int64_t selected = m_model.SelectedIndex();
    if (selected >= 0)
    {
        Open(static_cast<size_t>(selected));
    }
}

void View::Open(size_t index)
{
    if (index >= m_model.Count())
    {
        return;
    }
    const Item& item = m_model.At(index);
    const std::string path = Join(m_model.Path(), item.name);
    if (item.is_folder ||
        (item.info.kind == Desktop::Trash::NodeKind::Link && m_services.IsFolder(path)))
    {
        GoTo(path);
        return;
    }
    if (item.info.kind != Desktop::Trash::NodeKind::File)
    {
        Alert("The file was not opened", NoAppSentence());
        return;
    }
    std::string head;
    if (!m_services.ReadHead(path, &head))
    {
        Alert("The file was not opened", "This file cannot be read");
        return;
    }
    switch (Classify(item.name, head))
    {
    case OpenKind::Text:
        Launch(NotesApp, path);
        break;
    case OpenKind::Image:
        Launch(ViewerApp, path);
        break;
    case OpenKind::None:
        Alert("The file was not opened", NoAppSentence());
        break;
    }
}

void View::OpenWith(const std::string& app)
{
    const Item* item = m_model.Selected();
    if (item == nullptr)
    {
        return;
    }
    if (item->is_folder || item->info.kind != Desktop::Trash::NodeKind::File)
    {
        Alert("The file was not opened", NoAppSentence());
        return;
    }
    Launch(app, Join(m_model.Path(), item->name));
}

void View::Launch(const std::string& app, const std::string& path)
{
    if (!m_services.OpenIn(app, path))
    {
        Alert("The file was not opened",
              (app == ViewerApp ? "Viewer could not be started" : "Notes could not be started"));
    }
}

bool View::SelectedSubject(Subject* subject) const
{
    const Item* item = m_model.Selected();
    if (item == nullptr)
    {
        return false;
    }
    subject->folder = m_model.Path();
    subject->name = item->name;
    subject->shown = item->info;
    return true;
}

void View::Finished(const OpResult& result, const char* title)
{
    if (!result.Ok())
    {
        Alert(title, Describe(result.failure));
    }
    else if (!result.name.empty() && !m_model.InTrash())
    {
        m_model.Select(result.name);
    }
    m_model.Reload();
    Begin();
    m_window.SetFocus(m_grid);
}

void View::NewFolder()
{
    // The global menu stays usable behind a dialog, so each action that changes files checks.
    if (m_window.DialogOpen())
    {
        return;
    }
    const OpResult result = m_operations.NewFolder(m_model.Path());
    Finished(result, "The folder was not made");
}

void View::TrashSelected()
{
    Subject subject;
    if (m_window.DialogOpen() || m_model.InTrash() || !SelectedSubject(&subject))
    {
        return;
    }
    Finished(m_operations.MoveToTrash(subject, m_services.TrashDate()),
             "The item was not moved to the Trash");
}

void View::PutBackSelected()
{
    Subject subject;
    if (m_window.DialogOpen() || !m_model.InTrash() || !SelectedSubject(&subject))
    {
        return;
    }
    Finished(m_operations.PutBack(subject), "The item was not put back");
}

void View::RenameSelected()
{
    Subject subject;
    if (m_window.DialogOpen() || m_model.InTrash() || !SelectedSubject(&subject))
    {
        return;
    }
    struct Held
    {
        std::string text;
        UI::PushButton* ok = nullptr;
    };
    auto held = std::make_shared<Held>();
    auto field = std::make_unique<UI::TextField>(m_window);
    field->SetLabel("Name");
    if (!field->SetText(subject.name))
    {
        Alert("The item was not renamed", Describe(Failure::BadName));
        return;
    }
    field->SelectAll();
    UI::TextField* raw = field.get();
    field->SetOnActivated(
        [held]
        {
            if (held->ok != nullptr)
            {
                held->ok->Perform(0, UI::Action::Press, 0, {});
            }
        });
    UI::DialogContent content;
    content.widget = std::move(field);
    content.size = {320, 40};
    content.focus = raw;
    content.allowed = [held, raw](size_t index)
    {
        if (index == 1)
        {
            held->text = raw->Text();
        }
        return true;
    };
    content.opened = [held](UI::DialogBox& box) { held->ok = &box.ButtonAt(1); };
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
    buttons.push_back({"Rename", UI::ButtonKind::Primary, [this, held, subject]
                       {
                           const OpResult result = m_operations.Rename(subject, held->text);
                           Finished(result, "The item was not renamed");
                       }});
    m_window.ShowContentDialog("Rename", std::move(content), std::move(buttons), {});
}

void View::AskEmptyTrash()
{
    if (m_window.DialogOpen() || !m_model.InTrash() || Emptying())
    {
        return;
    }
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Empty Trash", UI::ButtonKind::Destructive, [this] { StartEmpty(); }});
    buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
    m_window.ShowDialog("Empty the Trash?", "Everything in it is deleted for good.",
                        std::move(buttons), {});
}

void View::StartEmpty()
{
    if (Emptying())
    {
        return;
    }
    if (!m_services.StartEmptyTrash())
    {
        Alert("The Trash was not emptied", "The program that empties it did not start");
        return;
    }
    m_empty_timer = m_window.AddRepeating(EmptyPollMs, [this] { PollEmpty(); }, m_content);
}

void View::PollEmpty()
{
    const EmptyState state = m_services.PollEmptyTrash();
    if (state == EmptyState::Running)
    {
        return;
    }
    m_window.CancelTimer(m_empty_timer);
    m_empty_timer = 0;
    if (state == EmptyState::Failed)
    {
        Alert("The Trash was not emptied", "Some items could not be removed");
    }
    Reload();
}

void View::ShowHidden()
{
    m_model.SetShowHidden(!m_model.ShowHidden());
    Refill();
}

bool View::Typing() const
{
    return m_window.Focus() == m_path;
}

void View::MoveFocus()
{
    UI::Widget* order[] = {m_list, m_path, m_grid};
    size_t at = 0;
    for (size_t index = 0; index < 3; ++index)
    {
        if (m_window.Focus() == order[index])
        {
            at = index + 1;
        }
    }
    for (size_t tries = 0; tries < 3; ++tries)
    {
        if (m_window.SetFocus(order[(at + tries) % 3]))
        {
            return;
        }
    }
}

bool View::Key(const UI::KeyEvent& event)
{
    if (event.action == UI::KeyAction::Release ||
        (event.modifiers &
         (Super() | UI::Mask(UI::Modifier::Control) | UI::Mask(UI::Modifier::Alt))) != 0)
    {
        return false;
    }
    switch (event.code)
    {
    case KeyF6:
        MoveFocus();
        return true;
    case KeyF2:
        if (!Typing())
        {
            RenameSelected();
            return true;
        }
        return false;
    case KeyDelete:
        if (!Typing() && !m_model.InTrash())
        {
            TrashSelected();
            return true;
        }
        return false;
    default:
        return false;
    }
}

void View::ContextMenu(UI::Point point)
{
    UI::MenuModel menu;
    const bool item = m_model.Selected() != nullptr;
    if (item)
    {
        menu.AddItem("Open", [this] { OpenSelected(); });
        menu.AddItem("Open With Notes", [this] { OpenWith(NotesApp); });
        menu.AddItem("Open With Viewer", [this] { OpenWith(ViewerApp); });
        if (m_model.InTrash())
        {
            menu.AddItem("Put Back", [this] { PutBackSelected(); });
        }
        else
        {
            menu.AddItem("Rename", [this] { RenameSelected(); });
            menu.AddItem("Move to Trash", [this] { TrashSelected(); });
        }
    }
    else if (m_model.InTrash())
    {
        menu.AddItem("Empty Trash", [this] { AskEmptyTrash(); });
    }
    else
    {
        menu.AddItem("New Folder", [this] { NewFolder(); });
        menu.AddCheckItem("Show Hidden Files", m_model.ShowHidden(), [this] { ShowHidden(); });
    }
    m_window.OpenMenuAt(std::move(menu), point);
}

} // namespace FeatherOS::FilesApp

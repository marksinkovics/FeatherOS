#include "user/apps/files/view.h"

#include "user/apps/files/delete_now.h"
#include "user/apps/files/format.h"
#include "user/apps/files/open_with.h"
#include "user/apps/files/properties.h"
#include "user/apps/files/transfer_ui.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/dialog.h"
#include "user/ui/event.h"
#include "user/ui/file_dialog.h"
#include "user/ui/layout.h"
#include "user/ui/semantic.h"

#include <errno.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace FeatherOS::FilesApp
{

namespace
{

constexpr uint16_t Key1 = 2;
constexpr uint16_t Key2 = 3;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyO = 24;
constexpr uint16_t KeyLeftBracket = 26;
constexpr uint16_t KeyRightBracket = 27;
constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyR = 19;
constexpr uint16_t KeyE = 18;
constexpr uint16_t KeyI = 23;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyX = 45;
constexpr uint16_t KeyN = 49;
constexpr uint16_t KeyPeriod = 52;
constexpr uint16_t KeyF2 = 60;
constexpr uint16_t KeyF6 = 64;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDelete = 111;
constexpr uint32_t StepDelayMs = 1;
constexpr uint32_t EmptyPollMs = 100;
constexpr int32_t InfoWidth = 360;
constexpr int32_t InfoHeight = 250;
constexpr int32_t Margin = 8;
constexpr size_t ReportLinesMax = 8;
// Path buttons the bottom bar shows: the ones at the end, behind a button for the rest.
constexpr size_t MaxCrumbs = 3;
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
    explicit FileGrid(View& view) : m_view(view) {}

    std::function<void(size_t)> on_context;

    std::optional<UI::DragData> DragContent(UI::Point point) override
    {
        const size_t cell = CellAt(point);
        return cell == None ? std::nullopt : m_view.DragOf(cell);
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point point) override
    {
        const size_t cell = CellAt(point);
        const std::string folder = m_view.FolderAt(cell);
        const uint32_t action = m_view.Over(folder, false, info);
        // Only a folder's cell is outlined; anywhere else drops into the folder shown.
        SetDropTarget(action != 0 && folder != m_view.FolderAt(None) ? cell : None);
        return action;
    }

    void OnDragLeave() override
    {
        SetDropTarget(None);
    }

    bool OnDrop(const UI::DropData& data, UI::Point point, uint32_t action) override
    {
        m_view.Drop(data, m_view.FolderAt(CellAt(point)), false, action);
        return true;
    }

    void OnContextMenu(UI::Point point, bool from_keyboard) override
    {
        if (!from_keyboard)
        {
            const size_t cell = CellAt(point);
            if (!IsSelected(cell))
            {
                SetSelected(cell);
            }
            if (on_context)
            {
                on_context(cell);
            }
        }
        UI::Widget::OnContextMenu(point, from_keyboard);
    }

private:
    View& m_view;
};

class FileTable final : public UI::TableView
{
public:
    explicit FileTable(View& view) : m_view(view) {}

    std::function<void(size_t)> on_context;

    std::optional<UI::DragData> DragContent(UI::Point point) override
    {
        return m_view.DragOf(RowAt(point));
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point point) override
    {
        const size_t row = RowAt(point);
        const std::string folder = m_view.FolderAt(row);
        const uint32_t action = m_view.Over(folder, false, info);
        SetDropRow(action != 0 && folder != m_view.FolderAt(None) ? row : None);
        return action;
    }

    void OnDragLeave() override
    {
        SetDropRow(None);
    }

    bool OnDrop(const UI::DropData& data, UI::Point point, uint32_t action) override
    {
        m_view.Drop(data, m_view.FolderAt(RowAt(point)), false, action);
        return true;
    }

    void OnContextMenu(UI::Point point, bool from_keyboard) override
    {
        if (!from_keyboard)
        {
            const size_t row = RowAt(point);
            if (!IsSelected(row))
            {
                SetSelected(row);
            }
            if (on_context)
            {
                on_context(row);
            }
        }
        UI::Widget::OnContextMenu(point, from_keyboard);
    }

private:
    size_t RowAt(UI::Point point) const
    {
        const size_t position = PositionAtY(point.y);
        return position == None ? None : RowAtPosition(position);
    }

    View& m_view;
};

// The places list, whose right click reports the row under the pointer without selecting it.
class PlaceRows final : public UI::ListView
{
public:
    using UI::ListView::ListView;

    std::function<void(size_t)> on_context;
    View* view = nullptr;
    // A row that is not mounted mounts on a click or an activation, never because the keyboard
    // moved the selection onto it. `tried` keeps a double click from asking twice.
    bool pointing = false;
    bool tried = false;

    bool OnPointer(const UI::PointerEvent& event) override
    {
        pointing = true;
        const bool handled = UI::ListView::OnPointer(event);
        pointing = false;
        tried = false;
        return handled;
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point point) override
    {
        const size_t row = RowAt(point.y);
        uint32_t action = 0;
        if (view != nullptr && row < view->Places().size())
        {
            const Place& place = view->Places()[row];
            action = view->Over(place.path, place.kind == PlaceKind::Trash, info);
        }
        SetDropTarget(action != 0 ? row : None);
        return action;
    }

    void OnDragLeave() override
    {
        SetDropTarget(None);
    }

    bool OnDrop(const UI::DropData& data, UI::Point point, uint32_t action) override
    {
        const size_t row = RowAt(point.y);
        if (view == nullptr || row >= view->Places().size())
        {
            return false;
        }
        const Place& place = view->Places()[row];
        view->Drop(data, place.path, place.kind == PlaceKind::Trash, action);
        return true;
    }

    void OnContextMenu(UI::Point point, bool from_keyboard) override
    {
        if (on_context)
        {
            on_context(from_keyboard ? None : RowAt(point.y));
        }
        UI::Widget::OnContextMenu(point, from_keyboard);
    }
};

// The path bar and the folder's frame take a drop into the folder shown.
template <typename Base> class Here final : public Base
{
public:
    template <typename... Args>
    explicit Here(View& view, Args&&... args) : Base(std::forward<Args>(args)...), m_view(view)
    {
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point) override
    {
        const uint32_t action = m_view.Over(m_view.FolderAt(UI::IconGrid::None), false, info);
        Mark(action != 0);
        return action;
    }

    void OnDragLeave() override
    {
        Mark(false);
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t action) override
    {
        m_view.Drop(data, m_view.FolderAt(UI::IconGrid::None), false, action);
        return true;
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        Base::Paint(canvas, context);
        if (m_marked)
        {
            const UI::Rectangle bounds = this->Bounds();
            canvas.StrokeRoundedRectangle({0, 0, bounds.width, bounds.height},
                                          this->Px(UI::RadiusSmall), this->Px(2),
                                          context.theme.accent);
        }
    }

private:
    void Mark(bool on)
    {
        if (on != m_marked)
        {
            m_marked = on;
            this->Invalidate();
        }
    }

    View& m_view;
    bool m_marked = false;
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

UI::GlyphId GlyphOf(const Item& item)
{
    if (item.is_folder)
    {
        return UI::GlyphId::Folder;
    }
    return item.info.kind == Desktop::Trash::NodeKind::Link ? UI::GlyphId::Arrow
                                                            : UI::GlyphId::File;
}

std::string Plural(size_t count, const char* one, const char* many)
{
    return std::to_string(count) + " " + (count == 1 ? one : many);
}

std::string ParentOf(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
}

} // namespace

View::View(UI::Window& window, Model& model, Operations& operations, DirectorySource& lists,
           Services& services, std::string home, std::function<void()> finish)
    : m_window(window), m_model(model), m_operations(operations), m_lists(lists),
      m_services(services), m_home(std::move(home)), m_finish(std::move(finish))
{
    m_places = BuildPlaces(m_home, m_services.Mounts(), m_services.Partitions());
    Build();
    BuildMenus();
    m_window.SetCloseHandler([this] { Close(); });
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
    m_window.SetCloseHandler({});
    UI::Clipboard::Cancel(this);
    if (m_job)
    {
        // The job holds handles and may hold a file in progress; it ends before the view does.
        m_job->Cancel();
        while (m_job->Step())
        {
        }
        DiscardDropStage();
    }
    if (m_copy_timer != 0)
    {
        m_window.CancelTimer(m_copy_timer);
    }
    StopTimer();
    if (m_empty_timer != 0)
    {
        m_window.CancelTimer(m_empty_timer);
    }
    if (m_places_timer != 0)
    {
        m_window.CancelTimer(m_places_timer);
    }
    if (m_watch_timer != 0)
    {
        m_window.CancelTimer(m_watch_timer);
    }
    if (m_eject_timer != 0)
    {
        m_window.CancelTimer(m_eject_timer);
    }
}

void View::Build()
{
    auto content = std::make_unique<ContentBox>();
    content->SetRole(UI::Role::Window);
    content->SetLabel("Files");
    content->on_context = [this](UI::Point point) { ContextMenu(point); };
    content->on_key = [this](const UI::KeyEvent& event) { return Key(event); };
    m_content = content.get();

    UI::LayoutParams grows;
    grows.stretch = 1;

    auto toolbar = std::make_unique<UI::Toolbar>();
    toolbar->SetLabel("Navigation");
    auto back = std::make_unique<UI::PushButton>(std::string_view{}, UI::ButtonKind::Quiet);
    back->SetGlyph(UI::GlyphId::Back);
    back->SetLabel("Back");
    back->SetOnActivated([this] { GoBack(); });
    m_back = back.get();
    toolbar->AddLeading(std::move(back));
    auto forward = std::make_unique<UI::PushButton>(std::string_view{}, UI::ButtonKind::Quiet);
    forward->SetGlyph(UI::GlyphId::Forward);
    forward->SetLabel("Forward");
    forward->SetOnActivated([this] { GoForward(); });
    m_forward = forward.get();
    toolbar->AddLeading(std::move(forward));
    auto up = std::make_unique<UI::PushButton>("Up", UI::ButtonKind::Quiet);
    up->SetOnActivated([this] { GoUp(); });
    toolbar->AddLeading(std::move(up));
    auto path = std::make_unique<Here<UI::TextField>>(*this, m_window);
    path->SetLabel("Path");
    path->SetOnActivated([this] { Navigate(m_path->Text()); });
    m_path = path.get();
    toolbar->SetMiddle(std::move(path));
    auto empty = std::make_unique<UI::PushButton>("Empty Trash", UI::ButtonKind::Destructive);
    empty->SetOnActivated([this] { AskEmptyTrash(); });
    empty->SetVisible(false);
    m_empty = empty.get();
    toolbar->AddTrailing(std::move(empty));
    m_toolbar = toolbar.get();
    content->Add(std::move(toolbar));

    auto inner = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    inner->SetSpacing(Margin);
    inner->SetPadding({Margin, Margin, Margin, Margin});
    inner->SetLayout(grows);

    auto body = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    body->SetSpacing(Margin);
    auto list = std::make_unique<PlaceRows>(m_window);
    list->on_context = [this](size_t row) { m_context_row = row; };
    list->SetLabel("Places");
    FillPlaces(*list);
    list->SetOnTrailing(
        [this](size_t index)
        {
            if (index < m_places.size() && m_places[index].mountable)
            {
                MountVolume(index);
            }
            else if (index < m_places.size())
            {
                EjectVolume(std::string(m_places[index].path));
            }
        });
    PlaceRows* rows = list.get();
    list->SetOnChanged(
        [this, rows](size_t index)
        {
            if (index >= m_places.size() || !m_places[index].mountable)
            {
                Chosen(index);
            }
            else if (rows->pointing)
            {
                rows->tried = true;
                MountVolume(index);
            }
        });
    list->SetOnActivated(
        [this, rows](size_t index)
        {
            if (index < m_places.size() && m_places[index].mountable && !rows->tried)
            {
                MountVolume(index);
            }
        });
    list->view = this;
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

    auto grid = std::make_unique<FileGrid>(*this);
    grid->SetLabel("Files");
    grid->SetMultipleSelection(true);
    grid->SetOnChanged([this](size_t) { Picked(); });
    grid->on_context = [this](size_t) { Picked(); };
    grid->SetOnActivated([this](size_t) { OpenSelected(); });
    m_grid = grid.get();
    auto scroll = std::make_unique<Here<UI::ScrollView>>(*this);
    scroll->SetLabel("Folder");
    scroll->SetScrollAxes(false, true);
    scroll->SetFocusable(false);
    scroll->SetContent(std::move(grid));
    scroll->SetLayout(grows);
    m_icons = scroll.get();
    body->Add(std::move(scroll));
    auto table = std::make_unique<FileTable>(*this);
    table->SetLabel("Files");
    table->AddColumn("Name");
    table->AddColumn("Size");
    table->AddColumn("Date Modified");
    table->SetOrderKept(true);
    table->SetLayout(grows);
    table->SetVisible(false);
    table->SetMultipleSelection(true);
    table->SetOnChanged([this](size_t) { Picked(); });
    table->on_context = [this](size_t) { Picked(); };
    table->SetOnActivated([this](size_t) { OpenSelected(); });
    table->SetOnSorted(
        [this](size_t column, bool ascending)
        {
            SetSort(column == 1   ? SortKey::Size
                    : column == 2 ? SortKey::Modified
                                  : SortKey::Name,
                    !ascending);
        });
    m_table = table.get();
    body->Add(std::move(table));
    body->SetLayout(grows);
    inner->Add(std::move(body));

    auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    row->SetSpacing(Margin);
    auto row_label = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    row_label->SetLayout(grows);
    m_row_label = row_label.get();
    row->Add(std::move(row_label));
    auto row_bar = std::make_unique<UI::ProgressBar>();
    row_bar->SetLabel("Copy progress");
    m_row_bar = row_bar.get();
    row->Add(std::move(row_bar));
    auto row_cancel = std::make_unique<UI::PushButton>("Cancel", UI::ButtonKind::Default);
    row_cancel->SetOnActivated([this] { CancelCopy(); });
    m_row_cancel = row_cancel.get();
    row->Add(std::move(row_cancel));
    row->SetVisible(false);
    m_row = row.get();
    inner->Add(std::move(row));

    auto status = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    m_status = status.get();
    inner->Add(std::move(status));
    content->Add(std::move(inner));

    auto bottom = std::make_unique<UI::Bottombar>();
    bottom->SetLabel("Status bar");
    auto count = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    m_count = count.get();
    bottom->AddLeading(std::move(count));
    auto crumbs = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    crumbs->SetLabel("Folder path");
    crumbs->SetSpacing(2);
    m_crumbs = crumbs.get();
    bottom->SetMiddle(std::move(crumbs));
    auto free = std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted);
    m_free = free.get();
    bottom->AddTrailing(std::move(free));
    auto size = std::make_unique<UI::Slider>();
    size->SetRange(0, static_cast<int32_t>(IconSizeCount) - 1);
    size->SetLabel("Icon size");
    size->SetOnChanged([this](int32_t step) { SetIconStep(static_cast<size_t>(step)); });
    m_size = size.get();
    bottom->AddTrailing(std::move(size));
    m_bottombar = bottom.get();
    content->Add(std::move(bottom));
    ApplyPreferences();
    m_window.GetRoot().SetContent(std::move(content));

    struct Shortcut
    {
        uint16_t code;
        uint8_t modifiers;
        void (View::*action)();
    };
    const Shortcut shortcuts[] = {
        {KeyO, Super(), &View::OpenSelected},
        {KeyA, Super(), &View::SelectAll},
        {KeyR, Super(), &View::Reload},
        {KeyN, SuperShift(), &View::NewFolder},
        {KeyE, Super(), &View::EjectCurrent},
        {KeyC, Super(), &View::CopySelected},
        {KeyX, Super(), &View::CutSelected},
        {KeyV, Super(), &View::Paste},
        {KeyBackspace, Super(), &View::TrashSelected},
        {KeyBackspace, SuperShift(), &View::DeleteSelected},
        {KeyI, Super(), &View::ShowInfo},
        {KeyPeriod, SuperShift(), &View::ShowHidden},
        {KeyUp, Super(), &View::GoUp},
        {Key1, Super(), &View::ShowIcons},
        {Key2, Super(), &View::ShowList},
        {KeyLeftBracket, Super(), &View::GoBack},
        {KeyRightBracket, Super(), &View::GoForward},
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
    m_window.AddShortcut(KeyN, Super(), [this] { m_services.NewWindow(m_model.Path()); });
}

void View::BuildMenus()
{
    m_menus = UI::MenuBarModel();
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("New Window", [this] { m_services.NewWindow(m_model.Path()); }).shortcut =
        "Super+N";
    file->AddItem("New Folder", [this] { NewFolder(); }).shortcut = "Super+Shift+N";
    file->AddItem("Open", [this] { OpenSelected(); }).shortcut = "Super+O";
    file->AddItem("Open With Notes", [this] { OpenWith(NotesApp); });
    file->AddItem("Open With Viewer", [this] { OpenWith(ViewerApp); });
    file->AddItem("Rename", [this] { RenameSelected(); }).shortcut = "F2";
    file->AddItem("Move to Trash", [this] { TrashSelected(); }).shortcut = "Delete";
    file->AddItem("Delete Now", [this] { DeleteSelected(); }).shortcut = "Shift+Delete";
    file->AddItem("Info", [this] { ShowInfo(); }).shortcut = "Super+I";
    file->AddItem("Put Back", [this] { PutBackSelected(); });
    file->AddItem("Empty Trash", [this] { AskEmptyTrash(); });
    m_menu_state = CurrentMenuState();
    UI::MenuItem& eject = file->AddItem("Eject", [this] { EjectCurrent(); });
    eject.shortcut = "Super+E";
    eject.enabled = m_menu_state.eject;
    file->AddSeparator();
    file->AddItem("Close", [this] { Close(); }).shortcut = "Super+W";
    UI::MenuModel* edit = m_menus.AddMenu("Edit");
    UI::MenuItem& copy = edit->AddItem("Copy", [this] { CopySelected(); });
    copy.shortcut = "Super+C";
    copy.enabled = m_menu_state.copy;
    UI::MenuItem& cut = edit->AddItem("Cut", [this] { CutSelected(); });
    cut.shortcut = "Super+X";
    cut.enabled = m_menu_state.cut;
    UI::MenuItem& paste = edit->AddItem("Paste", [this] { Paste(); });
    paste.shortcut = "Super+V";
    paste.enabled = m_menu_state.paste;
    edit->AddItem("Select All", [this] { SelectAll(); }).shortcut = "Super+A";
    UI::MenuModel* view = m_menus.AddMenu("View");
    view->AddCheckItem("as Icons", !m_prefs.list, [this] { ShowIcons(); }).shortcut = "Super+1";
    view->AddCheckItem("as List", m_prefs.list, [this] { ShowList(); }).shortcut = "Super+2";
    view->AddSeparator();
    UI::MenuModel& sort = view->AddSubmenu("Sort By");
    sort.AddCheckItem("Name", m_prefs.sort == SortKey::Name,
                      [this] { SetSort(SortKey::Name, m_prefs.sort_descending); });
    sort.AddCheckItem("Size", m_prefs.sort == SortKey::Size,
                      [this] { SetSort(SortKey::Size, m_prefs.sort_descending); });
    sort.AddCheckItem("Date Modified", m_prefs.sort == SortKey::Modified,
                      [this] { SetSort(SortKey::Modified, m_prefs.sort_descending); });
    sort.AddSeparator();
    sort.AddCheckItem("Ascending", !m_prefs.sort_descending,
                      [this] { SetSort(m_prefs.sort, false); });
    sort.AddCheckItem("Descending", m_prefs.sort_descending,
                      [this] { SetSort(m_prefs.sort, true); });
    view->AddSeparator();
    view->AddItem("Show Hidden Files", [this] { ShowHidden(); }).shortcut = "Super+Shift+.";
    view->AddItem("Reload", [this] { Reload(); }).shortcut = "Super+R";
    view->AddSeparator();
    view->AddCheckItem("Show Toolbar", m_prefs.toolbar,
                       [this] { Toggle(&Preferences::toolbar, "files.toolbar"); });
    view->AddCheckItem("Show Bottom Bar", m_prefs.statusbar,
                       [this] { Toggle(&Preferences::statusbar, "files.statusbar"); });
    view->AddCheckItem("Item Count", m_prefs.show_count,
                       [this] { Toggle(&Preferences::show_count, "files.show_count"); });
    view->AddCheckItem("Free Space", m_prefs.show_free,
                       [this] { Toggle(&Preferences::show_free, "files.show_free"); });
    view->AddCheckItem("Path", m_prefs.show_path,
                       [this] { Toggle(&Preferences::show_path, "files.show_path"); });
    view->AddCheckItem("Icon Size", m_prefs.show_size,
                       [this] { Toggle(&Preferences::show_size, "files.show_size"); });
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

void View::SetOnEjected(std::function<void()> callback)
{
    m_on_ejected = std::move(callback);
}

const std::string& View::AlertTitle() const
{
    return m_alert_title;
}

const std::string& View::AlertBody() const
{
    return m_alert_body;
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

UI::TableView& View::Table()
{
    return *m_table;
}

UI::Widget& View::ListingWidget()
{
    return m_prefs.list ? static_cast<UI::Widget&>(*m_table) : static_cast<UI::Widget&>(*m_grid);
}

UI::ListView& View::PlaceList()
{
    return *m_list;
}

UI::TextField& View::PathField()
{
    return *m_path;
}

UI::Toolbar& View::Bar()
{
    return *m_toolbar;
}

UI::Bottombar& View::StatusBar()
{
    return *m_bottombar;
}

UI::Slider& View::IconSlider()
{
    return *m_size;
}

UI::Widget& View::Breadcrumb()
{
    return *m_crumbs;
}

const std::string& View::CountText() const
{
    return m_count->Text();
}

const std::string& View::FreeText() const
{
    return m_free->Text();
}

const Preferences& View::Prefs() const
{
    return m_prefs;
}

void View::SetPreferences(
    const Preferences& preferences,
    std::function<void(const std::string& key, const std::string& value)> save)
{
    m_prefs = preferences;
    m_save = std::move(save);
    ApplyPreferences();
    BuildMenus();
    Refill();
}

void View::Save(const char* key, const char* value)
{
    if (m_save)
    {
        m_save(key, value);
    }
}

void View::ShowIcons()
{
    SetListView(false);
}

void View::ShowList()
{
    SetListView(true);
}

void View::SetListView(bool list)
{
    if (m_prefs.list == list)
    {
        return;
    }
    const bool focused = m_window.Focus() == &ListingWidget();
    m_prefs.list = list;
    Save("files.view", list ? "list" : "icons");
    ApplyPreferences();
    Refill();
    BuildMenus();
    if (focused)
    {
        m_window.SetFocus(&ListingWidget());
    }
    if (m_on_menus_changed)
    {
        m_on_menus_changed();
    }
}

void View::SetSort(SortKey key, bool descending)
{
    m_prefs.sort = key;
    m_prefs.sort_descending = descending;
    Save("files.sort", key == SortKey::Name ? "name" : key == SortKey::Size ? "size" : "modified");
    Save("files.sort_desc", descending ? "on" : "off");
    ApplyPreferences();
    Refill();
    BuildMenus();
    if (m_on_menus_changed)
    {
        m_on_menus_changed();
    }
}

void View::Toggle(bool Preferences::* part, const char* key)
{
    m_prefs.*part = !(m_prefs.*part);
    if (m_save)
    {
        m_save(key, m_prefs.*part ? "on" : "off");
    }
    ApplyPreferences();
    BuildMenus();
    if (m_on_menus_changed)
    {
        m_on_menus_changed();
    }
}

void View::SetIconStep(size_t step)
{
    m_prefs.icon_size = std::min(step, IconSizeCount - 1);
    if (m_save)
    {
        m_save("files.icon_size", std::to_string(IconSizes[m_prefs.icon_size]));
    }
    ApplyPreferences();
}

void View::ApplyPreferences()
{
    m_toolbar->SetVisible(m_prefs.toolbar);
    m_icon_view = !m_prefs.list;
    const bool size = m_prefs.show_size && m_icon_view;
    m_bottombar->SetVisible(m_prefs.statusbar &&
                            (m_prefs.show_count || m_prefs.show_free || m_prefs.show_path || size));
    m_bottombar->SetChildVisible(*m_count, m_prefs.show_count);
    m_bottombar->SetChildVisible(*m_free, m_prefs.show_free && !m_free->Text().empty());
    m_bottombar->SetChildVisible(*m_crumbs, m_prefs.show_path);
    m_bottombar->SetChildVisible(*m_size, size);
    m_size->SetValue(static_cast<int32_t>(m_prefs.icon_size));
    m_grid->SetIconSize(IconSizes[m_prefs.icon_size]);
    m_icons->SetVisible(!m_prefs.list);
    m_table->SetVisible(m_prefs.list);
    m_model.SetSort(m_prefs.sort, m_prefs.sort_descending);
    m_table->SortBy(m_prefs.sort == SortKey::Size       ? 1
                    : m_prefs.sort == SortKey::Modified ? 2
                                                        : 0,
                    !m_prefs.sort_descending);
}

void View::UpdateStatus()
{
    m_count->SetText(FormatCount(m_model.Count(), m_model.SelectedCount()));
}

void View::UpdateFree()
{
    const Place* volume = VolumeOf(m_places, m_model.Path());
    uint64_t free_bytes = 0;
    const bool known =
        m_services.FreeSpace(volume != nullptr ? volume->path : m_model.Path(), &free_bytes);
    m_free->SetText(known ? FormatSize(free_bytes) + " free" : std::string());
    m_bottombar->SetChildVisible(*m_free, m_prefs.show_free && known);
}

void View::UpdateCrumbs()
{
    const std::string& path = m_model.Path();
    if (path == m_crumb_path && m_crumbs->ChildCount() > 0)
    {
        return;
    }
    m_crumb_path = path;
    while (m_crumbs->ChildCount() > 0)
    {
        m_crumbs->Remove(*m_crumbs->ChildAt(0));
    }
    struct Crumb
    {
        std::string label;
        std::string target;
    };
    std::vector<Crumb> all{{"/", "/"}};
    for (size_t at = 1; at < path.size();)
    {
        size_t end = path.find('/', at);
        end = end == std::string::npos ? path.size() : end;
        if (end > at)
        {
            all.push_back({path.substr(at, end - at), path.substr(0, end)});
        }
        at = end + 1;
    }
    std::vector<Crumb> shown;
    const bool elided = all.size() > MaxCrumbs;
    if (elided)
    {
        shown.push_back({"...", all[all.size() - MaxCrumbs].target});
        shown.insert(shown.end(), all.end() - (MaxCrumbs - 1), all.end());
    }
    else
    {
        shown = all;
    }
    for (size_t index = 0; index < shown.size(); ++index)
    {
        if (index > 0)
        {
            auto separator = std::make_unique<UI::Label>(">", UI::TypeRole::Body, UI::Tone::Muted);
            UI::LayoutParams centred;
            centred.align = UI::Align::Center;
            separator->SetLayout(centred);
            m_crumbs->Add(std::move(separator));
        }
        auto button = std::make_unique<UI::PushButton>(UI::DisplayFileName(shown[index].label),
                                                       UI::ButtonKind::Quiet);
        if (index == 0 && elided)
        {
            button->SetLabel("Parent folders");
        }
        button->SetOnActivated([this, target = shown[index].target] { GoTo(target); });
        m_crumbs->Add(std::move(button));
    }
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
        m_places_timer = m_window.AddRepeating(PlacesPollMs, [this] { PollPlaces(); }, m_content);
    }
    if (m_watch_timer == 0)
    {
        m_watch_timer =
            m_window.AddRepeating(WatchIntervalMs, [this] { CheckFolder(); }, m_content);
    }
    m_started_from_note = wanted && folder != m_home;
    m_model.GoTo(wanted ? folder : m_home);
    Begin();
    m_window.SetFocus(&ListingWidget());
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
    FileInfo folder;
    if (m_lists.Lstat(m_model.Path(), &folder) == Desktop::Trash::Error::None)
    {
        m_watch.Arm(m_services.NowMs(), folder.changed);
    }
    else
    {
        m_watch.Disarm();
    }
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

void View::CheckFolder()
{
    if (!m_started || Reading() || m_window.DialogOpen())
    {
        return;
    }
    const bool moved =
        m_watch.Poll(m_services.NowMs(),
                     [this](int64_t* changed)
                     {
                         FileInfo folder;
                         if (m_lists.Lstat(m_model.Path(), &folder) != Desktop::Trash::Error::None)
                         {
                             return false;
                         }
                         *changed = folder.changed;
                         return true;
                     });
    if (moved)
    {
        Reload();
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
    m_table->Clear();
    if (m_prefs.list)
    {
        FillTable();
    }
    else
    {
        FillGrid();
    }
    UpdateStatus();
}

void View::Picked()
{
    const std::vector<size_t> items =
        m_prefs.list ? m_table->SelectedRows() : m_grid->SelectedItems();
    const size_t lead = m_prefs.list ? m_table->Selected() : m_grid->Selected();
    std::vector<std::string> names;
    for (const size_t index : items)
    {
        if (index < m_model.Count())
        {
            names.push_back(m_model.At(index).name);
        }
    }
    m_model.SelectNames(std::move(names), lead < m_model.Count() ? m_model.At(lead).name : "");
    SyncMenus();
}

void View::SelectAll()
{
    if (m_window.DialogOpen() || Typing() || m_model.Count() == 0)
    {
        return;
    }
    std::vector<size_t> all(m_model.Count());
    for (size_t index = 0; index < all.size(); ++index)
    {
        all[index] = index;
    }
    const int64_t lead = m_model.SelectedIndex();
    const size_t first = lead >= 0 ? static_cast<size_t>(lead) : 0;
    if (m_prefs.list)
    {
        m_table->SetSelectedRows(all, first);
    }
    else
    {
        m_grid->SetSelectedItems(all, first);
    }
    Picked();
}

void View::FillGrid()
{
    for (size_t index = 0; index < m_model.Count(); ++index)
    {
        const Item& item = m_model.At(index);
        m_grid->AddItem(UI::DisplayFileName(item.name), GlyphOf(item),
                        item.hidden ? UI::IconGrid::Tone::Muted : UI::IconGrid::Tone::Accent);
    }
    const int64_t selected = m_model.SelectedIndex();
    if (selected >= 0)
    {
        m_grid->SetSelectedItems(m_model.SelectedIndices(), static_cast<size_t>(selected));
    }
}

void View::FillTable()
{
    for (size_t index = 0; index < m_model.Count(); ++index)
    {
        const Item& item = m_model.At(index);
        const size_t row = m_table->AddRow(
            {UI::DisplayFileName(item.name), item.is_folder ? "--" : FormatSize(item.info.size),
             item.info.modified == 0 ? "--" : FormatDate(item.info.modified)});
        m_table->SetRowIcon(row, GlyphOf(item), item.hidden);
    }
    const int64_t selected = m_model.SelectedIndex();
    if (selected >= 0)
    {
        m_table->SetSelectedRows(m_model.SelectedIndices(), static_cast<size_t>(selected));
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
    if (!m_carry.empty())
    {
        m_message = std::move(m_carry);
        m_carry.clear();
    }
    Refresh();
    if (!m_focused)
    {
        m_focused = m_window.SetFocus(&ListingWidget());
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
    m_toolbar->SetChildVisible(*m_empty, m_model.InTrash());
    SelectPlace();
    UpdateFree();
    UpdateCrumbs();
    SyncMenus();
}

void View::FillPlaces(UI::ListView& list)
{
    for (const Place& place : m_places)
    {
        const size_t row =
            list.AddItem(UI::DisplayFileName(RowText(place)), PlaceGlyph(place.kind));
        if (place.mountable)
        {
            list.SetTrailing(row, UI::GlyphId::Plus, "Mount " + UI::DisplayFileName(place.label));
        }
        else if (place.kind == PlaceKind::Volume && !place.disk.empty())
        {
            list.SetTrailing(row, UI::GlyphId::Eject, "Eject " + UI::DisplayFileName(place.label));
        }
    }
}

void View::RefreshPlaces()
{
    std::vector<Place> places = BuildPlaces(m_home, m_services.Mounts(), m_services.Partitions());
    if (places != m_places)
    {
        m_places = std::move(places);
        m_list->Clear();
        FillPlaces(*m_list);
        BuildMenus();
        if (m_on_menus_changed)
        {
            m_on_menus_changed();
        }
        SelectPlace();
    }
    ShowVolume();
    SyncMenus();
}

bool View::PollPlaces()
{
    const Place* was = VolumeOf(m_places, m_model.Path());
    const std::string point = was != nullptr ? was->path : std::string();
    RefreshPlaces();
    if (point.empty())
    {
        return false;
    }
    for (const Place& place : m_places)
    {
        if (place.kind == PlaceKind::Volume && place.path == point)
        {
            return false;
        }
    }
    GoHome("The disk was removed");
    return true;
}

void View::GoHome(const std::string& status)
{
    m_carry = status;
    m_model.GoTo(m_home);
    Begin();
}

bool View::EjectableHere() const
{
    const Place* volume = VolumeOf(m_places, m_model.Path());
    return volume != nullptr && !volume->disk.empty();
}

MenuState View::CurrentMenuState() const
{
    const Place* here = VolumeOf(m_places, m_model.Path());
    MenuInputs in;
    in.selected = m_model.SelectedCount() > 0;
    in.in_trash = m_model.InTrash();
    in.job_running = m_job != nullptr || m_queue != nullptr;
    in.paste_pending = m_paste_pending;
    in.dialog_open = m_window.DialogOpen();
    in.read_only = here != nullptr && here->read_only;
    in.ejectable = here != nullptr && !here->disk.empty();
    in.job_touches = here != nullptr && JobTouches(*here);
    return MenusFor(in);
}

void View::SyncMenus()
{
    UpdateStatus();
    if (!(CurrentMenuState() == m_menu_state))
    {
        BuildMenus();
        if (m_on_menus_changed)
        {
            m_on_menus_changed();
        }
    }
}

void View::EjectCurrent()
{
    const Place* volume = VolumeOf(m_places, m_model.Path());
    if (volume != nullptr && !volume->disk.empty())
    {
        EjectVolume(std::string(volume->path));
    }
}

void View::EjectVolume(const std::string& path)
{
    if (m_eject_timer != 0 || m_window.DialogOpen())
    {
        return;
    }
    const Place* place = nullptr;
    for (const Place& candidate : m_places)
    {
        if (candidate.kind == PlaceKind::Volume && candidate.path == path)
        {
            place = &candidate;
        }
    }
    if (place == nullptr)
    {
        return;
    }
    switch (JudgeEject(*place, m_services.MayEject(), JobTouches(*place)))
    {
    case EjectVerdict::NotRemovable:
        return;
    case EjectVerdict::NeedsRight:
        AdminAlert(place->disk);
        return;
    case EjectVerdict::CopyRunning:
        Alert("The disk was not ejected", "In use by Files: a copy is running");
        return;
    case EjectVerdict::Allowed:
        break;
    }
    EjectJob job;
    job.disk = place->disk;
    job.label = place->label;
    job.prior = m_message;
    const Place* here = VolumeOf(m_places, m_model.Path());
    job.on_disk = here != nullptr && here->disk == job.disk;
    if (job.on_disk && m_model.State() == Listing::Reading)
    {
        StopTimer();
        m_model.Stop();
        job.stopped = true;
    }
    m_message = "Ejecting...";
    m_status->SetText(m_message);
    m_eject_timer = m_window.AddTimer(
        0,
        [this, job]
        {
            m_eject_timer = 0;
            RunEject(job);
        },
        m_content);
}

bool View::Ejecting() const
{
    return m_eject_timer != 0;
}

void View::RunEject(const EjectJob& job)
{
    const int result = m_services.Eject(job.disk);
    const std::string unplug = UI::DisplayFileName(job.label) + " can be unplugged";
    switch (result)
    {
    case 0:
        if (job.on_disk)
        {
            GoHome(unplug);
        }
        else
        {
            m_message = unplug;
            m_status->SetText(m_message);
            PollPlaces();
        }
        break;
    case EBUSY:
        RestoreAfterEject(job);
        Alert("The disk was not ejected", "It is in use by another program");
        break;
    case ENOENT:
        if (!PollPlaces())
        {
            RestoreAfterEject(job);
        }
        break;
    case EIO:
        if (!PollPlaces())
        {
            RestoreAfterEject(job);
        }
        Alert("The disk was not ejected",
              "Its last changes could not be written. Do not unplug it yet.");
        break;
    case EPERM:
        RestoreAfterEject(job);
        AdminAlert(job.disk);
        break;
    default:
        RestoreAfterEject(job);
        Alert("The disk was not ejected", "The disk did not answer");
        break;
    }
    if (m_on_ejected)
    {
        m_on_ejected();
    }
}

void View::RestoreAfterEject(const EjectJob& job)
{
    if (job.stopped)
    {
        m_model.Reload();
        Begin();
        return;
    }
    m_message = job.prior;
    m_status->SetText(m_message);
}

void View::AdminAlert(const std::string& disk)
{
    Alert("Ejecting needs the administrator", ("In Terminal: sudo eject " + disk).c_str());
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

void View::MountVolume(size_t index)
{
    if (m_window.DialogOpen())
    {
        return;
    }
    const std::string volume = m_places[index].source;
    const int error = m_services.Mount(volume);
    if (error == 0)
    {
        PollPlaces();
        const auto mounted = std::find_if(m_places.begin(), m_places.end(), [&](const Place& place)
                                          { return place.source == volume && !place.mountable; });
        if (mounted != m_places.end())
        {
            GoTo(mounted->path);
        }
        return;
    }
    Alert("The disk was not mounted", error == EPERM   ? "The desktop did not allow it"
                                      : error == EBUSY ? "It is already mounted"
                                                       : "It could not be read");
}

void View::Alert(const char* title, const char* sentence)
{
    m_alert_title = title;
    m_alert_body = sentence;
    m_window.ShowAlert(title, sentence, {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}},
                       UI::AlertType::Error);
    SyncMenus();
}

void View::OpenSelected()
{
    const std::vector<size_t> indices = m_model.SelectedIndices();
    if (indices.size() == 1)
    {
        Open(indices.front());
        return;
    }
    // Several: folders open in windows of their own, so the folder shown stays.
    std::vector<std::string> folders;
    std::vector<size_t> files;
    for (const size_t index : indices)
    {
        const Item& item = m_model.At(index);
        const std::string path = Join(m_model.Path(), item.name);
        if (item.is_folder ||
            (item.info.kind == Desktop::Trash::NodeKind::Link && m_services.IsFolder(path)))
        {
            folders.push_back(path);
        }
        else
        {
            files.push_back(index);
        }
    }
    for (const std::string& folder : folders)
    {
        m_services.NewWindow(folder);
    }
    for (const size_t index : files)
    {
        if (m_window.DialogOpen())
        {
            return;
        }
        Open(index);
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
    const std::vector<size_t> indices = m_model.SelectedIndices();
    for (const size_t index : indices)
    {
        const Item& item = m_model.At(index);
        if (item.is_folder || item.info.kind != Desktop::Trash::NodeKind::File)
        {
            Alert("The file was not opened", NoAppSentence());
            return;
        }
    }
    for (const size_t index : indices)
    {
        Launch(app, Join(m_model.Path(), m_model.At(index).name));
    }
}

void View::Launch(const std::string& app, const std::string& path)
{
    if (!m_services.OpenIn(app, path))
    {
        Alert("The file was not opened",
              (app == ViewerApp ? "Viewer could not be started" : "Notes could not be started"));
    }
}

std::vector<Subject> View::SelectedSubjects() const
{
    std::vector<Subject> subjects;
    for (const size_t index : m_model.SelectedIndices())
    {
        Subject subject;
        subject.folder = m_model.Path();
        subject.name = m_model.At(index).name;
        subject.shown = m_model.At(index).info;
        subjects.push_back(std::move(subject));
    }
    return subjects;
}

bool View::ListEntries(const std::vector<Subject>& subjects,
                       std::vector<UI::FileListEntry>* entries) const
{
    for (const Subject& subject : subjects)
    {
        UI::FileListEntry entry;
        if (!EntryOf(subject, &entry))
        {
            return false;
        }
        entries->push_back(std::move(entry));
    }
    return !entries->empty();
}

bool View::SelectedSubject(Subject* subject) const
{
    const Item* item = m_model.Selected();
    if (item == nullptr || m_model.SelectedCount() != 1)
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
    m_window.SetFocus(&ListingWidget());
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
    const std::vector<Subject> subjects = SelectedSubjects();
    if (m_window.DialogOpen() || m_model.InTrash() || subjects.empty())
    {
        return;
    }
    // The first failure is reported; items on a volume without a Trash are asked about at once.
    OpResult result;
    std::vector<Subject> elsewhere;
    for (const Subject& subject : subjects)
    {
        const OpResult one = m_operations.MoveToTrash(subject, m_services.TrashDate());
        if (one.failure == Failure::OtherVolume)
        {
            elsewhere.push_back(subject);
        }
        else if (result.Ok())
        {
            result = one;
        }
    }
    if (!elsewhere.empty() && result.Ok())
    {
        if (elsewhere.size() < subjects.size())
        {
            m_model.Reload();
            Begin();
        }
        AskDelete(elsewhere, true);
        return;
    }
    Finished(result, subjects.size() == 1 ? "The item was not moved to the Trash"
                                          : "The items were not moved to the Trash");
}

void View::DeleteSelected()
{
    const std::vector<Subject> subjects = SelectedSubjects();
    if (m_window.DialogOpen() || subjects.empty())
    {
        return;
    }
    AskDelete(subjects, false);
}

void View::AskDelete(const std::vector<Subject>& subjects, bool trash_failed)
{
    const Place* here = VolumeOf(m_places, m_model.Path());
    DeleteInputs in;
    in.in_trash = m_model.InTrash();
    in.job_touches = here != nullptr && JobTouches(*here);
    in.read_only = here != nullptr && here->read_only;
    const DeleteVerdict verdict = JudgeDeleteNow(in);
    if (verdict != DeleteVerdict::Allowed)
    {
        Alert("The item was not deleted", DescribeVerdict(verdict));
        return;
    }
    const DeleteQuestion question = subjects.size() == 1
                                        ? QuestionFor(UI::DisplayFileName(subjects.front().name),
                                                      subjects.front().shown.kind, trash_failed)
                                        : QuestionForMany(subjects.size(), trash_failed);
    // Cancel comes first: it holds the focus when the dialog opens, so Enter never deletes.
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
    buttons.push_back({"Delete", UI::ButtonKind::Destructive, [this, subjects]
                       {
                           OpResult result;
                           for (const Subject& subject : subjects)
                           {
                               const OpResult one = m_operations.DeleteNow(subject);
                               if (result.Ok() && !one.Ok())
                               {
                                   result = one;
                               }
                           }
                           Finished(result, subjects.size() == 1 ? "The item was not deleted"
                                                                 : "The items were not deleted");
                       }});
    m_window.ShowDialog(question.title, question.body, std::move(buttons), {});
}

void View::ShowInfo()
{
    Subject subject;
    if (m_window.DialogOpen() || !SelectedSubject(&subject))
    {
        return;
    }
    const FileInfo& info = subject.shown;
    const Place* here = VolumeOf(m_places, m_model.Path());
    const bool editable = MayChangeMode(m_services.UserId(), info,
                                        here != nullptr && here->read_only, m_model.InTrash());
    struct Held
    {
        bool on[SwitchCount] = {};
    };
    auto held = std::make_shared<Held>();
    auto box = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    box->SetLabel("Info");
    box->SetSpacing(4);
    for (const InfoRow& row :
         InfoRows(info, UI::DisplayFileName(subject.name), m_services.OwnerName(info.owner),
                  m_services.GroupName(info.group)))
    {
        auto line = std::make_unique<UI::Label>(row.label + ": " + row.value);
        line->SetWrapping(true);
        box->Add(std::move(line));
    }
    for (size_t first = 0; first < SwitchCount; first += 3)
    {
        auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
        row->SetSpacing(Margin);
        for (size_t index = first; index < first + 3; ++index)
        {
            held->on[index] = SwitchOn(info.mode, index);
            auto check = std::make_unique<UI::CheckBox>(SwitchLabel(index));
            check->SetChecked(held->on[index]);
            check->SetEnabled(editable);
            check->SetOnToggled([held, index](bool on) { held->on[index] = on; });
            row->Add(std::move(check));
        }
        box->Add(std::move(row));
    }
    UI::DialogContent content;
    content.widget = std::move(box);
    content.size = {InfoWidth, InfoHeight};
    std::vector<UI::DialogButton> buttons;
    if (editable)
    {
        buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
        buttons.push_back({"Apply", UI::ButtonKind::Primary, [this, subject, held]
                           {
                               const uint32_t mode = ModeWithSwitches(subject.shown.mode, held->on);
                               if (mode != (subject.shown.mode & 07777))
                               {
                                   Finished(m_operations.SetMode(subject, mode & PermissionBits),
                                            "The mode was not changed");
                               }
                           }});
    }
    else
    {
        buttons.push_back({"Close", UI::ButtonKind::Default, {}});
    }
    m_window.ShowContentDialog("Info", std::move(content), std::move(buttons), {});
}

void View::PutBackSelected()
{
    const std::vector<Subject> subjects = SelectedSubjects();
    if (m_window.DialogOpen() || !m_model.InTrash() || subjects.empty())
    {
        return;
    }
    OpResult result;
    for (const Subject& subject : subjects)
    {
        const OpResult one = m_operations.PutBack(subject);
        if (result.Ok())
        {
            result = one;
        }
    }
    Finished(result,
             subjects.size() == 1 ? "The item was not put back" : "The items were not put back");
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
    UI::Widget* order[] = {m_list, m_path, &ListingWidget()};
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

bool View::EditChord(const UI::KeyEvent& event)
{
    const uint8_t modifiers =
        event.modifiers & (Super() | UI::Mask(UI::Modifier::Control) | UI::Mask(UI::Modifier::Alt) |
                           UI::Mask(UI::Modifier::Shift));
    if (event.action != UI::KeyAction::Press || modifiers != UI::Mask(UI::Modifier::Control) ||
        Typing() || (m_window.Focus() != &ListingWidget() && m_window.Focus() != m_list))
    {
        return false;
    }
    if (event.code == KeyC)
    {
        CopySelected();
        return true;
    }
    if (event.code == KeyX)
    {
        CutSelected();
        return true;
    }
    if (event.code == KeyV)
    {
        Paste();
        return true;
    }
    return false;
}

bool View::Key(const UI::KeyEvent& event)
{
    if (EditChord(event))
    {
        return true;
    }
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
            if ((event.modifiers & UI::Mask(UI::Modifier::Shift)) != 0)
            {
                DeleteSelected();
            }
            else
            {
                TrashSelected();
            }
            return true;
        }
        return false;
    default:
        return false;
    }
}

bool View::CanCopy() const
{
    return CurrentMenuState().copy;
}

bool View::CanPaste() const
{
    return CurrentMenuState().paste;
}

bool View::CanCut() const
{
    return CurrentMenuState().cut;
}

void View::CopySelected()
{
    PutOnClipboard(false);
}

void View::CutSelected()
{
    PutOnClipboard(true);
}

void View::PutOnClipboard(bool cut)
{
    const std::vector<Subject> subjects = SelectedSubjects();
    std::vector<UI::FileListEntry> entries;
    if (!(cut ? CanCut() : CanCopy()) || subjects.empty())
    {
        return;
    }
    if (!ListEntries(subjects, &entries) || !UI::Clipboard::SetFiles(entries))
    {
        Alert(subjects.size() == 1 ? "The item was not copied" : "The items were not copied",
              Describe(Failure::BadName));
        return;
    }
    m_cut = cut ? std::move(entries) : std::vector<UI::FileListEntry>{};
    m_message = cut ? "Cut to the clipboard" : "Copied to the clipboard";
    m_status->SetText(m_message);
}

void View::Paste()
{
    if (!CanPaste())
    {
        return;
    }
    m_paste_pending = true;
    SyncMenus();
    const std::optional<UI::ClipboardContent> content = UI::Clipboard::AskContent(
        this, [this](const UI::ClipboardContent& answer) { Pasted(answer); });
    if (content)
    {
        Pasted(*content);
    }
}

void View::Pasted(const UI::ClipboardContent& content)
{
    m_paste_pending = false;
    std::vector<UI::FileListEntry> entries;
    if (content.kind != Desktop::Wire::ClipboardKind::Files ||
        !UI::DecodeFileList(content.bytes, &entries))
    {
        m_message = "The clipboard holds no files";
        m_status->SetText(m_message);
        SyncMenus();
        return;
    }
    const auto same = [](const UI::FileListEntry& a, const UI::FileListEntry& b)
    { return a.volume == b.volume && a.node == b.node && a.path == b.path; };
    if (!m_cut.empty() &&
        std::equal(m_cut.begin(), m_cut.end(), entries.begin(), entries.end(), same))
    {
        UI::DropData data;
        data.kind = Desktop::Wire::ClipboardKind::Files;
        data.files = std::move(entries);
        m_cut.clear();
        Drop(data, m_model.Path(), false, Desktop::Wire::DragMove);
        return;
    }
    std::vector<Subject> subjects;
    std::vector<std::string> parents;
    m_changed.clear();
    for (const UI::FileListEntry& entry : entries)
    {
        const std::string folder = ParentOf(entry.path);
        Subject subject;
        subject.folder = folder;
        subject.name = entry.path.substr(folder == "/" ? 1 : folder.size() + 1);
        if (m_lists.Lstat(entry.path, &subject.shown) != Desktop::Trash::Error::None ||
            subject.shown.volume != entry.volume || subject.shown.node != entry.node)
        {
            m_changed.push_back(subject.name);
            continue;
        }
        parents.push_back(folder);
        subjects.push_back(std::move(subject));
    }
    if (subjects.empty())
    {
        m_changed.clear();
        Alert("The item was not copied", Describe(Failure::Changed));
        return;
    }
    const Failure failure = StartCopy(subjects, parents, m_model.Path());
    if (failure != Failure::None)
    {
        m_changed.clear();
        Alert("The item was not copied", Describe(failure));
    }
}

Failure View::StartCopy(const std::vector<Subject>& subjects,
                        const std::vector<std::string>& parents, const std::string& destination)
{
    auto job = std::make_unique<CopyJob>();
    const Failure failure = m_operations.Copy(
        subjects, destination, m_lists, [](const CopyQuestion&) { return CopyAnswer::Later; },
        job.get());
    if (failure != Failure::None)
    {
        return failure;
    }
    m_job = std::move(job);
    m_job_folder = destination;
    m_job_points.clear();
    std::vector<std::string> folders = parents;
    folders.push_back(m_job_folder);
    for (const std::string& folder : folders)
    {
        std::string real;
        if (m_lists.Resolve(folder, &real) != Desktop::Trash::Error::None)
        {
            real = folder;
        }
        const Place* volume = VolumeOf(m_places, real);
        if (volume != nullptr)
        {
            m_job_points.push_back(volume->path);
        }
    }
    m_message = "Copying...";
    m_status->SetText(m_message);
    m_stopping = false;
    m_row_bar->SetValue(0);
    m_row_bar->SetIndeterminate(true);
    m_row_label->SetText(ProgressText(m_job->Progress()));
    m_row->SetVisible(true);
    m_copy_timer = m_window.AddRepeating(StepDelayMs, [this] { StepCopy(); }, m_content);
    SyncMenus();
    return Failure::None;
}

bool View::Copying() const
{
    return m_job != nullptr;
}

bool View::JobTouches(const Place& place) const
{
    if (m_job == nullptr)
    {
        return false;
    }
    for (const std::string& point : m_job_points)
    {
        if (point == place.path)
        {
            return true;
        }
    }
    return false;
}

void View::StepCopy()
{
    if (m_job == nullptr || m_question_open)
    {
        return;
    }
    const uint64_t start = m_services.NowMs();
    for (int steps = 0; steps < MaxStepsPerTick; ++steps)
    {
        if (!m_job->Step())
        {
            UpdateRow();
            FinishCopy();
            return;
        }
        if (m_job->Progress().state == CopyState::Asking)
        {
            AskQuestion();
            break;
        }
        if (m_services.NowMs() - start >= SliceMs)
        {
            break;
        }
    }
    UpdateRow();
}

void View::UpdateRow()
{
    const CopyProgress progress = m_job->Progress();
    const std::string text = m_stopping ? "Stopping..." : ProgressText(progress);
    if (m_row_label->Text() != text)
    {
        m_row_label->SetText(text);
    }
    const bool planning = progress.state == CopyState::Planning;
    if (m_row_bar->Indeterminate() != planning)
    {
        m_row_bar->SetIndeterminate(planning);
    }
    // A bar that moved back would read as a restart.
    if (!planning && ProgressMilli(progress) > m_row_bar->Value())
    {
        m_row_bar->SetValue(ProgressMilli(progress));
    }
}

void View::AskQuestion()
{
    const CopyQuestion* question = m_job->Question();
    if (question == nullptr || m_question_open)
    {
        return;
    }
    std::vector<std::string> names;
    for (const ItemResult& result : m_job->Results())
    {
        names.push_back(result.name);
    }
    m_question_open = true;
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Continue", UI::ButtonKind::Primary, [this]
                       {
                           m_question_open = false;
                           m_job->Answer(CopyAnswer::Continue);
                       }});
    buttons.push_back({"Stop", UI::ButtonKind::Default, [this]
                       {
                           m_question_open = false;
                           m_job->Answer(CopyAnswer::Stop);
                       }});
    // The toolkit cannot close a dialog from outside, so Escape is this window's Cancel here.
    m_window.ShowDialog("An item cannot be read", QuestionBody(*question, names),
                        std::move(buttons),
                        [this]
                        {
                            m_question_open = false;
                            CancelCopy();
                        });
}

void View::CancelCopy()
{
    if (m_job == nullptr || m_stopping)
    {
        return;
    }
    m_stopping = true;
    m_job->Cancel();
    m_row_cancel->SetEnabled(false);
    UpdateRow();
}

void View::Close()
{
    if (m_job == nullptr)
    {
        m_finish();
        return;
    }
    if (m_close_asked)
    {
        return;
    }
    m_close_asked = true;
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Stop Copying", UI::ButtonKind::Destructive, [this]
                       {
                           m_close_asked = false;
                           StopAndFinish();
                       }});
    buttons.push_back({"Keep Copying", UI::ButtonKind::Default, [this] { m_close_asked = false; }});
    m_window.ShowDialog("Stop copying?",
                        "Items copied so far stay; the one in progress is removed.",
                        std::move(buttons), [this] { m_close_asked = false; });
}

void View::StopAndFinish()
{
    if (m_job != nullptr)
    {
        m_job->Cancel();
        while (m_job->Step())
        {
        }
        m_job.reset();
        DiscardDropStage();
        m_job_points.clear();
        m_changed.clear();
        m_window.CancelTimer(m_copy_timer);
        m_copy_timer = 0;
    }
    m_finish();
}

UI::Widget& View::CopyRow()
{
    return *m_row;
}

UI::Label& View::CopyLabel()
{
    return *m_row_label;
}

UI::ProgressBar& View::CopyBar()
{
    return *m_row_bar;
}

void View::FinishCopy()
{
    const CopyState state = m_job->Progress().state;
    if (m_queue)
    {
        CommitDrop(*m_job);
    }
    const std::vector<std::string> lines = ReportLines(*m_job, ReportLinesMax, m_changed);
    const bool clean = state == CopyState::Done && lines.empty();
    const size_t items = m_job->Results().size();
    std::string made;
    for (const ItemResult& result : m_job->Results())
    {
        if (result.whole)
        {
            made = result.made;
            break;
        }
    }
    const std::string folder = m_job_folder;
    m_job.reset();
    m_job_points.clear();
    m_changed.clear();
    m_window.CancelTimer(m_copy_timer);
    m_copy_timer = 0;
    m_stopping = false;
    m_row->SetVisible(false);
    m_row_cancel->SetEnabled(true);

    if (m_queue)
    {
        NextDrop();
        return;
    }
    if (folder == m_model.Path())
    {
        if (!made.empty())
        {
            m_model.Select(made);
        }
        m_model.Reload();
        if (clean)
        {
            m_carry = "Copied " + Plural(items, "item", "items");
        }
        Begin();
    }
    else if (clean)
    {
        m_message = "Copied " + Plural(items, "item", "items");
        m_status->SetText(m_message);
    }
    if (!clean)
    {
        std::string body;
        for (const std::string& line : lines)
        {
            body += body.empty() ? "" : "\n";
            body += line;
        }
        const char* title = state == CopyState::Stopped     ? "The copy stopped"
                            : state == CopyState::Cancelled ? "The copy was cancelled"
                                                            : "Some items were not copied";
        m_alert_title = title;
        m_alert_body = body;
        m_window.ShowAlert(title, body, {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}},
                           UI::AlertType::Error);
    }
    SyncMenus();
}

bool View::Dropping() const
{
    return m_queue != nullptr;
}

std::string View::FolderAt(size_t cell) const
{
    if (cell < m_model.Count() && m_model.At(cell).info.kind == Desktop::Trash::NodeKind::Directory)
    {
        return Join(m_model.Path(), m_model.At(cell).name);
    }
    return m_model.Path();
}

std::optional<UI::DragData> View::DragOf(size_t cell) const
{
    if (cell >= m_model.Count() || m_model.InTrash())
    {
        return std::nullopt;
    }
    std::vector<Subject> subjects = SelectedSubjects();
    const bool in_selection =
        std::any_of(subjects.begin(), subjects.end(),
                    [&](const Subject& subject) { return subject.name == m_model.At(cell).name; });
    if (!in_selection)
    {
        Subject subject;
        subject.folder = m_model.Path();
        subject.name = m_model.At(cell).name;
        subject.shown = m_model.At(cell).info;
        subjects = {subject};
    }
    std::vector<UI::FileListEntry> entries;
    if (!ListEntries(subjects, &entries))
    {
        return std::nullopt;
    }
    UI::DragData data;
    data.kind = Desktop::Wire::ClipboardKind::Files;
    data.actions = Desktop::Wire::DragCopy | Desktop::Wire::DragMove;
    data.bytes = UI::EncodeFileList(entries);
    return data;
}

uint32_t View::Over(const std::string& folder, bool trash, const UI::DragInfo& info) const
{
    if (info.kind != Desktop::Wire::ClipboardKind::Files || m_job != nullptr ||
        m_queue != nullptr || m_window.DialogOpen() || (!trash && m_model.InTrash()))
    {
        return 0;
    }
    const Place* volume = VolumeOf(m_places, folder);
    if (volume != nullptr && volume->read_only)
    {
        return 0;
    }
    const bool alt = (info.modifiers & UI::Mask(UI::Modifier::Alt)) != 0;
    const uint32_t wanted = alt ? Desktop::Wire::DragCopy : Desktop::Wire::DragMove;
    if (trash)
    {
        return info.actions & Desktop::Wire::DragMove & wanted;
    }
    return (info.actions & wanted) != 0 ? wanted : info.actions & Desktop::Wire::DragCopy;
}

void View::DropLine(const std::string& name, Failure failure)
{
    m_queue->lines.push_back(UI::DisplayFileName(name) + ": " + Describe(failure));
}

void View::Drop(const UI::DropData& data, const std::string& folder, bool trash, uint32_t action)
{
    if (data.kind != Desktop::Wire::ClipboardKind::Files || m_job != nullptr ||
        m_queue != nullptr || m_window.DialogOpen())
    {
        return;
    }
    auto queue = std::make_unique<DropQueue>();
    queue->folder = folder;
    queue->copy = action == Desktop::Wire::DragCopy;
    std::vector<std::string> changed;
    for (const UI::FileListEntry& entry : data.files)
    {
        const std::string parent = ParentOf(entry.path);
        Subject subject;
        subject.folder = parent;
        subject.name = entry.path.substr(parent == "/" ? 1 : parent.size() + 1);
        if (m_lists.Lstat(entry.path, &subject.shown) != Desktop::Trash::Error::None ||
            subject.shown.volume != entry.volume || subject.shown.node != entry.node)
        {
            changed.push_back(subject.name);
            continue;
        }
        // A folder let go on itself.
        if (entry.path != folder)
        {
            queue->items.push_back(std::move(subject));
        }
    }
    m_queue = std::move(queue);
    for (const std::string& name : changed)
    {
        DropLine(name, Failure::Changed);
    }
    if (trash)
    {
        for (const Subject& subject : m_queue->items)
        {
            const OpResult result = m_operations.MoveToTrash(subject, m_services.TrashDate());
            if (result.Ok())
            {
                ++m_queue->done;
            }
            else
            {
                DropLine(subject.name, result.failure);
            }
        }
        m_queue->next = m_queue->items.size();
    }
    NextDrop();
}

void View::NextDrop()
{
    while (m_queue != nullptr && m_job == nullptr)
    {
        if (m_queue->next >= m_queue->items.size())
        {
            EndDrop();
            return;
        }
        const Subject& subject = m_queue->items[m_queue->next];
        const DropPlan plan = m_operations.PlanDrop(subject, m_queue->folder, m_queue->copy);
        if (plan.failure != Failure::None)
        {
            DropLine(subject.name, plan.failure);
            ++m_queue->next;
        }
        else if (plan.same_folder && !plan.copy)
        {
            ++m_queue->next;
        }
        else if (plan.taken)
        {
            AskClash(subject, plan);
            return;
        }
        else
        {
            Transfer(OnClash::Report, {}, plan.copy);
        }
    }
}

void View::AskClash(const Subject& subject, const DropPlan& plan)
{
    const bool copy = plan.copy;
    const FileInfo seen = plan.present;
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Keep Both", UI::ButtonKind::Primary, [this, copy]
                       {
                           Transfer(OnClash::KeepBoth, {}, copy);
                           NextDrop();
                       }});
    std::string body = "Keep both, or skip it.";
    if (plan.replaceable)
    {
        buttons.push_back({"Replace", UI::ButtonKind::Destructive, [this, copy, seen]
                           {
                               Transfer(OnClash::Replace, seen, copy);
                               NextDrop();
                           }});
        body = seen.kind == Desktop::Trash::NodeKind::Directory
                   ? "Replace deletes the folder that is there, with everything in it."
                   : "Replace deletes the item that is there.";
    }
    buttons.push_back({"Skip", UI::ButtonKind::Default, [this]
                       {
                           ++m_queue->next;
                           NextDrop();
                       }});
    m_window.ShowDialog(UI::DisplayFileName(subject.name) + " is already there", body,
                        std::move(buttons),
                        [this]
                        {
                            // Escape drops the rest of the items too.
                            m_queue->next = m_queue->items.size();
                            NextDrop();
                        });
}

void View::Transfer(OnClash clash, const FileInfo& seen, bool copy)
{
    const Subject subject = m_queue->items[m_queue->next++];
    if (!copy)
    {
        const OpResult result = m_operations.Move(subject, m_queue->folder, clash, seen);
        if (result.Ok() || result.failure == Failure::LeftBehind)
        {
            ++m_queue->done;
            m_queue->made = result.Ok() ? result.name : subject.name;
        }
        if (!result.Ok())
        {
            DropLine(subject.name, result.failure);
        }
        return;
    }
    std::string destination = m_queue->folder;
    if (clash == OnClash::Replace)
    {
        const OpResult stage = m_operations.Stage(m_queue->folder);
        if (!stage.Ok())
        {
            DropLine(subject.name, stage.failure);
            return;
        }
        m_queue->stage = stage.name;
        m_queue->name = subject.name;
        m_queue->seen = seen;
        destination = stage.name;
    }
    m_queue->copied = true;
    const Failure failure = StartCopy({subject}, {subject.folder}, destination);
    if (failure != Failure::None)
    {
        DropLine(subject.name, failure);
        DiscardDropStage();
    }
}

void View::DiscardDropStage()
{
    if (m_queue == nullptr || m_queue->stage.empty())
    {
        return;
    }
    const std::string stage = std::move(m_queue->stage);
    m_queue->stage.clear();
    if (!m_operations.DiscardStage(stage).Ok())
    {
        DropLine(stage.substr(stage.rfind('/') + 1), Failure::Failed);
    }
}

void View::CommitDrop(const CopyJob& job)
{
    const std::vector<std::string> lines = ReportLines(job, ReportLinesMax);
    m_queue->lines.insert(m_queue->lines.end(), lines.begin(), lines.end());
    const CopyState state = job.Progress().state;
    const bool whole = !job.Results().empty() && job.Results().front().whole;
    if (!m_queue->stage.empty())
    {
        // Only a copy with nothing left out or renamed may take the old item's place.
        if (state == CopyState::Done && whole && lines.empty() &&
            job.Results().front().made == m_queue->name)
        {
            const OpResult result = m_operations.CommitStaged(m_queue->stage, m_queue->name,
                                                              m_queue->folder, m_queue->seen);
            if (result.Ok() || result.failure == Failure::LeftBehind)
            {
                ++m_queue->done;
                m_queue->made = m_queue->name;
                m_queue->stage.clear();
            }
            if (!result.Ok())
            {
                DropLine(m_queue->name, result.failure);
            }
        }
        DiscardDropStage();
    }
    else if (whole)
    {
        ++m_queue->done;
        m_queue->made = job.Results().front().made;
    }
    if (state != CopyState::Done)
    {
        m_queue->next = m_queue->items.size();
    }
}

void View::EndDrop()
{
    const std::unique_ptr<DropQueue> queue = std::move(m_queue);
    const std::string summary = queue->done == 0
                                    ? std::string()
                                    : std::string(queue->copied ? "Copied " : "Moved ") +
                                          Plural(queue->done, "item", "items");
    if (queue->folder == m_model.Path() && !queue->made.empty())
    {
        m_model.Select(queue->made);
    }
    m_model.Reload();
    m_carry = summary;
    Begin();
    if (!queue->lines.empty())
    {
        std::string body;
        for (size_t index = 0; index < queue->lines.size() && index < ReportLinesMax; ++index)
        {
            body += body.empty() ? "" : "\n";
            body += queue->lines[index];
        }
        m_alert_title = queue->copied ? "Some items were not copied" : "Some items were not moved";
        m_alert_body = body;
        m_window.ShowAlert(m_alert_title, body,
                           {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}},
                           UI::AlertType::Error);
    }
    SyncMenus();
}

void View::PlaceMenu(const Place& place, UI::Point point)
{
    UI::MenuModel menu;
    const std::string path = place.path;
    menu.AddItem("Open", [this, path] { GoTo(path); });
    if (!place.disk.empty())
    {
        menu.AddItem("Eject", [this, path] { EjectVolume(path); });
    }
    m_window.OpenMenuAt(std::move(menu), point);
}

void View::ContextMenu(UI::Point point)
{
    const size_t row = std::exchange(m_context_row, UI::ListView::None);
    if (row < m_places.size() && m_places[row].kind == PlaceKind::Volume)
    {
        PlaceMenu(m_places[row], point);
        return;
    }
    UI::MenuModel menu;
    const bool item = m_model.Selected() != nullptr;
    const bool several = m_model.SelectedCount() > 1;
    if (several)
    {
        menu.AddItem("Open", [this] { OpenSelected(); });
        menu.AddItem("Cut", [this] { CutSelected(); }).enabled = CurrentMenuState().cut;
        menu.AddItem("Copy", [this] { CopySelected(); }).enabled = CurrentMenuState().copy;
        if (m_model.InTrash())
        {
            menu.AddItem("Put Back", [this] { PutBackSelected(); });
        }
        else
        {
            menu.AddItem("Move to Trash", [this] { TrashSelected(); });
            menu.AddItem("Delete Now", [this] { DeleteSelected(); });
        }
    }
    else if (item)
    {
        menu.AddItem("Open", [this] { OpenSelected(); });
        const Item* chosen = m_model.Selected();
        const std::string chosen_path = Join(m_model.Path(), chosen->name);
        if (chosen->is_folder || (chosen->info.kind == Desktop::Trash::NodeKind::Link &&
                                  m_services.IsFolder(chosen_path)))
        {
            menu.AddItem("Open in New Window",
                         [this, chosen_path] { m_services.NewWindow(chosen_path); });
        }
        UI::MenuModel& with = menu.AddSubmenu("Open With");
        with.AddItem("Notes", [this] { OpenWith(NotesApp); });
        with.AddItem("Viewer", [this] { OpenWith(ViewerApp); });
        menu.AddItem("Cut", [this] { CutSelected(); }).enabled = CurrentMenuState().cut;
        menu.AddItem("Copy", [this] { CopySelected(); }).enabled = CurrentMenuState().copy;
        if (m_model.InTrash())
        {
            menu.AddItem("Put Back", [this] { PutBackSelected(); });
        }
        else
        {
            menu.AddItem("Rename", [this] { RenameSelected(); });
            menu.AddItem("Move to Trash", [this] { TrashSelected(); });
            menu.AddItem("Delete Now", [this] { DeleteSelected(); });
        }
        menu.AddItem("Info", [this] { ShowInfo(); });
    }
    else if (m_model.InTrash())
    {
        menu.AddItem("Empty Trash", [this] { AskEmptyTrash(); });
    }
    else
    {
        menu.AddItem("New Folder", [this] { NewFolder(); });
        menu.AddItem("Paste", [this] { Paste(); }).enabled = CurrentMenuState().paste;
        menu.AddCheckItem("Show Hidden Files", m_model.ShowHidden(), [this] { ShowHidden(); });
    }
    m_window.OpenMenuAt(std::move(menu), point);
}

} // namespace FeatherOS::FilesApp

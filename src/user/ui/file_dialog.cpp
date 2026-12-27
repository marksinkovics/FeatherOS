#include "file_dialog.h"

#ifndef FEATHEROS_DOCUMENT_HOST_USER
#include "portal_client.h"
#endif

#include "../text/utf8.h"
#include "controls/button.h"
#include "controls/label.h"
#include "controls/list_view.h"
#include "controls/scroll_view.h"
#include "controls/toolbar.h"
#include "controls/text_field.h"
#include "directory_lister.h"
#include "file_places.h"
#include "layout.h"
#include "window.h"

#include <stdlib.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr int32_t DialogWidth = 720;
constexpr int32_t DialogHeight = 460;
constexpr int32_t PlacesWidth = 150;
constexpr int32_t PaneGap = 8;
constexpr uint16_t KeyBackspace = 14;
constexpr uint16_t KeyPeriod = 52;
constexpr uint32_t StepDelayMs = 1;
constexpr const char Ellipsis[] = "\xE2\x80\xA6";

std::string& Place()
{
    static std::string place;
    return place;
}

void Encode(char32_t code, std::string* out)
{
    if (code < 0x80)
    {
        out->push_back(static_cast<char>(code));
    }
    else if (code < 0x800)
    {
        out->push_back(static_cast<char>(0xC0 | (code >> 6)));
        out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
    else if (code < 0x10000)
    {
        out->push_back(static_cast<char>(0xE0 | (code >> 12)));
        out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
    else
    {
        out->push_back(static_cast<char>(0xF0 | (code >> 18)));
        out->push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

bool Unsafe(char32_t code)
{
    return code < 0x20 || (code >= 0x7F && code < 0xA0) || code == 0x061C || code == 0x180E ||
           (code >= 0x200B && code <= 0x200F) || (code >= 0x2028 && code <= 0x202E) ||
           (code >= 0x2060 && code <= 0x206F) || code == 0xFEFF || code > 0x10FFFF ||
           (code >= 0xD800 && code <= 0xDFFF) || (code >= 0xE0000 && code <= 0xE007F);
}

std::string SizeText(uint64_t size)
{
    if (size < 1024)
    {
        return std::to_string(size) + " B";
    }
    if (size < (1U << 20))
    {
        return std::to_string(size >> 10) + " KB";
    }
    if (size < (1U << 30))
    {
        return std::to_string(size >> 20) + " MB";
    }
    return std::to_string(size >> 30) + " GB";
}

bool EndsWith(const std::string& name, const std::string& ending)
{
    return name.size() >= ending.size() &&
           std::equal(ending.rbegin(), ending.rend(), name.rbegin(),
                      [](char a, char b)
                      {
                          return std::tolower(static_cast<unsigned char>(a)) ==
                                 std::tolower(static_cast<unsigned char>(b));
                      });
}

std::string Join(const std::string& folder, const std::string& name)
{
    return folder == "/" ? "/" + name : folder + "/" + name;
}

std::string Parent(const std::string& folder)
{
    const size_t slash = folder.rfind('/');
    return slash == std::string::npos || slash == 0 ? "/" : folder.substr(0, slash);
}

bool ValidSaveName(const std::string& name)
{
    return !name.empty() && name != "." && name != ".." && name.size() <= FileDialogSaveNameBytes &&
           name.find_first_of(std::string("/\0", 2)) == std::string::npos;
}

// Keys the list and fields do not take: Backspace goes up a folder, Super+Shift+. shows hidden
// names.
class Pane final : public Box
{
public:
    Pane() : Box(Direction::Column) {}

    std::function<bool(const KeyEvent&)> on_key;

    bool OnKey(const KeyEvent& event) override
    {
        return on_key && on_key(event);
    }
};

class FileDialog : public std::enable_shared_from_this<FileDialog>
{
public:
    using Direction = Box::Direction;

    FileDialog(Window& window, const FileDialogOptions& options, bool save,
               std::function<void(std::unique_ptr<Document>)> done,
               std::function<void(const std::string&)> folder_done = nullptr)
        : m_window(window), m_options(options), m_save(save), m_done(std::move(done)),
          m_folder_done(std::move(folder_done)),
          m_files(options.files != nullptr ? *options.files : SystemDocumentFiles())
    {
        if (m_options.home.empty())
        {
            const char* home = getenv("HOME");
            m_options.home = home != nullptr && home[0] == '/' ? home : "/";
        }
        if (m_options.title.empty())
        {
            m_options.title = m_folder_done ? "Open Folder" : save ? "Save" : "Open";
        }
    }

    void Show()
    {
        auto self = shared_from_this();
        auto pane = std::make_unique<Pane>();
        pane->SetSpacing(PaneGap);
        m_pane = pane.get();
        pane->on_key = [self](const KeyEvent& event) { return self->OnKey(event); };

        auto toolbar = std::make_unique<Toolbar>();
        toolbar->SetLabel("Navigation");
        auto back = std::make_unique<PushButton>(std::string_view{}, ButtonKind::Quiet);
        back->SetGlyph(GlyphId::Back);
        back->SetLabel("Back");
        back->SetOnActivated([self] { self->GoBack(); });
        m_back_button = back.get();
        toolbar->AddLeading(std::move(back));
        auto forward = std::make_unique<PushButton>(std::string_view{}, ButtonKind::Quiet);
        forward->SetGlyph(GlyphId::Forward);
        forward->SetLabel("Forward");
        forward->SetOnActivated([self] { self->GoForward(); });
        m_forward_button = forward.get();
        toolbar->AddLeading(std::move(forward));
        auto up = std::make_unique<PushButton>("Up", ButtonKind::Quiet);
        up->SetOnActivated([self] { self->Navigate(Parent(self->m_folder)); });
        toolbar->AddLeading(std::move(up));
        auto path = std::make_unique<TextField>(m_window);
        path->SetLabel("Path");
        m_path = path.get();
        path->SetOnActivated([self] { self->Navigate(self->m_path->Text()); });
        toolbar->SetMiddle(std::move(path));
        auto filter = std::make_unique<TextField>(m_window);
        filter->SetLabel("Filter");
        filter->SetPlaceholder("Filter");
        filter->SetOnChanged(
            [self]
            {
                if (self->m_lister != nullptr &&
                    self->m_lister->GetState() != DirectoryLister::State::Reading)
                {
                    self->Refill();
                }
            });
        m_filter = filter.get();
        toolbar->AddTrailing(std::move(filter));
        auto make = std::make_unique<PushButton>("New Folder", ButtonKind::Quiet);
        make->SetOnActivated([self] { self->NewFolder(); });
        toolbar->AddTrailing(std::move(make));
        pane->Add(std::move(toolbar));

        auto body = std::make_unique<Box>(Direction::Row);
        body->SetSpacing(PaneGap);
        LayoutParams grows;
        grows.stretch = 1;
        body->SetLayout(grows);
        const std::string mounts = m_options.files == nullptr ? ReadMounts() : std::string();
        m_places = BuildFilePlaces(m_options.home, mounts);
        auto side = std::make_unique<ListView>(m_window);
        side->SetLabel("Places");
        for (const FilePlace& place : m_places)
        {
            side->AddItem(DisplayFileName(place.label), place.glyph);
        }
        side->SetOnChanged(
            [self](size_t index)
            {
                if (index < self->m_places.size())
                {
                    self->Navigate(self->m_places[index].path);
                }
            });
        m_side = side.get();
        auto side_scroll = std::make_unique<ScrollView>();
        side_scroll->SetLabel("Places");
        side_scroll->SetScrollAxes(false, true);
        side_scroll->SetFocusable(false);
        side_scroll->SetPreferredSize({PlacesWidth, 0});
        side_scroll->SetContent(std::move(side));
        body->Add(std::move(side_scroll));

        auto list = std::make_unique<ListView>(m_window);
        list->SetLabel("Files");
        m_list = list.get();
        list->SetOnActivated([self](size_t index) { self->Activated(index); });
        list->SetOnChanged([self](size_t) { self->Picked(); });
        auto scroll = std::make_unique<ScrollView>();
        scroll->SetLabel("Files");
        scroll->SetScrollAxes(false, true);
        scroll->SetFocusable(false);
        scroll->SetContent(std::move(list));
        scroll->SetLayout(grows);
        body->Add(std::move(scroll));
        pane->Add(std::move(body));

        auto status = std::make_unique<Label>("", TypeRole::Body, Tone::Muted);
        m_status = status.get();
        pane->Add(std::move(status));

        if (m_save)
        {
            auto name = std::make_unique<TextField>(m_window);
            name->SetLabel("Name");
            name->SetText(m_options.name);
            m_name = name.get();
            name->SetOnActivated([self] { self->m_ok->Perform(0, Action::Press, 0, {}); });
            pane->Add(std::move(name));
        }

        std::vector<DialogButton> buttons;
        buttons.push_back({"Cancel", ButtonKind::Default, [self] { self->Finish(nullptr); }});
        buttons.push_back({m_save          ? "Save"
                           : m_folder_done ? "Choose"
                                           : "Open",
                           ButtonKind::Primary, [self] { self->Chosen(); }});
        DialogContent content;
        content.widget = std::move(pane);
        content.size = {DialogWidth, DialogHeight};
        content.allowed = [self](size_t index) { return index == 0 || self->Check(); };
        content.opened = [self](DialogBox& box)
        {
            self->m_ok = &box.ButtonAt(1);
            self->Begin();
        };
        m_window.ShowContentDialog(m_options.title, std::move(content), std::move(buttons),
                                   [self] { self->Finish(nullptr); });
    }

private:
    void Begin()
    {
        if (m_save)
        {
            // No bounds before the first layout, and a widget without any cannot take the focus.
            m_window.AddTimer(
                0,
                [self = shared_from_this()]
                {
                    if (self->m_name != nullptr)
                    {
                        self->m_window.SetFocus(self->m_name);
                    }
                },
                m_pane);
        }
        std::string start = m_options.folder.empty() ? Place() : m_options.folder;
        if (start.empty())
        {
            start = m_options.home;
        }
        if (!Navigate(start) && !Navigate("/"))
        {
            SetStatus("The folder cannot be read.");
        }
    }

    enum class Move : uint8_t
    {
        Push,
        Back,
        Forward,
    };

    bool Navigate(const std::string& requested, Move move = Move::Push)
    {
        std::string wanted = requested;
        if (wanted.empty())
        {
            return false;
        }
        if (wanted[0] != '/')
        {
            wanted = Join(m_folder.empty() ? "/" : m_folder, wanted);
        }
        std::string real;
        FileStatus status;
        FileError error = m_files.Resolve(wanted, &real);
        if (error == FileError::None)
        {
            error = m_files.Stat(real, true, &status);
        }
        if (error != FileError::None)
        {
            SetStatus(error == FileError::NotFound ? "That folder is not there."
                                                   : "That folder cannot be opened.");
            return false;
        }
        if (status.kind != FileKind::Directory)
        {
            SetStatus("That is a file, not a folder.");
            return false;
        }
        if (!m_folder.empty() && real != m_folder)
        {
            if (move == Move::Push)
            {
                m_back.push_back(m_folder);
                m_forward.clear();
            }
            else if (move == Move::Back)
            {
                m_forward.push_back(m_folder);
            }
            else
            {
                m_back.push_back(m_folder);
            }
        }
        m_folder = real;
        if (m_path != nullptr)
        {
            m_path->SetText(DisplayFileName(m_folder, 4 * FileDialogNameBytes));
        }
        if (m_filter != nullptr && !m_filter->Text().empty())
        {
            m_filter->SetText("");
        }
        SyncPlaces();
        StartListing();
        return true;
    }

    void GoBack()
    {
        if (m_back.empty())
        {
            return;
        }
        const std::string target = m_back.back();
        m_back.pop_back();
        Navigate(target, Move::Back);
        SyncPlaces();
    }

    void GoForward()
    {
        if (m_forward.empty())
        {
            return;
        }
        const std::string target = m_forward.back();
        m_forward.pop_back();
        Navigate(target, Move::Forward);
        SyncPlaces();
    }

    void SyncPlaces()
    {
        if (m_back_button != nullptr)
        {
            m_back_button->SetEnabled(!m_back.empty());
            m_forward_button->SetEnabled(!m_forward.empty());
        }
        if (m_side == nullptr)
        {
            return;
        }
        size_t row = ListView::None;
        size_t best = 0;
        for (size_t index = 0; index < m_places.size(); ++index)
        {
            const std::string& place = m_places[index].path;
            const bool inside =
                m_folder == place ||
                (m_folder.size() > place.size() && m_folder.compare(0, place.size(), place) == 0 &&
                 (place == "/" || m_folder[place.size()] == '/'));
            if (inside && place.size() >= best && (place != "/" || row == ListView::None))
            {
                best = place.size();
                row = index;
            }
        }
        m_side->SetSelected(row);
    }

    void NewFolder()
    {
        if (m_folder.empty())
        {
            return;
        }
        for (int number = 1; number < 100; ++number)
        {
            const std::string name =
                number == 1 ? "New Folder" : "New Folder " + std::to_string(number);
            FileStatus status;
            if (m_files.Stat(Join(m_folder, name), true, &status) == FileError::None)
            {
                continue;
            }
            if (m_files.MakeDirectory(Join(m_folder, name), 0755) != FileError::None)
            {
                SetStatus("The folder was not created.");
                return;
            }
            m_new_folder = name;
            StartListing();
            return;
        }
    }

    void Picked()
    {
        if (m_folder_done && m_list != nullptr && m_lister != nullptr)
        {
            const std::string target = DisplayFileName(FolderTarget(), 4 * FileDialogNameBytes);
            SetStatus("Choose opens " + target);
            if (m_path != nullptr)
            {
                m_path->SetText(target);
            }
        }
    }

    std::string FolderTarget() const
    {
        const DirectoryEntry* entry = Selected();
        return entry != nullptr && entry->kind == EntryKind::Directory ? Join(m_folder, entry->name)
                                                                       : m_folder;
    }

    bool Matches(const std::string& name) const
    {
        if (m_filter == nullptr || m_filter->Text().empty())
        {
            return true;
        }
        auto lower = [](std::string text)
        {
            for (char& letter : text)
            {
                letter = static_cast<char>(tolower(static_cast<unsigned char>(letter)));
            }
            return text;
        };
        return lower(name).find(lower(m_filter->Text())) != std::string::npos;
    }

    void StartListing()
    {
        StopTimer();
        m_shown.clear();
        if (m_list != nullptr)
        {
            m_list->Clear();
        }
        m_lister = std::make_unique<DirectoryLister>(m_files, m_folder);
        SetStatus("Reading the folder...");
        m_timer = m_window.AddRepeating(
            StepDelayMs, [self = shared_from_this()] { self->Step(); }, m_pane);
    }

    void StopTimer()
    {
        if (m_timer != 0)
        {
            m_window.CancelTimer(m_timer);
            m_timer = 0;
        }
    }

    void Step()
    {
        if (m_lister == nullptr || m_lister->Step() == DirectoryLister::State::Reading)
        {
            return;
        }
        StopTimer();
        Refill();
    }

    void Refill()
    {
        if (m_list == nullptr || m_lister == nullptr)
        {
            return;
        }
        m_list->Clear();
        m_shown.clear();
        const auto& entries = m_lister->Entries();
        for (size_t index = 0; index < entries.size(); ++index)
        {
            const DirectoryEntry& entry = entries[index];
            if ((entry.hidden && !m_hidden) || !Matches(entry.name))
            {
                continue;
            }
            std::string text = DisplayFileName(entry.name);
            if (entry.kind == EntryKind::Directory)
            {
                m_list->AddItem(text, GlyphId::Folder);
            }
            else if (m_folder_done)
            {
                continue;
            }
            else
            {
                if (!m_options.extensions.empty() &&
                    std::none_of(m_options.extensions.begin(), m_options.extensions.end(),
                                 [&entry](const std::string& ending)
                                 { return EndsWith(entry.name, ending); }))
                {
                    continue;
                }
                if (entry.kind == EntryKind::File)
                {
                    text += "  (" + SizeText(entry.size) + ")";
                }
                m_list->AddItem(text, GlyphId::File);
            }
            m_shown.push_back(index);
        }
        if (m_lister->GetState() == DirectoryLister::State::Failed)
        {
            SetStatus(DescribeDocumentError(m_lister->Error()));
        }
        else if (m_lister->More())
        {
            SetStatus("This folder has more names than are shown.");
        }
        else if (m_folder_done)
        {
            SetStatus("Choose opens " + DisplayFileName(FolderTarget(), 4 * FileDialogNameBytes));
        }
        else if (m_shown.empty())
        {
            SetStatus("This folder has nothing to show.");
        }
        else
        {
            SetStatus("");
        }
        if (!m_new_folder.empty())
        {
            for (size_t row = 0; row < m_shown.size(); ++row)
            {
                if (entries[m_shown[row]].name == m_new_folder)
                {
                    m_list->SetSelected(row);
                    SetStatus("Created " + m_new_folder);
                    break;
                }
            }
            m_new_folder.clear();
        }
        // A list without rows is not a Tab stop, so the focus waits for the first listing.
        if (!m_save && !m_focused && m_list->ItemCount() > 0)
        {
            m_focused = true;
            m_window.SetFocus(m_list);
        }
    }

    void SetStatus(const std::string& text)
    {
        if (m_status != nullptr)
        {
            m_status->SetText(text);
        }
    }

    const DirectoryEntry* Selected() const
    {
        if (m_list == nullptr || m_lister == nullptr)
        {
            return nullptr;
        }
        const size_t row = m_list->Selected();
        return row < m_shown.size() ? &m_lister->Entries()[m_shown[row]] : nullptr;
    }

    void Activated(size_t index)
    {
        if (index >= m_shown.size() || m_lister == nullptr)
        {
            return;
        }
        const DirectoryEntry entry = m_lister->Entries()[m_shown[index]];
        if (entry.kind == EntryKind::Directory)
        {
            Navigate(Join(m_folder, entry.name));
        }
        else if (entry.kind != EntryKind::File)
        {
            SetStatus("That cannot be opened.");
        }
        else if (m_folder_done)
        {
            SetStatus("That is a file, not a folder.");
        }
        else if (m_save)
        {
            m_name->SetText(DisplayFileName(entry.name, FileDialogSaveNameBytes));
            m_picked = entry.name;
            m_ok->Perform(0, Action::Press, 0, {});
        }
        else
        {
            m_ok->Perform(0, Action::Press, 0, {});
        }
    }

    // The button's guard: a folder or a bad name keeps the dialog open.
    bool Check()
    {
        if (m_lister == nullptr)
        {
            return false;
        }
        if (m_folder_done)
        {
            m_answer = FolderTarget();
            return true;
        }
        if (m_save)
        {
            std::string name = NameTyped();
            if (!ValidSaveName(name))
            {
                SetStatus("Type a name of up to 200 bytes without a slash.");
                return false;
            }
            FileStatus status;
            if (m_files.Stat(Join(m_folder, name), true, &status) == FileError::None &&
                status.kind == FileKind::Directory)
            {
                SetStatus("That name is a folder.");
                return false;
            }
            m_answer = std::move(name);
            return true;
        }
        const DirectoryEntry* entry = Selected();
        if (entry == nullptr)
        {
            SetStatus("Choose a file first.");
            return false;
        }
        if (entry->kind == EntryKind::Directory)
        {
            Navigate(Join(m_folder, entry->name));
            return false;
        }
        if (entry->kind != EntryKind::File)
        {
            SetStatus("That cannot be opened.");
            return false;
        }
        m_answer = entry->name;
        return true;
    }

    // A name picked from the list keeps its own bytes; one typed is what the field holds.
    std::string NameTyped() const
    {
        const std::string& text = m_name->Text();
        if (!m_picked.empty() && text == DisplayFileName(m_picked, FileDialogSaveNameBytes))
        {
            return m_picked;
        }
        return text;
    }

    void Chosen()
    {
        // The dialog's widgets are gone by now; Check() took the answer while they lived.
        if (m_folder_done)
        {
            const std::string chosen = m_answer;
            Place() = chosen;
            m_lister.reset();
            StopTimer();
            m_list = nullptr;
            m_side = nullptr;
            m_filter = nullptr;
            m_back_button = nullptr;
            m_forward_button = nullptr;
            m_path = nullptr;
            m_status = nullptr;
            m_ok = nullptr;
            FinishFolder(chosen);
            return;
        }
        const std::string& name = m_answer;
        const std::string path = Join(m_folder, name);
        Place() = m_folder;
        m_lister.reset();
        StopTimer();
        m_list = nullptr;
        m_side = nullptr;
        m_filter = nullptr;
        m_back_button = nullptr;
        m_forward_button = nullptr;
        m_name = nullptr;
        m_path = nullptr;
        m_status = nullptr;
        m_ok = nullptr;
        if (!m_save)
        {
            Finish(DocumentFactory::FromPath(m_files, path, false));
            return;
        }
        FileStatus status;
        if (m_files.Stat(path, true, &status) != FileError::None)
        {
            Finish(DocumentFactory::FromPath(m_files, path, true));
            return;
        }
        Ask(path, name);
    }

    void Ask(const std::string& path, const std::string& name)
    {
        auto self = shared_from_this();
        FileDialogOptions again = m_options;
        again.folder = Parent(path);
        again.name = name;
        Window* window = &m_window;
        auto done = m_done;
        m_window.ShowDialog(
            "Replace " + DisplayFileName(name, FileDialogNameBytes) + "?",
            "A file with this name already exists in this folder.",
            {{"Cancel", ButtonKind::Default,
              [window, again, done] { window->ShowSaveDialog(again, done); }},
             {"Replace", ButtonKind::Primary, [self, path]
              { self->Finish(DocumentFactory::FromPath(self->m_files, path, false)); }}},
            [self] { self->Finish(nullptr); });
    }

    void FinishFolder(const std::string& path)
    {
        StopTimer();
        std::function<void(const std::string&)> done = std::move(m_folder_done);
        m_folder_done = nullptr;
        if (done)
        {
            done(path);
        }
    }

    void Finish(std::unique_ptr<Document> document)
    {
        if (m_folder_done)
        {
            FinishFolder("");
            return;
        }
        StopTimer();
        std::function<void(std::unique_ptr<Document>)> done = std::move(m_done);
        m_done = nullptr;
        if (done)
        {
            done(std::move(document));
        }
    }

    bool OnKey(const KeyEvent& event)
    {
        if (event.action != KeyAction::Press)
        {
            return false;
        }
        if (event.code == KeyBackspace && event.modifiers == 0 && !m_folder.empty())
        {
            Navigate(Parent(m_folder));
            return true;
        }
        if (event.code == KeyPeriod &&
            event.modifiers == (Mask(Modifier::Super) | Mask(Modifier::Shift)))
        {
            m_hidden = !m_hidden;
            if (m_lister != nullptr && m_lister->GetState() != DirectoryLister::State::Reading)
            {
                Refill();
            }
            return true;
        }
        return false;
    }

    Window& m_window;
    FileDialogOptions m_options;
    bool m_save;
    std::function<void(std::unique_ptr<Document>)> m_done;
    std::function<void(const std::string&)> m_folder_done;
    DocumentFiles& m_files;
    std::string m_folder;
    std::string m_picked;
    std::string m_answer;
    bool m_hidden = false;
    bool m_focused = false;
    std::unique_ptr<DirectoryLister> m_lister;
    std::vector<size_t> m_shown;
    uint32_t m_timer = 0;
    Pane* m_pane = nullptr;
    TextField* m_path = nullptr;
    TextField* m_name = nullptr;
    ListView* m_list = nullptr;
    Label* m_status = nullptr;
    TextField* m_filter = nullptr;
    ListView* m_side = nullptr;
    PushButton* m_back_button = nullptr;
    PushButton* m_forward_button = nullptr;
    std::vector<FilePlace> m_places;
    std::vector<std::string> m_back;
    std::vector<std::string> m_forward;
    std::string m_new_folder;
    PushButton* m_ok = nullptr;
};

} // namespace

std::string DisplayFileName(std::string_view name, size_t limit)
{
    std::string out;
    size_t offset = 0;
    while (offset < name.size())
    {
        size_t used = 0;
        char32_t code = Text::DecodeNext(name.data() + offset, name.size() - offset, &used);
        if (used == 0)
        {
            break;
        }
        offset += used;
        if (Unsafe(code))
        {
            code = Text::ReplacementCharacter;
        }
        std::string piece;
        Encode(code, &piece);
        if (out.size() + piece.size() > limit)
        {
            out += Ellipsis;
            return out;
        }
        out += piece;
    }
    return out;
}

const std::string& FileDialogLastPlace()
{
    return Place();
}

void ForgetFileDialogPlace()
{
    Place().clear();
}

void ShowFileDialog(Window& window, const FileDialogOptions& options, bool save,
                    std::function<void(std::unique_ptr<Document>)> done)
{
#ifndef FEATHEROS_DOCUMENT_HOST_USER
    if (options.files == nullptr && UsesPortal())
    {
        ShowPortalFileDialog(window, options, save, std::move(done));
        return;
    }
#endif
    std::make_shared<FileDialog>(window, options, save, std::move(done))->Show();
}

void ShowFolderDialog(Window& window, const FileDialogOptions& options,
                      std::function<void(const std::string&)> done)
{
#ifndef FEATHEROS_DOCUMENT_HOST_USER
    if (options.files == nullptr && UsesPortal())
    {
        done("");
        return;
    }
#endif
    std::make_shared<FileDialog>(window, options, false, nullptr, std::move(done))->Show();
}

} // namespace FeatherOS::UI

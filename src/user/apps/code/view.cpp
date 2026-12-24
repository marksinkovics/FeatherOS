#include "view.h"

#include "user/ui/directory_lister.h"
#include "user/ui/event.h"
#include "user/ui/file_dialog.h"
#include "user/ui/semantic.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

namespace FeatherOS::CodeApp
{

namespace
{

constexpr int32_t Margin = 6;
constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyW = 17;
constexpr uint16_t KeyT = 20;
constexpr uint16_t KeyO = 24;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyS = 31;
constexpr uint16_t KeyF = 33;
constexpr uint16_t KeyG = 34;
constexpr uint16_t KeyL = 38;
constexpr uint16_t KeyX = 45;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyN = 49;
constexpr uint16_t KeySlash = 53;
constexpr int TabWidth = 4;
constexpr size_t SessionTabLimit = 32;

uint8_t Mod(UI::Modifier modifier)
{
    return UI::Mask(modifier);
}

std::string ParentOf(const std::string& path)
{
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0)
    {
        return "/";
    }
    return path.substr(0, slash);
}

std::string Join(const std::string& folder, const std::string& name)
{
    return (folder == "/" ? std::string() : folder) + "/" + name;
}

} // namespace

std::string DefaultSessionFile()
{
    const char* home = getenv("HOME");
    if (home == nullptr || home[0] != '/')
    {
        return {};
    }
    return std::string(home) + "/.config/code/session";
}

View::View(UI::Window& window, std::function<void()> finish,
           std::function<void(const std::string&)> set_title)
    : m_window(window), m_finish(std::move(finish)), m_set_title(std::move(set_title))
{
    Build();
    BuildMenus();
}

void View::Build()
{
    UI::LayoutParams grows;
    grows.stretch = 1;
    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Code");

    auto holder = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    m_tab_holder = holder.get();
    content->Add(std::move(holder));

    auto find_bar = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    find_bar->SetSpacing(Margin);
    find_bar->SetPadding({Margin, Margin, Margin, Margin});
    find_bar->SetVisible(false);
    auto find = std::make_unique<UI::TextField>(m_window);
    find->SetLabel("Find");
    find->SetPlaceholder("Find");
    find->SetLayout(grows);
    find->SetOnChanged([this] { UpdateMatches(); });
    find->SetOnActivated([this] { FindStep(true); });
    m_find = find.get();
    find_bar->Add(std::move(find));
    auto replace = std::make_unique<UI::TextField>(m_window);
    replace->SetLabel("Replace");
    replace->SetPlaceholder("Replace");
    replace->SetLayout(grows);
    replace->SetOnActivated([this] { ReplaceOne(); });
    m_replace = replace.get();
    find_bar->Add(std::move(replace));
    auto add_button = [&](const char* text, std::function<void()> action)
    {
        auto button = std::make_unique<UI::PushButton>(text);
        button->SetOnActivated(std::move(action));
        find_bar->Add(std::move(button));
    };
    add_button("Prev", [this] { FindStep(false); });
    add_button("Next", [this] { FindStep(true); });
    add_button("Replace", [this] { ReplaceOne(); });
    add_button("All", [this] { ReplaceEverything(); });
    auto match_case = std::make_unique<UI::CheckBox>("Case");
    match_case->SetOnToggled([this](bool) { UpdateMatches(); });
    m_case = match_case.get();
    find_bar->Add(std::move(match_case));
    auto whole = std::make_unique<UI::CheckBox>("Word");
    whole->SetOnToggled([this](bool) { UpdateMatches(); });
    m_word = whole.get();
    find_bar->Add(std::move(whole));
    auto count = std::make_unique<UI::Label>("", UI::TypeRole::Body);
    count->SetTone(UI::Tone::Muted);
    m_count = count.get();
    find_bar->Add(std::move(count));
    add_button("Done", [this] { HideBars(); });
    m_find_bar = find_bar.get();
    content->Add(std::move(find_bar));

    auto goto_bar = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    goto_bar->SetSpacing(Margin);
    goto_bar->SetPadding({Margin, Margin, Margin, Margin});
    goto_bar->SetVisible(false);
    auto line = std::make_unique<UI::TextField>(m_window);
    line->SetLabel("Go to line");
    line->SetPlaceholder("Go to line");
    line->SetLayout(grows);
    line->SetOnActivated(
        [this]
        {
            uint32_t number = 0;
            if (UI::ParseDecimal(m_goto->Text(), &number) && number > 0)
            {
                m_code->GoToLine(number - 1);
            }
            HideBars();
        });
    m_goto = line.get();
    goto_bar->Add(std::move(line));
    m_goto_bar = goto_bar.get();
    content->Add(std::move(goto_bar));

    auto body = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    body->SetLayout(grows);
    auto side = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    auto folder = std::make_unique<UI::Label>("", UI::TypeRole::Body);
    folder->SetTone(UI::Tone::Muted);
    m_folder_label = folder.get();
    side->Add(std::move(folder));
    auto tree_scroll = std::make_unique<UI::ScrollView>();
    tree_scroll->SetLabel("Folder");
    tree_scroll->SetLayout(grows);
    auto tree = std::make_unique<UI::ListView>(m_window);
    tree->SetLabel("Files");
    tree->SetOnActivated([this](size_t row) { TreeActivated(row); });
    m_tree = tree.get();
    tree_scroll->SetContent(std::move(tree));
    side->Add(std::move(tree_scroll));
    body->Add(std::move(side));

    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Editor");
    UI::LayoutParams wide;
    wide.stretch = 3;
    scroll->SetLayout(wide);
    auto code = std::make_unique<UI::CodeView>(m_window);
    code->SetLabel("Code");
    code->SetTabWidth(TabWidth);
    code->SetOnChanged([this] { Edited(); });
    code->SetOnCaretMoved([this] { Refresh(); });
    m_code = code.get();
    scroll->SetContent(std::move(code));
    m_scroll = scroll.get();
    body->Add(std::move(scroll));
    content->Add(std::move(body));

    auto status = std::make_unique<UI::Label>("", UI::TypeRole::Body);
    status->SetTone(UI::Tone::Muted);
    m_status = status.get();
    content->Add(std::move(status));
    m_window.GetRoot().SetContent(std::move(content));

    for (const uint8_t command : {Mod(UI::Modifier::Super), Mod(UI::Modifier::Control)})
    {
        const uint8_t shift = Mod(UI::Modifier::Shift);
        m_window.AddShortcut(KeyS, command, [this] { SaveActive(); });
        m_window.AddShortcut(KeyS, command | shift, [this] { ChooseName({}); });
        m_window.AddShortcut(KeyO, command, [this] { OpenDialog(); });
        m_window.AddShortcut(KeyT, command, [this] { NewTab(); });
        m_window.AddShortcut(KeyN, command, [this] { NewTab(); });
        m_window.AddShortcut(KeyW, command, [this] { CloseActive(); });
        m_window.AddShortcut(KeyF, command, [this] { ShowFind(); });
        m_window.AddShortcut(KeyG, command, [this] { FindStep(true); });
        m_window.AddShortcut(KeyG, command | shift, [this] { FindStep(false); });
        m_window.AddShortcut(KeyL, command, [this] { ShowGoTo(); });
    }
    m_window.AddShortcut(KeyEscape, 0, [this] { HideBars(); });
}

void View::BuildMenus()
{
    const uint8_t control = Mod(UI::Modifier::Control);
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("New Tab", [this] { NewTab(); }).shortcut = "Super+T";
    file->AddItem("Open...", [this] { OpenDialog(); }).shortcut = "Super+O";
    file->AddItem("Save", [this] { SaveActive(); }).shortcut = "Super+S";
    file->AddItem("Save As...", [this] { ChooseName({}); }).shortcut = "Super+Shift+S";
    file->AddSeparator();
    file->AddItem("Close Tab", [this] { CloseActive(); }).shortcut = "Super+W";
    UI::MenuModel* edit = m_menus.AddMenu("Edit");
    edit->AddItem("Undo", [this] { m_code->Undo(); }).shortcut = "Super+Z";
    edit->AddItem("Redo", [this] { m_code->Redo(); }).shortcut = "Super+Shift+Z";
    edit->AddSeparator();
    edit->AddItem("Cut", [this, control] { Send(KeyX, control); }).shortcut = "Ctrl+X";
    edit->AddItem("Copy", [this, control] { Send(KeyC, control); }).shortcut = "Ctrl+C";
    edit->AddItem("Paste", [this, control] { Send(KeyV, control); }).shortcut = "Ctrl+V";
    edit->AddItem("Select All", [this, control] { Send(KeyA, control); }).shortcut = "Ctrl+A";
    edit->AddSeparator();
    edit->AddItem("Toggle Comment", [this, control] { Send(KeySlash, control); }).shortcut =
        "Super+/";
    UI::MenuModel* find = m_menus.AddMenu("Find");
    find->AddItem("Find...", [this] { ShowFind(); }).shortcut = "Super+F";
    find->AddItem("Find Next", [this] { FindStep(true); }).shortcut = "Super+G";
    find->AddItem("Find Previous", [this] { FindStep(false); }).shortcut = "Super+Shift+G";
    find->AddItem("Go to Line...", [this] { ShowGoTo(); }).shortcut = "Super+L";
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

size_t View::TabCount() const
{
    return m_tabs.size();
}

size_t View::ActiveTab() const
{
    return m_active;
}

Tab* View::Active() const
{
    return m_active < m_tabs.size() ? m_tabs[m_active].get() : nullptr;
}

UI::CodeView& View::Code()
{
    return *m_code;
}

void View::Send(uint16_t code, uint8_t modifiers)
{
    m_window.SetFocus(m_code);
    m_code->OnKey({code, UI::KeyAction::Press, modifiers});
}

void View::Start(const std::vector<std::string>& paths, const std::string& session_file)
{
    m_session_file = session_file;
    std::string folder;
    size_t restore_active = 0;
    std::vector<SessionTab> restore;
    if (paths.empty() && !session_file.empty())
    {
        const int file = open(session_file.c_str(), O_RDONLY);
        if (file >= 0)
        {
            std::string text;
            char buffer[512];
            ssize_t got;
            while ((got = read(file, buffer, sizeof(buffer))) > 0 && text.size() < (1U << 20))
            {
                text.append(buffer, static_cast<size_t>(got));
            }
            close(file);
            Session session = ParseSession(text);
            folder = session.folder;
            restore = std::move(session.tabs);
            restore_active = session.active;
        }
    }
    for (const std::string& path : paths)
    {
        struct stat status;
        if (stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode))
        {
            folder = path;
        }
        else if (OpenPath(path) && folder.empty())
        {
            folder = ParentOf(m_tabs.back()->path);
        }
    }
    for (size_t index = 0; index < restore.size() && index < SessionTabLimit; ++index)
    {
        if (OpenPath(restore[index].path))
        {
            Tab& tab = *m_tabs.back();
            tab.caret = tab.anchor = std::min(restore[index].caret, tab.text.Size());
            tab.scroll_y = restore[index].scroll_y;
        }
    }
    if (m_tabs.empty())
    {
        Place(::FeatherOS::CodeApp::NewTab());
    }
    if (folder.empty())
    {
        const char* home = getenv("HOME");
        folder = home != nullptr && home[0] == '/' ? home : "/";
    }
    SetFolder(folder);
    Activate(std::min(restore_active, m_tabs.size() - 1));
}

std::string View::FolderPath() const
{
    return m_folder;
}

void View::SetFolder(const std::string& path)
{
    m_folder = path;
    m_rows.clear();
    m_tree->Clear();
    m_folder_label->SetText(path == "/" ? "/" : BaseName(path));
    if (path != "/")
    {
        m_rows.push_back({"..", true});
        m_tree->AddItem("..");
    }
    UI::DirectoryLister lister(UI::SystemDocumentFiles(), path);
    while (lister.Step() == UI::DirectoryLister::State::Reading)
    {
    }
    for (const UI::DirectoryEntry& entry : lister.Entries())
    {
        if (entry.hidden)
        {
            continue;
        }
        const bool directory = entry.kind == UI::EntryKind::Directory;
        m_rows.push_back({entry.name, directory});
        m_tree->AddItem(std::string(entry.display.Bytes()) + (directory ? "/" : ""));
    }
}

void View::TreeActivated(size_t row)
{
    if (row >= m_rows.size())
    {
        return;
    }
    const Row entry = m_rows[row];
    if (entry.name == "..")
    {
        SetFolder(ParentOf(m_folder));
    }
    else if (entry.folder)
    {
        SetFolder(Join(m_folder, entry.name));
    }
    else
    {
        OpenPath(Join(m_folder, entry.name));
    }
}

bool View::OpenPath(const std::string& given)
{
    std::string path = given;
    char folder[4096];
    if (!path.empty() && path[0] != '/' && getcwd(folder, sizeof(folder)) != nullptr)
    {
        path = std::string(folder) + "/" + path;
    }
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        if (m_tabs[index]->path == path)
        {
            Activate(index);
            return true;
        }
    }
    std::string error;
    std::unique_ptr<Tab> tab = OpenTab(UI::DocumentFactory::FromPath(path, false), &error);
    if (tab == nullptr)
    {
        Fail("The file was not opened", error);
        return false;
    }
    Place(std::move(tab));
    return true;
}

void View::Adopt(std::unique_ptr<UI::Document> document)
{
    std::string error;
    std::unique_ptr<Tab> tab = OpenTab(std::move(document), &error);
    if (tab == nullptr)
    {
        Fail("The file was not opened", error);
        return;
    }
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        if (!tab->path.empty() && m_tabs[index]->path == tab->path)
        {
            Activate(index);
            return;
        }
    }
    Place(std::move(tab));
}

void View::Place(std::unique_ptr<Tab> tab)
{
    SaveState();
    m_tabs.push_back(std::move(tab));
    Activate(m_tabs.size() - 1);
}

void View::NewTab()
{
    Place(::FeatherOS::CodeApp::NewTab());
}

void View::SaveState()
{
    Tab* tab = Active();
    if (tab != nullptr && m_code->GetDocument() == &tab->text)
    {
        tab->caret = m_code->Caret();
        tab->anchor = m_code->Anchor();
        tab->scroll_y = m_scroll->OffsetY();
    }
}

void View::Activate(size_t index)
{
    if (index >= m_tabs.size())
    {
        return;
    }
    SaveState();
    m_active = index;
    Tab& tab = *m_tabs[index];
    m_code->SetDocument(&tab.text);
    m_code->SetLanguage(tab.language);
    m_code->SetSelection(tab.anchor, tab.caret);
    m_scroll->ScrollTo(0, tab.scroll_y);
    RebuildTabs();
    UpdateMatches();
    Refresh();
    m_window.SetFocus(m_code);
}

void View::RebuildTabs()
{
    if (m_tab_bar != nullptr)
    {
        m_tab_holder->Remove(*m_tab_bar);
    }
    auto bar = std::make_unique<UI::TabBar>();
    for (const std::unique_ptr<Tab>& tab : m_tabs)
    {
        bar->AddTab(TabTitle(*tab));
    }
    bar->SetSelected(m_active);
    bar->SetOnChanged([this](size_t index) { Activate(index); });
    UI::LayoutParams grows;
    grows.stretch = 1;
    bar->SetLayout(grows);
    m_tab_bar = bar.get();
    m_tab_holder->Add(std::move(bar));
}

void View::Edited()
{
    const Tab* tab = Active();
    if (tab != nullptr && m_tab_bar != nullptr && m_active < m_tab_bar->TabCount() &&
        m_tab_bar->TabText(m_active) != TabTitle(*tab))
    {
        RebuildTabs();
    }
    UpdateMatches();
    Refresh();
}

void View::Refresh()
{
    const Tab* tab = Active();
    if (tab == nullptr)
    {
        return;
    }
    m_status->SetText(StatusText(*tab, m_code->CaretLine(), m_code->CaretColumn(), TabWidth, true));
    const std::string title = WindowTitle(tab);
    if (title != m_shown_title)
    {
        m_shown_title = title;
        m_set_title(title);
    }
}

void View::Fail(const char* title, const std::string& sentence)
{
    m_window.ShowAlert(title, sentence, {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}},
                       UI::AlertType::Error);
}

void View::Guard(size_t index, const std::function<void()>& proceed)
{
    if (index >= m_tabs.size())
    {
        return;
    }
    Tab* tab = m_tabs[index].get();
    if (!tab->text.Dirty() || tab->discard)
    {
        proceed();
        return;
    }
    Activate(index);
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Save", UI::ButtonKind::Primary, [this, proceed] { SaveActive(proceed); }});
    buttons.push_back({"Don't Save", UI::ButtonKind::Destructive, [tab, proceed]
                       {
                           tab->discard = true;
                           proceed();
                       }});
    buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
    m_window.ShowDialog("Save changes to " + tab->name + "?",
                        "Your changes are lost if you do not save them.", std::move(buttons), {});
}

void View::SaveActive(const std::function<void()>& proceed)
{
    Tab* tab = Active();
    if (tab == nullptr)
    {
        return;
    }
    if (tab->file == nullptr)
    {
        ChooseName(proceed);
        return;
    }
    std::string error;
    const bool saved = SaveTab(*tab, &error);
    RebuildTabs();
    Refresh();
    if (!saved)
    {
        Fail("The file was not saved", error);
        return;
    }
    if (proceed)
    {
        proceed();
    }
}

void View::ChooseName(const std::function<void()>& proceed)
{
    Tab* tab = Active();
    if (tab == nullptr)
    {
        return;
    }
    UI::FileDialogOptions options;
    options.title = "Save As";
    options.name = tab->file != nullptr ? tab->name : "untitled.txt";
    m_window.ShowSaveDialog(options,
                            [this, proceed, tab](std::unique_ptr<UI::Document> target)
                            {
                                if (target == nullptr)
                                {
                                    return;
                                }
                                std::string error;
                                const bool saved = SaveTabAs(*tab, std::move(target), &error);
                                if (m_code->GetDocument() == &tab->text)
                                {
                                    m_code->SetLanguage(tab->language);
                                }
                                RebuildTabs();
                                Refresh();
                                if (!saved)
                                {
                                    Fail("The file was not saved", error);
                                    return;
                                }
                                if (proceed)
                                {
                                    proceed();
                                }
                            });
}

void View::OpenDialog()
{
    UI::FileDialogOptions options;
    options.title = "Open";
    m_window.ShowOpenDialog(options,
                            [this](std::unique_ptr<UI::Document> document)
                            {
                                if (document != nullptr)
                                {
                                    Adopt(std::move(document));
                                }
                            });
}

void View::Remove(size_t index)
{
    if (m_tabs.size() == 1)
    {
        StoreSession();
        m_finish();
        return;
    }
    m_code->SetDocument(nullptr);
    m_tabs.erase(m_tabs.begin() + static_cast<ptrdiff_t>(index));
    Activate(std::min(index, m_tabs.size() - 1));
}

void View::CloseActive()
{
    const size_t index = m_active;
    Guard(index, [this, index] { Remove(index); });
}

bool View::AnyDirty() const
{
    return std::any_of(m_tabs.begin(), m_tabs.end(), [](const std::unique_ptr<Tab>& tab)
                       { return tab->text.Dirty() && !tab->discard; });
}

void View::CloseAll()
{
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        if (m_tabs[index]->text.Dirty() && !m_tabs[index]->discard)
        {
            Guard(index, [this] { CloseAll(); });
            return;
        }
    }
    StoreSession();
    m_finish();
}

void View::RequestClose()
{
    CloseAll();
}

bool View::OnQuitRequested()
{
    if (!AnyDirty())
    {
        StoreSession();
        return true;
    }
    CloseAll();
    return false;
}

void View::StoreSession()
{
    if (m_session_file.empty())
    {
        return;
    }
    SaveState();
    Session session;
    session.folder = m_folder;
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        const Tab& tab = *m_tabs[index];
        if (tab.path.empty())
        {
            continue;
        }
        if (index == m_active)
        {
            session.active = session.tabs.size();
        }
        session.tabs.push_back({tab.path, tab.caret, tab.scroll_y});
    }
    for (size_t slash = m_session_file.find('/', 1); slash != std::string::npos;
         slash = m_session_file.find('/', slash + 1))
    {
        mkdir(m_session_file.substr(0, slash).c_str(), 0755);
    }
    if (FILE* file = fopen(m_session_file.c_str(), "w"))
    {
        const std::string text = SerializeSession(session);
        fwrite(text.data(), 1, text.size(), file);
        fclose(file);
    }
}

void View::HideBars()
{
    m_find_bar->SetVisible(false);
    m_goto_bar->SetVisible(false);
    m_code->SetMatches({});
    m_window.SetFocus(m_code);
}

void View::ShowFind()
{
    m_goto_bar->SetVisible(false);
    m_find_bar->SetVisible(true);
    if (m_code->HasSelection())
    {
        const std::string selected = m_code->Selected();
        if (selected.find('\n') == std::string::npos)
        {
            m_find->SetText(selected);
        }
    }
    UpdateMatches();
    m_window.SetFocus(m_find);
}

void View::ShowGoTo()
{
    m_find_bar->SetVisible(false);
    m_goto_bar->SetVisible(true);
    m_goto->SetText("");
    m_window.SetFocus(m_goto);
}

void View::SetFindText(const std::string& needle)
{
    m_find_bar->SetVisible(true);
    m_find->SetText(needle);
    UpdateMatches();
}

Editor::SearchOptions View::Options() const
{
    Editor::SearchOptions options;
    options.match_case = m_case->Checked();
    options.whole_word = m_word->Checked();
    return options;
}

void View::UpdateMatches()
{
    if (!m_find_bar->Visible())
    {
        return;
    }
    const std::string& needle = m_find->Text();
    std::vector<Editor::Match> matches;
    if (!needle.empty())
    {
        matches = Editor::FindAll(m_code->GetDocument()->Text(), needle, Options());
    }
    m_count->SetText(needle.empty() ? "" : std::to_string(matches.size()) + " found");
    m_code->SetMatches(std::move(matches));
}

void View::FindStep(bool forward)
{
    const std::string& needle = m_find->Text();
    if (needle.empty())
    {
        ShowFind();
        return;
    }
    const size_t low = std::min(m_code->Caret(), m_code->Anchor());
    const size_t high = std::max(m_code->Caret(), m_code->Anchor());
    const auto match = Editor::FindNext(m_code->GetDocument()->Text(), needle, forward ? high : low,
                                        forward, true, Options());
    if (!match)
    {
        m_count->SetText("Not found");
        return;
    }
    m_code->SetSelection(match->offset, match->offset + match->length);
}

void View::ReplaceOne()
{
    const std::string& needle = m_find->Text();
    if (needle.empty() || !m_code->HasSelection())
    {
        FindStep(true);
        return;
    }
    const size_t begin = std::min(m_code->Caret(), m_code->Anchor());
    const auto here =
        Editor::FindNext(m_code->GetDocument()->Text(), needle, begin, true, false, Options());
    if (here && here->offset == begin && here->length == m_code->Selected().size())
    {
        m_code->ReplaceSelection(m_replace->Text());
    }
    FindStep(true);
}

void View::ReplaceAllWith(const std::string& needle, const std::string& replacement)
{
    m_find->SetText(needle);
    m_replace->SetText(replacement);
    ReplaceEverything();
}

void View::ReplaceEverything()
{
    const std::string needle = m_find->Text();
    if (needle.empty())
    {
        return;
    }
    const size_t count =
        Editor::ReplaceAll(*m_code->GetDocument(), needle, m_replace->Text(), Options());
    m_code->DocumentChanged();
    Edited();
    m_count->SetText(std::to_string(count) + " replaced");
}

} // namespace FeatherOS::CodeApp

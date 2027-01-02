#include "view.h"

#include "windows.h"

#include "user/desktop/session/session_client.h"
#include "user/editor/build_timing.h"
#include "user/editor/project_root.h"
#include "user/lsp/diagnostic_map.h"
#include "user/ui/controls/divider.h"
#include "user/ui/directory_lister.h"
#include "user/ui/event.h"
#include "user/ui/file_dialog.h"
#include "user/ui/semantic.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>

namespace FeatherOS::CodeApp
{

namespace
{

constexpr int32_t Margin = 6;
constexpr int32_t TitleHeight = 40;
constexpr int32_t SideWidth = 280;
constexpr int32_t ActivityWidth = 44;
constexpr int32_t BuildPanelHeight = 176;
constexpr int32_t HistoryWidth = 260;
constexpr int32_t DebugPanelHeight = 240;
constexpr uint16_t KeyF9 = 67;
constexpr uint16_t KeyF10 = 68;
constexpr uint16_t KeyF11 = 69;
constexpr uint16_t KeyF12 = 88;
constexpr int32_t StatusHeight = 30;
constexpr uint64_t TreeRefreshMs = 1500;
constexpr int32_t FindCardWidth = 430;
constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyR = 19;
constexpr uint16_t KeyW = 17;
constexpr uint16_t KeyT = 20;
constexpr uint16_t KeyO = 24;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyS = 31;
constexpr uint16_t KeyF = 33;
constexpr uint16_t KeyG = 34;
constexpr uint16_t KeyJ = 36;
constexpr uint16_t KeyK = 37;
constexpr uint16_t KeyL = 38;
constexpr uint16_t KeyX = 45;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyB = 48;
constexpr uint16_t KeyN = 49;
constexpr uint16_t KeyPeriod = 52;
constexpr uint16_t KeySlash = 53;
constexpr int TabWidth = 4;
constexpr size_t SessionTabLimit = 32;
constexpr uint32_t PollMs = 100;
constexpr uint32_t TerminalPollMs = 30;
constexpr uint16_t KeyF2 = 60;
constexpr uint16_t KeyF5 = 63;
constexpr uint64_t CheckTimeoutMs = 600000;
constexpr uint64_t LspDebounceMs = 300;
constexpr size_t MaxCompletions = 40;
constexpr size_t CompletionDetailBytes = 40;
constexpr size_t HoverTipBytes = 600;
constexpr uint64_t GitTimeoutMs = 120000;
constexpr size_t SearchSliceBytes = 128 * 1024;

uint64_t NowMs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

bool PathExists(const std::string& path)
{
    struct stat status;
    return stat(path.c_str(), &status) == 0;
}

bool IsNewer(const std::string& path, const std::string& other)
{
    struct stat first;
    struct stat second;
    return stat(path.c_str(), &first) == 0 && stat(other.c_str(), &second) == 0 &&
           first.st_mtime > second.st_mtime;
}

bool ReadAll(const std::string& path, std::string* text)
{
    const int file = open(path.c_str(), O_RDONLY);
    if (file < 0)
    {
        return false;
    }
    text->clear();
    char buffer[4096];
    ssize_t got;
    while ((got = read(file, buffer, sizeof(buffer))) > 0)
    {
        text->append(buffer, static_cast<size_t>(got));
        if (text->size() > Editor::ProjectSearch::FileLimit)
        {
            break;
        }
    }
    close(file);
    return got >= 0;
}

bool WriteAll(const std::string& path, const std::string& text)
{
    FILE* file = fopen(path.c_str(), "w");
    if (file == nullptr)
    {
        return false;
    }
    const bool ok = fwrite(text.data(), 1, text.size(), file) == text.size();
    return fclose(file) == 0 && ok;
}

Editor::SystemSample SampleSystem()
{
    Editor::SystemSample sample;
    std::string text;
    if (ReadAll("/proc/stat", &text))
    {
        Editor::ParseStat(text, &sample);
    }
    if (ReadAll("/proc/diskstats", &text))
    {
        Editor::ParseDiskStats(text, &sample);
    }
    if (ReadAll("/proc/battery", &text))
    {
        Editor::ParseBatteryText(text, &sample);
    }
    return sample;
}

constexpr off_t BuildLogLimit = 128 * 1024;

void LogBuild(const std::string& folder, const Editor::BuildReport& report)
{
    if (const int kmsg = open("/dev/kmsg", O_WRONLY); kmsg >= 0)
    {
        for (const std::string& line : report.kernel_lines)
        {
            const std::string text = line + "\n";
            if (write(kmsg, text.data(), text.size()) < 0)
            {
                break;
            }
        }
        close(kmsg);
    }
    mkdir((folder + "/.code").c_str(), 0755);
    const std::string path = folder + "/.code/build-times.log";
    struct stat status;
    const bool rotate = stat(path.c_str(), &status) == 0 && status.st_size > BuildLogLimit;
    if (FILE* file = fopen(path.c_str(), rotate ? "w" : "a"))
    {
        fprintf(file, "%s\n%s\n", report.kernel_lines[0].c_str(), report.summary.c_str());
        fclose(file);
    }
}

std::string Plural(size_t count, const char* noun)
{
    return std::to_string(count) + " " + noun + (count == 1 ? "" : "s");
}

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

bool ListFolder(const std::string& path, std::vector<TreeEntry>* entries)
{
    UI::DirectoryLister lister(UI::SystemDocumentFiles(), path);
    UI::DirectoryLister::State state;
    while ((state = lister.Step()) == UI::DirectoryLister::State::Reading)
    {
    }
    if (state != UI::DirectoryLister::State::Done)
    {
        return false;
    }
    for (const UI::DirectoryEntry& entry : lister.Entries())
    {
        entries->push_back({entry.name, entry.kind == UI::EntryKind::Directory, entry.hidden});
    }
    return true;
}

bool ListEntries(const std::string& path, std::vector<Editor::DirEntry>* entries)
{
    std::vector<TreeEntry> listed;
    if (!ListFolder(path, &listed))
    {
        return false;
    }
    for (const TreeEntry& entry : listed)
    {
        entries->push_back({entry.name, entry.folder});
    }
    return true;
}

std::string Relative(const std::string& folder, const std::string& path)
{
    const std::string prefix = folder == "/" ? "/" : folder + "/";
    return path.compare(0, prefix.size(), prefix) == 0 ? path.substr(prefix.size()) : path;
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
    : m_window(window), m_finish(std::move(finish)), m_set_title(std::move(set_title)),
      m_tree(ListFolder), m_builds(PathExists, ReadAll, IsNewer),
      m_lsp(ReadAll, PathExists, WriteAll), m_search(ListEntries, ReadAll),
      m_git_command(Editor::GitStatusCommand())
{
    m_builds.SetSampler(SampleSystem);
    m_builds.SetReporter(
        [this](const Editor::BuildReport& report)
        {
            LogBuild(m_folder, report);
            RecordBuild(report);
        });
    m_lsp.SetDiagnosticsHandler(
        [this](const std::string& path, const std::vector<Lsp::Diagnostic>& found)
        { OnLspDiagnostics(path, found); });
    m_check_planner = [this](const Tab& tab)
    { return Editor::PlanCheck(tab.language, tab.path, m_folder, ReadAll, PathExists); };
    Build();
    BuildMenus();
}

void View::Build()
{
    using Direction = UI::Box::Direction;
    UI::LayoutParams grows;
    grows.stretch = 1;
    UI::LayoutParams centered;
    centered.align = UI::Align::Center;
    UI::LayoutParams centered_grows = centered;
    centered_grows.stretch = 1;
    auto content = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::None);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Code");

    auto title = std::make_unique<UI::Panel>(Direction::Row, UI::Panel::Fill::Bar);
    title->SetFixedHeight(TitleHeight);
    title->SetEdge(UI::Panel::Edge::Bottom);
    title->SetPadding({Margin * 2, 0, Margin * 2, 0});
    title->SetSpacing(Margin);
    auto file_label = std::make_unique<UI::Label>("Code", UI::TypeRole::Body);
    file_label->SetLayout(centered_grows);
    m_file_label = file_label.get();
    title->Add(std::move(file_label));
    auto config_box = std::make_unique<UI::ComboBox>(m_window);
    config_box->AddItem("Debug");
    config_box->AddItem("Release");
    config_box->SetSelected(0);
    config_box->SetMinimumWidth(96);
    config_box->SetLayout(centered);
    config_box->SetOnChanged(
        [this](size_t index)
        { SetConfig(index == 1 ? Editor::BuildConfig::Release : Editor::BuildConfig::Debug); });
    m_config_box = config_box.get();
    title->Add(std::move(config_box));
    auto build_button = std::make_unique<UI::PushButton>("Build");
    build_button->SetTip("Build (Super+B)");
    build_button->SetOnActivated([this] { StartBuild(false); });
    build_button->SetLayout(centered);
    m_build_button = build_button.get();
    title->Add(std::move(build_button));
    auto run_button = std::make_unique<UI::PushButton>("Run");
    run_button->SetTip("Run (Super+R)");
    run_button->SetOnActivated([this] { StartBuild(true); });
    run_button->SetLayout(centered);
    m_run_button = run_button.get();
    title->Add(std::move(run_button));
    auto debug_button = std::make_unique<UI::PushButton>("Debug");
    debug_button->SetTip("Debug (F5)");
    debug_button->SetOnActivated([this] { StartDebug(); });
    debug_button->SetLayout(centered);
    m_debug_button = debug_button.get();
    title->Add(std::move(debug_button));
    auto debug_stop = std::make_unique<UI::PushButton>("Stop Debug", UI::ButtonKind::Quiet);
    debug_stop->SetTip("Stop debugging (Shift+F5)");
    debug_stop->SetOnActivated([this] { DebugStop(); });
    debug_stop->SetLayout(centered);
    debug_stop->SetEnabled(false);
    m_debug_stop_button = debug_stop.get();
    title->Add(std::move(debug_stop));
    auto debug_restart = std::make_unique<UI::PushButton>("Restart", UI::ButtonKind::Quiet);
    debug_restart->SetTip("Restart debugging (Super+Shift+F5)");
    debug_restart->SetOnActivated([this] { DebugRestart(); });
    debug_restart->SetLayout(centered);
    debug_restart->SetEnabled(false);
    m_debug_restart_button = debug_restart.get();
    title->Add(std::move(debug_restart));
    auto stop_button = std::make_unique<UI::PushButton>("Stop", UI::ButtonKind::Quiet);
    stop_button->SetTip("Stop (Super+.)");
    stop_button->SetOnActivated([this] { StopBuild(); });
    stop_button->SetLayout(centered);
    stop_button->SetVisible(false);
    m_stop_button = stop_button.get();
    title->Add(std::move(stop_button));
    content->Add(std::move(title));

    auto body = std::make_unique<UI::Box>(Direction::Row);
    body->SetLayout(grows);

    auto activity = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Bar);
    activity->SetFixedWidth(ActivityWidth);
    activity->SetEdge(UI::Panel::Edge::Right);
    struct Item
    {
        UI::GlyphId glyph;
        const char* label;
        bool planned;
    };
    size_t pane_index = 0;
    for (const Item& item :
         {Item{UI::GlyphId::Code, "Code", false}, Item{UI::GlyphId::Search, "Search", false},
          Item{UI::GlyphId::Git, "Git", false}, Item{UI::GlyphId::Bookmark, "Bookmarks", false}})
    {
        auto button = std::make_unique<UI::ActivityButton>(item.glyph, item.label);
        button->SetSelected(pane_index == 0);
        button->SetPlanned(item.planned);
        button->SetTip(item.label);
        const Pane pane = static_cast<Pane>(pane_index++);
        button->SetOnActivated([this, pane] { ShowPane(pane); });
        m_activity.push_back(button.get());
        activity->Add(std::move(button));
    }
    body->Add(std::move(activity));

    auto side = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Surface);
    side->SetFixedWidth(SideWidth);
    side->SetEdge(UI::Panel::Edge::Right);
    auto code_pane = std::make_unique<UI::Box>(Direction::Column);
    code_pane->SetLayout(grows);
    auto header = std::make_unique<UI::Box>(Direction::Row);
    header->SetPadding({Margin * 2, Margin, Margin, Margin});
    header->SetSpacing(Margin);
    auto heading = std::make_unique<UI::Label>("PROJECT", UI::TypeRole::Body);
    heading->SetTone(UI::Tone::Muted);
    heading->SetLayout(centered);
    header->Add(std::move(heading));
    auto folder = std::make_unique<UI::Label>("", UI::TypeRole::Body);
    folder->SetLayout(centered_grows);
    m_folder_label = folder.get();
    header->Add(std::move(folder));
    auto up = std::make_unique<UI::PushButton>("", UI::ButtonKind::Quiet);
    up->SetGlyph(UI::GlyphId::Up);
    up->SetLabel("Parent folder");
    up->SetTip("Parent folder");
    up->SetOnActivated([this] { GoUp(); });
    up->SetLayout(centered);
    header->Add(std::move(up));
    auto open_folder = std::make_unique<UI::PushButton>("", UI::ButtonKind::Quiet);
    open_folder->SetGlyph(UI::GlyphId::Folder);
    open_folder->SetLabel("Open Folder");
    open_folder->SetTip("Open Folder... (Super+Shift+O)");
    open_folder->SetOnActivated([this] { OpenFolderDialog(); });
    open_folder->SetLayout(centered);
    header->Add(std::move(open_folder));
    code_pane->Add(std::move(header));
    auto tree_scroll = std::make_unique<UI::ScrollView>();
    tree_scroll->SetLabel("Folder");
    tree_scroll->SetLayout(grows);
    auto tree = std::make_unique<TreeView>(m_window, m_tree);
    tree->SetOnOpenFile([this](const std::string& path) { OpenPath(path); });
    tree->SetOnSelect(
        [this](const std::string& path)
        {
            if (m_workspace.Multi())
            {
                m_workspace.Select(path);
                UpdateActiveRoot();
            }
        });
    m_tree_view = tree.get();
    tree_scroll->SetContent(std::move(tree));
    code_pane->Add(std::move(tree_scroll));
    m_pane_boxes[0] = code_pane.get();
    side->Add(std::move(code_pane));
    BuildPanes(*side);
    body->Add(std::move(side));

    auto column = std::make_unique<UI::Box>(Direction::Column);
    column->SetLayout(grows);
    auto strip = std::make_unique<UI::Panel>(Direction::Row, UI::Panel::Fill::Bar);
    strip->SetFixedHeight(UI::DocTab::Height);
    strip->SetEdge(UI::Panel::Edge::Bottom);
    strip->SetRole(UI::Role::TabList);
    strip->SetLabel("Tabs");
    m_tab_strip = strip.get();
    column->Add(std::move(strip));

    auto goto_bar = std::make_unique<UI::Box>(Direction::Row);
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
    column->Add(std::move(goto_bar));

    auto overlay = std::make_unique<UI::Overlay>();
    overlay->SetLayout(grows);
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Editor");
    auto code = std::make_unique<UI::CodeView>(m_window);
    code->SetLabel("Code");
    code->SetTabWidth(TabWidth);
    code->SetOnChanged([this] { Edited(); });
    code->SetOnCaretMoved([this] { Refresh(); });
    code->SetOnGutterClick([this](size_t line) { ToggleBreakpoint(line); });
    code->SetOnWordHover([this](const std::string& word) { ShowValueTip(word); });
    code->SetOnWordClick([this](const std::string& word) { return GoToDefinition(word); });
    m_code = code.get();
    scroll->SetContent(std::move(code));
    m_scroll = scroll.get();
    overlay->Add(std::move(scroll));

    auto card = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Raised);
    card->SetCard(true);
    card->SetFixedWidth(FindCardWidth);
    card->SetPadding({Margin, Margin, Margin, Margin});
    card->SetSpacing(Margin);
    card->SetVisible(false);
    card->SetLabel("Find");
    auto first = std::make_unique<UI::Box>(Direction::Row);
    first->SetSpacing(Margin);
    auto find = std::make_unique<UI::TextField>(m_window);
    find->SetLabel("Find");
    find->SetPlaceholder("Find");
    find->SetLayout(grows);
    find->SetOnChanged([this] { UpdateMatches(); });
    find->SetOnActivated([this] { FindStep(true); });
    m_find = find.get();
    first->Add(std::move(find));
    auto count = std::make_unique<UI::Label>("", UI::TypeRole::Body);
    count->SetTone(UI::Tone::Muted);
    count->SetLayout(centered);
    m_count = count.get();
    first->Add(std::move(count));
    auto step_button = [&](UI::GlyphId glyph, const char* name, bool forward)
    {
        auto button = std::make_unique<UI::PushButton>("");
        button->SetGlyph(glyph);
        button->SetLabel(name);
        button->SetTip(name);
        button->SetOnActivated([this, forward] { FindStep(forward); });
        first->Add(std::move(button));
    };
    step_button(UI::GlyphId::Up, "Previous match", false);
    step_button(UI::GlyphId::Chevdown, "Next match", true);
    card->Add(std::move(first));
    auto second = std::make_unique<UI::Box>(Direction::Row);
    second->SetSpacing(Margin);
    auto replace = std::make_unique<UI::TextField>(m_window);
    replace->SetLabel("Replace");
    replace->SetPlaceholder("Replace");
    replace->SetLayout(grows);
    replace->SetOnActivated([this] { ReplaceOne(); });
    m_replace = replace.get();
    second->Add(std::move(replace));
    auto replace_button = std::make_unique<UI::PushButton>("Replace");
    replace_button->SetOnActivated([this] { ReplaceOne(); });
    second->Add(std::move(replace_button));
    auto all_button = std::make_unique<UI::PushButton>("All");
    all_button->SetOnActivated([this] { ReplaceEverything(); });
    second->Add(std::move(all_button));
    card->Add(std::move(second));
    auto third = std::make_unique<UI::Box>(Direction::Row);
    third->SetSpacing(Margin * 2);
    auto match_case = std::make_unique<UI::CheckBox>("Aa");
    match_case->SetLabel("Match case");
    match_case->SetOnToggled([this](bool) { UpdateMatches(); });
    m_case = match_case.get();
    third->Add(std::move(match_case));
    auto whole = std::make_unique<UI::CheckBox>("Whole word");
    whole->SetOnToggled([this](bool) { UpdateMatches(); });
    m_word = whole.get();
    third->Add(std::move(whole));
    auto pattern = std::make_unique<UI::CheckBox>(".* soon");
    pattern->SetEnabled(false);
    third->Add(std::move(pattern));
    card->Add(std::move(third));
    m_find_card = card.get();
    overlay->Add(std::move(card));

    auto welcome = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Raised);
    welcome->SetCard(true);
    welcome->SetFixedWidth(FindCardWidth);
    welcome->SetPadding({Margin * 2, Margin * 2, Margin * 2, Margin * 2});
    welcome->SetSpacing(Margin);
    welcome->SetLabel("Welcome");
    welcome->Add(std::make_unique<UI::Label>("Open a project to start", UI::TypeRole::Body));
    auto welcome_folder =
        std::make_unique<UI::PushButton>("Open Folder...", UI::ButtonKind::Primary);
    welcome_folder->SetOnActivated([this] { OpenFolderDialog(); });
    welcome->Add(std::move(welcome_folder));
    auto welcome_file = std::make_unique<UI::PushButton>("Open File...");
    welcome_file->SetOnActivated([this] { OpenDialog(); });
    welcome->Add(std::move(welcome_file));
    m_welcome = welcome.get();
    overlay->Add(std::move(welcome));
    column->Add(std::move(overlay));
    m_column = column.get();

    auto divider = std::make_unique<UI::Divider>(
        UI::Divider::Orientation::Horizontal, [this](int32_t moved)
        { SetPanelHeight(m_drag_start_height + moved * 1000 / std::max(1, m_divider->Scale())); });
    divider->SetOnPress([this] { m_drag_start_height = PanelHeight(); });
    m_divider = divider.get();
    column->Add(std::move(divider));

    auto build = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Sunken);
    build->SetFixedHeight(BuildPanelHeight);
    build->SetEdge(UI::Panel::Edge::Top);
    build->SetLabel("Build panel");
    auto build_header = std::make_unique<UI::Box>(Direction::Row);
    build_header->SetSpacing(Margin);
    auto build_tabs = std::make_unique<UI::TabBar>();
    for (const char* name : {"Build", "Terminal", "Problems", "Debug"})
    {
        build_tabs->AddTab(name);
    }
    build_tabs->SetOnChanged(
        [this](size_t tab)
        {
            if (tab == 1 && !m_terminal_factory)
            {
                m_build_tabs->SetSelected(m_build_tab);
                return;
            }
            ShowBuildTab(tab);
        });
    m_build_tabs = build_tabs.get();
    build_tabs->SetLayout(grows);
    build_header->Add(std::move(build_tabs));
    auto chip = [&](UI::Label*& slot, UI::Tone tone)
    {
        auto label = std::make_unique<UI::Label>("", UI::TypeRole::Body);
        label->SetTone(tone);
        label->SetLayout(centered);
        slot = label.get();
        return label;
    };
    auto backend_chip = chip(m_backend_chip, UI::Tone::Muted);
    build_header->Add(std::move(backend_chip));
    auto state_chip = chip(m_state_chip, UI::Tone::Text);
    auto error_chip = chip(m_error_chip, UI::Tone::Bad);
    auto warning_chip = chip(m_warning_chip, UI::Tone::Warn);
    auto elapsed_chip = chip(m_elapsed_chip, UI::Tone::Muted);
    auto built_chip = chip(m_built_chip, UI::Tone::Muted);
    m_built_chip->SetVisible(false);
    auto check_box = std::make_unique<UI::CheckBox>("Check on save");
    check_box->SetChecked(m_check_on_save);
    check_box->SetOnToggled(
        [this](bool on)
        {
            m_check_on_save = on;
            if (!on)
            {
                m_check.Cancel();
            }
        });
    check_box->SetLayout(centered);
    m_check_box = check_box.get();
    build_header->Add(std::move(check_box));
    build->Add(std::move(build_header));
    auto build_body = std::make_unique<UI::Box>(Direction::Column);
    build_body->SetLayout(grows);
    auto output_scroll = std::make_unique<UI::ScrollView>();
    output_scroll->SetLabel("Build output");
    output_scroll->SetLayout(grows);
    auto output = std::make_unique<UI::CodeView>(m_window);
    output->SetLabel("Build output");
    output->SetReadOnly(true);
    output->SetShowGutter(false);
    output->SetDocument(&m_output_doc);
    output->SetLineTone(
        [this](size_t line) -> std::optional<UI::Tone>
        {
            switch (m_builds.KindOf(line))
            {
            case Editor::LineKind::Error:
            case Editor::LineKind::Failed:
                return UI::Tone::Bad;
            case Editor::LineKind::Warning:
                return UI::Tone::Warn;
            default:
                return UI::Tone::Muted;
            }
        });
    output->SetOnCaretMoved([this] { OutputCaretMoved(); });
    m_output = output.get();
    output_scroll->SetContent(std::move(output));
    m_output_scroll = output_scroll.get();
    auto build_page = std::make_unique<UI::Box>(Direction::Row);
    build_page->SetLayout(grows);
    build_page->Add(std::move(output_scroll));
    auto history_scroll = std::make_unique<UI::ScrollView>();
    history_scroll->SetLabel("Build history");
    history_scroll->SetLayout(grows);
    auto history_list = std::make_unique<UI::ListView>(m_window);
    history_list->SetLabel("Build history");
    m_history = history_list.get();
    history_scroll->SetContent(std::move(history_list));
    auto history_panel = std::make_unique<UI::Panel>(Direction::Column, UI::Panel::Fill::Sunken);
    history_panel->SetFixedWidth(HistoryWidth);
    history_panel->SetEdge(UI::Panel::Edge::Left);
    history_panel->Add(std::move(history_scroll));
    build_page->Add(std::move(history_panel));
    m_build_page = build_page.get();
    build_body->Add(std::move(build_page));
    auto problems_scroll = std::make_unique<UI::ScrollView>();
    problems_scroll->SetLabel("Problems");
    problems_scroll->SetLayout(grows);
    problems_scroll->SetVisible(false);
    auto problems_list = std::make_unique<UI::ListView>(m_window);
    problems_list->SetLabel("Problems");
    auto jump = [this](size_t row)
    {
        if (row < m_problem_items.size())
        {
            JumpTo(m_problem_items[row]);
        }
    };
    problems_list->SetOnChanged(jump);
    problems_list->SetOnActivated(jump);
    m_problems = problems_list.get();
    problems_scroll->SetContent(std::move(problems_list));
    m_problems_scroll = problems_scroll.get();
    build_body->Add(std::move(problems_scroll));
    DebugPanel::Hooks hooks;
    hooks.show = [this](const std::string& file, size_t line) { ShowExecution(file, line); };
    hooks.cleared = [this] { ClearExecution(); };
    hooks.reveal = [this] { ShowBuildTab(3); };
    hooks.refreshed = [this]
    {
        SyncDebugButtons();
        m_code->SetTip("");
        ApplyBookmarkLines();
    };
    hooks.watches_changed = [this](const std::vector<std::string>& watches)
    { SaveWatches(watches); };
    m_debug = std::make_unique<DebugPanel>(m_window, std::move(hooks));
    auto debug_body = m_debug->BuildBody();
    debug_body->SetVisible(false);
    m_debug_body = debug_body.get();
    build_body->Add(std::move(debug_body));
    auto terminal_body = std::make_unique<UI::Box>(Direction::Column);
    terminal_body->SetLayout(grows);
    terminal_body->SetVisible(false);
    m_terminal_body = terminal_body.get();
    build_body->Add(std::move(terminal_body));
    build->Add(std::move(build_body));
    m_build_panel = build.get();
    column->Add(std::move(build));
    body->Add(std::move(column));
    content->Add(std::move(body));

    auto status = std::make_unique<UI::Panel>(Direction::Row, UI::Panel::Fill::Bar);
    status->SetFixedHeight(StatusHeight);
    status->SetEdge(UI::Panel::Edge::Top);
    status->SetPadding({Margin * 2, 0, Margin, 0});
    status->SetSpacing(Margin * 3);
    auto cell = [&](UI::Label*& slot, UI::Tone tone)
    {
        auto label = std::make_unique<UI::Label>("", UI::TypeRole::Body);
        label->SetTone(tone);
        label->SetLayout(centered);
        slot = label.get();
        status->Add(std::move(label));
    };
    cell(m_position, UI::Tone::Text);
    cell(m_language, UI::Tone::Muted);
    cell(m_encoding, UI::Tone::Muted);
    cell(m_line_ending, UI::Tone::Muted);
    cell(m_indent, UI::Tone::Muted);
    cell(m_config_label, UI::Tone::Text);
    m_config_label->SetText("Debug");
    auto spacer = std::make_unique<UI::Box>(Direction::Row);
    spacer->SetLayout(grows);
    status->Add(std::move(spacer));
    auto busy = std::make_unique<UI::ProgressBar>();
    busy->SetIndeterminate(true);
    busy->SetLayout(centered);
    busy->SetVisible(false);
    m_activity_bar = busy.get();
    status->Add(std::move(error_chip));
    status->Add(std::move(warning_chip));
    status->Add(std::move(state_chip));
    status->Add(std::move(busy));
    status->Add(std::move(elapsed_chip));
    status->Add(std::move(built_chip));
    cell(m_saved, UI::Tone::Muted);
    auto problems = std::make_unique<UI::Label>("0 errors", UI::TypeRole::Body);
    problems->SetTone(UI::Tone::Muted);
    problems->SetLayout(centered);
    m_problem_count = problems.get();
    status->Add(std::move(problems));
    auto panel_button = std::make_unique<UI::PushButton>("Panel", UI::ButtonKind::Quiet);
    panel_button->SetTip("Build panel (Super+J)");
    panel_button->SetOnActivated([this] { ToggleBuildPanel(); });
    panel_button->SetLayout(centered);
    m_panel_button = panel_button.get();
    status->Add(std::move(panel_button));
    content->Add(std::move(status));
    m_window.GetRoot().SetContent(std::move(content));

    for (const uint8_t command : {Mod(UI::Modifier::Super), Mod(UI::Modifier::Control)})
    {
        const uint8_t shift = Mod(UI::Modifier::Shift);
        m_window.AddShortcut(KeyS, command, [this] { SaveActive(); });
        m_window.AddShortcut(KeyS, command | shift, [this] { ChooseName({}); });
        m_window.AddShortcut(KeyO, command, [this] { OpenDialog(); });
        m_window.AddShortcut(KeyO, command | shift, [this] { OpenFolderDialog(); });
        m_window.AddShortcut(KeyK, command | shift, [this] { CleanBuild(); });
        m_window.AddShortcut(KeyT, command, [this] { NewTab(); });
        m_window.AddShortcut(KeyN, command, [this] { NewWindow(""); });
        m_window.AddShortcut(KeyN, command | shift, [this] { OpenFolderInNewWindowDialog(); });
        m_window.AddShortcut(KeyW, command, [this] { CloseActive(); });
        m_window.AddShortcut(KeyF, command, [this] { ShowFind(); });
        m_window.AddShortcut(KeyG, command, [this] { FindStep(true); });
        m_window.AddShortcut(KeyG, command | shift, [this] { FindStep(false); });
        m_window.AddShortcut(KeyL, command, [this] { ShowGoTo(); });
        m_window.AddShortcut(KeyJ, command, [this] { ToggleBuildPanel(); });
        m_window.AddShortcut(KeyF2, command, [this] { ToggleBookmark(); });
        m_window.AddShortcut(KeyF, command | shift,
                             [this]
                             {
                                 ShowPane(Pane::Search);
                                 m_window.SetFocus(m_search_field);
                             });
        m_window.AddShortcut(KeyB, command, [this] { StartBuild(false); });
        m_window.AddShortcut(KeyR, command, [this] { StartBuild(true); });
        m_window.AddShortcut(KeyPeriod, command, [this] { StopBuild(); });
    }
    m_window.AddShortcut(KeyF12, 0, [this] { FindDefinition(m_code->Caret()); });
    m_window.AddShortcut(UI::KeySpace, Mod(UI::Modifier::Control), [this] { Complete(); });
    m_window.AddShortcut(KeyF5, 0, [this] { StartDebug(); });
    m_window.AddShortcut(KeyF5, Mod(UI::Modifier::Shift), [this] { DebugStop(); });
    m_window.AddShortcut(KeyF10, 0, [this] { DebugStepOver(); });
    m_window.AddShortcut(KeyF11, 0, [this] { DebugStepInto(); });
    m_window.AddShortcut(KeyF11, Mod(UI::Modifier::Shift), [this] { DebugFinish(); });
    m_window.AddShortcut(KeyF9, 0, [this] { ToggleCaretBreakpoint(); });
    m_window.AddShortcut(KeyEscape, 0, [this] { HideBars(); });
}

void View::BuildMenus()
{
    const uint8_t control = Mod(UI::Modifier::Control);
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("New Window", [this] { NewWindow(""); }).shortcut = "Super+N";
    file->AddItem("New Tab", [this] { NewTab(); }).shortcut = "Super+T";
    file->AddItem("Open...", [this] { OpenDialog(); }).shortcut = "Super+O";
    file->AddItem("Open Folder...", [this] { OpenFolderDialog(); }).shortcut = "Super+Shift+O";
    file->AddItem("Open Folder in New Window...", [this] { OpenFolderInNewWindowDialog(); })
        .shortcut = "Super+Shift+N";
    file->AddItem("Add Folder to Workspace...", [this] { AddFolderDialog(); });
    file->AddItem("Close Folder", [this] { CloseFolder(m_workspace.Selected()); });
    file->AddItem("Save", [this] { SaveActive(); }).shortcut = "Super+S";
    file->AddItem("Save As...", [this] { ChooseName({}); }).shortcut = "Super+Shift+S";
    file->AddSeparator();
    file->AddCheckItem("Reopen Last Project on Launch", m_reopen_last,
                       [this]
                       {
                           m_reopen_last = !m_reopen_last;
                           SyncReopenItem();
                           if (m_reopen_changed)
                           {
                               m_reopen_changed(m_reopen_last);
                           }
                           StoreSession();
                       });
    m_reopen_row = file->Count() - 1;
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
    edit->AddSeparator();
    edit->AddItem("Complete", [this] { Complete(); }).shortcut = "Ctrl+Space";
    edit->AddItem("Go to Definition", [this] { FindDefinition(m_code->Caret()); }).shortcut = "F12";
    UI::MenuModel* find = m_menus.AddMenu("Find");
    find->AddItem("Find...", [this] { ShowFind(); }).shortcut = "Super+F";
    find->AddItem("Find Next", [this] { FindStep(true); }).shortcut = "Super+G";
    find->AddItem("Find Previous", [this] { FindStep(false); }).shortcut = "Super+Shift+G";
    find->AddItem("Go to Line...", [this] { ShowGoTo(); }).shortcut = "Super+L";
    find->AddItem("Find in Folder...",
                  [this]
                  {
                      ShowPane(Pane::Search);
                      m_window.SetFocus(m_search_field);
                  })
        .shortcut = "Super+Shift+F";
    find->AddItem("Toggle Bookmark", [this] { ToggleBookmark(); }).shortcut = "Super+F2";
    UI::MenuModel* build = m_menus.AddMenu("Build");
    build->AddItem("Build", [this] { StartBuild(false); }).shortcut = "Super+B";
    build->AddItem("Run", [this] { StartBuild(true); }).shortcut = "Super+R";
    build->AddItem("Stop", [this] { StopBuild(); }).shortcut = "Super+.";
    build->AddItem("Clean Build Folder", [this] { CleanBuild(); }).shortcut = "Super+Shift+K";
    UI::MenuModel* debug = m_menus.AddMenu("Debug");
    debug->AddItem("Start / Continue", [this] { StartDebug(); }).shortcut = "F5";
    debug->AddItem("Step Over", [this] { DebugStepOver(); }).shortcut = "F10";
    debug->AddItem("Step Into", [this] { DebugStepInto(); }).shortcut = "F11";
    debug->AddItem("Step Out", [this] { DebugFinish(); }).shortcut = "Shift+F11";
    debug->AddItem("Run to Cursor", [this] { DebugRunToCursor(); });
    debug->AddItem("Stop", [this] { DebugStop(); }).shortcut = "Shift+F5";
    debug->AddItem("Restart", [this] { DebugRestart(); });
    debug->AddSeparator();
    debug->AddItem("Toggle Breakpoint", [this] { ToggleCaretBreakpoint(); }).shortcut = "F9";
    debug->AddItem("Debug in Terminal", [this] { StartDebugInTerminal(); });
    UI::MenuModel* view = m_menus.AddMenu("View");
    view->AddItem("Toggle Build Panel", [this] { ToggleBuildPanel(); }).shortcut = "Super+J";
    m_window_menu = m_menus.MenuCount();
    m_menus.AddMenu("Window");
    UI::MenuModel* help = m_menus.AddMenu("Help");
    help->AddItem("Developer Documentation", [this] { OpenDocumentation(); });
}

void View::OpenDocumentation()
{
    Desktop::Session::Answer answer;
    const Desktop::Session::AskError error = Desktop::Session::AskLaunch("docs", false, &answer);
    if (error != Desktop::Session::AskError::None ||
        answer.status != Desktop::Session::LaunchStatus::Started)
    {
        Fail("The documentation was not opened", "Documentation could not be started.");
    }
}

void View::SetWindowList(const std::vector<WindowRow>& rows,
                         const std::function<void(size_t)>& raise)
{
    UI::MenuModel& menu = m_menus.MenuAt(m_window_menu);
    menu.Clear();
    for (size_t index = 0; index < rows.size(); ++index)
    {
        menu.AddCheckItem(rows[index].name, rows[index].current, [raise, index] { raise(index); });
    }
}

std::string View::HistoryFile(const std::string& root) const
{
    return m_session_dir.empty() ? std::string()
                                 : ProjectSessionFile(m_session_dir, root) + ".builds";
}

Editor::BuildHistory& View::HistoryOf(const std::string& root)
{
    auto found = m_histories.find(root);
    if (found == m_histories.end())
    {
        Editor::BuildHistory history;
        const std::string path = HistoryFile(root);
        std::string text;
        if (!path.empty() && ReadAll(path, &text))
        {
            history = Editor::BuildHistory::Parse(text);
        }
        found = m_histories.emplace(root, std::move(history)).first;
    }
    return found->second;
}

void View::RecordBuild(const Editor::BuildReport& report)
{
    Editor::BuildHistory& history = HistoryOf(m_folder);
    history.Add({static_cast<int64_t>(time(nullptr)), report.total_ms, report.ok, report.config});
    m_history_dirty = true;
    const std::string path = HistoryFile(m_folder);
    if (path.empty())
    {
        return;
    }
    for (size_t slash = path.find('/', 1); slash != std::string::npos;
         slash = path.find('/', slash + 1))
    {
        mkdir(path.substr(0, slash).c_str(), 0755);
    }
    if (FILE* file = fopen(path.c_str(), "w"))
    {
        const std::string text = history.Serialize();
        fwrite(text.data(), 1, text.size(), file);
        fclose(file);
    }
}

std::vector<std::string> View::HistoryRows() const
{
    std::vector<std::string> rows;
    const auto found = m_histories.find(m_folder);
    if (found == m_histories.end())
    {
        return rows;
    }
    for (const Editor::BuildRecord& record : found->second.Records())
    {
        char when[24] = "";
        const time_t seconds = static_cast<time_t>(record.when);
        struct tm local;
        if (localtime_r(&seconds, &local) != nullptr)
        {
            strftime(when, sizeof(when), "%m-%d %H:%M", &local);
        }
        rows.push_back(Editor::FormatRecord(record, when));
    }
    return rows;
}

void View::ShowHistory()
{
    if (!m_history_dirty && m_history_shown_root == m_folder)
    {
        return;
    }
    if (m_histories.find(m_folder) == m_histories.end())
    {
        HistoryOf(m_folder);
    }
    m_history_dirty = false;
    m_history_shown_root = m_folder;
    m_history->Clear();
    for (const std::string& row : HistoryRows())
    {
        m_history->AddItem(row);
    }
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
    Editor::Workspace restored;
    std::vector<std::string> cli_roots;
    if (!session_file.empty())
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
            m_bookmarks.Set(std::move(session.bookmarks));
            if (m_session_dir.empty())
            {
                m_reopen_last = session.reopen;
            }
            SyncReopenItem();
            m_check_on_save = session.check_on_save;
            m_check_box->SetChecked(m_check_on_save);
            if (paths.empty() && (session.reopen || m_restore_always))
            {
                folder = session.folder;
                restored = Editor::Workspace::Parse(session.workspace, PathExists);
                restore = std::move(session.tabs);
                restore_active = session.active;
                m_build_panel->SetVisible(session.panel_open);
                m_panel_height = session.panel_height;
                ApplyPanelHeight();
            }
        }
    }
    for (const std::string& path : paths)
    {
        struct stat status;
        if (stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode))
        {
            folder = path;
            cli_roots.push_back(Editor::NormalizeRoot(path));
        }
        else if (OpenPath(path) && folder.empty())
        {
            folder = Editor::FolderForFile(m_tabs.back()->path, "", PathExists);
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
    m_project_chosen = !folder.empty() || (!m_tabs.empty() && m_tabs.back()->file != nullptr);
    if (folder.empty())
    {
        const char* home = getenv("HOME");
        folder = home != nullptr && home[0] == '/' ? home : "/";
    }
    if (cli_roots.size() > 1)
    {
        for (const std::string& root : cli_roots)
        {
            restored.AddRoot(root);
        }
    }
    if (restored.Multi())
    {
        folder = restored.Roots().front();
    }
    SetFolder(folder);
    if (restored.Multi())
    {
        for (const std::string& root : restored.Roots())
        {
            if (m_workspace.AddRoot(root))
            {
                LoadBreakpointsFrom(root);
            }
        }
        m_workspace.Select(restored.Selected());
        SyncBreakpoints();
        SyncRoots();
    }
    Activate(std::min(restore_active, m_tabs.size() - 1));
    UpdateActiveRoot();
    m_notified_project = ProjectKey();
}

std::string View::FolderPath() const
{
    return m_folder;
}

void View::SetFolder(const std::string& given)
{
    const std::string path = Editor::NormalizeRoot(given);
    m_workspace.Replace(path);
    ActivateRoot(path);
    SyncRoots();
}

void View::ActivateRoot(const std::string& path)
{
    m_folder = path;
    LspRestart(path);
    m_builds.SetFolder(path);
    {
        std::string text;
        SetConfigQuietly(ReadAll(path + "/.code/config", &text) ? Editor::ParseConfig(text)
                                                                : Editor::BuildConfig::Debug);
    }
    LoadBreakpoints();
    SyncBreakpoints();
    LoadWatches();
    ShowRootChip();
}

void View::SyncRoots()
{
    if (m_workspace.Multi())
    {
        std::vector<std::string> open;
        open.reserve(m_tabs.size());
        for (const std::unique_ptr<Tab>& tab : m_tabs)
        {
            open.push_back(tab->path);
        }
        m_tree.SetRoots(m_workspace.Roots(), m_workspace.OtherFiles(open));
        m_folder_label->SetText(std::to_string(m_workspace.Roots().size()) + " folders");
    }
    else
    {
        m_tree.SetRoot(m_folder);
        m_folder_label->SetText(m_folder == "/" ? "/" : BaseName(m_folder));
    }
    m_tree_view->Rebuild();
    SyncTree();
}

void View::ShowRootChip()
{
    const bool multi = m_workspace.Multi();
    m_builds.SetLabel(multi ? BaseName(m_folder) : std::string());
    m_backend_chip->SetText(multi ? BaseName(m_folder) + ": " + m_builds.Plan().Chip()
                                  : m_builds.Plan().Chip());
}

const Editor::Workspace& View::Workspace() const
{
    return m_workspace;
}

void View::UpdateActiveRoot()
{
    if (!m_workspace.Multi() || m_builds.Active() || m_debug->Active())
    {
        return;
    }
    const Tab* tab = Active();
    const std::string root = m_workspace.Active(tab != nullptr ? tab->path : std::string());
    if (!root.empty() && root != m_folder)
    {
        ActivateRoot(root);
    }
}

void View::AddFolder(const std::string& given)
{
    const std::string path = Editor::NormalizeRoot(given);
    if (path.empty())
    {
        return;
    }
    if (!m_project_chosen)
    {
        OpenProject(path);
        return;
    }
    if (HeldElsewhere(path))
    {
        return;
    }
    if (m_workspace.AddRoot(path))
    {
        LoadBreakpointsFrom(path);
        SyncBreakpoints();
    }
    m_workspace.Select(path);
    SyncRoots();
    UpdateActiveRoot();
    Refresh();
    StoreSession();
}

void View::AddFolderDialog()
{
    UI::FileDialogOptions options;
    options.title = "Add Folder to Workspace";
    options.folder = m_folder;
    m_window.ShowFolderDialog(options,
                              [this](const std::string& path)
                              {
                                  if (!path.empty())
                                  {
                                      AddFolder(path);
                                  }
                              });
}

void View::CloseFolder(const std::string& given)
{
    const std::string root = Editor::NormalizeRoot(given);
    if (!m_workspace.HasRoot(root))
    {
        return;
    }
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        const Tab& tab = *m_tabs[index];
        if ((!m_workspace.Multi() || Editor::IsUnder(root, tab.path)) && tab.text.Dirty() &&
            !tab.discard)
        {
            Guard(index, [this, root] { CloseFolder(root); });
            return;
        }
    }
    if (!m_workspace.Multi())
    {
        ClearProject();
        m_project_chosen = false;
        const char* home = getenv("HOME");
        SetFolder(home != nullptr && home[0] == '/' ? home : "/");
        Refresh();
        StoreSession();
        return;
    }
    if (m_folder == root)
    {
        if (m_builds.Active())
        {
            StopBuild();
        }
        m_debug->Stop();
        m_debug->ClearProject();
        SyncDebugButtons();
    }
    const Tab* focused = Active();
    m_code->SetDocument(nullptr);
    std::vector<std::unique_ptr<Tab>> kept;
    size_t active = 0;
    for (std::unique_ptr<Tab>& tab : m_tabs)
    {
        if (Editor::IsUnder(root, tab->path))
        {
            m_lsp.Close(tab->path);
            continue;
        }
        if (tab.get() == focused)
        {
            active = kept.size();
        }
        kept.push_back(std::move(tab));
    }
    m_tabs = std::move(kept);
    const auto outside = [&root](const std::vector<Editor::Bookmark>& all)
    {
        std::vector<Editor::Bookmark> left;
        for (const Editor::Bookmark& mark : all)
        {
            if (!Editor::IsUnder(root, mark.path))
            {
                left.push_back(mark);
            }
        }
        return left;
    };
    m_breakpoints.Set(outside(m_breakpoints.All()));
    m_bookmarks.Set(outside(m_bookmarks.All()));
    m_workspace.RemoveRoot(root);
    if (m_folder == root)
    {
        ActivateRoot(m_workspace.Active(std::string()));
    }
    SyncBreakpoints();
    FillBookmarks();
    SyncRoots();
    if (m_tabs.empty())
    {
        Place(::FeatherOS::CodeApp::NewTab());
    }
    else
    {
        Activate(active);
    }
    Refresh();
    StoreSession();
}

void View::GoUp()
{
    if (m_workspace.Multi())
    {
        return;
    }
    if (m_folder != "/")
    {
        SetFolder(ParentOf(m_folder));
    }
}

void View::SyncTree()
{
    const Tab* tab = Active();
    const std::string path = tab != nullptr ? tab->path : std::string();
    if (!path.empty() && m_tree.Reveal(path))
    {
        m_tree_view->Rebuild();
    }
    m_tree_view->SetOpenPath(path);
}

void View::RefreshTree()
{
    m_tree.Refresh();
    m_tree_view->Rebuild();
    SyncTree();
}

void View::AfterSave()
{
    RefreshTree();
    if (m_saving_for_build)
    {
        return;
    }
    const Tab* saved = Active();
    if (saved != nullptr && !saved->path.empty())
    {
        LspOpen(*saved);
        if (LspServes(*saved))
        {
            m_lsp.Change(saved->path, saved->text.Text());
            m_lsp.Save(saved->path);
        }
    }
    if (m_check_on_save && (saved == nullptr || !LspCovers(saved->path)))
    {
        StartCheck();
    }
    if (m_pane == Pane::Git)
    {
        RefreshGit();
    }
}

TreeView& View::Files()
{
    return *m_tree_view;
}

FileTree& View::Tree()
{
    return m_tree;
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
    Place(std::move(tab), true);
    return true;
}

void View::FollowFile(const std::string& path)
{
    if (m_folder.empty() || path.empty() || m_workspace.Multi())
    {
        return;
    }
    const std::string folder = Editor::FolderForFile(path, m_folder, PathExists);
    if (folder != m_folder)
    {
        SetFolder(folder);
    }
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
            FollowFile(tab->path);
            return;
        }
    }
    const std::string path = tab->path;
    Place(std::move(tab), true);
    FollowFile(path);
}

void View::Place(std::unique_ptr<Tab> tab, bool reuse_untitled)
{
    SaveState();
    if (reuse_untitled)
    {
        for (size_t index = 0; index < m_tabs.size(); ++index)
        {
            const Tab& old = *m_tabs[index];
            if (old.file == nullptr && old.path.empty() && old.text.Size() == 0)
            {
                m_code->SetDocument(nullptr);
                m_tabs[index] = std::move(tab);
                Activate(index);
                return;
            }
        }
    }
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
    if (m_workspace.Multi())
    {
        m_workspace.Select(tab.path);
        UpdateActiveRoot();
        SyncRoots();
    }
    LspOpen(tab);
    m_code->SetDocument(&tab.text);
    m_code->SetLanguage(tab.language);
    m_code->SetSelection(tab.anchor, tab.caret);
    m_scroll->ScrollTo(0, tab.scroll_y);
    ApplyMarks();
    ApplyBookmarkLines();
    RebuildTabs();
    SyncTree();
    UpdateMatches();
    Refresh();
    m_window.SetFocus(m_code);
}

void View::RebuildTabs()
{
    while (m_tab_strip->ChildCount() > 0)
    {
        m_tab_strip->Remove(*m_tab_strip->ChildAt(0));
    }
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        const Tab& tab = *m_tabs[index];
        auto widget = std::make_unique<UI::DocTab>(tab.name, TabTitle(tab), tab.text.Dirty(),
                                                   index == m_active);
        widget->SetOnSelect([this, index] { Activate(index); });
        widget->SetOnClose([this, index] { CloseTab(index); });
        m_tab_strip->Add(std::move(widget));
    }
}

void View::CloseTab(size_t index)
{
    if (index < m_tabs.size())
    {
        Activate(index);
        CloseActive();
    }
}

void View::Edited()
{
    const Tab* tab = Active();
    if (tab != nullptr && LspServes(*tab))
    {
        m_lsp_pending = tab->path;
        m_lsp_edit_ms = NowMs();
        StartBackgroundTimer();
    }
    if (tab != nullptr && !tab->path.empty() && m_marks.count(tab->path) != 0)
    {
        m_marks[tab->path] = m_code->Diagnostics();
        CountMarks();
    }
    if (tab != nullptr && m_active < m_tab_strip->ChildCount() &&
        m_tab_strip->ChildAt(m_active)->Label() != TabTitle(*tab))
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
    const StatusParts parts = StatusPartsOf(*tab, m_code->CaretLine(), m_code->CaretColumn(),
                                            TabWidth, true, time(nullptr));
    m_position->SetText(parts.position);
    m_language->SetText(parts.language);
    m_encoding->SetText(parts.encoding);
    m_line_ending->SetText(parts.line_ending);
    m_indent->SetText(parts.indent);
    m_saved->SetText(parts.saved);
    m_file_label->SetText(TabTitle(*tab));
    m_welcome->SetVisible(!m_project_chosen && m_tabs.size() == 1 && tab->file == nullptr &&
                          tab->text.Size() == 0);
    UpdateCurrent();
    const std::string title =
        WindowTitle(tab, m_project_chosen && m_show_project ? BaseName(ProjectKey()) : "");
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
    if (saved)
    {
        AfterSave();
    }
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
                                if (saved)
                                {
                                    AfterSave();
                                }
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

void View::OpenFolderDialog()
{
    UI::FileDialogOptions options;
    options.title = "Open Folder";
    options.folder = m_folder;
    m_window.ShowFolderDialog(options,
                              [this](const std::string& path)
                              {
                                  if (!path.empty())
                                  {
                                      OpenProject(path);
                                  }
                              });
}

void View::SyncReopenItem()
{
    m_menus.MenuAt(0).At(m_reopen_row).checked = m_reopen_last;
}

void View::OpenProject(const std::string& path)
{
    if (HeldElsewhere(path))
    {
        return;
    }
    for (size_t index = 0; index < m_tabs.size(); ++index)
    {
        if (m_tabs[index]->text.Dirty() && !m_tabs[index]->discard)
        {
            Guard(index, [this, path] { OpenProject(path); });
            return;
        }
    }
    ClearProject();
    m_project_chosen = true;
    SetFolder(path);
    Refresh();
    NotifyProject();
}

void View::ClearProject()
{
    m_debug->Stop();
    m_debug->ClearProject();
    SyncDebugButtons();
    m_code->SetDocument(nullptr);
    for (const std::unique_ptr<Tab>& tab : m_tabs)
    {
        m_lsp.Close(tab->path);
    }
    m_tabs.clear();
    m_breakpoints.Set({});
    SyncBreakpoints();
    m_bookmarks.Set({});
    m_execution_path.clear();
    m_search_list->Clear();
    m_git_changes.clear();
    m_git_list->Clear();
    Place(::FeatherOS::CodeApp::NewTab());
    FillBookmarks();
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
    m_lsp.Close(m_tabs[index]->path);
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
    NotifyProject();
    const std::string target = SessionPath();
    if (target.empty())
    {
        return;
    }
    SaveState();
    Session session;
    session.folder = m_folder;
    if (m_workspace.Multi())
    {
        session.workspace = m_workspace.Serialize();
    }
    session.panel_open = m_build_panel->Visible();
    session.panel_height = m_panel_height;
    session.check_on_save = m_check_on_save;
    session.reopen = m_reopen_last;
    session.bookmarks = m_bookmarks.All();
    session.breakpoints = m_breakpoints.All();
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
    for (size_t slash = target.find('/', 1); slash != std::string::npos;
         slash = target.find('/', slash + 1))
    {
        mkdir(target.substr(0, slash).c_str(), 0755);
    }
    // A rename keeps the old file whole if the process dies in the write.
    const std::string temporary = target + ".tmp";
    if (FILE* file = fopen(temporary.c_str(), "w"))
    {
        const std::string text = SerializeSession(session);
        const bool whole = fwrite(text.data(), 1, text.size(), file) == text.size();
        fclose(file);
        if (!whole || rename(temporary.c_str(), target.c_str()) != 0)
        {
            unlink(temporary.c_str());
        }
    }
}

std::string View::SessionPath() const
{
    if (m_session_dir.empty())
    {
        return m_session_file;
    }
    const std::string key = ProjectKey();
    return key.empty() ? std::string() : ProjectSessionFile(m_session_dir, key);
}

std::string View::ProjectKey() const
{
    if (!m_project_chosen || m_workspace.Roots().empty())
    {
        return {};
    }
    return m_workspace.Roots().front();
}

void View::NotifyProject()
{
    const std::string key = ProjectKey();
    if (key == m_notified_project)
    {
        return;
    }
    m_notified_project = key;
    if (m_project_changed)
    {
        m_project_changed(key);
    }
}

bool View::HeldElsewhere(const std::string& given)
{
    const std::string path = Editor::NormalizeRoot(given);
    if (!m_project_gate || path == ProjectKey() || !m_project_gate(path))
    {
        return false;
    }
    Fail("The folder is already open", BaseName(path) + " is already open in another Code window.");
    return true;
}

void View::SetShowProject(bool show)
{
    if (show != m_show_project)
    {
        m_show_project = show;
        Refresh();
    }
}

void View::SetSessionDir(const std::string& dir)
{
    m_session_dir = dir;
}

void View::SetRestoreAlways(bool restore)
{
    m_restore_always = restore;
}

void View::SetReopenLast(bool reopen)
{
    m_reopen_last = reopen;
    SyncReopenItem();
}

bool View::ReopenLast() const
{
    return m_reopen_last;
}

void View::SetReopenChanged(std::function<void(bool)> handler)
{
    m_reopen_changed = std::move(handler);
}

void View::SetWindowOpener(std::function<bool(const std::string&)> opener)
{
    m_window_opener = std::move(opener);
}

void View::SetProjectGate(std::function<bool(const std::string&)> gate)
{
    m_project_gate = std::move(gate);
}

void View::SetProjectChanged(std::function<void(const std::string&)> handler)
{
    m_project_changed = std::move(handler);
}

bool View::HasUnsaved() const
{
    return AnyDirty();
}

void View::NewWindow(const std::string& folder)
{
    if (!m_window_opener || !m_window_opener(folder))
    {
        Fail("No new window", "This window cannot open another one.");
    }
}

void View::OpenFolderInNewWindowDialog()
{
    UI::FileDialogOptions options;
    options.title = "Open Folder in New Window";
    options.folder = m_folder;
    m_window.ShowFolderDialog(options,
                              [this](const std::string& path)
                              {
                                  if (!path.empty())
                                  {
                                      NewWindow(path);
                                  }
                              });
}

void View::HideBars()
{
    m_find_card->SetVisible(false);
    m_goto_bar->SetVisible(false);
    m_matches.clear();
    m_code->SetMatches({});
    m_code->SetCurrentMatch(SIZE_MAX);
    m_window.SetFocus(m_code);
}

bool View::FindShown() const
{
    return m_find_card->Visible();
}

void View::ToggleBuildPanel()
{
    m_build_panel->SetVisible(!m_build_panel->Visible());
    m_divider->SetVisible(m_build_panel->Visible());
}

int32_t View::PanelHeight() const
{
    if (m_panel_height != 0)
    {
        return m_panel_height;
    }
    return m_build_tab == 3 ? DebugPanelHeight : BuildPanelHeight;
}

UI::Widget& View::Divider()
{
    return *m_divider;
}

UI::PushButton& View::DebugStopButton()
{
    return *m_debug_stop_button;
}

UI::PushButton& View::DebugRestartButton()
{
    return *m_debug_restart_button;
}

void View::SetPanelHeight(int32_t height)
{
    const UI::Rectangle column = m_column->Bounds();
    const int32_t scale = std::max(1, m_divider->Scale());
    const int32_t room = static_cast<int32_t>(static_cast<int64_t>(column.height) * 1000 / scale) -
                         UI::Divider::Thickness;
    m_panel_height = ClampPanelHeight(height, room);
    ApplyPanelHeight();
}

void View::ApplyPanelHeight()
{
    m_build_panel->SetFixedHeight(PanelHeight());
    m_divider->SetVisible(m_build_panel->Visible());
}

bool View::BuildPanelShown() const
{
    return m_build_panel->Visible();
}

Editor::BuildSession& View::Builds()
{
    return m_builds;
}

UI::CodeView& View::Output()
{
    return *m_output;
}

UI::ListView& View::Problems()
{
    return *m_problems;
}

size_t View::MarkedErrors() const
{
    size_t count = m_fileless_errors;
    for (const auto& entry : m_marks)
    {
        for (const Editor::Diagnostic& diagnostic : entry.second)
        {
            count += diagnostic.severity == Editor::Severity::Error ? 1 : 0;
        }
    }
    return count;
}

void View::SetTerminalFactory(TerminalFactory factory)
{
    m_terminal_factory = std::move(factory);
}

Apps::Terminal::Pane* View::Terminal()
{
    return m_terminal.get();
}

View::~View()
{
    DropTerminal();
}

void View::DropTerminal()
{
    if (m_terminal_timer != 0)
    {
        m_window.CancelTimer(m_terminal_timer);
        m_terminal_timer = 0;
    }
    if (m_terminal != nullptr)
    {
        m_terminal_body->Remove(m_terminal->View());
        m_terminal.reset();
    }
}

bool View::ShowTerminal()
{
    if (m_terminal != nullptr)
    {
        return true;
    }
    std::unique_ptr<Apps::Terminal::Pty> pty = m_terminal_factory(m_folder);
    if (pty == nullptr)
    {
        Fail("The terminal was not started", "The shell could not be started");
        return false;
    }
    m_terminal_finished = false;
    m_terminal =
        std::make_unique<Apps::Terminal::Pane>(m_window, std::move(pty),
                                               [this]
                                               {
                                                   m_terminal_finished = true;
                                                   m_window.AddTimer(0,
                                                                     [this]
                                                                     {
                                                                         if (m_terminal_finished)
                                                                         {
                                                                             DropTerminal();
                                                                             ShowBuildTab(0);
                                                                         }
                                                                     });
                                               });
    m_terminal_body->Add(m_terminal->TakeView());
    m_terminal_timer = m_window.AddRepeating(TerminalPollMs,
                                             [this]
                                             {
                                                 if (m_terminal != nullptr)
                                                 {
                                                     m_terminal->Serve();
                                                 }
                                             });
    return true;
}

void View::ShowBuildTab(size_t tab)
{
    if (tab == 1 && !m_terminal_factory)
    {
        return;
    }
    if (tab == 1 && !ShowTerminal())
    {
        m_build_tabs->SetSelected(m_build_tab);
        return;
    }
    m_build_tab = tab;
    m_build_tabs->SetSelected(tab);
    m_build_page->SetVisible(tab == 0);
    m_terminal_body->SetVisible(tab == 1);
    m_problems_scroll->SetVisible(tab == 2);
    m_debug_body->SetVisible(tab == 3);
    ApplyPanelHeight();
    m_build_panel->SetVisible(true);
    if (tab == 1 && m_terminal != nullptr)
    {
        m_window.SetFocus(&m_terminal->View());
    }
}

void View::SaveForBuild()
{
    for (auto& tab : m_tabs)
    {
        std::string error;
        if (tab->file != nullptr && tab->text.Dirty() && !SaveTab(*tab, &error))
        {
            Fail("The file was not saved", error);
        }
    }
    RebuildTabs();
    m_saving_for_build = true;
    AfterSave();
    m_saving_for_build = false;
    Refresh();
}

bool View::StartBuild(bool run, std::vector<std::string> run_prefix)
{
    if (m_builds.Active())
    {
        return false;
    }
    UpdateActiveRoot();
    SaveForBuild();
    m_check.Cancel();
    m_problem_source = ProblemSource::Build;
    m_check_diagnostics.clear();
    m_marks.clear();
    m_fileless_errors = 0;
    m_code->SetDiagnostics({});
    m_problems->Clear();
    m_shown_problems = SIZE_MAX;
    m_shown_output = SIZE_MAX;
    ShowBuildTab(0);
    const bool started = m_builds.Start(run, NowMs(), std::move(run_prefix));
    m_marked_generation = m_builds.Generation();
    if (started && m_poll_timer == 0)
    {
        m_poll_timer = m_window.AddRepeating(PollMs, [this] { PollBuild(); });
    }
    m_follow = 2;
    UpdateBuildPanel();
    CountMarks();
    return started;
}

void View::CleanBuild()
{
    if (m_builds.Active())
    {
        return;
    }
    m_problem_source = ProblemSource::Build;
    m_shown_problems = SIZE_MAX;
    m_shown_output = SIZE_MAX;
    ShowBuildTab(0);
    const bool started = m_builds.Clean(NowMs());
    m_marked_generation = m_builds.Generation();
    if (started && m_builds.Active() && m_poll_timer == 0)
    {
        m_poll_timer = m_window.AddRepeating(PollMs, [this] { PollBuild(); });
    }
    RefreshTree();
    UpdateBuildPanel();
}

void View::StopBuild()
{
    if (!m_builds.Active())
    {
        return;
    }
    m_builds.Stop(NowMs());
    PollBuild();
}

void View::PollBuild()
{
    const bool changed = m_builds.Tick(NowMs());
    const bool active = m_builds.Active();
    bool debug_blocked = false;
    if (!active && m_debug_pending)
    {
        m_debug_pending = false;
        if (m_builds.GetState() == Editor::BuildSession::State::Succeeded)
        {
            LaunchDebug();
        }
        else
        {
            m_builds.Annotate("Debug not started: the build did not succeed",
                              Editor::LineKind::Failed);
            debug_blocked = true;
        }
    }
    if (!active && m_poll_timer != 0)
    {
        m_window.CancelTimer(m_poll_timer);
        m_poll_timer = 0;
    }
    const uint64_t now = NowMs();
    if (!active || now - m_tree_refreshed_ms >= TreeRefreshMs)
    {
        m_tree_refreshed_ms = now;
        RefreshTree();
    }
    if (changed || !active)
    {
        UpdateBuildPanel();
        if (debug_blocked)
        {
            m_state_chip->SetText("Build failed: Debug not started");
        }
    }
    else
    {
        ShowElapsed(NowMs());
    }
    if (!active && m_marked_generation == m_builds.Generation() &&
        m_builds.GetState() != Editor::BuildSession::State::Idle)
    {
        SetMarks();
        m_marked_generation = 0;
    }
    if (m_follow > 0)
    {
        m_output_scroll->ScrollTo(0, 1 << 28);
        --m_follow;
    }
}

void View::ShowElapsed(uint64_t now)
{
    m_elapsed_chip->SetText(m_builds.ElapsedText(now));
    const std::string built = m_builds.BuiltText();
    m_built_chip->SetText(built);
    m_built_chip->SetVisible(!built.empty());
}

void View::ShowOutput(bool follow)
{
    const std::string& text = m_builds.Output();
    if (text.size() != m_shown_output)
    {
        m_shown_output = text.size();
        m_output_doc.Load(text);
        m_output->DocumentChanged();
        if (follow)
        {
            m_follow = 2;
        }
    }
}

void View::UpdateBuildPanel()
{
    ShowOutput(true);
    const uint64_t now = NowMs();
    ShowRootChip();
    ShowHistory();
    m_state_chip->SetText(m_builds.StatusText());
    m_error_chip->SetText(Plural(m_builds.Errors(), "error"));
    m_error_chip->SetVisible(m_builds.Errors() != 0);
    m_warning_chip->SetText(Plural(m_builds.Warnings(), "warning"));
    m_warning_chip->SetVisible(m_builds.Warnings() != 0);
    ShowElapsed(now);
    const bool active = m_builds.Active();
    m_stop_button->SetVisible(active);
    m_build_button->SetEnabled(!active);
    m_run_button->SetEnabled(!active);
    m_debug_button->SetEnabled(!active);
    m_config_box->SetEnabled(!active);
    m_activity_bar->SetVisible(active);
    if (m_builds.ProgressTotal() != 0)
    {
        m_activity_bar->SetIndeterminate(false);
        m_activity_bar->SetValue(static_cast<int32_t>(
            m_builds.ProgressDone() * UI::ProgressBar::Full / m_builds.ProgressTotal()));
    }
    else
    {
        m_activity_bar->SetIndeterminate(true);
    }
    FillProblems();
}

void View::FillProblems()
{
    const auto& found =
        m_problem_source == ProblemSource::Check ? m_check_diagnostics : m_builds.Diagnostics();
    if (found.size() == m_shown_problems)
    {
        return;
    }
    m_shown_problems = found.size();
    m_problem_items = found;
    m_problems->Clear();
    for (const Editor::Diagnostic& diagnostic : found)
    {
        std::string row = diagnostic.file.empty() ? "" : BaseName(diagnostic.file);
        if (diagnostic.line != 0)
        {
            row += ":" + std::to_string(diagnostic.line);
            if (diagnostic.column != 0)
            {
                row += ":" + std::to_string(diagnostic.column);
            }
        }
        row += std::string(row.empty() ? "" : "  ") +
               (diagnostic.severity == Editor::Severity::Error ? "error: " : "warning: ") +
               diagnostic.message;
        m_problems->AddItem(row);
    }
}

void View::SetMarks()
{
    SetMarksFrom(m_builds.Diagnostics());
}

void View::SetMarksFrom(const std::vector<Editor::Diagnostic>& found)
{
    m_marks.clear();
    m_fileless_errors = 0;
    for (const Editor::Diagnostic& diagnostic : found)
    {
        if (diagnostic.file.empty() || diagnostic.line == 0)
        {
            m_fileless_errors += diagnostic.severity == Editor::Severity::Error ? 1 : 0;
        }
        else
        {
            m_marks[diagnostic.file].push_back(diagnostic);
        }
    }
    ApplyMarks();
    CountMarks();
}

void View::ApplyMarks()
{
    const Tab* tab = Active();
    const auto found = tab != nullptr ? m_marks.find(tab->path) : m_marks.end();
    m_code->SetDiagnostics(found != m_marks.end() ? found->second
                                                  : std::vector<Editor::Diagnostic>());
}

void View::CountMarks()
{
    const size_t errors = MarkedErrors();
    m_problem_count->SetText(Plural(errors, "error"));
    m_problem_count->SetTone(errors != 0 ? UI::Tone::Bad : UI::Tone::Muted);
}

void View::OutputCaretMoved()
{
    const size_t row = m_builds.DiagnosticOf(m_output->CaretLine());
    if (row < m_builds.Diagnostics().size())
    {
        JumpTo(m_builds.Diagnostics()[row]);
    }
}

void View::JumpTo(const Editor::Diagnostic& diagnostic)
{
    JumpToLocation(diagnostic.file, diagnostic.line, diagnostic.column);
}

void View::JumpToLocation(const std::string& path, size_t line_number, size_t column)
{
    if (path.empty() || !OpenPath(path))
    {
        return;
    }
    Editor::Document& text = *m_code->GetDocument();
    const size_t line = std::min(line_number == 0 ? 0 : line_number - 1, text.LineCount() - 1);
    size_t offset = text.LineStart(line);
    if (column > 1)
    {
        offset += std::min(column - 1, text.LineEnd(line) - offset);
    }
    m_code->SetSelection(offset, offset);
    m_window.SetFocus(m_code);
}

void View::ShowFind()
{
    m_goto_bar->SetVisible(false);
    m_find_card->SetVisible(true);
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
    m_find_card->SetVisible(false);
    m_goto_bar->SetVisible(true);
    m_goto->SetText("");
    m_window.SetFocus(m_goto);
}

void View::SetFindText(const std::string& needle)
{
    m_find_card->SetVisible(true);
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
    if (!m_find_card->Visible())
    {
        return;
    }
    const std::string& needle = m_find->Text();
    m_matches.clear();
    if (!needle.empty())
    {
        m_matches = Editor::FindAll(m_code->GetDocument()->Text(), needle, Options());
    }
    m_code->SetMatches(m_matches);
    UpdateCurrent();
}

void View::UpdateCurrent()
{
    if (!m_find_card->Visible())
    {
        return;
    }
    if (m_matches.empty())
    {
        m_count->SetText(m_find->Text().empty() ? "" : "No results");
        m_code->SetCurrentMatch(SIZE_MAX);
        return;
    }
    const size_t low = std::min(m_code->Caret(), m_code->Anchor());
    size_t at = 0;
    while (at + 1 < m_matches.size() && m_matches[at].offset < low)
    {
        ++at;
    }
    if (m_matches[at].offset < low)
    {
        at = 0;
    }
    m_count->SetText(std::to_string(at + 1) + " of " + std::to_string(m_matches.size()));
    m_code->SetCurrentMatch(m_matches[at].offset);
}

void View::FindStep(bool forward)
{
    const std::string& needle = m_find->Text();
    if (needle.empty() || !m_find_card->Visible())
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
        m_count->SetText("No results");
        return;
    }
    m_code->SetSelection(match->offset, match->offset + match->length);
    UpdateCurrent();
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

void View::BuildPanes(UI::Box& side)
{
    using Direction = UI::Box::Direction;
    UI::LayoutParams grows;
    grows.stretch = 1;
    UI::LayoutParams centered;
    centered.align = UI::Align::Center;
    UI::LayoutParams centered_grows = centered;
    centered_grows.stretch = 1;
    auto heading = [&](const char* title, UI::Box& into)
    {
        auto row = std::make_unique<UI::Box>(Direction::Row);
        row->SetPadding({Margin * 2, Margin, Margin, Margin});
        row->SetSpacing(Margin);
        auto label = std::make_unique<UI::Label>(title, UI::TypeRole::Body);
        label->SetTone(UI::Tone::Muted);
        label->SetLayout(centered_grows);
        row->Add(std::move(label));
        UI::Box* raw = row.get();
        into.Add(std::move(row));
        return raw;
    };
    auto muted = [&](UI::Label*& slot, UI::Box& into)
    {
        auto label = std::make_unique<UI::Label>("", UI::TypeRole::Body);
        label->SetTone(UI::Tone::Muted);
        slot = label.get();
        auto row = std::make_unique<UI::Box>(Direction::Row);
        row->SetPadding({Margin * 2, 0, Margin, Margin});
        row->Add(std::move(label));
        into.Add(std::move(row));
    };
    auto list_in = [&](UI::ListView*& slot, const char* name, UI::Box& into)
    {
        auto scroll = std::make_unique<UI::ScrollView>();
        scroll->SetLabel(name);
        scroll->SetLayout(grows);
        auto list = std::make_unique<UI::ListView>(m_window);
        list->SetLabel(name);
        slot = list.get();
        scroll->SetContent(std::move(list));
        into.Add(std::move(scroll));
    };

    auto search = std::make_unique<UI::Box>(Direction::Column);
    search->SetLayout(grows);
    search->SetVisible(false);
    heading("SEARCH", *search);
    auto field_row = std::make_unique<UI::Box>(Direction::Row);
    field_row->SetPadding({Margin, 0, Margin, Margin});
    auto field = std::make_unique<UI::TextField>(m_window);
    field->SetLabel("Search in folder");
    field->SetPlaceholder("Search in folder");
    field->SetLayout(grows);
    field->SetOnActivated([this] { SearchProject(m_search_field->Text()); });
    m_search_field = field.get();
    field_row->Add(std::move(field));
    search->Add(std::move(field_row));
    auto options = std::make_unique<UI::Box>(Direction::Row);
    options->SetPadding({Margin * 2, 0, Margin, Margin});
    options->SetSpacing(Margin * 2);
    auto match_case = std::make_unique<UI::CheckBox>("Aa");
    match_case->SetLabel("Match case");
    m_search_case = match_case.get();
    options->Add(std::move(match_case));
    auto whole = std::make_unique<UI::CheckBox>("Whole word");
    m_search_word = whole.get();
    options->Add(std::move(whole));
    search->Add(std::move(options));
    muted(m_search_status, *search);
    auto progress = std::make_unique<UI::ProgressBar>();
    progress->SetIndeterminate(true);
    progress->SetVisible(false);
    m_search_progress = progress.get();
    auto progress_row = std::make_unique<UI::Box>(Direction::Row);
    progress_row->SetPadding({Margin * 2, 0, Margin, Margin});
    progress->SetLayout(grows);
    progress_row->Add(std::move(progress));
    search->Add(std::move(progress_row));
    list_in(m_search_list, "Search results", *search);
    m_search_list->SetOnChanged([this](size_t row) { OpenHit(row); });
    m_search_list->SetOnActivated([this](size_t row) { OpenHit(row); });
    m_pane_boxes[1] = search.get();
    side.Add(std::move(search));

    auto git = std::make_unique<UI::Box>(Direction::Column);
    git->SetLayout(grows);
    git->SetVisible(false);
    UI::Box* git_head = heading("GIT", *git);
    auto refresh = std::make_unique<UI::PushButton>("Refresh", UI::ButtonKind::Quiet);
    refresh->SetTip("Refresh the status");
    refresh->SetOnActivated([this] { RefreshGit(); });
    refresh->SetLayout(centered);
    git_head->Add(std::move(refresh));
    muted(m_git_status, *git);
    list_in(m_git_list, "Changed files", *git);
    auto open_change = [this](size_t row)
    {
        if (row < m_git_changes.size() && m_git_changes[row].chip != 'D')
        {
            OpenPath(m_folder + "/" + m_git_changes[row].path);
        }
    };
    m_git_list->SetOnChanged(open_change);
    m_git_list->SetOnActivated(open_change);
    m_pane_boxes[2] = git.get();
    side.Add(std::move(git));

    auto marks = std::make_unique<UI::Box>(Direction::Column);
    marks->SetLayout(grows);
    marks->SetVisible(false);
    UI::Box* marks_head = heading("BOOKMARKS", *marks);
    auto toggle = std::make_unique<UI::PushButton>("Toggle", UI::ButtonKind::Quiet);
    toggle->SetTip("Toggle a bookmark on this line (Super+F2)");
    toggle->SetOnActivated([this] { ToggleBookmark(); });
    toggle->SetLayout(centered);
    marks_head->Add(std::move(toggle));
    list_in(m_bookmark_list, "Bookmarks", *marks);
    m_bookmark_list->SetOnChanged([this](size_t row) { OpenBookmark(row); });
    m_bookmark_list->SetOnActivated([this](size_t row) { OpenBookmark(row); });
    m_pane_boxes[3] = marks.get();
    side.Add(std::move(marks));
}

void View::ShowPane(Pane pane)
{
    m_pane = pane;
    for (size_t index = 0; index < 4; ++index)
    {
        m_pane_boxes[index]->SetVisible(index == static_cast<size_t>(pane));
        m_activity[index]->SetSelected(index == static_cast<size_t>(pane));
    }
    if (pane == Pane::Git)
    {
        RefreshGit();
    }
    else if (pane == Pane::Bookmarks)
    {
        FillBookmarks();
    }
    else if (pane == Pane::Code)
    {
        m_window.SetFocus(m_tree_view);
    }
}

Pane View::CurrentPane() const
{
    return m_pane;
}

void View::StartBackgroundTimer()
{
    if (m_background_timer == 0)
    {
        m_background_timer = m_window.AddRepeating(PollMs, [this] { PollBackground(); });
    }
}

void View::PollBackground()
{
    const uint64_t now = NowMs();
    if (m_check.Tick(now))
    {
        FinishCheck();
    }
    if (m_git.Tick(now))
    {
        FinishGit();
    }
    LspTick(now);
    if (m_debug_running)
    {
        if (!m_debug->Active())
        {
            m_debug_running = false;
            m_builds.RunEnded(now);
        }
        ShowElapsed(now);
    }
    if (m_search.Active())
    {
        m_search.Step(SearchSliceBytes);
        ShowSearchStatus();
    }
    if (m_background_timer != 0 && !m_check.Running() && !m_git.Running() && !m_search.Active() &&
        !LspBusy() && !m_debug_running)
    {
        m_window.CancelTimer(m_background_timer);
        m_background_timer = 0;
    }
}

bool View::StartCheck()
{
    const Tab* tab = Active();
    if (tab == nullptr || tab->path.empty() || m_builds.Active())
    {
        return false;
    }
    const Editor::CheckPlan plan = m_check_planner(*tab);
    if (plan.argv.empty())
    {
        m_check.Cancel();
        return false;
    }
    m_check_path = tab->path;
    m_check_directory = plan.directory;
    if (!m_check.Start(plan.argv, plan.directory, NowMs(), CheckTimeoutMs))
    {
        m_state_chip->SetText("Check failed: " + m_check.Error());
        return false;
    }
    m_state_chip->SetText("Checking " + tab->name);
    StartBackgroundTimer();
    return true;
}

void View::FinishCheck()
{
    if (m_check.GetState() != Editor::BackgroundCommand::State::Done)
    {
        m_state_chip->SetText("Check failed: " + m_check.Error());
        return;
    }
    m_check_diagnostics.clear();
    for (Editor::Diagnostic& diagnostic : Editor::ParseOutput(m_check.Output(), m_check_directory))
    {
        if (diagnostic.severity != Editor::Severity::Note)
        {
            m_check_diagnostics.push_back(std::move(diagnostic));
        }
    }
    if (m_check_diagnostics.empty() && m_check.ExitStatus() != 0)
    {
        Editor::Diagnostic failure;
        failure.severity = Editor::Severity::Error;
        failure.message = "the check exited with status " + std::to_string(m_check.ExitStatus());
        m_check_diagnostics.push_back(std::move(failure));
    }
    ShowCheckDiagnostics("Checked " + BaseName(m_check_path));
}

void View::ShowCheckDiagnostics(const std::string& label)
{
    m_problem_source = ProblemSource::Check;
    m_shown_problems = SIZE_MAX;
    SetMarksFrom(m_check_diagnostics);
    size_t errors = 0;
    size_t warnings = 0;
    for (const Editor::Diagnostic& diagnostic : m_check_diagnostics)
    {
        (diagnostic.severity == Editor::Severity::Error ? errors : warnings) += 1;
    }
    m_state_chip->SetText(label);
    m_error_chip->SetText(Plural(errors, "error"));
    m_error_chip->SetVisible(errors != 0);
    m_warning_chip->SetText(Plural(warnings, "warning"));
    m_warning_chip->SetVisible(warnings != 0);
    FillProblems();
    if (!m_check_diagnostics.empty() && m_build_panel->Visible() && !m_builds.Active())
    {
        ShowBuildTab(2);
    }
}

bool View::LspServes(const Tab& tab) const
{
    return !tab.path.empty() && !m_folder.empty() &&
           (tab.language == Editor::Language::C || tab.language == Editor::Language::Cpp) &&
           m_lsp.Available();
}

bool View::LspCovers(const std::string& path) const
{
    const Tab* tab = Active();
    return tab != nullptr && tab->path == path && LspServes(*tab) &&
           m_lsp.State() == Lsp::ServiceState::Ready;
}

bool View::LspBusy() const
{
    const Lsp::ServiceState state = m_lsp.State();
    return state == Lsp::ServiceState::Starting || state == Lsp::ServiceState::Ready ||
           state == Lsp::ServiceState::Restarting;
}

void View::LspOpen(const Tab& tab)
{
    if (!LspServes(tab))
    {
        return;
    }
    if (!m_lsp_started)
    {
        m_lsp_started = true;
        m_lsp.Start(m_folder, NowMs());
    }
    m_lsp.Open(tab.path, tab.language == Editor::Language::C ? "c" : "cpp", tab.text.Text());
    StartBackgroundTimer();
}

void View::LspRestart(const std::string& folder)
{
    if (m_lsp_started)
    {
        m_lsp.Stop(NowMs());
        m_lsp_started = false;
    }
    m_lsp_found.clear();
    const std::string prefix = folder + "/";
    for (const std::unique_ptr<Tab>& tab : m_tabs)
    {
        if (tab->path.compare(0, prefix.size(), prefix) == 0)
        {
            LspOpen(*tab);
        }
    }
}

void View::LspTick(uint64_t now)
{
    if (!m_lsp_pending.empty() && now >= m_lsp_edit_ms + LspDebounceMs)
    {
        for (const std::unique_ptr<Tab>& tab : m_tabs)
        {
            if (tab->path == m_lsp_pending)
            {
                m_lsp.Change(tab->path, tab->text.Text());
            }
        }
        m_lsp_pending.clear();
    }
    m_lsp.Tick(now);
    const std::string status = m_lsp.StatusText();
    if (status != m_lsp_status)
    {
        m_lsp_status = status;
        if (!status.empty())
        {
            m_state_chip->SetText(status);
        }
    }
}

void View::OnLspDiagnostics(const std::string& path, const std::vector<Lsp::Diagnostic>& found)
{
    std::vector<Editor::Diagnostic> mapped = Lsp::ToEditorDiagnostics(path, found);
    m_lsp_found[path] = std::move(mapped);
    m_check_diagnostics.clear();
    for (const auto& entry : m_lsp_found)
    {
        m_check_diagnostics.insert(m_check_diagnostics.end(), entry.second.begin(),
                                   entry.second.end());
    }
    ShowCheckDiagnostics("Checked " + BaseName(path) + " (clangd)");
}

bool View::LspPosition(size_t offset, int* line, int* column) const
{
    const Tab* tab = Active();
    if (tab == nullptr || !LspServes(*tab) || m_lsp.State() != Lsp::ServiceState::Ready ||
        offset > tab->text.Size())
    {
        return false;
    }
    const size_t row = tab->text.LineOf(offset);
    *line = static_cast<int>(row) + 1;
    *column = static_cast<int>(offset - tab->text.LineStart(row)) + 1;
    return true;
}

void View::Complete()
{
    int line = 0;
    int column = 0;
    if (!LspPosition(m_code->Caret(), &line, &column))
    {
        return;
    }
    const Tab* tab = Active();
    m_lsp.Change(tab->path, tab->text.Text());
    m_lsp.Cancel(m_lsp_complete);
    m_lsp_complete = m_lsp.Complete(
        tab->path, line, column,
        [this](Lsp::RequestStatus status, const std::vector<Lsp::CompletionItem>& items)
        { FinishComplete(status, items); });
}

void View::FinishComplete(Lsp::RequestStatus status, const std::vector<Lsp::CompletionItem>& items)
{
    m_lsp_complete = 0;
    if (status != Lsp::RequestStatus::Ok || items.empty())
    {
        return;
    }
    const Editor::Document* document = m_code->GetDocument();
    if (document == nullptr)
    {
        return;
    }
    const Editor::Document& text = *document;
    const size_t caret = m_code->Caret();
    const size_t line_start = text.LineStart(text.LineOf(caret));
    const std::string before = text.LineText(text.LineOf(caret)).substr(0, caret - line_start);
    const size_t word = Editor::WordStart(before, before.size());
    const size_t start = line_start + word;
    const std::string typed = before.substr(word);
    UI::MenuModel menu;
    size_t shown = 0;
    for (const Lsp::CompletionItem& item : items)
    {
        if (shown == MaxCompletions)
        {
            break;
        }
        const std::string insert = item.insert_text.empty() ? item.label : item.insert_text;
        if (insert.compare(0, typed.size(), typed) != 0)
        {
            continue;
        }
        ++shown;
        UI::MenuItem& row = menu.AddItem(item.label,
                                         [this, start, insert]
                                         {
                                             m_code->SetSelection(start, m_code->Caret());
                                             m_code->ReplaceSelection(insert);
                                         });
        row.shortcut = item.detail.substr(0, CompletionDetailBytes);
    }
    if (shown != 0)
    {
        m_window.OpenMenuAt(std::move(menu), m_code->CaretRootPoint());
    }
}

void View::HoverWord(size_t offset)
{
    m_lsp.Cancel(m_lsp_hover);
    m_lsp_hover = 0;
    int line = 0;
    int column = 0;
    if (!LspPosition(offset, &line, &column))
    {
        return;
    }
    m_lsp_hover = m_lsp.Hover(Active()->path, line, column,
                              [this](Lsp::RequestStatus status, const std::string& text)
                              {
                                  m_lsp_hover = 0;
                                  if (status == Lsp::RequestStatus::Ok && !text.empty())
                                  {
                                      m_code->SetTip(text.substr(0, HoverTipBytes));
                                      m_window.RestartTooltip();
                                  }
                              });
}

void View::FindDefinition(size_t offset)
{
    int line = 0;
    int column = 0;
    if (!LspPosition(offset, &line, &column))
    {
        return;
    }
    m_lsp.Cancel(m_lsp_definition);
    m_lsp_definition =
        m_lsp.Definition(Active()->path, line, column,
                         [this](Lsp::RequestStatus status, const std::vector<Lsp::Location>& found)
                         { ShowDefinition(status, found); });
}

void View::ShowDefinition(Lsp::RequestStatus status, const std::vector<Lsp::Location>& found)
{
    m_lsp_definition = 0;
    if (status == Lsp::RequestStatus::Ok && !found.empty())
    {
        JumpToLocation(found.front().path, static_cast<size_t>(found.front().line),
                       static_cast<size_t>(found.front().column));
    }
}

bool View::CheckActive() const
{
    return m_check.Running();
}

bool View::CheckOnSave() const
{
    return m_check_on_save;
}

void View::SetCheckOnSave(bool on)
{
    m_check_on_save = on;
    m_check_box->SetChecked(on);
    if (!on)
    {
        m_check.Cancel();
    }
}

const std::vector<Editor::Diagnostic>& View::CheckDiagnostics() const
{
    return m_check_diagnostics;
}

void View::SetCheckPlanner(std::function<Editor::CheckPlan(const Tab&)> planner)
{
    m_check_planner = std::move(planner);
}

void View::SearchProject(const std::string& needle)
{
    if (m_search_field->Text() != needle)
    {
        m_search_field->SetText(needle);
    }
    Editor::SearchOptions options;
    options.match_case = m_search_case->Checked();
    options.whole_word = m_search_word->Checked();
    m_search_list->Clear();
    m_search.Start(m_folder, needle, options);
    ShowSearchStatus();
    if (m_search.Active())
    {
        StartBackgroundTimer();
    }
}

void View::ShowSearchStatus()
{
    const auto& hits = m_search.Hits();
    for (size_t row = m_search_list->ItemCount(); row < hits.size(); ++row)
    {
        const Editor::SearchHit& hit = hits[row];
        m_search_list->AddItem(Relative(m_folder, hit.path) + ":" + std::to_string(hit.line) +
                               "  " + hit.text);
    }
    const bool active = m_search.Active();
    m_search_progress->SetVisible(active);
    std::string text;
    if (m_search.Needle().empty())
    {
        text = "";
    }
    else if (active)
    {
        text = "Searching... " + std::to_string(m_search.FilesScanned()) + " files, " +
               Plural(hits.size(), "result");
    }
    else if (hits.empty())
    {
        text = "No results";
    }
    else
    {
        text = Plural(hits.size(), "result") + (m_search.Truncated() ? " (first ones)" : "") +
               " in " + Plural(m_search.FilesScanned(), "file") + " scanned";
    }
    m_search_status->SetText(text);
}

bool View::SearchActive() const
{
    return m_search.Active();
}

const std::vector<Editor::SearchHit>& View::SearchHits() const
{
    return m_search.Hits();
}

UI::ListView& View::SearchResults()
{
    return *m_search_list;
}

UI::TextField& View::SearchField()
{
    return *m_search_field;
}

void View::OpenHit(size_t row)
{
    if (row >= m_search.Hits().size())
    {
        return;
    }
    const Editor::SearchHit hit = m_search.Hits()[row];
    JumpToLocation(hit.path, hit.line, hit.column);
    const Tab* tab = Active();
    if (tab != nullptr && tab->path == hit.path)
    {
        const size_t begin = m_code->Caret();
        const size_t end = std::min(begin + m_search.Needle().size(), tab->text.Size());
        m_code->SetSelection(begin, end);
    }
}

Editor::Bookmarks& View::Marks()
{
    return m_bookmarks;
}

void View::ToggleBookmark()
{
    const Tab* tab = Active();
    if (tab == nullptr || tab->path.empty())
    {
        return;
    }
    m_bookmarks.Toggle(tab->path, m_code->CaretLine());
    ApplyBookmarkLines();
    FillBookmarks();
    StoreSession();
}

Editor::Bookmarks& View::Breakpoints()
{
    return m_breakpoints;
}

void View::ToggleBreakpoint(size_t line)
{
    const Tab* tab = Active();
    if (tab == nullptr || tab->path.empty())
    {
        return;
    }
    m_breakpoints.Toggle(tab->path, line);
    ApplyBookmarkLines();
    SyncBreakpoints();
    SaveBreakpoints();
    StoreSession();
}

void View::ToggleCaretBreakpoint()
{
    ToggleBreakpoint(m_code->CaretLine());
}

void View::SyncBreakpoints()
{
    m_workspace.SetBreakpoints(m_breakpoints.All());
    std::vector<Editor::DebugLocation> locations;
    for (const Editor::Bookmark& mark : ActiveBreakpoints())
    {
        locations.push_back({mark.path, mark.line});
    }
    m_debug->SetBreakpoints(std::move(locations));
}

std::vector<Editor::Bookmark> View::ActiveBreakpoints() const
{
    return m_workspace.Multi() ? m_workspace.BreakpointsOf(m_folder) : m_breakpoints.All();
}

void View::LoadBreakpoints()
{
    LoadBreakpointsFrom(m_folder);
}

void View::LoadBreakpointsFrom(const std::string& root)
{
    if (root.empty())
    {
        return;
    }
    std::string text;
    if (!ReadAll(root + "/.code/breakpoints", &text))
    {
        return;
    }
    std::vector<Editor::Bookmark> all = m_breakpoints.All();
    for (const Editor::Bookmark& mark : ParseBreakpoints(text, root))
    {
        if (std::find(all.begin(), all.end(), mark) == all.end())
        {
            all.push_back(mark);
        }
    }
    m_breakpoints.Set(std::move(all));
    ApplyBookmarkLines();
    SyncBreakpoints();
}

void View::LoadWatches()
{
    std::string text;
    const bool found = !m_folder.empty() && ReadAll(m_folder + "/.code/watches", &text);
    m_debug->SetWatches(found ? ParseWatches(text) : std::vector<std::string>());
}

void View::SaveWatches(const std::vector<std::string>& watches) const
{
    if (m_folder.empty())
    {
        return;
    }
    const std::string directory = m_folder + "/.code";
    mkdir(directory.c_str(), 0755);
    if (FILE* file = fopen((directory + "/watches").c_str(), "w"))
    {
        const std::string text = SerializeWatches(watches);
        fwrite(text.data(), 1, text.size(), file);
        fclose(file);
    }
}

void View::ShowValueTip(const std::string& word)
{
    std::string tip;
    Editor::DebugValue value;
    if (!word.empty() && m_debug->Session().GetState() == Editor::DebugSession::State::Stopped &&
        m_debug->Session().Inspect(word, &value) && value.ok)
    {
        tip = word + " = " + value.value;
        if (!value.type.empty())
        {
            tip += "  (" + value.type + ")";
        }
    }
    m_code->SetTip(tip);
    if (tip.empty() && !word.empty())
    {
        HoverWord(m_code->WordOffset());
    }
}

bool View::GoToDefinition(const std::string& word)
{
    std::string file;
    size_t line = 0;
    if (!m_debug->Session().Definition(word, &file, &line))
    {
        int lsp_line = 0;
        int lsp_column = 0;
        if (LspPosition(m_code->WordOffset(), &lsp_line, &lsp_column))
        {
            FindDefinition(m_code->WordOffset());
            return true;
        }
        return false;
    }
    const std::string path = ResolveSource(file);
    if (path.empty() || !PathExists(path))
    {
        return false;
    }
    JumpToLocation(path, line + 1, 1);
    return true;
}

void View::SaveBreakpoints() const
{
    if (m_folder.empty())
    {
        return;
    }
    const auto write = [](const std::string& root, const std::vector<Editor::Bookmark>& marks)
    {
        const std::string directory = root + "/.code";
        mkdir(directory.c_str(), 0755);
        if (FILE* file = fopen((directory + "/breakpoints").c_str(), "w"))
        {
            const std::string text = SerializeBreakpoints(marks, root);
            fwrite(text.data(), 1, text.size(), file);
            fclose(file);
        }
    };
    if (!m_workspace.Multi())
    {
        write(m_folder, m_breakpoints.All());
        return;
    }
    for (const std::string& root : m_workspace.Roots())
    {
        const std::vector<Editor::Bookmark> marks = m_workspace.BreakpointsOf(root);
        if (!marks.empty() || PathExists(root + "/.code/breakpoints"))
        {
            write(root, marks);
        }
    }
}

Editor::BuildConfig View::Config() const
{
    return m_builds.Config();
}

void View::SetConfigQuietly(Editor::BuildConfig config)
{
    m_builds.SetConfig(config);
    m_config_hint.clear();
    m_config_box->SetSelected(config == Editor::BuildConfig::Release ? 1 : 0);
    m_config_label->SetText(m_builds.Plan().ConfigLabel());
    ShowRootChip();
}

void View::SetConfig(Editor::BuildConfig config)
{
    if (m_builds.Active())
    {
        m_config_box->SetSelected(m_builds.Config() == Editor::BuildConfig::Release ? 1 : 0);
        return;
    }
    SetConfigQuietly(config);
    if (!m_folder.empty())
    {
        const std::string directory = m_folder + "/.code";
        mkdir(directory.c_str(), 0755);
        if (FILE* file = fopen((directory + "/config").c_str(), "w"))
        {
            const std::string text = std::string(Editor::ConfigName(config)) + "\n";
            fwrite(text.data(), 1, text.size(), file);
            fclose(file);
        }
        else
        {
            m_config_label->SetText(std::string(Editor::ConfigName(config)) +
                                    " (not saved: cannot write .code/config)");
        }
    }
}

UI::ComboBox& View::ConfigBox()
{
    return *m_config_box;
}

UI::Label& View::ConfigLabel()
{
    return *m_config_label;
}

void View::SetDebugBackend(DebugPanel::BackendFactory factory)
{
    m_debug->SetBackendFactory(std::move(factory));
}

DebugPanel& View::Debugger()
{
    return *m_debug;
}

std::string View::ResolveSource(const std::string& file) const
{
    if (file.empty() || (file[0] == '/' && PathExists(file)))
    {
        return file;
    }
    std::string tail = file;
    while (tail.compare(0, 2, "./") == 0 || tail.compare(0, 3, "../") == 0)
    {
        tail.erase(0, tail.find('/') + 1);
    }
    if (!m_folder.empty() && PathExists(m_folder + "/" + tail))
    {
        return m_folder + "/" + tail;
    }
    const std::string suffix = "/" + tail;
    auto ends = [&](const std::string& path)
    {
        return path.size() > suffix.size() &&
               path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    for (const auto& tab : m_tabs)
    {
        if (ends(tab->path))
        {
            return tab->path;
        }
    }
    for (const Editor::Bookmark& mark : m_breakpoints.All())
    {
        if (ends(mark.path))
        {
            return mark.path;
        }
    }
    return file;
}

void View::ShowExecution(const std::string& file, size_t line)
{
    m_execution_path = ResolveSource(file);
    m_execution_line = line;
    if (!m_execution_path.empty() && PathExists(m_execution_path))
    {
        JumpToLocation(m_execution_path, line + 1, 0);
    }
    ApplyBookmarkLines();
}

void View::ClearExecution()
{
    m_execution_path.clear();
    ApplyBookmarkLines();
}

bool View::StartDebug()
{
    if (m_debug->Session().GetState() == Editor::DebugSession::State::Stopped)
    {
        return m_debug->Continue();
    }
    if (m_builds.Active() || m_debug->Active())
    {
        return false;
    }
    std::string hint;
    if (m_builds.Config() != Editor::BuildConfig::Debug)
    {
        SetConfig(Editor::BuildConfig::Debug);
        hint = "Debug uses the Debug configuration (Release was selected)";
        m_config_label->SetText("Debug - " + hint);
    }
    m_debug_hint = hint;
    m_debug_pending = true;
    if (!StartBuild(false))
    {
        m_debug_pending = false;
        return false;
    }
    return true;
}

void View::LaunchDebug()
{
    const Editor::RunTarget target = m_builds.Target();
    std::string error;
    std::string note = std::string(Editor::ConfigName(m_builds.Config())) + " configuration";
    if (!m_builds.Plan().build_name.empty())
    {
        note += " (" + m_builds.Plan().build_name + "/)";
    }
    if (target.argv.empty())
    {
        error = target.error;
    }
    else
    {
        note += ", target " + target.argv[0];
        if (!PathExists(target.argv[0]))
        {
            error = "the target " + target.argv[0] + " does not exist after the build";
        }
        else if (m_debug->Begin(target.argv, m_folder, &error))
        {
            m_debug->SetLaunchNote(note);
            m_builds.RunStarted(NowMs());
            m_debug_running = true;
            ShowElapsed(NowMs());
            StartBackgroundTimer();
            m_debug->Session().Note("Debug: " + note + "\n" +
                                    (m_debug_hint.empty() ? "" : m_debug_hint + "\n"));
            return;
        }
    }
    ShowBuildTab(0);
    error = error.empty() ? "Cannot debug" : "Cannot debug: " + error;
    m_output_doc.Load(m_builds.Output() + "\n" + error + "\n");
    m_output->DocumentChanged();
    m_state_chip->SetText(error);
}

void View::DebugStop()
{
    m_debug->Stop();
    SyncDebugButtons();
}

void View::DebugRestart()
{
    std::string error;
    m_debug->Restart(&error);
    SyncDebugButtons();
}

void View::SyncDebugButtons()
{
    m_debug_stop_button->SetEnabled(m_debug->Active());
    m_debug_restart_button->SetEnabled(m_debug->Active() && m_debug->CanRestart());
}

void View::DebugStepOver()
{
    m_debug->StepOver();
}

void View::DebugStepInto()
{
    m_debug->StepInto();
}

void View::DebugFinish()
{
    m_debug->Finish();
}

void View::DebugRunToCursor()
{
    const Tab* tab = Active();
    if (tab != nullptr && !tab->path.empty())
    {
        m_debug->RunToCursor(tab->path, m_code->CaretLine());
    }
}

bool View::StartDebugInTerminal()
{
    if (m_builds.Active())
    {
        return false;
    }
    std::string script = SessionPath();
    if (m_session_dir.empty() && !script.empty())
    {
        script.erase(script.rfind('/') + 1);
        script += "debug.fdb";
    }
    else if (!script.empty())
    {
        script += ".fdb";
    }
    if (script.empty() || script.rfind('/') == std::string::npos)
    {
        script = "/tmp/code-debug.fdb";
    }
    StoreSession();
    if (FILE* file = fopen(script.c_str(), "w"))
    {
        const std::string text = DebugScript(ActiveBreakpoints());
        fwrite(text.data(), 1, text.size(), file);
        fclose(file);
    }
    return StartBuild(true, {"/system/terminal", "--cwd", m_folder, "--run", "fdb", "-x", script});
}

void View::ApplyBookmarkLines()
{
    const Tab* tab = Active();
    std::vector<size_t> lines =
        tab != nullptr ? m_breakpoints.LinesIn(tab->path) : std::vector<size_t>();
    std::vector<size_t> pending;
    if (tab != nullptr && m_debug != nullptr)
    {
        for (const Editor::DebugLocation& where : m_debug->Session().Pending())
        {
            if (where.file == tab->path)
            {
                pending.push_back(where.line);
                lines.push_back(where.line);
            }
        }
    }
    std::sort(lines.begin(), lines.end());
    lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
    std::sort(pending.begin(), pending.end());
    m_code->SetBreakpointLines(std::move(lines));
    m_code->SetPendingBreakpointLines(std::move(pending));
    m_code->SetBookmarkLines(tab != nullptr ? m_bookmarks.LinesIn(tab->path)
                                            : std::vector<size_t>());
    m_code->SetExecutionLine(tab != nullptr && !m_execution_path.empty() &&
                                     tab->path == m_execution_path
                                 ? std::optional<size_t>(m_execution_line)
                                 : std::nullopt);
}

void View::FillBookmarks()
{
    m_bookmark_list->Clear();
    std::map<std::string, std::string> texts;
    for (const Editor::Bookmark& mark : m_bookmarks.All())
    {
        std::string row = Relative(m_folder, mark.path) + ":" + std::to_string(mark.line + 1);
        for (const auto& tab : m_tabs)
        {
            if (tab->path != mark.path || mark.line >= tab->text.LineCount())
            {
                continue;
            }
            const std::string& all = texts.try_emplace(mark.path, tab->text.Text()).first->second;
            const size_t begin = tab->text.LineStart(mark.line);
            std::string line = all.substr(begin, tab->text.LineEnd(mark.line) - begin);
            const size_t first = line.find_first_not_of(" \t");
            row += "  " + (first == std::string::npos ? std::string() : line.substr(first, 120));
        }
        m_bookmark_list->AddItem(row);
    }
}

UI::ListView& View::BookmarkList()
{
    return *m_bookmark_list;
}

void View::OpenBookmark(size_t row)
{
    if (row < m_bookmarks.All().size())
    {
        const Editor::Bookmark mark = m_bookmarks.All()[row];
        JumpToLocation(mark.path, mark.line + 1, 1);
    }
}

void View::RefreshGit()
{
    if (!m_git.Start(m_git_command, m_folder, NowMs(), GitTimeoutMs))
    {
        m_git_changes.clear();
        m_git_list->Clear();
        m_git_status->SetText("git: " + m_git.Error());
        return;
    }
    m_git_status->SetText("Reading status...");
    StartBackgroundTimer();
}

void View::FinishGit()
{
    m_git_changes.clear();
    m_git_list->Clear();
    if (m_git.GetState() != Editor::BackgroundCommand::State::Done)
    {
        m_git_status->SetText("git: " + m_git.Error());
        return;
    }
    if (m_git.ExitStatus() != 0)
    {
        m_git_status->SetText("Not a git repository");
        return;
    }
    m_git_changes = Editor::ParseGitStatus(m_git.Output());
    for (const Editor::GitChange& change : m_git_changes)
    {
        m_git_list->AddItem(std::string(1, change.chip) + "  " + change.path);
    }
    m_git_status->SetText(m_git_changes.empty() ? "No changes"
                                                : Plural(m_git_changes.size(), "change"));
}

bool View::GitBusy() const
{
    return m_git.Running();
}

const std::vector<Editor::GitChange>& View::GitChanges() const
{
    return m_git_changes;
}

UI::ListView& View::GitList()
{
    return *m_git_list;
}

void View::SetGitCommand(std::vector<std::string> argv)
{
    m_git_command = std::move(argv);
}

} // namespace FeatherOS::CodeApp

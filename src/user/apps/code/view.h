#ifndef FEATHEROS_USER_APPS_CODE_VIEW_H
#define FEATHEROS_USER_APPS_CODE_VIEW_H

#include "debug_panel.h"
#include "model.h"
#include "tree.h"
#include "tree_view.h"
#include "user/apps/terminal/pane.h"
#include "user/editor/background_command.h"
#include "user/editor/bookmarks.h"
#include "user/editor/build_history.h"
#include "user/editor/build_session.h"
#include "user/editor/checker.h"
#include "user/editor/git_status.h"
#include "user/lsp/clangd_service.h"
#include "user/editor/project_search.h"
#include "user/editor/search.h"
#include "user/editor/workspace.h"
#include "user/ui/controls/activity_button.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/code_view.h"
#include "user/ui/controls/combo_box.h"
#include "user/ui/controls/doc_tab.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/panel.h"
#include "user/ui/controls/progress.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/tabs.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::CodeApp
{

constexpr UI::Size WindowSize{1040, 680};

// The side panels the activity bar switches between.
enum class Pane
{
    Code,
    Search,
    Git,
    Bookmarks,
};

// The window of the code editor (design d3-editor, E1b): a title strip, an activity bar, the
// project tree, the tabs over a CodeView with a find overlay, a slot for the build panel and a
// status bar. Whatever would lose a changed document asks Save, Don't Save or Cancel.
class View
{
public:
    View(UI::Window& window, std::function<void()> finish,
         std::function<void(const std::string&)> set_title);
    ~View();
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // `paths` open as tabs; without any, the last session comes back.
    void Start(const std::vector<std::string>& paths, const std::string& session_file);
    void RequestClose();
    bool OnQuitRequested();
    void Adopt(std::unique_ptr<UI::Document> document);
    bool OpenPath(const std::string& path);
    const UI::MenuBarModel& Menus() const;
    // The Window menu: one row per window of the process, `current` checked; choosing a row calls
    // `raise` with its index.
    struct WindowRow
    {
        std::string name;
        bool current;
    };
    void SetWindowList(const std::vector<WindowRow>& rows,
                       const std::function<void(size_t)>& raise);
    // Adds a finished build to the active root's history, which is saved beside the session files.
    void RecordBuild(const Editor::BuildReport& report);
    // The rows of the build history shown for the active root, newest first.
    std::vector<std::string> HistoryRows() const;

    // Several windows of one process (design d3-editor, multi-window). Each View is one project:
    // its state is kept in `dir`, one file per project, so that windows never share a file.
    void SetSessionDir(const std::string& dir);
    // Restores the project's tabs from its file whatever the "reopen" preference says.
    void SetRestoreAlways(bool restore);
    // The "Reopen Last Project on Launch" preference is the process's: the owner sets it before
    // Start and hears every change.
    void SetReopenLast(bool reopen);
    bool ReopenLast() const;
    void SetReopenChanged(std::function<void(bool)> handler);
    // Opens a window of the same process on `folder` (empty: no project); false when none can be
    // opened. Without it the two New Window items do nothing.
    void SetWindowOpener(std::function<bool(const std::string&)> opener);
    // True when another window holds the project; the project is then not opened here.
    void SetProjectGate(std::function<bool(const std::string&)> gate);
    // The project (first root) of this window changed; empty before one is chosen.
    void SetProjectChanged(std::function<void(const std::string&)> handler);
    std::string ProjectKey() const;
    // The window title names the project only where there are several windows to tell apart.
    void SetShowProject(bool show);
    bool HasUnsaved() const;

    size_t TabCount() const;
    size_t ActiveTab() const;
    Tab* Active() const;
    UI::CodeView& Code();
    void ShowFind();
    void FindStep(bool forward);
    void SetFindText(const std::string& needle);
    void ReplaceAllWith(const std::string& needle, const std::string& replacement);
    bool FindShown() const;
    void HideBars();
    void ToggleBuildPanel();
    void OpenDocumentation();
    bool BuildPanelShown() const;
    // Saves the changed files, then builds, and with `run` runs the project's target after it.
    bool StartBuild(bool run, std::vector<std::string> run_prefix = {});
    void StopBuild();
    void CleanBuild();
    Editor::BuildSession& Builds();
    UI::CodeView& Output();
    UI::ListView& Problems();
    // 0 Build, 2 Problems.
    void ShowBuildTab(size_t tab);
    void JumpTo(const Editor::Diagnostic& diagnostic);
    // Errors still marked, after the edits since the build.
    size_t MarkedErrors() const;
    TreeView& Files();
    FileTree& Tree();
    void SaveActive(const std::function<void()>& proceed = {});
    void NewTab();
    void CloseActive();
    void CloseTab(size_t index);
    std::string FolderPath() const;
    void SetFolder(const std::string& path);
    // Opens another project: closes every tab (asking about unsaved ones), clears its
    // breakpoints and bookmarks, then shows the folder.
    void OpenProject(const std::string& path);
    // Multi-folder workspace. The active root is FolderPath(): the root of the focused tab's file,
    // else the selected root of the tree.
    void AddFolder(const std::string& path);
    void AddFolderDialog();
    // Closes the root's tabs (asking about unsaved ones) and forgets its breakpoints, bookmarks and
    // watches. The last root closes the project.
    void CloseFolder(const std::string& path);
    const Editor::Workspace& Workspace() const;
    void UpdateActiveRoot();
    void StoreSession();

    void ShowPane(Pane pane);
    Pane CurrentPane() const;

    // Check on save (E4): a syntax-only compile of the saved file, in the background.
    bool StartCheck();
    bool CheckActive() const;
    bool CheckOnSave() const;
    void SetCheckOnSave(bool on);
    const std::vector<Editor::Diagnostic>& CheckDiagnostics() const;
    // Replaces how a tab becomes a command; for tests.
    void SetCheckPlanner(std::function<Editor::CheckPlan(const Tab&)> planner);
    // Polls the check, the git status and the project search once; the window timer calls it.
    void PollBackground();

    // Project search (E5): runs in slices from the window timer.
    void SearchProject(const std::string& needle);
    bool SearchActive() const;
    const std::vector<Editor::SearchHit>& SearchHits() const;
    UI::ListView& SearchResults();
    UI::TextField& SearchField();
    void OpenHit(size_t row);

    Editor::Bookmarks& Marks();
    // Toggles a bookmark on the caret's line of a file with a path.
    void ToggleBookmark();
    // The gutter's click: a breakpoint on the 0-based line of a file with a path.
    void ToggleBreakpoint(size_t line);
    Editor::Bookmarks& Breakpoints();
    // Builds, then runs the run target under the debugger in the Debug tab, stopping at the
    // breakpoints; while the program is stopped it continues instead.
    bool StartDebug();
    // The same under fdb in a Terminal window, stopping at main and at the breakpoints.
    bool StartDebugInTerminal();
    void DebugStop();
    void DebugRestart();
    int32_t PanelHeight() const;
    UI::Widget& Divider();
    UI::PushButton& DebugStopButton();
    UI::PushButton& DebugRestartButton();
    // Design pixels; clamped so the editor keeps its minimum.
    void SetPanelHeight(int32_t height);
    void DebugStepOver();
    void DebugStepInto();
    void DebugFinish();
    void DebugRunToCursor();
    void ToggleCaretBreakpoint();
    void SetDebugBackend(DebugPanel::BackendFactory factory);
    // Makes the pseudo-terminal and its shell in `folder` (empty: the home folder) for the
    // Terminal tab; without it the tab stays disabled.
    using TerminalFactory =
        std::function<std::unique_ptr<Apps::Terminal::Pty>(const std::string& folder)>;
    void SetTerminalFactory(TerminalFactory factory);
    // Null until the Terminal tab was first shown.
    Apps::Terminal::Pane* Terminal();
    DebugPanel& Debugger();
    // The path of a file the debug information names, as the editor can open it.
    std::string ResolveSource(const std::string& file) const;
    // The project's breakpoint file, `.code/breakpoints`.
    void LoadBreakpoints();
    void SaveBreakpoints() const;
    void LoadWatches();
    void SaveWatches(const std::vector<std::string>& watches) const;
    void ShowValueTip(const std::string& word);
    bool GoToDefinition(const std::string& word);
    // The Debug / Release choice of the project, stored in `.code/config`.
    Editor::BuildConfig Config() const;
    void SetConfig(Editor::BuildConfig config);
    void SetConfigQuietly(Editor::BuildConfig config);
    UI::ComboBox& ConfigBox();
    UI::Label& ConfigLabel();
    UI::ListView& BookmarkList();
    void OpenBookmark(size_t row);

    void RefreshGit();
    bool GitBusy() const;
    const std::vector<Editor::GitChange>& GitChanges() const;
    UI::ListView& GitList();
    // Replaces `git status --porcelain=v1`; for tests.
    void SetGitCommand(std::vector<std::string> argv);

private:
    void BuildPanes(UI::Box& side);
    void StartBackgroundTimer();
    void FinishCheck();
    void ShowCheckDiagnostics(const std::string& label);
    bool LspServes(const Tab& tab) const;
    bool LspCovers(const std::string& path) const;
    bool LspBusy() const;
    void LspOpen(const Tab& tab);
    void LspTick(uint64_t now);
    void LspRestart(const std::string& folder);
    void OnLspDiagnostics(const std::string& path, const std::vector<Lsp::Diagnostic>& found);
    void Complete();
    void FinishComplete(Lsp::RequestStatus status, const std::vector<Lsp::CompletionItem>& items);
    void HoverWord(size_t offset);
    void FindDefinition(size_t offset);
    void ShowDefinition(Lsp::RequestStatus status, const std::vector<Lsp::Location>& found);
    bool LspPosition(size_t offset, int* line, int* column) const;
    void FinishGit();
    void ShowSearchStatus();
    void FillBookmarks();
    void ApplyBookmarkLines();
    void LaunchDebug();
    void SyncDebugButtons();
    void ApplyPanelHeight();
    void SyncBreakpoints();
    void ShowExecution(const std::string& file, size_t line);
    void ClearExecution();
    void JumpToLocation(const std::string& path, size_t line, size_t column);
    void Build();
    void BuildMenus();
    void PollBuild();
    void UpdateBuildPanel();
    std::string HistoryFile(const std::string& root) const;
    Editor::BuildHistory& HistoryOf(const std::string& root);
    void ShowHistory();
    void FillProblems();
    void SetMarks();
    void SetMarksFrom(const std::vector<Editor::Diagnostic>& found);
    void ApplyMarks();
    void CountMarks();
    void OutputCaretMoved();
    void SaveForBuild();
    void ShowOutput(bool follow);
    void ShowElapsed(uint64_t now);
    // An opened file takes the place of an empty untitled tab.
    void Place(std::unique_ptr<Tab> tab, bool reuse_untitled = false);
    void Activate(size_t index);
    void SaveState();
    void RebuildTabs();
    void Refresh();
    void Edited();
    void Fail(const char* title, const std::string& sentence);
    void Guard(size_t index, const std::function<void()>& proceed);
    void ChooseName(const std::function<void()>& proceed);
    void OpenDialog();
    void OpenFolderDialog();
    void OpenFolderInNewWindowDialog();
    void NewWindow(const std::string& folder);
    std::string SessionPath() const;
    void NotifyProject();
    bool HeldElsewhere(const std::string& path);
    void ClearProject();
    void SyncReopenItem();
    void FollowFile(const std::string& path);
    void ActivateRoot(const std::string& root);
    void SyncRoots();
    void ShowRootChip();
    void LoadBreakpointsFrom(const std::string& root);
    std::vector<Editor::Bookmark> ActiveBreakpoints() const;
    void Remove(size_t index);
    void CloseAll();
    bool AnyDirty() const;
    void ShowGoTo();
    void UpdateMatches();
    void UpdateCurrent();
    void SyncTree();
    void AfterSave();
    void RefreshTree();
    void GoUp();
    void ReplaceOne();
    void ReplaceEverything();
    Editor::SearchOptions Options() const;
    void Send(uint16_t code, uint8_t modifiers);
    UI::Window& m_window;
    std::function<void()> m_finish;
    std::function<void(const std::string&)> m_set_title;
    UI::MenuBarModel m_menus;
    std::vector<std::unique_ptr<Tab>> m_tabs;
    size_t m_active = 0;
    std::string m_session_file;
    std::string m_session_dir;
    bool m_restore_always = false;
    std::function<void(bool)> m_reopen_changed;
    std::function<bool(const std::string&)> m_window_opener;
    std::function<bool(const std::string&)> m_project_gate;
    std::function<void(const std::string&)> m_project_changed;
    std::string m_notified_project;
    bool m_show_project = false;
    std::string m_folder;
    Editor::Workspace m_workspace;
    FileTree m_tree;
    UI::Panel* m_tab_strip = nullptr;
    UI::Panel* m_find_card = nullptr;
    UI::TextField* m_find = nullptr;
    UI::TextField* m_replace = nullptr;
    UI::CheckBox* m_case = nullptr;
    UI::CheckBox* m_word = nullptr;
    UI::Label* m_count = nullptr;
    std::vector<Editor::Match> m_matches;
    UI::Box* m_goto_bar = nullptr;
    UI::TextField* m_goto = nullptr;
    TreeView* m_tree_view = nullptr;
    UI::Label* m_folder_label = nullptr;
    UI::ScrollView* m_scroll = nullptr;
    UI::CodeView* m_code = nullptr;
    UI::Panel* m_build_panel = nullptr;
    UI::PushButton* m_panel_button = nullptr;
    UI::PushButton* m_build_button = nullptr;
    UI::PushButton* m_run_button = nullptr;
    UI::PushButton* m_stop_button = nullptr;
    UI::PushButton* m_debug_stop_button = nullptr;
    UI::PushButton* m_debug_restart_button = nullptr;
    UI::Widget* m_divider = nullptr;
    UI::Widget* m_column = nullptr;
    int32_t m_panel_height = 0;
    int32_t m_drag_start_height = 0;
    UI::Panel* m_welcome = nullptr;
    bool m_project_chosen = false;
    uint64_t m_tree_refreshed_ms = 0;
    UI::ProgressBar* m_activity_bar = nullptr;
    UI::TabBar* m_build_tabs = nullptr;
    size_t m_build_tab = 0;
    bool ShowTerminal();
    void DropTerminal();
    UI::Label* m_backend_chip = nullptr;
    UI::Label* m_state_chip = nullptr;
    UI::Label* m_error_chip = nullptr;
    UI::Label* m_warning_chip = nullptr;
    UI::Label* m_elapsed_chip = nullptr;
    UI::Label* m_built_chip = nullptr;
    UI::Label* m_problem_count = nullptr;
    UI::Box* m_build_page = nullptr;
    UI::ScrollView* m_output_scroll = nullptr;
    UI::ListView* m_history = nullptr;
    std::map<std::string, Editor::BuildHistory> m_histories;
    std::string m_history_shown_root;
    bool m_history_dirty = true;
    UI::ScrollView* m_problems_scroll = nullptr;
    UI::CodeView* m_output = nullptr;
    UI::ListView* m_problems = nullptr;
    Editor::Document m_output_doc;
    Editor::BuildSession m_builds;
    uint32_t m_poll_timer = 0;
    size_t m_shown_output = SIZE_MAX;
    size_t m_shown_problems = SIZE_MAX;
    int m_follow = 0;
    std::map<std::string, std::vector<Editor::Diagnostic>> m_marks;
    size_t m_fileless_errors = 0;
    uint64_t m_marked_generation = 0;
    bool m_panel_open_at_start = true;
    UI::Label* m_file_label = nullptr;
    UI::Label* m_position = nullptr;
    UI::Label* m_language = nullptr;
    UI::Label* m_encoding = nullptr;
    UI::Label* m_line_ending = nullptr;
    UI::Label* m_indent = nullptr;
    UI::Label* m_saved = nullptr;
    UI::Label* m_config_label = nullptr;
    UI::ComboBox* m_config_box = nullptr;
    std::string m_config_hint;
    std::string m_shown_title;
    Pane m_pane = Pane::Code;
    std::vector<UI::ActivityButton*> m_activity;
    UI::Box* m_pane_boxes[4] = {};
    Editor::BackgroundCommand m_check;
    Lsp::ClangdService m_lsp;
    bool m_lsp_started = false;
    uint64_t m_lsp_hover = 0;
    uint64_t m_lsp_complete = 0;
    uint64_t m_lsp_definition = 0;
    std::map<std::string, std::vector<Editor::Diagnostic>> m_lsp_found;
    std::string m_lsp_pending;
    uint64_t m_lsp_edit_ms = 0;
    std::string m_lsp_status;
    std::string m_check_path;
    std::string m_check_directory;
    std::vector<Editor::Diagnostic> m_check_diagnostics;
    enum class ProblemSource
    {
        Build,
        Check,
    };
    ProblemSource m_problem_source = ProblemSource::Build;
    std::vector<Editor::Diagnostic> m_problem_items;
    bool m_check_on_save = true;
    bool m_reopen_last = true;
    size_t m_reopen_row = 0;
    size_t m_window_menu = 0;
    bool m_saving_for_build = false;
    UI::CheckBox* m_check_box = nullptr;
    std::function<Editor::CheckPlan(const Tab&)> m_check_planner;
    uint32_t m_background_timer = 0;
    Editor::ProjectSearch m_search;
    UI::TextField* m_search_field = nullptr;
    UI::CheckBox* m_search_case = nullptr;
    UI::CheckBox* m_search_word = nullptr;
    UI::Label* m_search_status = nullptr;
    UI::ProgressBar* m_search_progress = nullptr;
    UI::ListView* m_search_list = nullptr;
    Editor::Bookmarks m_bookmarks;
    Editor::Bookmarks m_breakpoints;
    UI::PushButton* m_debug_button = nullptr;
    std::unique_ptr<DebugPanel> m_debug;
    UI::Box* m_debug_body = nullptr;
    UI::Box* m_terminal_body = nullptr;
    TerminalFactory m_terminal_factory;
    std::unique_ptr<Apps::Terminal::Pane> m_terminal;
    uint32_t m_terminal_timer = 0;
    bool m_terminal_finished = false;
    bool m_debug_pending = false;
    bool m_debug_running = false;
    std::string m_debug_hint;
    std::string m_execution_path;
    size_t m_execution_line = 0;
    UI::ListView* m_bookmark_list = nullptr;
    Editor::BackgroundCommand m_git;
    std::vector<std::string> m_git_command;
    std::vector<Editor::GitChange> m_git_changes;
    UI::Label* m_git_status = nullptr;
    UI::ListView* m_git_list = nullptr;
};

std::string DefaultSessionFile();

} // namespace FeatherOS::CodeApp

#endif

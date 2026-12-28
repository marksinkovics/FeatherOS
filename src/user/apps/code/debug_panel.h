#ifndef FEATHEROS_USER_APPS_CODE_DEBUG_PANEL_H
#define FEATHEROS_USER_APPS_CODE_DEBUG_PANEL_H

#include "user/editor/debug_backend.h"
#include "user/editor/debug_session.h"
#include "user/editor/document.h"
#include "user/editor/value_tree.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/code_view.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/window.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::CodeApp
{

// The Debug tab of the bottom panel: the toolbar, the call stack, the variables or registers of
// the selected frame and the program's output with an input line, over an Editor::DebugSession.
class DebugPanel
{
public:
    using BackendFactory = std::function<std::unique_ptr<Editor::DebugBackend>(
        const std::vector<std::string>& argv, const std::string& folder)>;

    struct Hooks
    {
        // The program stopped at, or the selected frame is at, this source position (line 0-based).
        std::function<void(const std::string& file, size_t line)> show;
        // The run ended or stopped being the current one; the editor drops its marker.
        std::function<void()> cleared;
        // The panel wants to be visible (a run began or stopped).
        std::function<void()> reveal;
        // The session published something: the editor refreshes its breakpoint markers.
        std::function<void()> refreshed;
        // The watch list changed; the editor saves it.
        std::function<void(const std::vector<std::string>& watches)> watches_changed;
    };

    DebugPanel(UI::Window& window, Hooks hooks);
    DebugPanel(const DebugPanel&) = delete;
    DebugPanel& operator=(const DebugPanel&) = delete;

    std::unique_ptr<UI::Box> BuildBody();
    void SetBackendFactory(BackendFactory factory);

    // The line under the toolbar starts with this ("Debug configuration, build/hello").
    void SetLaunchNote(const std::string& text);
    // Starts the program (stopping an earlier run); false with `*error` when it cannot.
    bool Begin(std::vector<std::string> argv, const std::string& folder, std::string* error);
    bool Restart(std::string* error);
    void Stop();
    bool Continue();
    bool StepOver();
    bool StepInto();
    bool Finish();
    bool RunToCursor(const std::string& file, size_t line);
    void SetBreakpoints(std::vector<Editor::DebugLocation> breakpoints);
    void SetWatches(std::vector<std::string> watches);
    bool AddWatch(const std::string& expression);
    void RemoveSelectedWatch();

    bool Active() const;
    bool CanRestart() const;
    // Forget the watches, expanded rows and change baselines of the previous project.
    void ClearProject();
    bool CanStart() const;
    Editor::DebugSession& Session();
    // Reads the session once; called by the timer and by tests.
    void Poll();

    UI::ListView& CallStack();
    UI::ListView& Variables();
    UI::ListView& Registers();
    UI::ListView& Watches();
    UI::TextField& WatchInput();
    Editor::ValueTree& LocalsTree();
    Editor::ValueTree& WatchTree();
    UI::CodeView& Output();
    UI::TextField& Input();
    UI::PushButton& ContinueButton();
    UI::Label& Status();

private:
    void Refresh();
    void FillStack();
    void FillVariables();
    void FillRegisters();
    void FillWatches();
    void ShowTree(UI::ListView& list, const Editor::ValueTree& tree);
    void Activate(Editor::ValueTree& tree, UI::ListView& list, size_t row);
    void FillOutput();
    void UpdateButtons();
    void StartTimer();
    void ShowRegisters(bool on);
    void SendInput();

    UI::Window& m_window;
    Hooks m_hooks;
    BackendFactory m_backend_factory;
    Editor::DebugSession m_session;
    std::vector<std::string> m_argv;
    std::string m_folder;
    uint32_t m_timer = 0;
    int m_idle_ticks = 0;
    uint64_t m_shown_generation = 0;
    bool m_was_stopped = false;
    size_t m_shown_output = SIZE_MAX;
    size_t m_shown_frame = SIZE_MAX;
    bool m_filling = false;
    UI::PushButton* m_continue = nullptr;
    UI::PushButton* m_over = nullptr;
    UI::PushButton* m_into = nullptr;
    UI::PushButton* m_finish = nullptr;
    UI::CheckBox* m_registers_toggle = nullptr;
    UI::Label* m_status = nullptr;
    UI::Label* m_detail = nullptr;
    std::string m_detail_prefix;
    UI::Label* m_variables_title = nullptr;
    UI::ListView* m_stack = nullptr;
    UI::ListView* m_variables = nullptr;
    UI::ListView* m_registers = nullptr;
    UI::ListView* m_watches = nullptr;
    UI::TextField* m_watch_input = nullptr;
    UI::PushButton* m_watch_remove = nullptr;
    Editor::ValueTree m_locals_tree;
    Editor::ValueTree m_watch_tree;
    // The watch expression of each row of the watch list; empty for a row that is not a root.
    std::vector<std::string> m_watch_rows;
    UI::ScrollView* m_variables_scroll = nullptr;
    UI::ScrollView* m_registers_scroll = nullptr;
    UI::ScrollView* m_output_scroll = nullptr;
    UI::CodeView* m_output = nullptr;
    UI::TextField* m_input = nullptr;
    Editor::Document m_output_doc;
    int m_follow = 0;
};

} // namespace FeatherOS::CodeApp

#endif

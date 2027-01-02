#ifndef FEATHEROS_APPS_TERMINAL_APP_H
#define FEATHEROS_APPS_TERMINAL_APP_H

#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/grid_view.h"
#include "user/apps/terminal/session.h"
#include "user/ui/drag.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"
#include "user/vt/selection.h"

namespace FeatherOS::Apps::Terminal
{

// What the window needs from the system besides the session.
class Services
{
public:
    virtual ~Services() = default;
    // Asks the desktop for another Terminal; false when it did not start one.
    virtual bool NewWindow() = 0;
    virtual void SetTitle(const std::string& title) = 0;
    // The screen's text after the output has been quiet (`--log`); may do nothing.
    virtual void LogScreen(const std::string& text) = 0;
};

class App;

// The grid with the keys, the pointer and the size of a terminal (design M44 1.3).
class TerminalView final : public GridView
{
public:
    TerminalView(Emulator& emulator, App& app);

    bool OnKey(const UI::KeyEvent& event) override;
    bool OnText(char32_t code_point) override;
    bool OnCommit(std::string_view text) override;
    bool OnPointer(const UI::PointerEvent& event) override;
    void Arrange(const UI::Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point position) override;
    void OnDragLeave() override;
    bool OnDrop(const UI::DropData& data, UI::Point position, uint32_t action) override;

private:
    Emulator& m_emulator;
    App& m_app;
    bool m_dragging = false;
    bool m_scrolling = false;
    bool m_drop_over = false;

    void ScrollTo(int32_t y);
};

// One Terminal window: the view, the menus and the rules between the keys, the clipboard, the
// session and the close question. The program wires it to the real pseudo-terminal.
class App
{
public:
    static constexpr uint32_t TickMs = 100;
    static constexpr uint32_t WheelLines = 3;

    enum class Mode : uint8_t
    {
        // The view is the window's content; the app has its menus, shortcuts and focus.
        Window,
        // The host takes the view (TakeView) and keeps the keys, the menus and the focus.
        Embedded,
    };

    App(UI::Window& window, Session& session, Emulator& emulator, Services& services,
        std::function<void()> finish, Mode mode = Mode::Window);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Types the launch note, focuses the grid and tells the pseudo-terminal the size.
    void Start(std::string_view note);
    const UI::MenuBarModel& Menus() const;
    TerminalView& View();
    std::unique_ptr<TerminalView> TakeView();

    // One round of the master's: read, feed, answer, paint; the interest for the next wait.
    void Serve();
    // What the program should wait for on the master.
    uint32_t Interest() const;
    // Called with the interest after anything but Serve changed it (a key, a paste).
    void SetOnInterest(std::function<void(uint32_t interest)> callback);

    void Type(const char* bytes, size_t length);
    void Copy();
    void Paste();
    void SelectAll();
    void ClearScrollback();
    // Super+W, Close and Quit: asks first when a job runs.
    void RequestClose();
    void NewWindow();
    void CellsChanged();
    Vt::Selection& GetSelection();
    const Vt::Selection& GetSelection() const;
    bool Ended() const;
    std::string ScreenText() const;

private:
    friend class TerminalView;

    UI::Window& m_window;
    Session& m_session;
    Emulator& m_emulator;
    Services& m_services;
    std::function<void()> m_finish;
    std::function<void(uint32_t)> m_on_interest;
    UI::MenuBarModel m_menus;
    Vt::Selection m_selection;
    Mode m_mode;
    std::unique_ptr<TerminalView> m_owned_view;
    TerminalView* m_view = nullptr;
    std::string m_title;
    uint32_t m_timer = 0;
    uint32_t m_resize_timer = 0;
    bool m_dirty = false;
    bool m_busy = false;
    bool m_started = false;
    bool m_focused = false;
    bool m_closing = false;

    void BuildMenus();
    void Tick();
    void Resized();
    void Changed();
    void UpdateTitle();
    void PasteText(const std::string& text);
    // A drop types text and never more than the user could have meant (R9 of
    // docs/design/drag-and-drop.md); false when nothing was typed.
    bool DropText(std::string_view text, bool restricted);
    bool DropFiles(const std::vector<UI::FileListEntry>& files);
    void About();
};

} // namespace FeatherOS::Apps::Terminal

#endif

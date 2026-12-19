#ifndef FEATHEROS_USER_UI_APPLICATION_H
#define FEATHEROS_USER_UI_APPLICATION_H

#include "connection_hub.h"
#include "document.h"
#include "geometry.h"
#include "layer_host.h"
#include "menu_bar_model.h"
#include "window.h"
#include "window_host.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/wire/messages.h"

#include <stdint.h>

#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

// A program's event loop over an open Connection (design M41 1.2, M42 1.10): it owns the hub and
// the windows' hosts, waits until the nearest timer of any window or the next event, delivers what
// the compositor sends to the window it is for and lets that window draw.
//
// Up to MaxWindows windows, layers included; each has its own timers, shortcuts and frames. The
// compositor's events that are not a surface's (a request to quit or to open a window, a click on
// a notification, a choice from the application's menus) are queued while the connection is read
// and handled between two events, so a handler may open or close windows.
//
// Closing a window (CloseRequested, the window quitting itself, or Close) destroys it and the
// application goes on, waiting for a new one: a program that has nothing else to wait for opts out
// with SetQuitsWithLastWindow(true). Run ends on Quit, on the last window's close when it opted
// out, and when the connection ends.

// The documents the program was launched with (M44 1.1), in the order given: each made by
// Document::FromDescriptor from the descriptor the session passed, which it closes. Takes them
// once; later calls return none. One a document cannot be made of is left out. `limit` is how much
// of one that is not path-backed is kept.
std::vector<std::unique_ptr<Document>> LaunchDocuments(size_t limit = DocumentReadLimit);

class Application
{
public:
    static constexpr size_t MaxWindows = 8;

    explicit Application(Desktop::Connection& connection);
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    bool QuitsWithLastWindow() const;
    // Tells the compositor too (Wire::AppQuitsWithLastWindow).
    void SetQuitsWithLastWindow(bool quits);
    // Reduce motion whatever the compositor says, so that a picture can be reproduced.
    void SetStill(bool still);

    // The window of `size` unless the compositor asks for another, in the compositor's theme,
    // typing through the US keymap; null when it cannot be made or MaxWindows are open. The caller
    // fills its root.
    Window* OpenWindow(const char* title, Size size);
    // The portal's Full Disk Access dialog (Desktop::Window::SetGuarded).
    Window* OpenGuardedWindow(const char* title, Size size);
    // A layer surface of the shell (M42 1.3), with the same theme and keymap; null as above, and
    // for a placement Wire::ValidLayer refuses. A premultiplied ARGB layer's root is transparent,
    // so that its shadow margins and the compositor's scrim show through.
    Window* OpenLayer(const Desktop::Wire::SetLayer& placement, Size size,
                      Graphics::PixelFormat format = Graphics::PixelFormat::PremultipliedArgb);
    // Destroys the window after the call that is running; false for one that is not open.
    bool Close(Window* window);
    // The oldest open window, which a program with one window means by "the window".
    Window* GetWindow() const;
    WindowHost* GetHost() const;
    size_t WindowCount() const;
    Window* WindowAt(size_t index) const;
    WindowHost* HostOf(const Window* window) const;
    // The window's layer host, null for a window.
    LayerHost* LayerOf(const Window* window) const;

    // The compositor asked for a window: called with the connection quiet, and the application
    // says so to the compositor (Wire::AppOpensWindows). Without one the dock does not offer it.
    void SetOpensWindows(std::function<void()> handler);
    // The same, handed the note: once when Run starts if the program was launched with one (the
    // gate's), and with an empty note for each later request.
    void SetOpensWindows(std::function<void(std::string_view note)> handler);
    // A document or a note handed to the running app (docs/design/open-running.md), called with
    // the connection quiet: `text` is a path or note and `document` null, or `document` came
    // through the portal and `text` is empty. `limit` is as for LaunchDocuments.
    void SetDocumentHandler(
        std::function<void(std::string_view text, std::unique_ptr<Document> document)> handler,
        size_t limit = DocumentReadLimit);
    // Called for each closed window, before it is destroyed.
    void SetWindowClosedHandler(std::function<void(Window*)> handler);
    // The compositor asked the application to quit (Quit in the menu or the dock, or the session
    // ending). The handler returns true to quit; on false the application tells the compositor it
    // will not, which cancels an ending session, and shows its own question. Without a handler it
    // quits.
    void SetQuitRequestedHandler(std::function<bool()> handler);
    void SetNotifyActivatedHandler(std::function<void(uint32_t id)> handler);
    // Called between two events at least every `interval_ms` (a program that must look at a
    // descriptor of its own), also while no window is open.
    void SetTick(uint32_t interval_ms, std::function<void()> tick);
    // The shell's value of a setting, only heard by a process with the Settings role: `serial` is
    // the one of its own SettingSet, 0 for another's change or a late answer. Called outside
    // Dispatch, in order; at most 64 wait.
    void
    SetSettingChangedHandler(std::function<void(uint32_t serial, std::string_view text)> handler);
    // The display's modes and the end of a trial of one, only heard by a process with the Settings
    // role. Called outside Dispatch, in order; at most 16 wait.
    void SetModeHandlers(std::function<void(const Desktop::Wire::Modes&)> modes,
                         std::function<void(const Desktop::Wire::ModeResult&)> result);
    // The shell's lists and keys; only a process with the Shell role that attached is sent any.
    void SetShellListener(Desktop::ShellListener* listener);

    // Gives the compositor the menus for the bar, replacing the last list; false when it could not
    // be sent. A choice of the list's row runs its action; one of an older list runs nothing.
    bool SetMenus(const MenuBarModel& menus);
    // The serial of the list sent last, 0 before any.
    uint32_t MenuSerial() const;

    // Serves `descriptor` beside the connection: `handler` runs between events, with the
    // Desktop::Peer::Watch* bits, whenever the descriptor is ready for what `interest` (the
    // Peer::Readable and Writable bits) asks, and again at the next wait while it still is, so it
    // must take what it can and stop watching what it cannot use. One descriptor at a time.
    void Watch(int descriptor, uint32_t interest, std::function<void(uint32_t ready)> handler);
    void SetWatchInterest(uint32_t interest);
    // Like Watch for several descriptors that are only read; `handler` runs when one is ready
    // and may call this again for the new set.
    void WatchReaders(const std::vector<int>& descriptors, std::function<void()> handler);
    void Unwatch();

    ConnectionHub& Hub();
    uint64_t NowMs();

    // 0 when it ended by Quit or by the last window's close, 1 when the connection ended.
    int Run();
    // One pass of Run that does not wait, for a caller with a loop of its own; true when it did
    // something, so there may be more. False also once Run would have ended.
    bool Step();
    void Quit();
    bool Disconnected() const;
    // Run would return: what ends the process, for a caller that steps.
    bool Ended() const;

private:
    class Events;
    Window* OpenWindowAs(const char* title, Size size, bool guarded);
    struct Entry
    {
        std::unique_ptr<WindowHost> host;
        std::unique_ptr<Window> window;
        LayerHost* layer = nullptr;
        bool close_requested = false;
    };
    enum class Pass : uint8_t
    {
        End,
        Idle,
        Worked,
    };
    struct Pending
    {
        enum class Kind : uint8_t
        {
            Quit,
            Open,
            Menu,
            Notify,
            Clipboard,
            Setting,
            Document,
            Display,
        };
        Kind kind;
        uint32_t first;
        uint32_t second;
    };

    void DeliverNote();
    Pass Iterate(bool wait);
    Window* Adopt(std::unique_ptr<WindowHost> host);
    Entry* EntryOf(const WindowHost* host) const;
    Entry* EntryOf(const Window* window) const;
    void ApplyTheme(Entry& entry, ThemeId theme, AccentId accent, bool reduce_motion);
    bool Closing(const Entry& entry) const;
    void SweepClosed();
    void ProcessPending();
    void SendFlags();
    // To a restarted compositor: the flags and the menu list.
    void Reannounce();

    Desktop::Connection& m_connection;
    ConnectionHub m_hub;
    std::unique_ptr<Events> m_events;
    std::vector<std::unique_ptr<Entry>> m_entries;
    std::vector<Pending> m_pending;
    std::function<void()> m_open_handler;
    std::function<void(std::string_view)> m_note_handler;
    bool m_note_delivered = false;
    std::function<void(std::string_view, std::unique_ptr<Document>)> m_document_handler;
    size_t m_document_limit = 0;
    std::function<void(Window*)> m_closed_handler;
    void Deliver(uint32_t grant, const std::string& text);
    void RunWatchHandler();
    std::function<bool()> m_quit_handler;
    std::function<void(uint32_t)> m_watch_handler;
    int m_watched = -1;
    std::function<void(uint32_t)> m_notify_handler;
    std::function<void()> m_tick;
    uint32_t m_tick_interval = 0;
    uint64_t m_tick_due = 0;
    std::function<void(uint32_t, std::string_view)> m_setting_handler;
    std::function<void(const Desktop::Wire::Modes&)> m_modes_handler;
    std::function<void(const Desktop::Wire::ModeResult&)> m_mode_result_handler;
    std::optional<MenuBarModel> m_menus;
    uint32_t m_menu_serial = 0;
    std::vector<Desktop::Wire::MenuItem> m_sent_menu;
    bool m_quits_with_last_window;
    bool m_still;
    bool m_quit;
    bool m_disconnected;
};

} // namespace FeatherOS::UI

#endif

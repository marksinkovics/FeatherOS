#ifndef FEATHEROS_USER_UI_APPLICATION_H
#define FEATHEROS_USER_UI_APPLICATION_H

#include "geometry.h"
#include "window.h"
#include "window_host.h"

#include "user/desktop/client/connection.h"

#include <stdint.h>

#include <memory>

namespace FeatherOS::UI
{

// A program's event loop over an open Connection (design M41 1.2): it owns the window host and
// the one Window, waits until the next timer or frame, delivers what the compositor sends and
// lets the window draw.
//
// Closing the window (CloseRequested, or the window quitting itself) destroys it and the
// application goes on, waiting for a new one: nothing can ask for one before M42's dock, so a
// program that has nothing else to wait for opts out with SetQuitsWithLastWindow(true). Run
// ends on Quit, on the last window's close when it opted out, and when the connection ends.
class Application
{
public:
    explicit Application(Desktop::Connection& connection);
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    bool QuitsWithLastWindow() const;
    void SetQuitsWithLastWindow(bool quits);
    // Reduce motion whatever the compositor says, so that a picture can be reproduced.
    void SetStill(bool still);

    // The window of `size` unless the compositor asks for another, in the compositor's theme,
    // typing through the US keymap; null when it cannot be made or one is open. The caller
    // fills its root.
    Window* OpenWindow(const char* title, Size size);
    Window* GetWindow() const;
    WindowHost* GetHost() const;

    // 0 when it ended by Quit or by the window's close, 1 when the connection ended.
    int Run();
    void Quit();
    bool Disconnected() const;

private:
    void ApplyTheme(ThemeId theme, AccentId accent, bool reduce_motion);
    void CloseWindow();
    bool WindowClosing() const;

    Desktop::Connection& m_connection;
    std::unique_ptr<WindowHost> m_host;
    std::unique_ptr<Window> m_window;
    bool m_quits_with_last_window;
    bool m_still;
    bool m_quit;
    bool m_disconnected;
    bool m_close_requested;
};

} // namespace FeatherOS::UI

#endif

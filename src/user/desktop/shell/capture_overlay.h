#ifndef FEATHEROS_USER_DESKTOP_SHELL_CAPTURE_OVERLAY_H
#define FEATHEROS_USER_DESKTOP_SHELL_CAPTURE_OVERLAY_H

#include "user/desktop/client/shell.h"
#include "user/ui/geometry.h"
#include "user/ui/window.h"

#include <stdint.h>

#include <functional>
#include <map>
#include <string>

namespace FeatherOS::Desktop::Shell
{

// What the selection of Super+Shift+4 knows (docs/design/screenshot.md 5, step 3). Points and
// rectangles are output pixels.
class CaptureSelection final
{
public:
    using Windows = std::map<uint32_t, Wire::ShellWindow>;

    CaptureSelection(const Windows& windows, UI::Size output);

    bool PickingWindow() const;
    // Between dragging a rectangle and picking a window; a drag under way is dropped.
    void ToggleMode();
    void Move(UI::Point at);
    void Press(UI::Point at);
    void Cancel();
    // The selection part of the launch note, `rect X Y W H` or `window ID [noshadow]`; empty when
    // the release chose nothing.
    std::string Release(UI::Point at, bool no_shadow);
    // The dragged rectangle or the picked window's frame, cut to the output; empty with none.
    UI::Rectangle Area() const;

private:
    UI::Point Within(UI::Point at) const;
    // The topmost shown window under the pointer, 0 for none.
    uint32_t Picked() const;

    const Windows& m_windows;
    UI::Size m_output;
    UI::Point m_at{0, 0};
    UI::Point m_from{0, 0};
    bool m_picking = false;
    bool m_inside = false;
    bool m_pressed = false;
};

class CaptureView;

// The full-screen layer that holds a CaptureSelection.
class CaptureOverlay final
{
public:
    struct Hooks
    {
        // A LayerModal over the whole output with the keyboard and no scrim; null when it cannot
        // be made.
        std::function<UI::Window*()> open;
        std::function<void(UI::Window* window)> close;
        // The layer is closed by then.
        std::function<void(const std::string& selection)> take;
        std::function<void(const std::string& line)> say;
    };

    CaptureOverlay(const CaptureSelection::Windows& windows, Hooks hooks);

    bool IsOpen() const;
    bool Open(UI::Size output);
    void Close();
    // A window moved, came or went.
    void Refresh();

private:
    void Choose(const std::string& selection);

    const CaptureSelection::Windows& m_windows;
    Hooks m_hooks;
    UI::Window* m_window = nullptr;
    CaptureView* m_view = nullptr;
};

} // namespace FeatherOS::Desktop::Shell

#endif

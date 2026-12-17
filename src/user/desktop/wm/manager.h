#ifndef FEATHEROS_USER_DESKTOP_WM_MANAGER_H
#define FEATHEROS_USER_DESKTOP_WM_MANAGER_H

#include "user/desktop/wm/geometry.h"

#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace FeatherOS::Desktop::Wm
{

using WindowId = uint32_t; // 0 is none

// What one window is.
struct WindowInfo
{
    WindowId id = 0;
    // What the window shows: the zone's rectangle in a zone, else `floating`.
    Rectangle frame{0, 0, 0, 0};
    // The rectangle kept beside a zone, and the window's own when it has none.
    Rectangle floating{0, 0, 0, 0};
    Zone zone = Zone::None;
    uint32_t workspace = 1;
    bool minimized = false;
    bool focused = false;
    // On the current workspace and not minimized.
    bool visible = false;
};

struct Hit
{
    WindowId window = 0;
    Part part = Part::None;
};

// The window policy's state (design M40 1.3, D1, D5, D10): windows by number, their frames, the
// stacking over all workspaces (top first), the focus and the workspaces. It never allocates
// from a number a client gave, answers every call at once and takes no time: an animation only
// shows what is already decided here. A call with an unknown window, or one used twice, does
// nothing and says so.
//
// I6: at most one window has the focus; it is on the current workspace and not minimized; and
// whenever such a window exists, one has it. Each call that could break that ends by giving the
// focus to the topmost window that is allowed it (focusTop).
class Manager
{
public:
    static constexpr uint32_t MaximumWindows = 256;
    static constexpr uint32_t DefaultWorkspaces = 4;
    static constexpr uint32_t MaximumWorkspaces = 9;

    Manager();

    // relayout(): floating windows go through ClampToArea (then Reachable, which only matters for
    // a window lower than ReachableHeight); those in a zone follow their zone.
    void SetOutput(Size output, const Reserved& reserved);
    // A new border keeps the floating windows' content size and the zones' frames.
    void SetStyle(const FrameStyle& style);
    // While a grab, the menu, the switcher or the overview is active a new window goes just below
    // the focused one and does not take the focus.
    void SetHold(bool held);

    // A new window goes to the current workspace, on top and focused, in the place openApp()
    // gives it; `wanted` is a frame size. False for the number 0, a number in use, or
    // MaximumWindows windows.
    bool Open(WindowId window, Size wanted);
    // The same at a given position (seed()).
    bool OpenAt(WindowId window, Size wanted, int32_t x, int32_t y);
    // Close and unmap alike; the focus moves at once.
    bool Remove(WindowId window);

    // The client's limits; they bound interactive resizing only (Limits).
    bool SetLimits(WindowId window, const ContentLimits& limits);
    // A client's size or the end of a move for a window in no zone: the size inside
    // MinimumFrame and the area, then Reachable. False for a window in a zone.
    bool SetFrame(WindowId window, const Rectangle& wanted);

    // The user asked for it: raise and focus. False unless the window is visible.
    bool Focus(WindowId window);
    // To the top of the stack without the focus. False unless the window is visible.
    bool Raise(WindowId window);
    // openApp() of a window that exists: its workspace, restored, raised and focused.
    bool Activate(WindowId window);
    bool Minimize(WindowId window);
    // unminimize(): on the current workspace it is also raised and focused.
    bool Restore(WindowId window);
    // showDesktop(): every window of the current workspace.
    void ShowDesktop();

    // A restore from the same zone, and `Zone::None`, leave the zone; the floating rectangle is
    // kept beside a zone and comes back through Reachable.
    bool SetSnap(WindowId window, Zone zone);
    // A resize begun in a zone: the zone's rectangle becomes the window's own, which is not what a
    // restore gives back. True also for a window in no zone.
    bool Float(WindowId window);

    // setWs(): a number outside 1 to the count, or the current one, does nothing.
    bool SetWorkspace(uint32_t workspace);
    // moveToWs(): the number must be one of the workspaces.
    bool MoveToWorkspace(WindowId window, uint32_t workspace);
    // Cut to 1 to MaximumWorkspaces; windows beyond the new count go to the last workspace, and so
    // does the view.
    void SetWorkspaceCount(uint32_t count);
    // Its windows go to the one before it (the next, for the first), the later ones are numbered
    // down by one, and the view stays on the same windows. False for a number that is not one of
    // the workspaces, and for the last workspace left.
    bool RemoveWorkspace(uint32_t workspace);

    // While the client has not drawn a size the window shows the old one: the pointer finds the
    // frame that is on the screen. Null (and a window that goes) ends it. Nothing but At looks.
    bool SetDrawn(WindowId window, const Rectangle* drawn);

    bool Contains(WindowId window) const;
    bool Info(WindowId window, WindowInfo* info) const;
    size_t Count() const;
    // Every window's Info, top first, over all workspaces: the stack in one pass.
    void Infos(std::vector<WindowInfo>* infos) const;
    // Top first, over all workspaces; `index` outside the list gives 0.
    WindowId StackAt(size_t index) const;
    std::vector<WindowId> Stack() const;
    WindowId Focused() const;
    uint32_t Workspace() const;
    uint32_t WorkspaceCount() const;
    const Rectangle& GetArea() const;
    Size GetOutput() const;
    const FrameStyle& GetStyle() const;
    bool Held() const;
    // The client's limits as frame limits against the current style and area.
    FrameLimits Limits(WindowId window) const;

    // The topmost visible window that has a part at the point, with that part. The covering window
    // (SetCover) has the whole output as its content, whatever its frame.
    Hit At(int32_t x, int32_t y) const;
    // The window that covers the output now, 0 for none. At honours it only while it is focused and
    // visible, so a focus change needs no second call to end it.
    void SetCover(WindowId window);
    WindowId Cover() const;

private:
    struct Window
    {
        WindowId id;
        uint32_t workspace;
        bool minimized;
        Zone zone;
        Rectangle floating;
        ContentLimits limits;
        bool has_drawn = false;
        Rectangle drawn{0, 0, 0, 0};
    };

    size_t Find(WindowId window) const;
    bool VisibleAt(size_t index) const;
    Rectangle FrameAt(size_t index) const;
    // ClampToArea, then Reachable.
    Rectangle Fit(const Rectangle& rectangle) const;
    bool Add(WindowId window, const Rectangle& place);
    void RaiseAt(size_t index);
    // focus(): raise and take the focus.
    void FocusAt(size_t index);
    // focusTop(): the first window that may have the focus, or none.
    void FocusTop();
    void Settle();

    std::vector<Window> m_windows; // top first
    WindowId m_focus = 0;
    WindowId m_cover = 0;
    uint32_t m_workspace = 1;
    uint32_t m_workspace_count = DefaultWorkspaces;
    Size m_output{0, 0};
    Reserved m_reserved;
    Rectangle m_area{0, 0, 0, 0};
    FrameStyle m_style;
    bool m_held = false;
};

} // namespace FeatherOS::Desktop::Wm

#endif

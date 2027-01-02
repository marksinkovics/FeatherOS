#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_DESK_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_DESK_H

#include "user/desktop/compositor/drag_image.h"
#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/effects.h"
#include "user/desktop/compositor/frame_menu.h"
#include "user/desktop/compositor/frame_stats.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/overview_view.h"
#include "user/desktop/compositor/switcher_view.h"
#include "user/desktop/compositor/thumbnails.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/animation.h"
#include "user/desktop/wm/manager.h"
#include "user/desktop/wm/menu.h"
#include "user/desktop/wm/resize.h"
#include "user/desktop/wm/shortcuts.h"
#include "user/desktop/wm/overview.h"
#include "user/desktop/wm/switcher.h"
#include "user/ui/pointer_ids.h"
#include "user/ui/tokens.h"

#include <stdint.h>

#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FeatherOS::Desktop
{

// What the compositor's log hears; called from Desk::Settle, after the placement.
class DeskLog
{
public:
    DeskLog() = default;
    DeskLog(const DeskLog&) = delete;
    DeskLog& operator=(const DeskLog&) = delete;
    virtual ~DeskLog() = default;

    // The content rectangle, in the output's pixels.
    virtual void WindowMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                              uint32_t height) = 0;
    virtual void WindowUnmapped(SurfaceId surface) = 0;
    // The user asked the window to close (a button, Super+W, the menu), whether or not the Close
    // can go out now.
    virtual void WindowCloseRequested(SurfaceId surface) = 0;
    virtual void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                             uint32_t height) = 0;
};

// The window policy's seat (design M40 1.4, 1.9, D8, D12): the seat's host and the server's only
// WindowObserver. It keeps the policy's Manager, the scene nodes of every window's decorations and
// the order of the windows in step, over the real Server, Scene and Seat, and includes no system
// header.
//
// Callbacks and server events only record what happened (a queued event, the policy's state);
// Settle applies it to the scene, the server and the seat, after the seat call or the request that
// caused it returned. The content node of a window is only ever given a source by the server.
//
// Surface numbers and window numbers are the same number.
class Desk final : public SeatHost, public WindowObserver
{
public:
    Desk(Server* server, Scene* scene);
    ~Desk() override;

    void SetLog(DeskLog* log);
    // The theme, the buttons' side and the reserved zones may change at any time; windows follow.
    void SetTheme(UI::ThemeId theme, UI::AccentId accent);
    // The interface scale in thousandths; fixed at the compositor start (I13), set before any
    // window is placed.
    void SetScale(int32_t scale);
    void SetLayout(Wm::ButtonLayout layout);
    // What the command line reserves for a shell that is not there. The zones the layers of a real
    // shell reserve (Server::LayerReserved) are added to it, the larger of the two on each side,
    // and the result is cut to leave the minimum work area (Wm::ClampReserved).
    void SetReserved(const Wm::Reserved& reserved);
    void SetWorkspaceCount(uint32_t count);
    bool RemoveWorkspace(uint32_t workspace);
    // The output changed (also the first size): floating windows are fitted, a grab is cancelled,
    // popups end.
    void SetOutput(int32_t width, int32_t height);

    // The surface that has the keyboard (design M42 1.4, D6): the layer of an open popup; else the
    // topmost modal layer that takes the keyboard; else the topmost popover that does; else the
    // layer ShellFocus gave it to; else the focused window. A layer holds it without any window
    // losing its focused look or its place. Settle gives the seat this. While the phase is not
    // Active (M43 1.2): the lock's layer or 0, never a window or a shell layer.
    SurfaceId KeyboardOwner() const;

    // Until nothing is queued: the server's actions, the events in order, the scene and the server
    // follow the policy, the seat's focus follows the policy's, a grab that lost its window is
    // cancelled. Called after every seat call and every request.
    void Settle(Seat* seat);

    // The console went off the screen: the window menu closes (a grab is cancelled by the seat) and
    // every transition ends; none starts until Shown.
    void Hidden();
    void Shown();

    // The loop's time, in milliseconds on the clock the server's Tick uses: a size request that has
    // waited ResizePatience is forced. Never goes back. Settle follows what it changed.
    void Tick(int64_t now);
    // The clock Tick's time comes from. A snapshot transition's timeline starts when its picture
    // is drawn, read from this, not at the wake's Tick: drawing it takes tens of milliseconds, and
    // a fade that started before it would show its first frame part way. None: Tick's time.
    using Clock = int64_t (*)();
    void SetClock(Clock clock);
    // The absolute time of the next request to be forced, -1 (NoDeadline) for none.
    int64_t NextDeadline() const;
    // A size request waits for its client: the picture is not final.
    bool ResizeWaiting() const;
    // The pointer's shape the policy wants: a handle's resize shape while the pointer is on one and
    // through the grab it began, else the arrow.
    UI::PointerId Pointer() const;
    // The pointer is not drawn: the client under it asked for the shape None and covers the screen.
    bool PointerHidden() const;
    // A window in the full-screen state (it asked, with the focus), and one that covers the bar and
    // the dock now: the state, the focus, the screen's size committed (I27).
    bool FullscreenOf(SurfaceId window) const;
    bool Covering(SurfaceId window) const;

    // Transitions (design 1.6, D9 to D11). State is final when an action is taken; a transition
    // only shows it, as one snapshot node of the Effect layer that fades and moves while the live
    // windows it replaces are hidden. At most one at a time: a new one ends the running one first.
    // With reduce motion none starts, and `hold_ms` (a test aid, 0 for none) stops every transition
    // that long after its start until EndAnimations. A theme, layout or output change ends them.
    void SetMotion(bool reduce_motion, int64_t hold_ms);
    // Which transitions the desk starts by itself, a mask of Transition* (none by default, so that
    // a test sees the policy's picture at once; the compositor turns it on): a window that maps
    // fades in (120 ms, rising 6 px), one that goes (unmapped by its client, or its client gone)
    // fades out from a snapshot taken while its buffer is still mapped (80 ms), an outline flies
    // between a window and its dock item when it is minimized or restored (140 ms), the snap
    // preview's edges move when the zone changes (80 ms) and the pointer is the Working one for 500
    // ms after a window maps, and the windows of a workspace the view comes to fade from 35 percent
    // and slide 2 percent of the width in from the side the old one lies on (120 ms; the windows
    // of the old one are gone at once). Reduce motion keeps all of them off but the pointer, which
    // stays on its first drawing.
    static constexpr uint32_t TransitionOpen = 1;
    static constexpr uint32_t TransitionClose = 2;
    static constexpr uint32_t TransitionFlight = 4;
    static constexpr uint32_t TransitionPreview = 8;
    static constexpr uint32_t TransitionPointer = 16;
    static constexpr uint32_t TransitionWorkspace = 32;
    // The fade of the switcher and of the overview.
    static constexpr uint32_t TransitionPanel = 64;
    static constexpr uint32_t AllTransitions = 127;
    void SetTransitions(uint32_t mask);
    // Draws the windows' nodes into a snapshot, hides the live ones and shows the snapshot moving
    // as the timeline says; the pose's rectangle is an offset of the snapshot's own place, its
    // size is ignored. False, with the windows as they were, when none is on the screen, the
    // snapshot would be empty, or no transition may start (reduce motion, Hidden, no duration).
    // The windows must be settled.
    bool FadeWindows(const std::vector<SurfaceId>& windows, const Wm::Timeline& timeline);
    // The place a flight ends at without a dock (design 1.6): (W / 2, H - 30, 30, 30).
    Wm::Rectangle DockRect() const;
    // The loop's frame: poses follow the clock, called once at the start of a frame, before the
    // scene is painted. Never goes back.
    void Advance(int64_t now);
    // The frame ended: `ran` when a transition ran in it, `took_ms` its painting and present. Two
    // slow frames in a row end every transition (the budget rule).
    void FrameDone(bool ran, int64_t took_ms);
    // Ends every transition at once, held ones too: the picture is the one none would have given.
    void EndAnimations();
    // A transition runs and wants a frame at each tick of the grid.
    bool Animating() const;
    // A transition waits held, or runs: the picture is not final.
    bool AnimationsPending() const;
    // The absolute time of the next end of a running transition, -1 for none.
    int64_t AnimationWake(int64_t now) const;
    // The names of the transitions a hold stopped since the last call, to be logged once drawn.
    std::vector<std::string> TakeHeld();
    // A hold has stopped the Working pointer and no frame has drawn it yet.
    bool HoldDue() const;
    uint64_t BudgetEnds() const;
    // Transitions the desk started, not counting the pointer's.
    uint64_t Started() const;
    // The drawing of the Working pointer, the loop's time.
    uint32_t PointerFrame() const;
    size_t FlightCount() const;
    NodeId FlightNodeOf(SurfaceId window) const;
    NodeId FadeNodeOf() const;
    const SnapshotFade& Fade() const;

    // Thumbnails (design 1.8, D14, I8, I13): the windows whose thumbnails a view shows now, each
    // with the largest size its box allows, replacing the last list. The desk draws them in
    // slices at the start of each frame (Advance), keeps the last finished one of each, and tells
    // the server which of them count as drawn for Frame. A window the desk does not manage is
    // left out; one over the limits of Thumbnails is not admitted (the view shows an app tile).
    struct ThumbnailWant
    {
        SurfaceId window = 0;
        Wm::Size box{0, 0};
    };
    void SetThumbnails(const std::vector<ThumbnailWant>& wants);
    bool ThumbnailAdmitted(SurfaceId window) const;
    // The last finished picture, null before the first (the view shows `desk`); its size is
    // ThumbnailSizeOf's unless the window was resized since.
    const Graphics::Surface* ThumbnailOf(SurfaceId window) const;
    Wm::Size ThumbnailSizeOf(SurfaceId window) const;
    // The windows whose picture was finished since the last call: the view damages them.
    std::vector<SurfaceId> TakeThumbnails();
    // A slice or a due thumbnail wants a frame at the next tick of the grid, a waiting one wakes
    // the loop at ThumbnailWake (-1 for none), and the compositor is not idle while any is owed.
    bool ThumbnailsWorking(int64_t now) const;
    int64_t ThumbnailWake(int64_t now) const;
    bool ThumbnailsPending() const;
    const Thumbnails& GetThumbnails() const;

    // The view goes to workspace `workspace` (Control+1 to 9, the overview); popups end. False for
    // the current one or a number beyond the count.
    bool SetWorkspace(uint32_t workspace);
    // One desk back (-1) or on (1); false when it stays.
    bool StepWorkspace(int32_t direction);
    // The window goes to a workspace (a title drag, the menu, the overview's drag); popups
    // end, and the focus moves on when it was the window's.
    bool MoveToWorkspace(SurfaceId window, uint32_t workspace);

    // A minimized window comes back (a window list, the switcher): on the current workspace it is
    // also raised and focused. False when it was not minimized.
    bool Restore(SurfaceId window);

    // The switcher (design 1.8, D14): the windows of the current workspace, top first, minimized
    // ones included, each with a thumbnail. Opened at the second window (the last one when `back`);
    // `held` means a held key opened it, whose release commits (the seat's Super). Popups and the
    // window menu end, and a window that maps meanwhile goes below the focused one. False for no
    // window; while it is open this steps instead. Committing restores a minimized window (with
    // its flight) and otherwise raises and focuses; cancelling changes nothing.
    bool OpenSwitcher(bool back, bool held);
    bool SwitcherOpen() const;
    // Cancels; the box, its layer and its shadow, and the thumbnails' memory go.
    void CloseSwitcher();
    // False when it is not open.
    bool CommitSwitcher();
    const Wm::Switcher& GetSwitcher() const;
    // The box in the output, empty while it is closed.
    Wm::Rectangle SwitcherBox() const;
    NodeId SwitcherNodeOf() const;

    // The overview (design 1.8, D14, I14): the strip of workspaces over the grid of the current
    // workspace's windows (minimized ones too, in the order they were mapped), each with a
    // thumbnail. It lies over everything from the reserved top down, takes every key but the
    // table's digits, O, Tab and Grave and every press and wheel over it (Escape or Super+O closes
    // it), and a window that maps meanwhile goes below the focused one. Popups and the window menu
    // end when it opens, and so does the switcher; opening the switcher ends it. An output,
    // workspace or window change lays it out again. False when it is open already.
    //
    // The pointer: a press on a mini or on Add is a click at its release, on an item a click that
    // goes to the window (the overview closes; a minimized one comes back), or from 5 px a drag
    // whose release over another mini sends the window there, and on a × asks the window's client
    // to close; the background of the grid closes it, and a wheel scrolls the grid or the strip.
    // Every press on the panel is a grab, ended once by its release or by whatever cancels it.
    // Keys: Tab and Shift+Tab walk over the minis, Add and the items; Enter and Space act on the
    // one the keyboard is on, Delete closes an item's window, Escape closes the overview.
    bool OpenOverview();
    // Closes it; no-op when it is not open. The panel fades out unless the transition is off.
    void CloseOverview();
    // Super+O.
    void ToggleOverview();
    bool OverviewOpen() const;
    const Wm::Overview& GetOverview() const;
    NodeId OverviewNodeOf() const;

    // The scene file of what is on the screen (frames bottom to top). The pointer is the caller's.
    void Describe(SceneFile* file) const;

    const Wm::Manager& GetManager() const;
    // The window's frame as drawn: a grab's own rectangle while it is dragged, and while a size
    // request waits for the client the size it last drew, anchored inside that. False for a window
    // the desk does not manage.
    bool FrameOf(SurfaceId surface, Wm::Rectangle* frame) const;
    // The frame the policy wants, which is FrameOf's unless a size request waits.
    bool WantedFrameOf(SurfaceId surface, Wm::Rectangle* frame) const;
    const Wm::ResizeTracker* ResizeOf(SurfaceId surface) const;
    NodeId ShadowNodeOf(SurfaceId surface) const;
    NodeId FrameNodeOf(SurfaceId surface) const;
    bool Grabbing() const;
    // What the frame drawn now shows the user doing, for --stats (design M40 8).
    Activity CurrentActivity() const;
    // Size requests answered since the last Clear, each as the time its size was first wanted
    // (Wm::ResizeTracker::Outcome::asked_at); kept only while recording, at most MaxResizeAnswers.
    static constexpr size_t MaxResizeAnswers = 64;
    void RecordResizeAnswers(bool on);
    size_t ResizeAnswerCount() const;
    int64_t ResizeAnswerAt(size_t index) const;
    void ClearResizeAnswers();
    const Wm::Menu& GetMenu() const;
    // The menu's box in the output, empty while it is closed.
    Wm::Rectangle MenuBox() const;
    NodeId MenuNodeOf() const;
    // The zone a title drag would snap to where the pointer is, None outside a drag.
    Wm::Zone PreviewZone() const;
    NodeId PreviewNodeOf() const;
    // The rectangle the preview shows now: the zone's, or where its edges are while they move.
    Wm::Rectangle PreviewRect() const;
    // Events queued and not yet settled, for tests.
    size_t QueuedEvents() const;

    // SeatHost
    SurfaceId SurfaceAt(int32_t x, int32_t y) override;
    bool SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) override;
    void PointerEnter(SurfaceId surface, int32_t x, int32_t y) override;
    void PointerLeave(SurfaceId surface) override;
    void PointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms) override;
    void PointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                       uint32_t modifiers) override;
    void PointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                       uint32_t time_ms) override;
    void KeyEnter(SurfaceId surface, uint32_t modifiers) override;
    void KeyLeave(SurfaceId surface) override;
    void Key(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
             uint32_t time_ms) override;
    PressResult Press(int32_t x, int32_t y, uint32_t button, uint32_t modifiers,
                      uint32_t time_ms) override;
    void GrabMotion(int32_t x, int32_t y, uint32_t time_ms) override;
    void GrabEnd(bool cancelled, uint32_t time_ms) override;
    void Hover(int32_t x, int32_t y) override;
    void Wheel(int32_t x, int32_t y, int32_t horizontal, int32_t vertical,
               uint32_t time_ms) override;
    bool TakeKey(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t time_ms) override;
    void ModifiersChanged(uint32_t modifiers, bool super_held) override;
    void InputReset() override;
    // The drag image's node, 0 while there is none.
    NodeId DragNodeOf() const;

    // WindowObserver
    void MemoryTight() override;
    void WindowMapped(SurfaceId surface, uint32_t width, uint32_t height) override;
    void WindowCommitted(SurfaceId surface, uint32_t serial, uint32_t width,
                         uint32_t height) override;
    void WindowChanged(SurfaceId surface) override;
    void WindowRaiseRequested(SurfaceId surface) override;
    void WindowUnmapping(SurfaceId surface) override;
    void WindowUnmapped(SurfaceId surface) override;
    void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                     uint32_t height) override;
    void ShellActed(const Wire::ShellAction& action) override;
    void ShellLooked(const Wire::SetLook& look) override;
    bool AccessWindows(std::vector<AccessWindow>* windows) const override;
    bool DragBlocked() const override;
    void DragRaise(SurfaceId surface) override;
    SurfaceId WindowAt(int32_t x, int32_t y) override;

    // The shell's look (M42 1.12) as the policy applied it: the theme, the buttons' side, the
    // workspace count and reduce motion are the desk's own; the wallpaper and the pointer's size
    // are the stage's, which the compositor sets from this. True once for each look applied.
    bool TakeLook(Wire::SetLook* look);

    // The switcher, the overview or the window menu is open (ShellState::flags bit 1).
    bool ViewOpen() const;

    // What a capture of one window draws, and where. `opaque`: every pixel of the box will have
    // alpha 255. False unless `surface` is a window shown on the current workspace.
    bool CaptureNodes(SurfaceId surface, bool shadow, std::vector<NodeId>* nodes,
                      Graphics::Rectangle* box, bool* opaque) const;

private:
    struct Event
    {
        enum class Kind : uint8_t
        {
            Mapped,
            Committed,
            Changed,
            Unmapped,
            PopupMapped,
            ShellAction,
            Look,
        };
        Kind kind;
        SurfaceId surface;
        uint32_t width = 0;
        uint32_t height = 0;
        int32_t x = 0;
        int32_t y = 0;
        uint32_t serial = 0;
        // ShellAction: the action, the app's number and the value; the window is `surface`.
        uint32_t action = 0;
        uint32_t app = 0;
        uint32_t value = 0;
        // Look: what SetLook said.
        Wire::SetLook look = {};
    };

    struct Entry
    {
        SurfaceId id = 0;
        NodeId shadow = 0;
        NodeId frame = 0;
        NodeId content = 0;
        std::unique_ptr<WindowDecoration> decoration = std::make_unique<WindowDecoration>();
        Wm::Size buffer{0, 0};
        bool argb = false;
        std::string title;
        std::string app;
        // What the scene shows now.
        bool applied = false;
        bool visible = false;
        // Hidden by a transition that shows its picture instead; `visible` is still the policy's.
        int veils = 0;
        bool minimized = false;
        // The window asked for the whole output (SetFullscreen) while it had the focus.
        bool fullscreen = false;
        // Its node is in the Fullscreen layer, without decoration.
        bool covering = false;
        Wm::Rectangle rectangle{0, 0, 0, 0};
        int32_t content_x = 0;
        int32_t content_y = 0;
        Wm::ResizeTracker resize;
        // What the client was last told; every field is sent anew at a mapping.
        uint32_t sent_state = UINT32_MAX;
        Wm::Size sent_size{0, 0};
        // HideApp minimized it: no flight (D20), once.
        bool quiet_minimize = false;
    };

    struct Grab
    {
        bool active = false;
        SurfaceId window = 0;
        // A title-bar button pressed and not released yet; None for a move. `shown` is the button's
        // pressed look: the pointer is still on it.
        Wm::Part part = Wm::Part::None;
        bool shown = false;
        int32_t last_x = 0;
        int32_t last_y = 0;
        Wm::Rectangle rectangle{0, 0, 0, 0};
        // A title press: where it began, where in the frame (the offsets), whether it became a
        // move, and whether it was a second click, which acts at its release unless it moved.
        bool moving = false;
        bool double_click = false;
        int32_t press_x = 0;
        int32_t press_y = 0;
        int32_t offset_x = 0;
        int32_t offset_y = 0;
        // A handle's drag: the frame as it was at the press, kept so that the pointer's distance
        // from the press, not the steps between motions, makes the frame.
        Wm::Rectangle start{0, 0, 0, 0};
        // A window in a zone has been made floating by this handle drag.
        bool floated = false;
        // A title drag that has begun: the zone under the pointer, which its release applies.
        Wm::Zone zone = Wm::Zone::None;
        // Where the shown frame sits inside the wanted one while the client has not drawn it.
        Wm::ResizeAnchor anchor;
    };

    // The last title press, for the double click.
    struct Click
    {
        bool valid = false;
        SurfaceId window = 0;
        uint32_t time = 0;
        int32_t x = 0;
        int32_t y = 0;
    };

    void Queue(const Event& event);
    void Handle(const Event& event);
    void OnMapped(const Event& event);
    void OnCommitted(const Event& event);
    void OnChanged(const Event& event);
    void OnUnmapped(const Event& event);
    // The shell's window actions of design 1.5 (the ones that are the policy's).
    void DoShellAction(const Event& event);
    bool TakeRegistered(uint32_t id, uint32_t flags, KeyKind kind, uint32_t time_ms);
    void DoLook(const Wire::SetLook& look);
    // Where a minimize or a restore of the window flies to: its app's dock item, else the default.
    Wm::Rectangle FlightTarget(SurfaceId window) const;

    Entry* Find(SurfaceId surface) const;
    bool Covers(const Entry& entry, const Wm::WindowInfo& info) const;
    void TakeFullscreen(Entry* entry);
    Wm::ContentLimits LimitsOf(SurfaceId surface) const;
    Wm::Reserved Applied() const;
    // The two sources of reserved zones merged, not yet cut to the output.
    Wm::Reserved Wanted() const;
    // Takes the layers' zones from the server when they changed: the area changes as an output
    // change does (running transitions end, a drag or resize is cancelled, windows are fitted and
    // sized again).
    void FollowZones();
    void CancelGrab();
    // A view opened, the console went or the output changed: the dismissable layers of the shell
    // end and a layer's hold on the keyboard goes back.
    void EndShellLayers();
    // The window keys are taken and do nothing while a layer has the keyboard.
    bool LayerHasKeyboard() const;
    // The screen just closed or opened: what the user had in hand ends (M43 1.2, I6).
    void PhaseChanged(Seat* seat, bool closed);
    // The keys while the phase is not Active: only the compositor's own are taken (D5).
    bool TakeClosedKey(Wm::Shortcut shortcut, KeyKind kind);
    // A press while a modal layer is mapped (design 1.3).
    PressResult ModalPress(int32_t x, int32_t y, SurfaceId modal);
    // The style the theme and the layout make; the manager and every look use it.
    Wm::FrameStyle Style() const;
    // Makes the window's three nodes follow the policy; true when something changed.
    bool Follow(Entry* entry);
    // A flight of the window's outline between two rectangles; false (nothing started) when none
    // may start.
    bool CanFly() const;
    bool StartFlight(SurfaceId window, const Wm::Rectangle& from, const Wm::Rectangle& to,
                     bool veil);
    void ShowFlight(SurfaceId window, const Wm::Rectangle& rectangle);
    void EndFlight(SurfaceId window);
    // One veil less; the window shows again when none is left.
    void Unveil(Entry* entry);
    void EndFadeTransition();
    // The windows that mapped fade in together, once the policy has settled.
    void StartOpens();
    // The fade of the windows a switch of the view shows, once the policy has settled.
    void StartSwitch();
    // Control+digit in a title drag: the dragged window and the view go together.
    void CarryToWorkspace(uint32_t workspace);
    bool PreviewMoving() const;
    // Gives Thumbnails the wanted windows as they are drawn now and the server the admitted ones.
    void RefreshThumbnails();
    bool FollowAll();
    bool FollowOrder();
    // Ends the grab's record, and applies where the window ended up unless it is gone: the zone
    // when there is one, else its rectangle.
    void FinishGrab(Wm::Zone zone = Wm::Zone::None);
    void StartTitleGrab(SurfaceId window, const Wm::WindowInfo& info, int32_t x, int32_t y);
    void StartResizeGrab(SurfaceId window, Wm::Part part, int32_t x, int32_t y);
    void DragHandle(int32_t x, int32_t y);
    void DragTitle(int32_t x, int32_t y);
    void EndTitleGrab(bool cancelled);
    // Shows the snap preview while a title drag is over a zone, and hides it when it is not.
    void FollowPreview();
    // Snaps or restores by a key of the table; a window's menu was built for its old zone, so it
    // closes when the zone changes.
    void SnapKey(SurfaceId window, Wm::Zone zone);
    // The box a window's shadow and frame cover, in the output.
    Wm::Rectangle BoxOf(const Entry& entry) const;
    // The three nodes of the window, in scene order.
    void NodesOf(const Entry& entry, std::vector<NodeId>* nodes) const;
    // Shows the held snapshot as `timeline` begins; false (and everything released) when no
    // transition starts.
    bool RunFade(const Wm::Timeline& timeline);
    // The snapshot goes, the windows it replaced show again.
    void EndFade();
    void ApplySteps(const std::vector<Wm::Step>& steps);
    void ShowFade(const Wm::Pose& pose);
    // Ends a grab whose window can no longer be dragged (minimized or on another workspace).
    void CheckGrab();
    // The button's action, at its release.
    void PressButton(SurfaceId window, Wm::Part part);
    void CloseWindow(SurfaceId window);
    void OpenMenu(SurfaceId window, bool keyboard);
    void CloseMenu();
    bool InMenu(int32_t x, int32_t y) const;
    // A press on the open menu: the row's action, or nothing on a header and the padding.
    void MenuPress(int32_t x, int32_t y);
    void ChooseMenu(const Wm::MenuChoice& choice, SurfaceId window);
    void MenuKey(uint16_t code, KeyKind kind);
    void FollowMenu();
    // What a drag's pointer is over: nothing else than a modal layer while one is mapped.
    SurfaceId DragTargetAt(int32_t x, int32_t y);
    // The seat's side of a drag after a settle: its grab, what it is over and its image.
    void FollowDrag(Seat* seat);
    // Closes the menu when its window is no longer the focused, visible one.
    void CheckMenu();

    // The switcher's rows follow the windows, and its box the layout; the node shows them.
    std::vector<SwitcherEntry> SwitcherEntries() const;
    void LayoutSwitcher();
    void FollowSwitcher();
    void SwitcherRemove(SurfaceId window);
    void CheckSwitcher();
    bool SwitcherKey(uint16_t code, KeyKind kind, uint32_t modifiers);
    bool InSwitcher(int32_t x, int32_t y) const;
    // Closes the switcher; `fade` false when another panel or a change of the screen replaces it.
    void EndSwitcher(bool fade);

    std::vector<OverviewEntry> OverviewEntries() const;
    std::vector<std::vector<OverviewSpaceWindow>> OverviewSpaces() const;
    void LayoutOverview();
    void FollowOverview();
    void EndOverview(bool fade);
    bool OverviewKey(uint16_t code, KeyKind kind, uint32_t modifiers);
    bool InOverview(int32_t x, int32_t y) const;
    Wm::OverviewTarget OverviewTargetAt(int32_t x, int32_t y) const;
    PressResult OverviewPress(int32_t x, int32_t y, uint32_t button);
    void OverviewMotion(int32_t x, int32_t y);
    void OverviewRelease(bool cancelled);
    // Forgets the overview's grab and has the seat end its own; once.
    void CancelOverviewGrab();
    void CheckOverview();
    void FollowOverviewPointer();
    void ActivateOverview(const Wm::OverviewTarget& target);
    // Focuses a window, or brings it back when it is minimized (the switcher's commit).
    void GoToWindow(SurfaceId window);
    // Fades a panel's node in (the node hides until the fade ends) or out (the node is already
    // being hidden) as a snapshot of the Effect layer; nothing when the transition is off.
    void FadePanel(NodeId node, const Graphics::Rectangle& rectangle, bool in, int64_t duration,
                   const char* name);
    // The frame the policy wants, and the one drawn for it.
    Wm::Rectangle WantedFrame(const Entry& entry, const Wm::WindowInfo& info) const;
    Wm::Rectangle ShownFrame(const Entry& entry, const Wm::WindowInfo& info) const;
    // Asks the client for the sizes the policy wants and tells it its state (design 1.5); true when
    // the drawn frame may have changed.
    bool Reconcile(Entry* entry);
    bool ReconcileAll();
    bool SendConfigure(Entry* entry, const Wm::WindowInfo& info);
    // The shown frame of a resize that the client answered becomes the policy's.
    void AdoptAnswer(Entry* entry, const Wm::WindowInfo& info);
    Wm::ResizeAnchor AnchorOf(SurfaceId window) const;

    Server* m_server;
    Scene* m_scene;
    DeskLog* m_log = nullptr;
    Wm::Manager m_manager;
    UI::ThemeId m_theme_id = UI::ThemeId::Dusk;
    UI::AccentId m_accent_id = UI::AccentId::Default;
    UI::Theme m_theme = UI::BaseTheme(UI::ThemeId::Dusk);
    Wm::ButtonLayout m_layout = Wm::ButtonLayout::Left;
    int32_t m_scale = 1000;
    int64_t m_hold_ms = 0;
    bool m_look_pending = false;
    Wire::SetLook m_look = {};
    Wm::Reserved m_reserved;
    Wm::Reserved m_layer_reserved;
    std::map<SurfaceId, std::unique_ptr<Entry>> m_entries;
    // The order last applied to the scene, bottom first.
    std::vector<SurfaceId> m_order;
    std::deque<Event> m_events;
    Grab m_grab;
    Click m_click;
    // A press on the overview: what it began on and whether it became a drag.
    struct OverviewGrab
    {
        bool active = false;
        Wm::OverviewTarget target;
        // It began on the grid's background, which closes the overview at the release.
        bool background = false;
        bool moving = false;
        int32_t press_x = 0;
        int32_t press_y = 0;
        int32_t last_x = 0;
        int32_t last_y = 0;
    };
    OverviewGrab m_overview_grab;
    int32_t m_pointer_x = 0;
    int32_t m_pointer_y = 0;
    bool m_pointer_seen = false;
    Wm::Menu m_menu;
    FrameMenu m_menu_view;
    NodeId m_menu_node = 0;
    DragImage m_drag_image;
    NodeId m_drag_node = 0;
    uint32_t m_drag_shown = 0;
    uint32_t m_modifiers = 0;
    SnapPreview m_preview;
    NodeId m_preview_node = 0;
    Wm::Rectangle m_menu_box{0, 0, 0, 0};
    Wm::Switcher m_switcher;
    SwitcherView m_switcher_view;
    NodeId m_switcher_node = 0;
    // Opened and not ended yet, also after the model emptied itself.
    bool m_switcher_shown = false;
    // As the menu's: only a move of the pointer selects an item.
    bool m_switcher_sync = false;
    int32_t m_switcher_pointer_x = 0;
    int32_t m_switcher_pointer_y = 0;
    // The switcher's node in the output once shown, and whether its fade-in is still to start.
    Graphics::Rectangle m_switcher_rect{0, 0, 0, 0};
    bool m_switcher_fade_in = false;
    Wm::Overview m_overview;
    OverviewView m_overview_view;
    NodeId m_overview_node = 0;
    bool m_overview_shown = false;
    Graphics::Rectangle m_overview_rect{0, 0, 0, 0};
    bool m_overview_fade_in = false;
    // The panel node the running fade-in hides, 0 for none.
    NodeId m_panel_veil = 0;
    bool m_menu_dirty = false;
    // A menu that opens under a resting pointer is not selected by it, nor by any hit test the
    // seat redoes later (a key, a window that goes, the end of a client's capture): only a move
    // of the pointer selects. Settle takes the seat's position after the opening.
    bool m_menu_sync = false;
    int32_t m_menu_pointer_x = 0;
    int32_t m_menu_pointer_y = 0;
    // Force Quit chosen and not applied yet: Settle checks again that the client is still silent.
    std::vector<SurfaceId> m_force_quits;
    SurfaceId m_hover_window = 0;
    Wm::Part m_hover_part = Wm::Part::None;
    UI::PointerId m_hover_shape = UI::PointerId::Arrow;
    // The surface the pointer is in, whose shape is the pointer's; 0 over a decoration, a view or
    // the desktop.
    SurfaceId m_pointer_surface = 0;
    int64_t m_now = 0;
    Clock m_clock = nullptr;
    Wm::Animator m_animator;
    Thumbnails m_thumbnails;
    std::vector<ThumbnailWant> m_thumbnail_wants;
    // Finished since TakeThumbnails, kept here because Advance reads the finished ones too.
    std::vector<SurfaceId> m_thumbnails_done;
    SnapshotFade m_fade;
    NodeId m_fade_node = 0;
    // The window whose picture m_fade holds before it has gone: it fades out at its Unmapped event.
    SurfaceId m_fade_window = 0;
    bool m_fade_pending = false;
    bool m_fade_running = false;
    std::vector<SurfaceId> m_veiled;
    std::vector<std::string> m_held;
    uint32_t m_transitions = 0;
    std::vector<SurfaceId> m_opened;
    // A switch of the view not shown yet, from the workspace the view was on when it began.
    bool m_switch_pending = false;
    uint32_t m_switch_from = 1;
    struct Flight
    {
        SurfaceId window = 0;
        NodeId node = 0;
        // The window is hidden until the flight lands.
        bool veils = false;
        OutlineFlight outline;
    };
    std::vector<std::unique_ptr<Flight>> m_flights;
    Wm::Spinner m_spinner;
    // What the preview shows while its edges move: the zone's rectangle it is going to, and the
    // one it shows.
    Wm::Rectangle m_preview_target{0, 0, 0, 0};
    Wm::Rectangle m_preview_shown{0, 0, 0, 0};
    bool m_preview_moving = false;
    uint64_t m_started = 0;
    bool m_record_answers = false;
    std::vector<int64_t> m_answers;
    bool m_shown = true;
    bool m_super_held = false;
    bool m_dirty = false;
    bool m_refresh = false;
    bool m_cancel_grab = false;
    bool m_closed_seen = false;
    uint32_t m_time = 0;
};

} // namespace FeatherOS::Desktop

#endif

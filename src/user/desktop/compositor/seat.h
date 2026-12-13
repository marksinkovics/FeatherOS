#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_SEAT_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_SEAT_H

#include <stdint.h>

namespace FeatherOS::Desktop
{

using SurfaceId = uint32_t; // 0 is none

// The modifier bits of /dev/fb0's key events (FB_MOD_*), which the seat passes on as they come.
constexpr uint32_t ModShift = 1;
constexpr uint32_t ModControl = 2;
constexpr uint32_t ModAlt = 4;
constexpr uint32_t ModCapsLock = 8;
constexpr uint32_t ModSuper = 16;

// The numbers of FB_EVENT_RELEASE, PRESS and REPEAT, and of the wire's Key kinds.
enum class KeyKind : uint32_t
{
    Release = 0,
    Press = 1,
    Repeat = 2,
};

// What the host decides for the first press of a capture (D8).
enum class PressAction : uint8_t
{
    // The press goes to the surface under the pointer, if there is one.
    Deliver,
    // The press, its motion and every other button of the capture go nowhere.
    Swallow,
    // As Swallow, and the motion goes to GrabMotion until the button that started it goes up.
    Grab,
};

struct PressResult
{
    PressAction action;
    // True: the keyboard focus goes to `focus` (0 for none) before anything is delivered. False
    // leaves it where it is.
    bool set_focus;
    SurfaceId focus;
};

// Where a tablet's value, 0 and 32767 at the edges, lies on a side of that many pixels.
int32_t MapAbsolute(int32_t value, int32_t side);

// What the seat asks of the compositor and tells it. It may not call the seat from a callback.
// Surfaces are told only what the seat decided for them; a surface the host removed hears nothing
// more (SurfaceRemoved).
class SeatHost
{
public:
    SeatHost() = default;
    SeatHost(const SeatHost&) = delete;
    SeatHost& operator=(const SeatHost&) = delete;
    virtual ~SeatHost() = default;

    // The topmost surface that takes input at the point; 0 for none.
    virtual SurfaceId SurfaceAt(int32_t x, int32_t y) = 0;
    // Where the surface's top-left is, false when it does not exist.
    virtual bool SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) = 0;

    // Coordinates are the surface's own pixels and may lie outside it during a press. Buttons are
    // /dev/mouse's codes (BTN_LEFT 0x110 on), scroll notches Linux's (positive is up and right).
    virtual void PointerEnter(SurfaceId surface, int32_t x, int32_t y) = 0;
    virtual void PointerLeave(SurfaceId surface) = 0;
    virtual void PointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms) = 0;
    virtual void PointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                               uint32_t modifiers) = 0;
    virtual void PointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                               uint32_t time_ms) = 0;
    // The wheel turned with no surface under the pointer and no button held, at (x, y).
    virtual void Wheel(int32_t, int32_t, int32_t, int32_t, uint32_t) {}
    // KeyLeave ends every key the surface was sent a press for.
    virtual void KeyEnter(SurfaceId surface, uint32_t modifiers) = 0;
    virtual void KeyLeave(SurfaceId surface) = 0;
    virtual void Key(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
                     uint32_t time_ms) = 0;

    // The first button of a capture, with the pointer's place, before anything else is done with
    // it: also over a decoration or the desktop, where no surface has the pointer. `button` is
    // /dev/mouse's code and `modifiers` the bits held now.
    virtual PressResult Press(int32_t x, int32_t y, uint32_t button, uint32_t modifiers,
                              uint32_t time_ms) = 0;
    // The pointer moved during a grab, to (x, y) in the output's pixels.
    virtual void GrabMotion(int32_t x, int32_t y, uint32_t time_ms) = 0;
    // The grab ended: by the release of the button that started it, or cancelled (Hidden, lost
    // input, CancelGrab). Called exactly once per grab.
    virtual void GrabEnd(bool cancelled, uint32_t time_ms) = 0;
    // The pointer moved, or what is under it changed, and no surface has it (and no button is
    // held): over a decoration, a view or the desktop.
    virtual void Hover(int32_t x, int32_t y) = 0;
    // Called for every key event before the focus is looked at, also when nothing has the focus.
    // True keeps the key from the client: its press, its repeats and its release.
    virtual bool TakeKey(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t time_ms) = 0;
    // Before TakeKey, with the modifier bits of the event and whether they make Super (the bit, or
    // Control and Alt together when the seat was asked to count them).
    virtual void ModifiersChanged(uint32_t modifiers, bool super_held) = 0;
    // Before everything the seat holds is released at once (Hidden, lost input): the releases that
    // follow, modifiers included, are nobody's choice.
    virtual void InputReset() {}
};

// The one place that decides which surface hears which input (I9). Input comes in time order,
// from /dev/fb0 (keys, Shown, Hidden) and /dev/mouse (its records); the seat keeps the pointer's
// place, the held buttons and keys, the focus and the surface a press belongs to.
//
// - A press keeps the pointer on its surface until every button is up; the positions it gets then
//   may lie outside. After the last release the pointer enters what is under it.
// - Every press the seat sent gets its release, a PointerLeave (TakeGrab) or, for keys, a
//   KeyLeave: when the focus moves
//   (a held key is not released to the new surface), on Hidden, on lost input, and when a
//   surface goes. The surface that goes is told nothing.
// - The host's Press decides what a press is (D8): delivered to the surface under the pointer,
//   swallowed, or the start of a grab, with the focus it names. A grab and a swallowed press keep
//   the surface and the other buttons of the capture away from the pointer up to the last release.
//   A grab ends with the release of the button that started it, or is cancelled, once.
// - A key is offered to the host's TakeKey first. A key it takes, its repeats and its release
//   never reach a client, whatever the focus does meanwhile; a key a client was sent a press for is
//   not taken from it later.
// - A report of /dev/mouse is applied at its SYN_REPORT: the movement first, then the buttons in
//   order, then the wheels.
// - The user's preferences are applied here and nowhere else: relative movement is scaled
//   (absolute positions are not), natural scrolling turns both wheels round, and the left and
//   right buttons can be swapped.
class Seat
{
public:
    Seat(SeatHost* host, bool ctrl_alt_super);

    // The first size puts the pointer in the middle. Later sizes clamp it.
    void SetOutput(int32_t width, int32_t height);
    // Off until asked: the wheels then count as the kernel gives them, up and right.
    void SetNaturalScroll(bool natural);
    // Takes effect at the first press with no button held.
    void SetSwapButtons(bool swapped);
    // Percent; 0 is 100.
    void SetPointerSpeed(uint32_t percent);
    // Milliseconds before a held key repeats and repeats a second; a delay of 0 passes the
    // keyboard's own repeats through. Else the seat sends them itself, from Tick.
    void SetKeyRepeat(uint32_t delay_ms, uint32_t rate);
    void Tick(int64_t now_ms);
    // 0 while the first repeat is yet to be timed, the time of the next, or -1 for none.
    int64_t NextRepeat() const;

    // One record of /dev/mouse, with the time of its report in milliseconds.
    void MouseRecord(uint16_t type, uint16_t code, int32_t value, uint32_t time_ms);
    void KeyEvent(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t time_ms);

    // The console went off the screen: every held button and key is released, and input is
    // dropped until Shown.
    void Hidden(uint32_t time_ms);
    void Shown();
    // dropped_events rose or /dev/mouse sent SYN_DROPPED: everything held is released.
    void LostInput(uint32_t time_ms);

    // The host's hit test changed (a window moved, appeared or went).
    void Refresh();
    // After the host removed the surface from its hit test. A grab or a swallowed press goes on:
    // the host ends a grab whose window went with CancelGrab.
    void SurfaceRemoved(SurfaceId surface);
    // The surface the press of this button was sent to, while it is held; 0 for none.
    SurfaceId PressSurface(uint32_t button) const;
    // Turns the capture that `surface` holds into a grab by the host, for a drag: the surface gets
    // PointerLeave and no release of any button. False, with nothing changed, unless the press of
    // `button` was sent to it and is still held.
    bool TakeGrab(SurfaceId surface, uint32_t button, uint32_t time_ms);
    // Ends a grab with GrabEnd(true); the buttons held go nowhere up to the last release. Nothing
    // without a grab.
    void CancelGrab(uint32_t time_ms);
    // 0 for none.
    void SetFocus(SurfaceId surface);

    int32_t X() const;
    int32_t Y() const;
    // False until the first report of a pointer device.
    bool PointerSeen() const;
    SurfaceId Over() const;
    SurfaceId Focus() const;
    uint32_t Modifiers() const;
    bool IsHidden() const;
    bool IsGrabbing() const;
    uint32_t ButtonsDown() const;

private:
    static constexpr uint32_t ButtonCount = 8;
    static constexpr uint32_t MaxKeys = 32;
    static constexpr uint32_t MaxChanges = 16;

    struct ButtonChange
    {
        uint8_t index;
        bool pressed;
    };

    void FlushReport(uint32_t time_ms);
    void MovePointer(int32_t x, int32_t y, uint32_t time_ms);
    void ApplyButton(uint32_t index, bool pressed, uint32_t time_ms);
    bool Retarget();
    bool Local(SurfaceId surface, int32_t* x, int32_t* y);
    bool SuperHeld() const;
    void EndGrab(bool cancelled, uint32_t time_ms);
    void DropClientKeys();
    void ReleaseHeld(uint32_t time_ms);
    void ClearPending();
    int32_t ClampX(int64_t x) const;
    int32_t ClampY(int64_t y) const;

    SeatHost* m_host;
    bool m_ctrl_alt_super;
    int32_t m_width = 0;
    int32_t m_height = 0;
    int32_t m_x = 0;
    int32_t m_y = 0;
    bool m_seen = false;
    bool m_hidden = false;
    uint32_t m_modifiers = 0;
    uint32_t m_time = 0;

    SurfaceId m_over = 0;
    SurfaceId m_focus = 0;
    uint32_t m_buttons = 0; // held, as the seat knows
    uint32_t m_sent = 0;    // held, and pressed on m_over
    bool m_capture = false;
    bool m_swallow = false; // a grab or a swallowed press owns the buttons until the last is up
    bool m_grab = false;
    uint32_t m_grab_button = 0;

    // A key the client got a press for, or one the host took; a taken one stays through focus
    // changes until its release.
    struct HeldKey
    {
        uint16_t code;
        bool taken;
    };
    HeldKey m_keys[MaxKeys] = {};
    uint32_t m_key_count = 0;

    uint32_t m_repeat_delay = 0;
    uint32_t m_repeat_rate = 25;
    uint16_t m_repeat_code = 0;
    bool m_repeat_arm = false;
    int64_t m_repeat_next = -1;

    bool m_natural_scroll = false;
    bool m_swap_wanted = false;
    bool m_swapped = false;
    int64_t m_speed = 100;
    // Hundredths of a pixel not yet moved.
    int64_t m_rest_x = 0;
    int64_t m_rest_y = 0;
    int64_t m_rel_x = 0;
    int64_t m_rel_y = 0;
    int64_t m_wheel_horizontal = 0;
    int64_t m_wheel_vertical = 0;
    int32_t m_abs_x = 0;
    int32_t m_abs_y = 0;
    bool m_has_abs_x = false;
    bool m_has_abs_y = false;
    ButtonChange m_changes[MaxChanges] = {};
    uint32_t m_change_count = 0;
};

} // namespace FeatherOS::Desktop

#endif

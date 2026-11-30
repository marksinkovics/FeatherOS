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

// What the host decides for the first press of a capture (M41 1.8.1 rule 4).
struct PressOutcome
{
    // The press, its motion and every other button of the capture go nowhere: the press only
    // dismissed something, and the seat neither raises nor focuses.
    bool swallow;
    // The surface that gets the focus when the press is not swallowed: the surface itself, or the
    // window a popup belongs to (keys never go to a popup). 0 leaves the focus where it is.
    SurfaceId focus;
};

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
    // KeyLeave ends every key the surface was sent a press for.
    virtual void KeyEnter(SurfaceId surface, uint32_t modifiers) = 0;
    virtual void KeyLeave(SurfaceId surface) = 0;
    virtual void Key(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
                     uint32_t time_ms) = 0;

    // The first press of a capture, with the surface under the pointer (0 over nothing), before
    // anything else is done with it. Not called for the other buttons of the capture.
    virtual PressOutcome Press(SurfaceId surface)
    {
        return PressOutcome{false, surface};
    }
    // A press on a surface: raise it. Sent before the press itself is.
    virtual void Raise(SurfaceId surface) = 0;
    // Super and the left button held over a surface: move it by the pointer's own movement. The
    // surface gets none of the press, the motion and the release.
    virtual void MoveWindow(SurfaceId surface, int32_t dx, int32_t dy) = 0;
    virtual void MoveWindowEnd(SurfaceId surface) = 0;
};

// The one place that decides which surface hears which input (I9). Input comes in time order,
// from /dev/fb0 (keys, Shown, Hidden) and /dev/mouse (its records); the seat keeps the pointer's
// place, the held buttons and keys, the focus and the surface a press belongs to.
//
// - A press keeps the pointer on its surface until every button is up; the positions it gets then
//   may lie outside. After the last release the pointer enters what is under it.
// - Every press the seat sent gets its release or, for keys, a KeyLeave: when the focus moves
//   (a held key is not released to the new surface), on Hidden, on lost input, and when a
//   surface goes. The surface that goes is told nothing.
// - A press on a surface raises it and gives it the focus (the surface the host's Press names).
//   With Super held (or Control and Alt with ctrl_alt_super) the left button's press starts a
//   move of that surface instead: the surface gets none of the press, nor of the motion and the
//   other buttons, up to the last release. Letting go of Super does not end the move; letting go
//   of the left button does.
// - A report of /dev/mouse is applied at its SYN_REPORT: the movement first, then the buttons in
//   order, then the wheels.
class Seat
{
public:
    Seat(SeatHost* host, bool ctrl_alt_super);

    // The first size puts the pointer in the middle. Later sizes clamp it.
    void SetOutput(int32_t width, int32_t height);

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
    // After the host removed the surface from its hit test.
    void SurfaceRemoved(SurfaceId surface);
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
    bool IsDragging() const;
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
    SurfaceId m_drag = 0;
    uint32_t m_buttons = 0; // held, as the seat knows
    uint32_t m_sent = 0;    // held, and pressed on m_over
    bool m_capture = false;
    bool m_swallow = false; // a move owns the buttons until the last is up

    uint16_t m_keys[MaxKeys] = {};
    uint32_t m_key_count = 0;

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

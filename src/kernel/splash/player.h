#ifndef FEATHEROS_KERNEL_SPLASH_PLAYER_H
#define FEATHEROS_KERNEL_SPLASH_PLAYER_H

#include <stdint.h>

#include "user/boot_picture/layout.h"

// The boot splash's state machine (docs/design/M38.md 1.5): what to show and when to end, from
// events and the time it is given. It reads no clock, takes no lock and draws nothing, so any
// sequence of calls can be tested; the kernel's tick (A3b) calls it under display_lock.
namespace FeatherOS::Splash
{

enum class Phase : uint8_t
{
    Off,
    Prepared,
    Playing,
    Holding,
};

enum class End : uint8_t
{
    None,
    Console,
    Owner,
    Switch,
    Stall,
    Failure,
};

const char* EndName(End end);

// 15 s in Holding without a new stage, owner or text event.
constexpr uint64_t StallMs = 15000;

// The earliest tick-clock time (ms) of the next draw after one at `drawn_at_ms` that took
// `duration_us`: four times as long later, rounded up to whole samples (every second tick, D11).
uint64_t NextDrawAt(uint64_t drawn_at_ms, uint64_t duration_us);

struct Tick
{
    BootPicture::State state;
    // None, or the reason the splash must end now; it stays the same until Ended.
    End end;
};

// Time is the argument of every call that needs it, in milliseconds of any clock that does not
// run backwards; a time before an earlier one counts as that one. Time 0 of the animation is the
// first Advance after Start. Every call is accepted in every phase; one that has no meaning there
// changes nothing.
class Player
{
public:
    // Off to Prepared: the background is on the screen, no file yet. Ignored in any other phase.
    void Prepare();
    // Prepared and the file is good: the next Advance starts the clock. False in any other phase.
    bool Start(uint32_t track_width);
    // Stages only go forward; one that is not ahead of the current stage is ignored.
    void StageReached(BootPicture::Stage stage, uint64_t now_ms);
    void TextWanted(uint64_t now_ms);
    // Also sets stage Desktop.
    void OwnerArrived(uint64_t now_ms);
    void OwnerGone(uint64_t now_ms);
    void Failed();
    void Switched();
    // Shortens StallMs for a test; one call before the clock starts.
    void SetStallMs(uint64_t stall_ms)
    {
        m_stall_ms = stall_ms;
    }
    Tick Advance(uint64_t now_ms);
    // The end was carried out: back to Off, once; a second call changes nothing.
    void Ended();
    // Test gate: while held, a present owner does not end the splash.
    void HoldOwnerEnd(bool hold)
    {
        m_hold_owner_end = hold;
    }

    Phase GetPhase() const
    {
        return m_phase;
    }
    End Pending() const
    {
        return m_end;
    }

private:
    uint32_t BarAt(uint64_t now_ms) const;
    void Rebase(uint64_t now_ms);
    uint64_t Clamp(uint64_t now_ms);

    Phase m_phase = Phase::Off;
    End m_end = End::None;
    bool m_have_file = false;
    bool m_clock = false;
    bool m_failed = false;
    bool m_switched = false;
    bool m_text = false;
    bool m_owner = false;
    bool m_hold_owner_end = false;
    // The bar goes to 100%: an owner or the text was wanted, and it stays so.
    bool m_full = false;
    BootPicture::Stage m_stage = BootPicture::Stage::Processors;
    uint32_t m_track = 0;
    uint64_t m_start_ms = 0;
    uint64_t m_now_ms = 0;
    uint64_t m_event_ms = 0;
    uint64_t m_stall_ms = StallMs;
    // The bar's transition: from this width, begun at this time.
    uint32_t m_bar_from = 0;
    uint64_t m_bar_start_ms = 0;
};

} // namespace FeatherOS::Splash

#endif

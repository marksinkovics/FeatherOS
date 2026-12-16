#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_ROUND_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_ROUND_H

#include "user/desktop/compositor/clock.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/idle_lock.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/shell_link.h"
#include "user/desktop/compositor/stage.h"
#include "user/desktop/compositor/veil.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::Desktop
{

// What one client may be read for in one wake (I5).
class ReadBudget
{
public:
    // `mapped` is what the client's buffers were mapped for since this wake's first read.
    bool Left(uint64_t mapped) const;
    size_t Capacity(size_t chunk) const;
    void Charge(size_t bytes, size_t descriptors);

private:
    size_t m_left = Wire::MaxReadPerWake;
};

// What the round needs from the process around it: the screen, the time, the sockets, the input and
// the log.
class RoundHost
{
public:
    virtual ~RoundHost() = default;

    virtual int64_t Time() = 0;
    virtual Graphics::Surface* Target() = 0;
    // False when nothing reached the screen; the region stays to be presented.
    virtual bool Present(const Graphics::Region& changed) = 0;
    virtual bool MayPresent() = 0;
    // Gives the seat the oldest input not yet applied; false when there is none.
    virtual bool ApplyNextInput() = 0;
    virtual void ReadClient(ClientId client, int64_t now) = 0;

    virtual void ReportRoles();
    virtual void ShortcutsIgnored(uint64_t count);
    virtual void VeilGone();
    virtual void VeilFirstFrame(const Veil& veil, const Graphics::Surface& screen);
    virtual void Composing();
    virtual void Composed();
    virtual void FrameShown(const Graphics::Region& changed);
    virtual void BudgetEnded(uint64_t ends, int64_t now);
    virtual void Held(const std::vector<std::string>& names);
    virtual void PresentFailed();
    // Around the drawing and the answer of one capture.
    virtual void CaptureStarts();
    virtual void CaptureEnded();
};

// The order in which one wake of the compositor does its work.
class Round
{
public:
    Round(RoundHost* host, Stage* stage, Server* server, Desk* desk, ShellLink* shell_link,
          Seat* seat, int32_t scale);
    Round(const Round&) = delete;
    Round& operator=(const Round&) = delete;

    // The deadlines that have passed, before anything is read. `now` is real time; the compositor's
    // own clocks run on ui time (docs/design/compositor-time.md 2), which Tick derives from it.
    void Tick(int64_t now);
    void ApplyInput();
    void ReadClient(ClientId client, int64_t now);
    // The reads of the ready clients and everything that follows them.
    void Finish(const std::vector<ClientId>& ready, int64_t woke);
    // What the server and the policy decided while the seat called them, or while a request changed
    // the windows, is told to the seat between two seat calls, never inside one.
    void Settle();
    // The poll timeout in ms (-1 for none) from every deadline the round owns, in the domain each
    // belongs to: real time for the server, the shell link and the thumbnail frame throttle, ui
    // time for the frame clock, the desk and the veil (docs/design/compositor-time.md 4).
    int32_t Timeout(int64_t now_us) const;
    // Whether Pace would step or answer the Tester's Advance now; the loop does not sleep then.
    bool CanPace() const;

    // The screen is black after idle time and the next input only wakes it.
    bool Blanked() const;
    Veil& BootVeil();
    const Veil& BootVeil() const;
    FrameClock& Clock();
    const FrameClock& Clock() const;
    // Frames that reached the screen.
    uint64_t Frames() const;
    // The screen refused too many frames in a row.
    bool Failed() const;

private:
    int64_t UiAt(int64_t real);
    void Feed(int64_t ui);
    void Frame(int64_t ui);
    bool FrameDue(int64_t ui) const;
    // The oldest capture waiting (docs/design/screenshot.md 3.3).
    void RunCapture();
    Wire::Captured DrawCapture(ClientId client, const Wire::Capture& capture);
    // One step of the Tester's Advance, at the end of a wake (design 4).
    void Pace(int64_t real);
    void AnswerAdvance(uint32_t status, uint32_t flags, const char* app_id);

    RoundHost* m_host;
    Stage* m_stage;
    Server* m_server;
    Desk* m_desk;
    ShellLink* m_shell_link;
    Seat* m_seat;
    int32_t m_scale;
    Veil m_veil;
    bool m_veil_reported = false;
    FrameClock m_clock;
    IdleLock m_idle;
    IdleLock m_screen_off;
    uint64_t m_frames = 0;
    uint64_t m_shortcuts_reported = 0;
    int m_present_failures = 0;
    bool m_failed = false;
    // What Pace remembers of the advance it is stepping.
    bool m_pace_live = false;
    bool m_pace_transition = false;
    uint64_t m_pace_frames = 0;
    uint64_t m_wake_frames = 0;
    uint64_t m_busy_seen = 0;
};

} // namespace FeatherOS::Desktop

#endif

#ifndef FEATHEROS_USER_DESKTOP_WM_RESIZE_H
#define FEATHEROS_USER_DESKTOP_WM_RESIZE_H

#include "user/desktop/wm/geometry.h"

#include <stdint.h>

namespace FeatherOS::Desktop::Wm
{

// How long a size request may wait for the client's answer before the window follows the policy
// without it (design M40 1.5 rule 5). The design's 250 ms stands after a Debug run of `wintest
// --slow-resize` under QEMU, which prints how long it takes to draw a size ("drew WxH in N ms"):
// 12 ms for 400x250 and 6 ms for 340x210 on x86-64, 8 and 6 ms on AArch64. So a client that
// draws in a frame or two answers about twenty times inside it, one that takes 100 ms (the smoke's
// `--slow-resize 100`) still does, and a silent one is padded well inside the 400 ms the smoke
// allows `--hang`.
constexpr int64_t ResizePatience = 250;

// Where the shown frame sits inside the wanted one while the client has not drawn the new size, in
// thousandths of the difference: 0 keeps the left (top) edge, 1000 the right (bottom) edge. A west
// or north handle keeps the opposite edge to the pixel, a move out of a zone keeps the pointer's
// ratio along the title.
struct ResizeAnchor
{
    int32_t x = 0;
    int32_t y = 0;

    bool operator==(const ResizeAnchor&) const = default;
};

// The frame a client's buffer makes by itself: its content with the insets, never below
// MinimumFrame.
Size NaturalFrame(Size content, const FrameStyle& style);

// One window's size requests (design M40 1.5), pure: sizes are frames, time is an argument and the
// serial is the caller's. `wanted` is what the policy keeps for the window, `shown` the size drawn
// while a request waits.
//
// At most one request is outstanding. A newer wanted size is only remembered and sent when the
// answer arrives, so a slow client paces its own resize and a silent one fills nothing. The
// answer is a commit whose serial is at or after the request's; an older serial changes what is
// shown only. After ResizePatience the request is forced: the window follows `wanted` at once and
// nothing more is sent until the client answers.
class ResizeTracker
{
public:
    // A window's first frame. `request` asks for `content` at once (a frame the policy had to cut).
    void Start(Size frame, bool request, Size content, int64_t now);

    // The policy now wants a window of this size. A request is made when none is outstanding and
    // `request` (the client's own buffer is not already that size); when the frame is not on the
    // screen it does not wait. True when a request is made: its Configure must be sent and
    // reported with Sent.
    bool Want(Size frame, bool request, Size content, ResizeAnchor anchor, bool on_screen,
              int64_t now);
    // The serial the request's Configure was given.
    void Sent(uint32_t serial);
    // A request made and not sent yet.
    bool Unsent() const;

    struct Outcome
    {
        // The request is answered: shown is the buffer's natural frame.
        bool resolved = false;
        // A newer wanted size was remembered and a request for it is made now (Unsent).
        bool resend = false;
        // When the policy first wanted the size this answer shows: the request's own start, or
        // the first newer want that waited behind an earlier request (what the stats time).
        int64_t asked_at = 0;
    };
    // A commit of the window with this serial and a buffer whose natural frame this is.
    Outcome Commit(uint32_t serial, Size natural, bool on_screen, int64_t now);

    // True when the request has just been forced.
    bool Tick(int64_t now);
    // The window left the screen: a request does not wait for it.
    void Force();
    // The absolute time the request is forced, -1 when nothing waits.
    int64_t Deadline() const;

    // A frame the policy changed with no request (a self-resize, a cut by the policy that left the
    // client's size alone): nothing is outstanding, so the frame is what is shown.
    void Adopt(Size frame);

    bool Pending() const;
    bool Forced() const;
    // Outstanding and not forced: the window shows `Shown`, not `Wanted`.
    bool Waiting() const;
    Size Wanted() const;
    Size Shown() const;
    uint32_t Serial() const;
    Size Content() const;
    ResizeAnchor Anchor() const;

    // The shown size anchored inside the policy's rectangle.
    Rectangle Anchored(const Rectangle& wanted) const;
    // The frame to draw for the policy's rectangle: its own unless a request waits.
    Rectangle Draw(const Rectangle& wanted) const;

private:
    void Begin(Size content, bool on_screen, int64_t now);

    Size m_wanted{0, 0};
    Size m_shown{0, 0};
    Size m_requested{0, 0};
    Size m_content{0, 0};
    Size m_want_content{0, 0};
    ResizeAnchor m_anchor;
    bool m_pending = false;
    bool m_forced = false;
    bool m_unsent = false;
    uint32_t m_serial = 0;
    int64_t m_sent_at = 0;
    int64_t m_asked_at = 0;
    bool m_queued = false;
    int64_t m_queued_at = 0;
};

// What a request may ask for: a side of 4096 and two buffers in the 64 MiB a client may map, the
// width kept and the height cut (design 1.5 rule 9). A frame beyond it is padded.
Size CapRequest(Size content);

} // namespace FeatherOS::Desktop::Wm

#endif

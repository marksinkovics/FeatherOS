#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_THUMBNAILS_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_THUMBNAILS_H

#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wm/geometry.h"
#include "user/graphics/surface.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <vector>

// Thumbnails of windows for the switcher and the overview (design M40 1.8, D14, I8, I13): each is
// the window's title bar, drawn unfocused at full size, and its content, scaled together into a
// surface of the compositor's own, in slices of at most ThumbnailSlice source pixels per frame.
//
// Buffer lifetimes: a slice reads the window's content only through the scene's node (M39 I2),
// whose source the server clears before its buffer is unmapped, and only inside the pixels that
// source has now. The window's commits, resizes and its end are told to Thumbnails (Touch, Set,
// Gone) from inside the request that caused them, so a job is dropped before the next slice can
// run. A resize, an unmap and a changed spec always drop it; a same-size commit goes on over the
// newer content once a job was dropped for one (see Touch), and the follow-up job it leaves due
// draws a single commit.
namespace FeatherOS::Desktop
{

// The most source pixels one Advance reads, the title strip's pixels and a fixed charge for each
// job counted in. One destination pixel is the smallest piece, so a window far larger than its
// thumbnail can take a little more. From a Debug run (-O0 programs, painting code at -O2) of
// 1000 x 700 windows: about 27 ns a pixel on x86-64 under TCG, so 128 Ki pixels take 3.3 ms there
// (worst seen 7.5 ms), 256 Ki take 6 ms (worst 8 ms); aarch64 takes 4 ms for 256 Ki. A slice should
// stay a quarter of the frame grid.
constexpr int64_t ThumbnailSlice = 128 * 1024;
// A thumbnail is drawn again no sooner than this many milliseconds after the last job began.
constexpr int64_t ThumbnailInterval = 100;
constexpr size_t MaximumThumbnails = 64;
// Finished thumbnails, the one being drawn and its title strip together.
constexpr uint64_t MaximumThumbnailBytes = 4 * 1024 * 1024;
// Charged for starting a job, for the title bar's painting that no pixel count covers.
constexpr int64_t ThumbnailJobCharge = 4096;

// Where the parts of a frame go in its thumbnail; every rectangle is in pixels of the thumbnail,
// the frame being scaled by min(box / frame, 1) with both sides rounded half up.
struct ThumbnailLayout
{
    Wm::Size size{0, 0};
    // The rows of the frame above the content, which the title strip holds.
    int32_t strip_rows = 0;
    Wm::Rectangle strip{0, 0, 0, 0};
    // Where the whole content area goes; what the client's buffer does not cover stays `surface`.
    Wm::Rectangle content{0, 0, 0, 0};
};

// A zero size for a frame or box with no area.
ThumbnailLayout LayoutThumbnail(Wm::Size frame, Wm::Size box, const Wm::FrameStyle& style);

struct ThumbnailSpec
{
    SurfaceId window = 0;
    // The window's content node: the scene's way to its buffer.
    NodeId content = 0;
    // The frame as it is drawn; the focus, the hover and the buffer's size are not used.
    FrameLook look;
    // The largest thumbnail.
    Wm::Size box{0, 0};
};

class Thumbnails
{
public:
    Thumbnails();
    ~Thumbnails();
    Thumbnails(const Thumbnails&) = delete;
    Thumbnails& operator=(const Thumbnails&) = delete;

    // What is wanted now, replacing the last list; what is not in it is forgotten at once. A spec
    // that differs from the last for its window starts that thumbnail over (the finished one
    // stays until the new one is done). Over MaximumThumbnails, or MaximumThumbnailBytes together
    // with the work surface and strip of the largest, the later ones are not admitted: they get no
    // memory and no work, and the view shows an app tile.
    void Set(const std::vector<ThumbnailSpec>& specs);
    bool Admitted(SurfaceId window) const;
    // The last finished picture, whose size may be the old layout's while a new one is drawn; null
    // before the first. Valid until the next call that changes thumbnails.
    const Graphics::Surface* Finished(SurfaceId window) const;
    // The size the thumbnail will have; empty for a window that is not admitted.
    Wm::Size SizeOf(SurfaceId window) const;

    // The window committed a buffer of this size (its first, too): it is drawn again when its
    // interval has passed, and a job under way is dropped or goes on as the rule in thumbnails.cpp
    // says. A new entry takes the spec's look.buffer as the size of the last commit.
    void Touch(SurfaceId window, Wm::Size buffer);
    // The window is gone or its buffer is: its job, its thumbnail and its place go.
    void Gone(SurfaceId window);

    // Reads at most `budget` source pixels from the scene (a job's first charge may overshoot
    // by one piece) and finishes thumbnails as they complete; call it once at the start of a
    // frame, before the scene is painted. `now` is milliseconds on one monotonic clock.
    void Advance(const Scene& scene, int64_t now, int64_t budget = ThumbnailSlice);
    // The windows whose finished thumbnail changed since the last call.
    std::vector<SurfaceId> TakeFinished();

    // A job runs, or a thumbnail is due: the loop wants a frame at the next tick of the grid.
    bool Working(int64_t now) const;
    // The time the next waiting thumbnail is due, -1 for none (or one due already).
    int64_t NextWake(int64_t now) const;
    // Anything is owed: a job, or a thumbnail whose picture is not up to date.
    bool Pending() const;

    // Memory held now, and the work the last Advance charged.
    uint64_t Bytes() const;
    int64_t LastWork() const;
    size_t Count() const;
    // Jobs started and dropped before they ended, for tests and measurements.
    uint64_t JobsStarted() const;
    uint64_t JobsDropped() const;

private:
    struct Entry;
    struct Job;

    Entry* Find(SurfaceId window) const;
    void Admit();
    void StartJob(Entry* entry, int64_t now);
    void DropJob(bool keep_dirty);
    // Advances the job by at most `allowance` pixels (at least one piece); returns the charge.
    int64_t Step(const Scene& scene, int64_t allowance);

    std::vector<std::unique_ptr<Entry>> m_entries;
    std::unique_ptr<Job> m_job;
    int64_t m_now = 0;
    int64_t m_work = 0;
    uint64_t m_started = 0;
    uint64_t m_dropped = 0;
    std::vector<SurfaceId> m_finished;
};

} // namespace FeatherOS::Desktop

#endif

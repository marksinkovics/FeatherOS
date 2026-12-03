#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wire/messages.h"
#include "user/desktop/wm/geometry.h"
#include "user/desktop/wm/resize.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <ostream>
#include <random>
#include <string>

namespace Wm = FeatherOS::Desktop::Wm;
using Wm::Part;
using Wm::Rectangle;
using Wm::Size;

namespace FeatherOS::Graphics
{

static bool operator==(const Rectangle& a, const Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static std::ostream& operator<<(std::ostream& stream, const Rectangle& r)
{
    return stream << "(" << r.x << "," << r.y << " " << r.width << "x" << r.height << ")";
}

} // namespace FeatherOS::Graphics

namespace FeatherOS::UI
{

static std::ostream& operator<<(std::ostream& stream, const Size& size)
{
    return stream << size.width << "x" << size.height;
}

} // namespace FeatherOS::UI

namespace
{

constexpr Part Handles[] = {Part::North,     Part::South,     Part::East,      Part::West,
                            Part::NorthEast, Part::NorthWest, Part::SouthEast, Part::SouthWest};

Wm::FrameLimits Unbounded()
{
    return {{0, 0}, {INT32_MAX, INT32_MAX}};
}

// The prototype's handle code, line by line (`w.x/y/w/h`, MW 240, MH 160, BAR). It lets the bottom
// edge slide when the top meets the bar; design 1.10 lists that as a difference.
Rectangle Prototype(Part part, const Rectangle& s, int32_t dx, int32_t dy, int32_t bar)
{
    const bool e = part == Part::East || part == Part::NorthEast || part == Part::SouthEast;
    const bool w = part == Part::West || part == Part::NorthWest || part == Part::SouthWest;
    const bool n = part == Part::North || part == Part::NorthEast || part == Part::NorthWest;
    const bool so = part == Part::South || part == Part::SouthEast || part == Part::SouthWest;
    Rectangle r = s;
    if (e)
    {
        r.width = std::max(240, s.width + dx);
    }
    if (so)
    {
        r.height = std::max(160, s.height + dy);
    }
    if (w)
    {
        r.width = std::max(240, s.width - dx);
        r.x = s.x + s.width - r.width;
    }
    if (n)
    {
        r.height = std::max(160, s.height - dy);
        r.y = std::max(bar, s.y + s.height - r.height);
    }
    return r;
}

struct Screen
{
    Rectangle area;
    Rectangle start;
};

// The work areas of design 1.3 with the bar and the dock, and a window well inside each.
const Screen Screens[] = {
    {{0, 28, 1024, 678}, {100, 100, 400, 300}},
    {{0, 28, 1920, 990}, {200, 150, 800, 500}},
};

} // namespace

TEST_CASE("Resize of every handle is the prototype's, where the top is clear of the bar",
          "[wm][resize]")
{
    for (const Screen& screen : Screens)
    {
        const Rectangle area = {0, 0, 4000, 4000};
        for (const Part part : Handles)
        {
            for (int32_t dx = -500; dx <= 500; dx += 37)
            {
                for (int32_t dy = -260; dy <= 400; dy += 29)
                {
                    const Rectangle expected = Prototype(part, screen.start, dx, dy, 0);
                    const bool north = part == Part::North || part == Part::NorthEast ||
                                       part == Part::NorthWest;
                    if (north && expected.y == 0 &&
                        expected.y + expected.height != screen.start.y + screen.start.height)
                    {
                        // The top met the bar and the prototype let the bottom slide (1.10).
                        continue;
                    }
                    CHECK(Wm::Resize(part, screen.start, dx, dy, Unbounded(), area) == expected);
                }
            }
        }
    }
}

TEST_CASE("Resize pins each handle at 1024x768 and 1920x1080", "[wm][resize]")
{
    const Screen& a = Screens[0];
    const Wm::FrameLimits free = Unbounded();
    CHECK(Wm::Resize(Part::East, a.start, 50, 999, free, a.area) == Rectangle{100, 100, 450, 300});
    CHECK(Wm::Resize(Part::East, a.start, -300, 0, free, a.area) == Rectangle{100, 100, 240, 300});
    CHECK(Wm::Resize(Part::West, a.start, -50, 7, free, a.area) == Rectangle{50, 100, 450, 300});
    CHECK(Wm::Resize(Part::West, a.start, 300, 0, free, a.area) == Rectangle{260, 100, 240, 300});
    CHECK(Wm::Resize(Part::North, a.start, 9, -40, free, a.area) == Rectangle{100, 60, 400, 340});
    CHECK(Wm::Resize(Part::North, a.start, 0, 200, free, a.area) == Rectangle{100, 240, 400, 160});
    CHECK(Wm::Resize(Part::South, a.start, 0, 100, free, a.area) == Rectangle{100, 100, 400, 400});
    CHECK(Wm::Resize(Part::South, a.start, 0, -200, free, a.area) == Rectangle{100, 100, 400, 160});
    CHECK(Wm::Resize(Part::NorthEast, a.start, 10, -20, free, a.area) ==
          Rectangle{100, 80, 410, 320});
    CHECK(Wm::Resize(Part::NorthWest, a.start, -20, -20, free, a.area) ==
          Rectangle{80, 80, 420, 320});
    CHECK(Wm::Resize(Part::SouthEast, a.start, 30, 40, free, a.area) ==
          Rectangle{100, 100, 430, 340});
    CHECK(Wm::Resize(Part::SouthWest, a.start, -30, 40, free, a.area) ==
          Rectangle{70, 100, 430, 340});
    // The area is the largest a side gets, and the opposite edge stays when west does.
    CHECK(Wm::Resize(Part::East, a.start, 2000, 0, free, a.area) == Rectangle{100, 100, 1024, 300});
    CHECK(Wm::Resize(Part::West, a.start, -2000, 0, free, a.area) ==
          Rectangle{500 - 1024, 100, 1024, 300});

    const Screen& b = Screens[1];
    CHECK(Wm::Resize(Part::East, b.start, 120, 0, free, b.area) == Rectangle{200, 150, 920, 500});
    CHECK(Wm::Resize(Part::NorthWest, b.start, -100, -60, free, b.area) ==
          Rectangle{100, 90, 900, 560});
    CHECK(Wm::Resize(Part::SouthWest, b.start, 700, 700, free, b.area) ==
          Rectangle{760, 150, 240, 990});
    CHECK(Wm::Resize(Part::North, b.start, 0, -2000, free, b.area) == Rectangle{200, 28, 800, 622});
}

TEST_CASE("the north handle keeps the bottom edge and stops at the area's top", "[wm][resize]")
{
    const Screen& a = Screens[0];
    const Wm::FrameLimits free = Unbounded();
    // The prototype lets the top stop and the bottom slide down; here the bottom stays (1.10).
    const Rectangle stopped = Wm::Resize(Part::North, a.start, 0, -100, free, a.area);
    CHECK(stopped.y == 28);
    CHECK(stopped.y + stopped.height == 400);
    const Rectangle far = Wm::Resize(Part::NorthWest, a.start, -50, -5000, free, a.area);
    CHECK(far.y == 28);
    CHECK(far.y + far.height == 400);
    CHECK(far.x + far.width == 500);
    // A window whose top is above the area already is not pulled down by the handle.
    const Rectangle above{100, 10, 400, 300};
    CHECK(Wm::Resize(Part::North, above, 0, 0, free, a.area) == above);
    CHECK(Wm::Resize(Part::North, above, 0, -40, free, a.area) == Rectangle{100, 10, 400, 300});
    CHECK(Wm::Resize(Part::North, above, 0, 50, free, a.area) == Rectangle{100, 60, 400, 250});
    // Every handle with no movement leaves the frame alone, and the bottom edge of a north
    // resize is the start's whatever the pointer does.
    for (const Part part : Handles)
    {
        CHECK(Wm::Resize(part, a.start, 0, 0, free, a.area) == a.start);
    }
    for (int32_t dy = -3000; dy <= 3000; dy += 111)
    {
        const Rectangle r = Wm::Resize(Part::North, a.start, 17, dy, free, a.area);
        CHECK(r.y + r.height == a.start.y + a.start.height);
        CHECK(r.y >= 28);
        CHECK(r.x == a.start.x);
        CHECK(r.width == a.start.width);
    }
    for (int32_t dx = -3000; dx <= 3000; dx += 111)
    {
        const Rectangle r = Wm::Resize(Part::West, a.start, dx, 13, free, a.area);
        CHECK(r.x + r.width == a.start.x + a.start.width);
        CHECK(r.y == a.start.y);
        CHECK(r.height == a.start.height);
    }
}

TEST_CASE("a part that is no handle gives the start, and a side not named stays", "[wm][resize]")
{
    const Screen& a = Screens[0];
    for (const Part part : {Part::None, Part::Content, Part::Title, Part::Close, Part::Minimize,
                            Part::Maximize, Part::Menu})
    {
        CHECK_FALSE(Wm::IsHandle(part));
        CHECK(Wm::Resize(part, a.start, 99, 99, Unbounded(), a.area) == a.start);
    }
    for (const Part part : Handles)
    {
        CHECK(Wm::IsHandle(part));
    }
    CHECK(Wm::Resize(Part::East, a.start, 40, 40, Unbounded(), a.area).height == 300);
    CHECK(Wm::Resize(Part::South, a.start, 40, 40, Unbounded(), a.area).width == 400);
    // An axis that is not touched is not clamped: a window already below the floor stays.
    const Rectangle small{100, 100, 100, 100};
    CHECK(Wm::Resize(Part::East, small, 0, 0, Unbounded(), a.area).height == 100);
    CHECK(Wm::Resize(Part::South, small, 0, 0, Unbounded(), a.area).width == 100);
}

TEST_CASE("the client's limits bound a handle, and the floor is 240x160 or its minimum",
          "[wm][resize]")
{
    const Screen& a = Screens[0];
    const Wm::FrameStyle style;
    Wm::ContentLimits content;
    // No limits: the floor is the prototype's.
    {
        const Wm::FrameLimits limits = Wm::LimitsOf(content, style, a.area);
        CHECK(Wm::ResizeFloor(limits) == Size{240, 160});
    }
    // A minimum above it wins, a minimum below it does not.
    content.min_width = 400;
    content.min_height = 300;
    {
        const Wm::FrameLimits limits = Wm::LimitsOf(content, style, a.area);
        CHECK(Wm::ResizeFloor(limits) == Size{402, 334});
        const Rectangle r = Wm::Resize(Part::SouthEast, a.start, -300, -300, limits, a.area);
        CHECK(r.width == 402);
        CHECK(r.height == 334);
        const Rectangle w = Wm::Resize(Part::NorthWest, a.start, 300, 300, limits, a.area);
        CHECK(w.width == 402);
        CHECK(w.x + w.width == 500);
        CHECK(w.height == 334);
        CHECK(w.y + w.height == 400);
    }
    content = {};
    content.min_width = 100;
    content.min_height = 50;
    {
        const Wm::FrameLimits limits = Wm::LimitsOf(content, style, a.area);
        CHECK(Wm::ResizeFloor(limits) == Size{240, 160});
    }
    // A maximum cuts the drag; one under the floor wins over it.
    content = {};
    content.max_width = 500;
    content.max_height = 350;
    {
        const Wm::FrameLimits limits = Wm::LimitsOf(content, style, a.area);
        const Rectangle r = Wm::Resize(Part::SouthEast, a.start, 400, 400, limits, a.area);
        CHECK(r.width == 502);
        CHECK(r.height == 384);
        // The top stops at the area's, so the frame is lower than the maximum.
        const Rectangle w = Wm::Resize(Part::NorthWest, a.start, -400, -400, limits, a.area);
        CHECK(w.width == 502);
        CHECK(w.x + w.width == 500);
        CHECK(w.height == 372);
        CHECK(w.y == 28);
    }
    content = {};
    content.max_width = 150;
    content.max_height = 100;
    {
        const Wm::FrameLimits limits = Wm::LimitsOf(content, style, a.area);
        CHECK(Wm::ResizeFloor(limits) == Size{152, 134});
        const Rectangle big = Wm::Resize(Part::SouthEast, a.start, 300, 300, limits, a.area);
        CHECK(big.width == 152);
        CHECK(big.height == 134);
        const Rectangle small = Wm::Resize(Part::SouthEast, a.start, -300, -300, limits, a.area);
        CHECK(small.width == 152);
        CHECK(small.height == 134);
    }
    // A minimum above the area counts as the area; the area is a side's last word.
    content = {};
    content.min_width = 5000;
    content.min_height = 5000;
    {
        const Wm::FrameLimits limits = Wm::LimitsOf(content, style, a.area);
        const Rectangle r = Wm::Resize(Part::SouthEast, a.start, 10, 10, limits, a.area);
        CHECK(r.width == 1024);
        CHECK(r.height == 678);
    }
}

TEST_CASE("a handle is safe at 32-bit extremes", "[wm][resize]")
{
    const Screen& a = Screens[0];
    const int32_t values[] = {INT32_MIN, INT32_MIN + 1, -1, 0, 1, INT32_MAX - 1, INT32_MAX};
    for (const Part part : Handles)
    {
        for (const int32_t dx : values)
        {
            for (const int32_t dy : values)
            {
                const Rectangle r = Wm::Resize(part, a.start, dx, dy, Unbounded(), a.area);
                CHECK(r.width >= 0);
                CHECK(r.height >= 0);
                CHECK(r.width <= a.area.width);
                CHECK(r.height <= a.area.height);
                for (const int32_t extreme : values)
                {
                    const Rectangle start{extreme, extreme, INT32_MAX, INT32_MAX};
                    Wm::Resize(part, start, dx, dy, Unbounded(), a.area);
                    Wm::Resize(part, {extreme, extreme, -5, -5}, dx, dy, Unbounded(), a.area);
                }
            }
        }
    }
}

TEST_CASE("NaturalFrame is a buffer's frame, never below the buttons, and a request is capped",
          "[wm][resize]")
{
    Wm::FrameStyle style;
    CHECK(Wm::NaturalFrame({320, 200}, style) == Size{322, 234});
    CHECK(Wm::NaturalFrame({1, 1}, style) == Wm::MinimumFrame(style));
    CHECK(Wm::NaturalFrame({0, 0}, style) == Wm::MinimumFrame(style));
    style.border = 2;
    CHECK(Wm::NaturalFrame({320, 200}, style) == Size{324, 236});

    namespace Wire = FeatherOS::Desktop::Wire;
    CHECK(Wm::CapRequest({320, 200}) == Size{320, 200});
    CHECK(Wm::CapRequest({0, 0}) == Size{0, 0});
    CHECK(Wm::CapRequest({-4, 20}) == Size{0, 20});
    CHECK(Wm::CapRequest({5000, 100}) == Size{4096, 100});
    // Two buffers of at most 32 MiB each: 8 Mi pixels.
    CHECK(Wm::CapRequest({4096, 2048}) == Size{4096, 2048});
    CHECK(Wm::CapRequest({4096, 4096}) == Size{4096, 2048});
    CHECK(Wm::CapRequest({1920, 1080}) == Size{1920, 1080});
    for (int32_t width = 1; width <= 6000; width += 97)
    {
        for (int32_t height = 1; height <= 6000; height += 89)
        {
            const Size r = Wm::CapRequest({width, height});
            CHECK(r.width <= static_cast<int32_t>(Wire::MaxBufferSide));
            CHECK(r.height <= static_cast<int32_t>(Wire::MaxBufferSide));
            CHECK(uint64_t{static_cast<uint32_t>(r.width)} * static_cast<uint32_t>(r.height) * 4 *
                      2 <=
                  Wire::MaxMappedBytesPerClient);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// The tracker (design 1.5)

namespace
{

constexpr Wm::ResizeAnchor TopLeft{0, 0};
constexpr Wm::ResizeAnchor Right{1000, 0};

// A tracker that has a request outstanding, sent with serial 7, for a 400x300 frame (398x266
// content with a 1 px border) over a window that was 322x234.
Wm::ResizeTracker Requested(int64_t now = 1000, Wm::ResizeAnchor anchor = TopLeft)
{
    Wm::ResizeTracker tracker;
    tracker.Start({322, 234}, false, {0, 0}, 0);
    REQUIRE(tracker.Want({400, 300}, true, {398, 266}, anchor, true, now));
    tracker.Sent(7);
    return tracker;
}

} // namespace

TEST_CASE("a size change makes one request, sent and answered by serial", "[wm][resize]")
{
    Wm::ResizeTracker tracker;
    tracker.Start({322, 234}, false, {0, 0}, 0);
    CHECK_FALSE(tracker.Pending());
    CHECK(tracker.Wanted() == Size{322, 234});
    // The same size, or a change the client's buffer already has, asks for nothing.
    CHECK_FALSE(tracker.Want({322, 234}, true, {320, 200}, TopLeft, true, 10));
    CHECK_FALSE(tracker.Want({330, 234}, false, {328, 200}, TopLeft, true, 10));
    CHECK_FALSE(tracker.Pending());
    CHECK(tracker.Wanted() == Size{330, 234});
    CHECK(tracker.Draw({5, 6, 330, 234}) == Rectangle{5, 6, 330, 234});

    CHECK(tracker.Want({400, 300}, true, {398, 266}, TopLeft, true, 20));
    CHECK(tracker.Pending());
    CHECK(tracker.Unsent());
    CHECK(tracker.Content() == Size{398, 266});
    tracker.Sent(5);
    CHECK_FALSE(tracker.Unsent());
    CHECK(tracker.Serial() == 5);
    CHECK(tracker.Waiting());
    // It shows the size that was drawn, not the one wanted.
    CHECK(tracker.Shown() == Size{330, 234});
    CHECK(tracker.Draw({5, 6, 400, 300}) == Rectangle{5, 6, 330, 234});
    CHECK(tracker.Deadline() == 20 + Wm::ResizePatience);

    // Sent only counts once.
    tracker.Sent(9);
    CHECK(tracker.Serial() == 5);
}

TEST_CASE("only one request is outstanding; the newest wish is remembered and sent at the answer",
          "[wm][resize]")
{
    Wm::ResizeTracker tracker = Requested();
    // Fifty more wishes, none a request.
    for (int32_t width = 401; width < 451; ++width)
    {
        CHECK_FALSE(tracker.Want({width, 300}, true, {width - 2, 266}, TopLeft, true, 1010));
        CHECK(tracker.Serial() == 7);
        CHECK(tracker.Content() == Size{398, 266});
    }
    CHECK(tracker.Wanted() == Size{450, 300});
    // The answer arrives with the buffer of the first request: the newest wish goes out now.
    const Wm::ResizeTracker::Outcome outcome = tracker.Commit(7, {400, 300}, true, 1100);
    CHECK(outcome.resolved);
    CHECK(outcome.resend);
    CHECK(tracker.Pending());
    CHECK(tracker.Unsent());
    CHECK(tracker.Content() == Size{448, 266});
    CHECK(tracker.Shown() == Size{400, 300});
    CHECK(tracker.Deadline() == 1100 + Wm::ResizePatience);
    tracker.Sent(8);
    // And that one's answer is the last.
    const Wm::ResizeTracker::Outcome last = tracker.Commit(8, {450, 300}, true, 1200);
    CHECK(last.resolved);
    CHECK_FALSE(last.resend);
    CHECK_FALSE(tracker.Pending());
}

TEST_CASE("an answer reports when its size was first wanted, not when its request went out",
          "[wm][resize][stats]")
{
    Wm::ResizeTracker tracker;
    tracker.Start({322, 234}, false, {0, 0}, 0);
    CHECK(tracker.Want({400, 300}, true, {398, 266}, TopLeft, true, 100));
    tracker.Sent(1);
    // Two newer wishes wait behind the request; the first one's time is the later size's.
    CHECK_FALSE(tracker.Want({420, 300}, true, {418, 266}, TopLeft, true, 120));
    CHECK_FALSE(tracker.Want({440, 300}, true, {438, 266}, TopLeft, true, 130));
    const Wm::ResizeTracker::Outcome first = tracker.Commit(1, {400, 300}, true, 150);
    CHECK(first.resolved);
    CHECK(first.resend);
    CHECK(first.asked_at == 100);
    tracker.Sent(2);
    const Wm::ResizeTracker::Outcome second = tracker.Commit(2, {440, 300}, true, 190);
    CHECK(second.resolved);
    CHECK_FALSE(second.resend);
    CHECK(second.asked_at == 120);
    // The wish after that starts its own time.
    CHECK(tracker.Want({460, 300}, true, {458, 266}, TopLeft, true, 300));
    tracker.Sent(3);
    CHECK(tracker.Commit(3, {460, 300}, true, 320).asked_at == 300);
}

TEST_CASE("a commit resolves from the request's serial on, and an older one only shows its size",
          "[wm][resize]")
{
    // Rule 2: the serial is an acknowledgement, and a later one counts too.
    for (const uint32_t serial : {7U, 8U, 100U})
    {
        Wm::ResizeTracker tracker = Requested();
        const Wm::ResizeTracker::Outcome outcome = tracker.Commit(serial, {400, 300}, true, 1050);
        CHECK(outcome.resolved);
        CHECK_FALSE(outcome.resend);
        CHECK_FALSE(tracker.Pending());
        CHECK_FALSE(tracker.Forced());
        CHECK(tracker.Deadline() == -1);
    }
    // Rule 4: an older serial, a commit with no serial at all, shows the buffer's size and
    // leaves the request.
    for (const uint32_t serial : {0U, 1U, 6U})
    {
        Wm::ResizeTracker tracker = Requested();
        const Wm::ResizeTracker::Outcome outcome = tracker.Commit(serial, {330, 250}, true, 1050);
        CHECK_FALSE(outcome.resolved);
        CHECK_FALSE(outcome.resend);
        CHECK(tracker.Pending());
        CHECK(tracker.Waiting());
        CHECK(tracker.Serial() == 7);
        CHECK(tracker.Shown() == Size{330, 250});
        CHECK(tracker.Draw({0, 0, 400, 300}) == Rectangle{0, 0, 330, 250});
        // The patience runs from the request, not from the commit.
        CHECK(tracker.Deadline() == 1000 + Wm::ResizePatience);
    }
    // A commit with nothing outstanding does nothing here.
    Wm::ResizeTracker idle;
    idle.Start({322, 234}, false, {0, 0}, 0);
    const Wm::ResizeTracker::Outcome none = idle.Commit(5, {10, 10}, true, 0);
    CHECK_FALSE(none.resolved);
    CHECK_FALSE(idle.Pending());
}

TEST_CASE("the answer is final: a client that keeps its size stays, a resend is only for a wish "
          "the answer is not",
          "[wm][resize]")
{
    // Answered with the old buffer: resolved, shown is that size, nothing more is asked.
    Wm::ResizeTracker tracker = Requested();
    const Wm::ResizeTracker::Outcome refused = tracker.Commit(7, {322, 234}, true, 1020);
    CHECK(refused.resolved);
    CHECK_FALSE(refused.resend);
    CHECK(tracker.Shown() == Size{322, 234});
    CHECK_FALSE(tracker.Pending());
    CHECK_FALSE(tracker.Waiting());

    // A wish that the buffer that arrived already is needs no new request.
    Wm::ResizeTracker same = Requested();
    CHECK_FALSE(same.Want({322 + 40, 234 + 40}, true, {360, 240}, TopLeft, true, 1010));
    const Wm::ResizeTracker::Outcome met = same.Commit(7, {362, 274}, true, 1020);
    CHECK(met.resolved);
    CHECK_FALSE(met.resend);

    // A wish for the size just asked for is no new request either.
    Wm::ResizeTracker again = Requested();
    CHECK_FALSE(again.Want({410, 300}, true, {408, 266}, TopLeft, true, 1010));
    CHECK_FALSE(again.Want({400, 300}, true, {398, 266}, TopLeft, true, 1015));
    const Wm::ResizeTracker::Outcome back = again.Commit(7, {400, 300}, true, 1020);
    CHECK(back.resolved);
    CHECK_FALSE(back.resend);
}

TEST_CASE("after 250 ms a request is forced: the window follows the wish and nothing is sent more",
          "[wm][resize]")
{
    Wm::ResizeTracker tracker = Requested(1000);
    CHECK(tracker.Deadline() == 1250);
    CHECK_FALSE(tracker.Tick(1249));
    CHECK(tracker.Waiting());
    CHECK_FALSE(tracker.Tick(900));
    CHECK(tracker.Tick(1250));
    CHECK(tracker.Forced());
    CHECK(tracker.Pending());
    CHECK_FALSE(tracker.Waiting());
    CHECK(tracker.Deadline() == -1);
    CHECK_FALSE(tracker.Tick(2000));
    // Shown is the wish at once, and follows it.
    CHECK(tracker.Draw({1, 2, 400, 300}) == Rectangle{1, 2, 400, 300});
    CHECK_FALSE(tracker.Want({500, 320}, true, {498, 286}, TopLeft, true, 1300));
    CHECK(tracker.Draw({1, 2, 500, 320}) == Rectangle{1, 2, 500, 320});
    CHECK(tracker.Content() == Size{398, 266});
    CHECK(tracker.Serial() == 7);
    // The late answer: the buffer shows, then the newest wish is asked for.
    const Wm::ResizeTracker::Outcome late = tracker.Commit(7, {400, 300}, true, 1400);
    CHECK(late.resolved);
    CHECK(late.resend);
    CHECK_FALSE(tracker.Forced());
    CHECK(tracker.Waiting());
    CHECK(tracker.Content() == Size{498, 286});
    CHECK(tracker.Shown() == Size{400, 300});
    CHECK(tracker.Deadline() == 1400 + Wm::ResizePatience);
}

TEST_CASE("a window that is not on the screen does not wait", "[wm][resize]")
{
    Wm::ResizeTracker tracker;
    tracker.Start({322, 234}, false, {0, 0}, 0);
    CHECK(tracker.Want({400, 300}, true, {398, 266}, TopLeft, false, 100));
    CHECK(tracker.Pending());
    CHECK(tracker.Forced());
    CHECK_FALSE(tracker.Waiting());
    CHECK(tracker.Deadline() == -1);
    CHECK(tracker.Draw({0, 0, 400, 300}) == Rectangle{0, 0, 400, 300});
    tracker.Sent(2);

    // Leaving the screen while one waits forces it.
    Wm::ResizeTracker waiting = Requested();
    CHECK(waiting.Waiting());
    waiting.Force();
    CHECK(waiting.Forced());
    CHECK(waiting.Deadline() == -1);
    // Nothing to force when nothing is outstanding.
    Wm::ResizeTracker idle;
    idle.Start({322, 234}, false, {0, 0}, 0);
    idle.Force();
    CHECK_FALSE(idle.Forced());
}

TEST_CASE("a first frame the policy cut asks for its size at once", "[wm][resize]")
{
    Wm::ResizeTracker tracker;
    tracker.Start({700, 500}, true, {698, 466}, 40);
    CHECK(tracker.Pending());
    CHECK(tracker.Unsent());
    CHECK(tracker.Content() == Size{698, 466});
    // It is drawn cut already, so waiting shows the same frame.
    CHECK(tracker.Draw({24, 40, 700, 500}) == Rectangle{24, 40, 700, 500});
    tracker.Sent(2);
    // An answer with the full buffer: the frame stays the policy's cut one in the tracker's eyes
    // (the buffer's natural frame is shown, the manager decides what to keep).
    const Wm::ResizeTracker::Outcome outcome = tracker.Commit(2, {700, 500}, true, 60);
    CHECK(outcome.resolved);
    CHECK_FALSE(outcome.resend);
}

TEST_CASE("a west or north drag keeps the opposite edge to the pixel while the buffer is old",
          "[wm][resize]")
{
    // The right edge of the wished frame stays the right edge of the shown one.
    for (int32_t wanted_width = 240; wanted_width <= 500; wanted_width += 13)
    {
        Wm::ResizeTracker tracker;
        tracker.Start({322, 234}, false, {0, 0}, 0);
        const Wm::ResizeAnchor anchor{1000, 1000};
        CHECK(tracker.Want({wanted_width, 300}, true, {wanted_width - 2, 266}, anchor, true, 10));
        const Rectangle wanted{1000 - wanted_width, 700 - 300, wanted_width, 300};
        const Rectangle drawn = tracker.Draw(wanted);
        CHECK(drawn.x + drawn.width == wanted.x + wanted.width);
        CHECK(drawn.y + drawn.height == wanted.y + wanted.height);
        CHECK(drawn.width == 322);
        CHECK(drawn.height == 234);
        // Another buffer size arrives with an older serial: the edge still does not move.
        tracker.Sent(2);
        tracker.Commit(1, {300, 200}, true, 20);
        const Rectangle again = tracker.Draw(wanted);
        CHECK(again.x + again.width == wanted.x + wanted.width);
        CHECK(again.y + again.height == wanted.y + wanted.height);
        CHECK(again.width == 300);
        CHECK(again.height == 200);
    }
    // An east or south drag keeps the top-left, and a ratio keeps the pointer's fraction.
    Wm::ResizeTracker east = Requested(1000, TopLeft);
    const Rectangle kept = east.Draw({50, 60, 400, 300});
    CHECK(kept.x == 50);
    CHECK(kept.y == 60);
    Wm::ResizeTracker half;
    half.Start({400, 300}, false, {0, 0}, 0);
    CHECK(half.Want({200, 300}, true, {198, 266}, {500, 0}, true, 10));
    CHECK(half.Draw({100, 0, 200, 300}) == Rectangle{0, 0, 400, 300});
}

TEST_CASE("the tracker follows a model over random wishes, commits and timeouts", "[wm][resize]")
{
    std::mt19937 random(0x40a2b);
    // The model: what must be true after each step, from the rules alone.
    for (int round = 0; round < 40; ++round)
    {
        Wm::ResizeTracker tracker;
        Size wanted{322, 234};
        tracker.Start(wanted, false, {0, 0}, 0);
        bool pending = false;
        bool forced = false;
        bool unsent = false;
        uint32_t serial = 0;
        uint32_t next_serial = 1;
        int64_t sent_at = 0;
        Size requested = wanted;
        Size content{0, 0};
        Size shown = wanted;
        int64_t now = 0;
        int requests = 0;
        int outstanding = 0;
        const Wm::ResizeAnchor anchors[] = {{0, 0}, {1000, 0}, {0, 1000}, {1000, 1000}, {500, 0}};
        Wm::ResizeAnchor anchor{};

        for (int step = 0; step < 2500; ++step)
        {
            now += static_cast<int64_t>(random() % 40);
            switch (random() % 8)
            {
            case 0:
            case 1:
            case 2: // a wish
            {
                const Size frame{static_cast<int32_t>(240 + random() % 600),
                                 static_cast<int32_t>(160 + random() % 400)};
                const bool request = random() % 4 != 0;
                const bool on_screen = random() % 6 != 0;
                anchor = anchors[random() % 5];
                const Size wish_content{frame.width - 2, frame.height - 34};
                const bool before = pending;
                const bool made =
                    tracker.Want(frame, request, wish_content, anchor, on_screen, now);
                if (frame == wanted)
                {
                    REQUIRE_FALSE(made);
                    break;
                }
                const Size drawn = pending && !forced ? shown : wanted;
                wanted = frame;
                if (before || !request)
                {
                    REQUIRE_FALSE(made);
                    if (!before)
                    {
                        shown = frame;
                    }
                    break;
                }
                REQUIRE(made);
                shown = drawn;
                pending = true;
                unsent = true;
                forced = !on_screen;
                requested = wanted;
                content = wish_content;
                sent_at = now;
                serial = 0;
                ++requests;
                ++outstanding;
                break;
            }
            case 3: // the Configure goes
                if (unsent)
                {
                    tracker.Sent(next_serial);
                    serial = next_serial++;
                    unsent = false;
                }
                break;
            case 4:
            case 5: // a commit, from any serial up to the newest assigned
            {
                const uint32_t named = static_cast<uint32_t>(random() % (next_serial + 1));
                const Size natural{static_cast<int32_t>(140 + random() % 700),
                                   static_cast<int32_t>(35 + random() % 500)};
                const bool on_screen = random() % 6 != 0;
                const Wm::ResizeTracker::Outcome outcome =
                    tracker.Commit(named, natural, on_screen, now);
                if (!pending)
                {
                    REQUIRE_FALSE(outcome.resolved);
                    REQUIRE_FALSE(outcome.resend);
                    break;
                }
                shown = natural;
                if (unsent || named < serial)
                {
                    REQUIRE_FALSE(outcome.resolved);
                    break;
                }
                REQUIRE(outcome.resolved);
                --outstanding;
                pending = false;
                forced = false;
                const bool resend = wanted != requested && wanted != natural;
                REQUIRE(outcome.resend == resend);
                if (resend)
                {
                    pending = true;
                    unsent = true;
                    forced = !on_screen;
                    requested = wanted;
                    sent_at = now;
                    serial = 0;
                    ++requests;
                    ++outstanding;
                    content = tracker.Content();
                }
                break;
            }
            case 6: // time
            {
                const bool fired = tracker.Tick(now);
                const bool expect = pending && !forced && now - sent_at >= Wm::ResizePatience;
                REQUIRE(fired == expect);
                forced = forced || expect;
                break;
            }
            default: // left the screen
                tracker.Force();
                forced = forced || pending;
                break;
            }

            // I7: never more than one outstanding.
            REQUIRE(outstanding >= 0);
            REQUIRE(outstanding <= 1);
            REQUIRE(tracker.Pending() == pending);
            REQUIRE(tracker.Forced() == forced);
            REQUIRE(tracker.Unsent() == unsent);
            REQUIRE(tracker.Waiting() == (pending && !forced));
            REQUIRE(tracker.Wanted() == wanted);
            REQUIRE(tracker.Deadline() == (pending && !forced ? sent_at + Wm::ResizePatience : -1));
            if (pending)
            {
                REQUIRE(tracker.Content() == content);
            }
            // Forced never outlives the request.
            REQUIRE((!forced || pending));
            // The drawn frame: the wish itself unless waiting; anchored inside it, and when the
            // anchor holds a far edge, that edge never moves, so the old buffer never jumps.
            const Rectangle place{300, 200, wanted.width, wanted.height};
            const Rectangle drawn = tracker.Draw(place);
            if (!(pending && !forced))
            {
                REQUIRE(drawn == place);
            }
            else
            {
                REQUIRE(Size{drawn.width, drawn.height} == shown);
                if (tracker.Anchor().x == 1000)
                {
                    REQUIRE(drawn.x + drawn.width == place.x + place.width);
                }
                if (tracker.Anchor().x == 0)
                {
                    REQUIRE(drawn.x == place.x);
                }
                if (tracker.Anchor().y == 1000)
                {
                    REQUIRE(drawn.y + drawn.height == place.y + place.height);
                }
                if (tracker.Anchor().y == 0)
                {
                    REQUIRE(drawn.y == place.y);
                }
            }
        }
        REQUIRE(requests > 0);
    }
}

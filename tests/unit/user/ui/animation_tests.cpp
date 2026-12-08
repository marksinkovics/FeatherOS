#include <catch2/catch_test_macros.hpp>

#include "user/ui/animation.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/timer.h"
#include "user/ui/window.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace UI = FeatherOS::UI;

namespace
{

// The cubic Bezier of CSS, in doubles; the toolkit itself has none (I1).
double ReferenceBezier(double s, double p1, double p2)
{
    const double u = 1.0 - s;
    return 3 * u * u * s * p1 + 3 * u * s * s * p2 + s * s * s;
}

double ReferenceEase(double time, const UI::Easing& easing)
{
    double low = 0.0;
    double high = 1.0;
    for (int step = 0; step < 80; ++step)
    {
        const double middle = (low + high) / 2;
        if (ReferenceBezier(middle, easing.x1 / 1000.0, easing.x2 / 1000.0) < time)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    return ReferenceBezier((low + high) / 2, easing.y1 / 1000.0, easing.y2 / 1000.0);
}

double Distance(int32_t value, double reference)
{
    const double difference = value - reference * 1000.0;
    return difference < 0 ? -difference : difference;
}

} // namespace

TEST_CASE("ui animation the easing is the design's (.2, .7, .2, 1)", "[ui]")
{
    const UI::Easing easing = UI::StandardEasing();
    CHECK(easing.x1 == 200);
    CHECK(easing.y1 == 700);
    CHECK(easing.x2 == 200);
    CHECK(easing.y2 == 1000);
}

TEST_CASE("ui animation the eased progress is within a thousandth of a double reference",
          "[ui]")
{
    // The design's curve is written out, not taken from the toolkit, so a wrong constant shows.
    const UI::Easing curves[] = {{200, 700, 200, 1000}, {250, 100, 250, 1000}, {0, 0, 1000, 1000},
                                 {420, 0, 580, 1000},   {0, 0, 580, 1000},     {1000, 0, 0, 1000}};
    for (const UI::Easing& curve : curves)
    {
        double worst = 0;
        for (int32_t point = 0; point <= 1000; ++point)
        {
            const double reference = ReferenceEase(point / 1000.0, curve);
            worst = std::max(worst, Distance(UI::Ease(point, curve), reference));
        }
        INFO("curve " << curve.x1 << " " << curve.y1 << " " << curve.x2 << " " << curve.y2);
        CHECK(worst <= 1.0);
    }
    // 1000 points of the toolkit's standard curve against the design's, none 1/1000 away.
    const UI::Easing design{200, 700, 200, 1000};
    for (int32_t point = 0; point < 1000; ++point)
    {
        INFO("point " << point);
        CHECK(Distance(UI::Ease(point, UI::StandardEasing()), ReferenceEase(point / 1000.0, design)) <=
              1.0);
    }
}

TEST_CASE("ui animation the easing is exact at both ends and monotone", "[ui]")
{
    const UI::Easing curves[] = {UI::StandardEasing(), {250, 100, 250, 1000}, {420, 0, 580, 1000}};
    for (const UI::Easing& curve : curves)
    {
        CHECK(UI::Ease(0, curve) == 0);
        CHECK(UI::Ease(1000, curve) == 1000);
        CHECK(UI::Ease(-5, curve) == 0);
        CHECK(UI::Ease(5000, curve) == 1000);
        int32_t previous = 0;
        for (int32_t point = 0; point <= 1000; ++point)
        {
            const int32_t value = UI::Ease(point, curve);
            CHECK(value >= previous);
            CHECK(value <= 1000);
            previous = value;
        }
    }
}

TEST_CASE("ui animation the standard curve is fast early: the axes are not swapped", "[ui]")
{
    // At a tenth of the time the design's curve is far along; its transpose is not.
    CHECK(UI::Ease(100, UI::StandardEasing()) > 300);
    CHECK(UI::Ease(500, UI::StandardEasing()) > 800);
    const UI::Easing transposed{200, 200, 700, 1000};
    CHECK(UI::Ease(100, transposed) < 200);
}

TEST_CASE("ui animation a value runs from its start to its end and holds there", "[ui]")
{
    const UI::Animation animation(100, 1100, 120, 1000);
    CHECK(animation.Value(0) == 100);
    CHECK(animation.Value(1000) == 100);
    CHECK(animation.Running(1000));
    CHECK(animation.Running(1119));
    CHECK_FALSE(animation.Running(1120));
    CHECK(animation.Value(1120) == 1100);
    CHECK(animation.Value(999999) == 1100);
    CHECK(animation.Target() == 1100);
    int32_t previous = 100;
    for (uint64_t now = 1000; now <= 1120; ++now)
    {
        const int32_t value = animation.Value(now);
        CHECK(value >= previous);
        previous = value;
    }
    CHECK(animation.Value(1060) > 600);
}

TEST_CASE("ui animation works downwards, rounds to the nearest and never clamps", "[ui]")
{
    const UI::Animation down(1000, 0, 100, 0);
    CHECK(down.Value(0) == 1000);
    CHECK(down.Value(100) == 0);
    int32_t previous = 1000;
    for (uint64_t now = 0; now <= 100; ++now)
    {
        CHECK(down.Value(now) <= previous);
        previous = down.Value(now);
    }
    const UI::Animation negative(-300, 700, 100, 0);
    CHECK(negative.Value(0) == -300);
    CHECK(negative.Value(100) == 700);
    CHECK(negative.Value(50) > 0);
    const UI::Animation linear(0, 1000, 1000, 0, false, {0, 0, 1000, 1000});
    for (uint64_t now = 0; now <= 1000; now += 37)
    {
        CHECK(linear.Value(now) >= static_cast<int32_t>(now) - 1);
        CHECK(linear.Value(now) <= static_cast<int32_t>(now) + 1);
    }
    const UI::Animation huge(INT32_MIN, INT32_MAX, 10, 0);
    CHECK(huge.Value(10) == INT32_MAX);
    CHECK(huge.Value(0) == INT32_MIN);
    const UI::Animation instant(5, 9, 0, 50);
    CHECK(instant.Value(50) == 9);
    CHECK_FALSE(instant.Running(50));
}

TEST_CASE("ui animation reduce motion jumps to the end", "[ui]")
{
    const UI::Animation animation(0, 1000, 120, 500, true);
    CHECK(animation.Value(500) == 1000);
    CHECK_FALSE(animation.Running(500));

    UI::Animation moving(0, 1000, 120, 0);
    CHECK(moving.Running(10));
    moving.Retarget(0, 120, 60, true);
    CHECK(moving.Value(60) == 0);
    CHECK_FALSE(moving.Running(60));
}

TEST_CASE("ui animation a retarget starts from where the value is", "[ui]")
{
    UI::Animation animation(0, 1000, 120, 0);
    const int32_t middle = animation.Value(60);
    animation.Retarget(0, 120, 60);
    CHECK(animation.Value(60) == middle);
    CHECK(animation.Value(180) == 0);
    animation.Jump(42);
    CHECK(animation.Value(0) == 42);
    CHECK(animation.Value(1000000) == 42);
    CHECK_FALSE(animation.Running(0));
}

TEST_CASE("ui animation a clock that goes backwards holds the first value", "[ui]")
{
    const UI::Animation animation(10, 20, 100, 1000);
    CHECK(animation.Value(500) == 10);
    CHECK(animation.Value(0) == 10);
}

namespace
{

struct Timers
{
    UI::TimerQueue queue;
    std::vector<int> order;

    uint32_t Once(uint64_t now, uint64_t delay, int tag)
    {
        return queue.Add(now, delay, 0, [this, tag] { order.push_back(tag); }, nullptr);
    }
};

} // namespace

TEST_CASE("ui animation timers fire in deadline order, and in creation order at the same deadline",
          "[ui]")
{
    Timers timers;
    timers.Once(0, 30, 3);
    timers.Once(0, 10, 1);
    timers.Once(0, 20, 2);
    timers.Once(0, 30, 4);
    timers.Once(0, 10, 0);
    uint64_t next = 0;
    REQUIRE(timers.queue.Next(&next));
    CHECK(next == 10);
    CHECK(timers.queue.Run(9) == 0);
    CHECK(timers.queue.Run(100) == 5);
    CHECK(timers.order == std::vector<int>{1, 0, 2, 3, 4});
    CHECK(timers.queue.Count() == 0);
    CHECK_FALSE(timers.queue.Next(&next));
    CHECK(timers.queue.Run(1000) == 0);
}

TEST_CASE("ui animation a timer fires at its deadline and only once", "[ui]")
{
    Timers timers;
    timers.Once(100, 50, 1);
    CHECK(timers.queue.Run(149) == 0);
    CHECK(timers.queue.Run(150) == 1);
    CHECK(timers.queue.Run(151) == 0);
}

TEST_CASE("ui animation cancelling stops a timer, from outside and inside a callback", "[ui]")
{
    Timers timers;
    const uint32_t first = timers.Once(0, 10, 1);
    uint32_t second = 0;
    uint32_t third = 0;
    second = timers.queue.Add(
        0, 20, 0,
        [&]
        {
            timers.order.push_back(2);
            CHECK(timers.queue.Cancel(third));
            CHECK_FALSE(timers.queue.Cancel(second));
        },
        nullptr);
    third = timers.Once(0, 30, 3);
    CHECK(timers.queue.Cancel(first));
    CHECK_FALSE(timers.queue.Cancel(first));
    CHECK_FALSE(timers.queue.Cancel(0));
    CHECK(timers.queue.Run(100) == 2 - 1);
    CHECK(timers.order == std::vector<int>{2});
    CHECK(timers.queue.Count() == 0);
}

TEST_CASE("ui animation a timer added by a callback waits for the next run", "[ui]")
{
    Timers timers;
    int runs = 0;
    timers.queue.Add(
        0, 0, 0,
        [&]
        {
            ++runs;
            timers.Once(0, 0, 9);
        },
        nullptr);
    CHECK(timers.queue.Run(0) == 1);
    CHECK(runs == 1);
    CHECK(timers.order.empty());
    CHECK(timers.queue.Run(0) == 1);
    CHECK(timers.order == std::vector<int>{9});
}

TEST_CASE("ui animation a callback that always adds a timer still ends the run", "[ui]")
{
    UI::TimerQueue queue;
    int runs = 0;
    std::function<void()> again = [&]
    {
        ++runs;
        queue.Add(0, 0, 0, again, nullptr);
    };
    queue.Add(0, 0, 0, again, nullptr);
    for (int round = 1; round <= 5; ++round)
    {
        CHECK(queue.Run(0) == 1);
        CHECK(runs == round);
    }
}

TEST_CASE("ui animation a repeating timer keeps its period and does not catch up in a burst",
          "[ui]")
{
    UI::TimerQueue queue;
    int fired = 0;
    const uint32_t id = queue.Add(0, 10, 10, [&] { ++fired; }, nullptr);
    CHECK(queue.Run(10) == 1);
    CHECK(queue.Run(19) == 0);
    CHECK(queue.Run(25) == 1);
    uint64_t next = 0;
    REQUIRE(queue.Next(&next));
    CHECK(next == 30);
    // A long stall is one firing, then the cadence goes on from the time it ended.
    CHECK(queue.Run(100000) == 1);
    CHECK(fired == 3);
    REQUIRE(queue.Next(&next));
    CHECK(next == 100010);
    CHECK(queue.Run(100000) == 0);
    CHECK(queue.Cancel(id));
    CHECK(queue.Run(1000000) == 0);
}

TEST_CASE("ui animation a repeating timer can cancel itself and has a period of at least 1",
          "[ui]")
{
    UI::TimerQueue queue;
    int fired = 0;
    uint32_t id = 0;
    id = queue.Add(0, 0, 5, [&] { if (++fired == 2) queue.Cancel(id); }, nullptr);
    CHECK(queue.Run(0) == 1);
    CHECK(queue.Run(5) == 1);
    CHECK(queue.Run(10) == 0);
    CHECK(fired == 2);

    int fast = 0;
    queue.Add(0, 0, 0 + 1, [&] { ++fast; }, nullptr);
    CHECK(queue.Run(50) == 1);
    CHECK(fast == 1);
}

TEST_CASE("ui animation a clock that goes backwards keeps every timer's remaining time", "[ui]")
{
    Timers timers;
    timers.Once(1000, 100, 1);
    CHECK(timers.queue.Run(1050) == 0);
    // The clock jumps back by 1000: 50 ms are still to go, not 1050.
    CHECK(timers.queue.Run(50) == 0);
    uint64_t next = 0;
    REQUIRE(timers.queue.Next(&next));
    CHECK(next == 100);
    CHECK(timers.queue.Run(99) == 0);
    CHECK(timers.queue.Run(100) == 1);

    // A jump forward fires what is due once.
    Timers jump;
    jump.Once(0, 10, 1);
    jump.queue.Add(0, 20, 20, [&] { jump.order.push_back(2); }, nullptr);
    CHECK(jump.queue.Run(1000000) == 2);
    CHECK(jump.queue.Run(1000000) == 0);
    CHECK(jump.order == std::vector<int>{1, 2});
}

TEST_CASE("ui animation timers never overflow", "[ui]")
{
    UI::TimerQueue queue;
    bool fired = false;
    queue.Add(UINT64_MAX - 5, UINT64_MAX, 0, [&] { fired = true; }, nullptr);
    CHECK(queue.Run(UINT64_MAX - 1) == 0);
    CHECK(queue.Run(UINT64_MAX) == 1);
    CHECK(fired);
    int repeats = 0;
    queue.Add(UINT64_MAX - 1, 0, UINT64_MAX, [&] { ++repeats; }, nullptr);
    CHECK(queue.Run(UINT64_MAX - 1) == 1);
    // The deadline saturates at the end of time; one run is still one firing.
    CHECK(queue.Run(UINT64_MAX) == 1);
    CHECK(repeats == 2);
}

TEST_CASE("ui animation ids are never 0 and are not reused while the timer exists", "[ui]")
{
    UI::TimerQueue queue;
    std::vector<uint32_t> ids;
    for (int index = 0; index < 100; ++index)
    {
        ids.push_back(queue.Add(0, 1000, 0, [] {}, nullptr));
    }
    for (size_t index = 0; index < ids.size(); ++index)
    {
        CHECK(ids[index] != 0);
        for (size_t other = index + 1; other < ids.size(); ++other)
        {
            CHECK(ids[index] != ids[other]);
        }
    }
}

TEST_CASE("ui animation timers cancel by owner", "[ui]")
{
    UI::TimerQueue queue;
    int one = 0;
    int two = 0;
    int mine = 0;
    queue.Add(0, 1, 0, [&] { ++one; }, &one);
    queue.Add(0, 1, 5, [&] { ++two; }, &two);
    queue.Add(0, 1, 0, [&] { ++mine; }, nullptr);
    CHECK(queue.CancelWhere([&](const void* owner) { return owner == &one || owner == &two; }) ==
          2);
    CHECK(queue.Run(10) == 1);
    CHECK(one + two == 0);
    CHECK(mine == 1);
}

namespace
{

// Animates a value on the clock through Animate() and OnAnimate, as a switch's knob will.
class Knob : public UI::Widget
{
public:
    Knob() : m_animation(0, 1000, 120, 0) {}

    void Start(int32_t to, uint64_t now)
    {
        m_animation.Retarget(to, 120, now, ReduceMotion());
        Animate();
        Invalidate();
    }

    bool OnAnimate(uint64_t now) override
    {
        ++frames;
        last = m_animation.Value(now);
        Invalidate();
        return m_animation.Running(now);
    }

    void Paint(FeatherOS::Graphics::Canvas& canvas, const UI::PaintContext&) override
    {
        canvas.FillRectangle({0, 0, Bounds().width, Bounds().height},
                             FeatherOS::Graphics::Rgb(0, 128, 255));
    }

    int32_t last = 0;
    int frames = 0;

private:
    UI::Animation m_animation;
};

struct Rig
{
    Rig() : host({40, 30}), window(host)
    {
        auto group = std::make_unique<UI::Widget>();
        auto child = std::make_unique<Knob>();
        child->Arrange({2, 2, 20, 10});
        knob = child.get();
        group->Add(std::move(child));
        window.GetRoot().SetContent(std::move(group));
        host.SetNow(0);
        Settle(0);
    }

    // Frames until the window asks for no more, as an application loop would.
    int Settle(uint64_t now)
    {
        int frames = 0;
        while (host.TakeFrameReady() && frames < 200)
        {
            window.Frame(now + static_cast<uint64_t>(frames) * 16);
            ++frames;
        }
        return frames;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Knob* knob = nullptr;
};

} // namespace

TEST_CASE("ui animation a window asks for frames while an animation runs and stops when it ends",
          "[ui]")
{
    Rig rig;
    const size_t before = rig.host.RequestCount();
    rig.knob->Start(1000, 0);
    CHECK(rig.window.Animating());
    CHECK(rig.host.RequestCount() == before + 1);
    // One outstanding request however many times it is asked.
    rig.knob->Start(1000, 0);
    rig.knob->Animate();
    CHECK(rig.host.RequestCount() == before + 1);

    int frames = 0;
    uint64_t now = 0;
    while (rig.host.TakeFrameReady())
    {
        REQUIRE(frames < 50);
        CHECK(rig.window.RequestOutstanding());
        rig.window.Frame(now);
        now += 16;
        ++frames;
        CHECK(rig.host.RequestCount() <= before + 1 + static_cast<size_t>(frames));
    }
    CHECK(frames >= 7);
    CHECK(frames <= 10);
    CHECK_FALSE(rig.window.Animating());
    CHECK(rig.knob->last == 1000);
    CHECK_FALSE(rig.window.RequestOutstanding());
    const size_t settled = rig.host.RequestCount();
    // Ended: further frame events ask for nothing.
    CHECK_FALSE(rig.window.Frame(now));
    CHECK(rig.host.RequestCount() == settled);
    CHECK_FALSE(rig.host.TakeFrameReady());
}

TEST_CASE("ui animation a frame asks for the next one only with damage, a layout or an animation",
          "[ui]")
{
    Rig rig;
    const size_t base = rig.host.RequestCount();
    CHECK_FALSE(rig.window.Frame(100));
    CHECK(rig.host.RequestCount() == base);
    CHECK_FALSE(rig.window.RequestOutstanding());

    // An animation that changes no pixels still asks for frames, one at a time.
    class Quiet : public UI::Widget
    {
    public:
        bool OnAnimate(uint64_t) override
        {
            return ++runs < 3;
        }

        int runs = 0;
    };
    auto quiet = std::make_unique<Quiet>();
    Quiet* pointer = quiet.get();
    rig.window.GetRoot().Content()->Add(std::move(quiet));
    rig.Settle(100);
    pointer->Animate();
    CHECK(rig.host.TakeFrameReady());
    for (int frame = 0; frame < 3; ++frame)
    {
        CHECK(rig.window.Animating());
        rig.window.Frame(200 + static_cast<uint64_t>(frame));
        if (frame < 2)
        {
            CHECK(rig.host.TakeFrameReady());
        }
    }
    CHECK(pointer->runs == 3);
    CHECK_FALSE(rig.window.Animating());
    CHECK_FALSE(rig.host.TakeFrameReady());
}

TEST_CASE("ui animation reduce motion ends an animation in the frame it starts", "[ui]")
{
    Rig rig;
    rig.window.SetReduceMotion(true);
    CHECK(rig.window.ReduceMotion());
    CHECK(rig.knob->ReduceMotion());
    rig.knob->Start(1000, 50);
    CHECK(rig.host.TakeFrameReady());
    CHECK(rig.window.Frame(50));
    CHECK(rig.knob->last == 1000);
    CHECK_FALSE(rig.window.Animating());
    CHECK_FALSE(rig.host.TakeFrameReady());

    // The theme event carries the flag.
    UI::HostEvent event;
    event.kind = UI::HostEventKind::ThemeChanged;
    event.theme = UI::ThemeId::Paper;
    event.reduce_motion = false;
    rig.window.Dispatch(event, 60);
    CHECK_FALSE(rig.window.ReduceMotion());
    CHECK(rig.window.GetRoot().GetTheme().id == UI::ThemeId::Paper);
}

TEST_CASE("ui animation a widget removed while animating gets no more frames", "[ui]")
{
    Rig rig;
    rig.knob->Start(1000, 0);
    CHECK(rig.window.Animating());
    Knob* knob = rig.knob;
    std::unique_ptr<UI::Widget> removed = rig.window.GetRoot().Content()->Remove(*knob);
    REQUIRE(removed != nullptr);
    CHECK_FALSE(rig.window.Animating());
    const int frames = knob->frames;
    rig.Settle(16);
    CHECK(knob->frames == frames);
}

TEST_CASE("ui animation timers of a window run in order, from the window's clock", "[ui]")
{
    UI::OffscreenHost host({10, 10});
    UI::Window window(host);
    std::vector<int> order;
    host.SetNow(1000);
    window.AddTimer(50, [&] { order.push_back(2); });
    window.AddTimer(10, [&] { order.push_back(1); });
    uint64_t next = 0;
    REQUIRE(window.NextTimerDeadline(&next));
    CHECK(next == 1010);
    CHECK(window.Run(1009) == 0);
    CHECK(window.Run(1100) == 2);
    CHECK(order == std::vector<int>{1, 2});
    CHECK_FALSE(window.NextTimerDeadline(&next));

    // A timer added inside a callback counts from the run's time.
    window.AddTimer(0, [&] { window.AddTimer(30, [&] { order.push_back(3); }); });
    CHECK(window.Run(5000) == 1);
    REQUIRE(window.NextTimerDeadline(&next));
    CHECK(next == 5030);
    const uint32_t repeating = window.AddRepeating(10, [&] { order.push_back(4); });
    CHECK(window.Run(5030) == 2);
    window.CancelTimer(repeating);
    CHECK(window.Run(5100) == 0);
}

#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wm/animation.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <random>
#include <vector>

namespace Wm = FeatherOS::Desktop::Wm;
namespace UI = FeatherOS::UI;

namespace
{

// An independent solver: the curve as CSS defines it, in doubles, by bisection.
double Bezier(double s, double p1, double p2)
{
    const double u = 1 - s;
    return 3 * u * u * s * p1 + 3 * u * s * s * p2 + s * s * s;
}

double Reference(double t, const UI::Easing& e)
{
    double low = 0;
    double high = 1;
    for (int step = 0; step < 80; ++step)
    {
        const double middle = (low + high) / 2;
        (Bezier(middle, e.x1 / 1000.0, e.x2 / 1000.0) < t ? low : high) = middle;
    }
    return Bezier((low + high) / 2, e.y1 / 1000.0, e.y2 / 1000.0);
}

Wm::Timeline Slide(int32_t from_x, int32_t to_x, int64_t duration, const char* name = "slide")
{
    Wm::Timeline timeline;
    timeline.name = name;
    timeline.duration = duration;
    timeline.from.rectangle = {from_x, 0, 100, 50};
    timeline.to.rectangle = {to_x, 40, 200, 150};
    timeline.from.opacity = 0;
    timeline.to.opacity = 255;
    return timeline;
}

std::vector<Wm::Step> Advanced(Wm::Animator& animator, int64_t now)
{
    std::vector<Wm::Step> steps;
    animator.Advance(now, &steps);
    return steps;
}

} // namespace

TEST_CASE("the three curves are the design's and match CSS at reference points",
          "[wm][animation]")
{
    REQUIRE(Wm::EasingOf(Wm::Curve::Standard).x1 == 200);
    REQUIRE(Wm::EasingOf(Wm::Curve::Standard).y1 == 700);
    REQUIRE(Wm::EasingOf(Wm::Curve::Standard).x2 == 200);
    REQUIRE(Wm::EasingOf(Wm::Curve::Standard).y2 == 1000);
    const UI::Easing flight = Wm::EasingOf(Wm::Curve::Flight);
    REQUIRE((flight.x1 == 400 && flight.y1 == 0 && flight.x2 == 200 && flight.y2 == 1000));
    const UI::Easing preview = Wm::EasingOf(Wm::Curve::Preview);
    REQUIRE((preview.x1 == 250 && preview.y1 == 100 && preview.x2 == 250 && preview.y2 == 1000));

    // Pinned from an independent solver, in thousandths at t = 0, 0.1, ... 1.
    const int32_t pinned[3][11] = {
        {0, 359, 638, 793, 878, 930, 961, 981, 992, 998, 1000},
        {0, 26, 134, 367, 614, 776, 876, 938, 975, 994, 1000},
        {0, 95, 295, 513, 683, 802, 885, 941, 976, 994, 1000},
    };
    const Wm::Curve curves[3] = {Wm::Curve::Standard, Wm::Curve::Flight, Wm::Curve::Preview};
    for (int curve = 0; curve < 3; ++curve)
    {
        for (int tenth = 0; tenth <= 10; ++tenth)
        {
            const int32_t value = UI::Ease(tenth * 100, Wm::EasingOf(curves[curve]));
            INFO("curve " << curve << " t " << tenth * 100);
            REQUIRE(std::abs(value - pinned[curve][tenth]) <= 1);
        }
        for (int32_t t = 0; t <= 1000; t += 7)
        {
            const double want = Reference(t / 1000.0, Wm::EasingOf(curves[curve])) * 1000;
            INFO("curve " << curve << " t " << t);
            REQUIRE(std::abs(UI::Ease(t, Wm::EasingOf(curves[curve])) - want) <= 1.0);
        }
    }
}

TEST_CASE("a coordinate is from + (to - from) * t / 1000, rounded half away from zero",
          "[wm][animation]")
{
    REQUIRE(Wm::Interpolate(0, 5, 100) == 1);   // 0.5
    REQUIRE(Wm::Interpolate(0, -5, 100) == -1); // -0.5
    REQUIRE(Wm::Interpolate(0, 5, 99) == 0);    // 0.495
    REQUIRE(Wm::Interpolate(0, -5, 99) == 0);
    REQUIRE(Wm::Interpolate(10, 20, 0) == 10);
    REQUIRE(Wm::Interpolate(10, 20, 1000) == 20);
    REQUIRE(Wm::Interpolate(20, 10, 500) == 15);
    REQUIRE(Wm::Interpolate(7, 7, 333) == 7);
    // An overshoot of the curve is not cut.
    REQUIRE(Wm::Interpolate(0, 100, 1100) == 110);
    REQUIRE(Wm::Interpolate(0, 100, -100) == -10);
    // 64-bit arithmetic: the whole range at full and over-full progress.
    REQUIRE(Wm::Interpolate(INT32_MIN, INT32_MAX, 1000) == INT32_MAX);
    REQUIRE(Wm::Interpolate(INT32_MAX, INT32_MIN, 1000) == INT32_MIN);
    REQUIRE(Wm::Interpolate(INT32_MIN, INT32_MAX, 0) == INT32_MIN);

    const Wm::Timeline timeline = Slide(0, 100, 100);
    const Wm::Pose half = Wm::Interpolate(timeline.from, timeline.to, 500);
    REQUIRE(half.rectangle.x == 50);
    REQUIRE(half.rectangle.y == 20);
    REQUIRE(half.rectangle.width == 150);
    REQUIRE(half.rectangle.height == 100);
    REQUIRE(half.opacity == 128);
}

TEST_CASE("a timeline follows the clock: start, middle, end, and an ended one is gone",
          "[wm][animation]")
{
    Wm::Animator animator;
    const Wm::Timeline timeline = Slide(0, 100, 100);
    const uint32_t id = animator.Start(7, timeline, 1000);
    REQUIRE(id != 0);
    REQUIRE(animator.Active());
    REQUIRE_FALSE(animator.Held());

    std::vector<Wm::Step> steps = Advanced(animator, 1000);
    REQUIRE(steps.size() == 1);
    REQUIRE(steps[0].id == id);
    REQUIRE(steps[0].owner == 7);
    REQUIRE_FALSE(steps[0].ended);
    REQUIRE(steps[0].pose == timeline.from);

    steps = Advanced(animator, 1050);
    const int32_t eased = UI::Ease(500, Wm::EasingOf(Wm::Curve::Standard));
    REQUIRE(steps[0].pose == Wm::Interpolate(timeline.from, timeline.to, eased));
    REQUIRE(steps[0].pose.rectangle.x == Wm::Interpolate(0, 100, eased));
    REQUIRE_FALSE(steps[0].ended);

    steps = Advanced(animator, 1100);
    REQUIRE(steps.size() == 1);
    REQUIRE(steps[0].ended);
    REQUIRE(steps[0].pose == timeline.to);
    REQUIRE_FALSE(animator.Active());
    REQUIRE_FALSE(animator.Any());
    REQUIRE(Advanced(animator, 1200).empty());
}

TEST_CASE("a pose is a function of the time alone: late, missed and many frames agree",
          "[wm][animation]")
{
    const Wm::Timeline timeline = Slide(-40, 300, 140);
    Wm::Animator every;
    Wm::Animator sparse;
    every.Start(1, timeline, 500);
    sparse.Start(1, timeline, 500);
    const int64_t sampled[] = {500, 537, 560, 640, 641, 700};
    size_t next = 0;
    for (int64_t now = 500; now <= 640; ++now)
    {
        const std::vector<Wm::Step> steps = Advanced(every, now);
        if (next < std::size(sampled) && sampled[next] == now)
        {
            const std::vector<Wm::Step> late = Advanced(sparse, now);
            REQUIRE(steps.size() == late.size());
            REQUIRE(steps[0].pose == late[0].pose);
            REQUIRE(steps[0].ended == late[0].ended);
            ++next;
        }
    }
    // A frame that comes a second late shows the end, not a step towards it.
    Wm::Animator late;
    late.Start(1, timeline, 500);
    const std::vector<Wm::Step> steps = Advanced(late, 1500);
    REQUIRE(steps[0].ended);
    REQUIRE(steps[0].pose == timeline.to);
    // The same time twice is the same pose.
    Wm::Animator twice;
    twice.Start(1, timeline, 0);
    REQUIRE(Advanced(twice, 70)[0].pose == Advanced(twice, 70)[0].pose);
}

TEST_CASE("time that goes backwards counts as the last time heard", "[wm][animation]")
{
    Wm::Animator animator;
    const Wm::Timeline timeline = Slide(0, 100, 100);
    animator.Start(1, timeline, 200);
    const Wm::Pose at150 = Advanced(animator, 260)[0].pose;
    REQUIRE(Advanced(animator, 230)[0].pose == at150);
    REQUIRE(Advanced(animator, 0)[0].pose == at150);
    // A start before the clock heard is made at the clock's time.
    const uint32_t later = animator.Start(2, timeline, 10);
    REQUIRE(later != 0);
    std::vector<Wm::Step> steps = Advanced(animator, 260);
    REQUIRE(steps.size() == 2);
    REQUIRE(steps[1].id == later);
    REQUIRE(steps[1].pose == timeline.from);
    REQUIRE(Advanced(animator, 360).size() == 2);
}

TEST_CASE("End ends one owner, EndAll everything, each at its final pose", "[wm][animation]")
{
    Wm::Animator animator;
    const Wm::Timeline first = Slide(0, 100, 100, "first");
    const Wm::Timeline second = Slide(10, 20, 500, "second");
    animator.Start(1, first, 0);
    animator.Start(2, second, 0);
    animator.Start(1, second, 0);
    Advanced(animator, 10);

    std::vector<Wm::Step> ended;
    animator.End(1, &ended);
    REQUIRE(ended.size() == 2);
    REQUIRE(ended[0].ended);
    REQUIRE(ended[0].pose == first.to);
    REQUIRE(std::string(ended[0].name) == "first");
    REQUIRE(ended[1].pose == second.to);
    REQUIRE(animator.Active());
    REQUIRE(Advanced(animator, 20).size() == 1);

    ended.clear();
    animator.EndAll(&ended);
    REQUIRE(ended.size() == 1);
    REQUIRE(ended[0].owner == 2);
    REQUIRE(ended[0].pose == second.to);
    REQUIRE_FALSE(animator.Any());
    ended.clear();
    animator.EndAll(&ended);
    REQUIRE(ended.empty());
}

TEST_CASE("reduce motion starts nothing, and a timeline with no duration neither", "[wm][animation]")
{
    Wm::Animator animator;
    animator.SetReduceMotion(true);
    REQUIRE(animator.ReduceMotion());
    REQUIRE(animator.Start(1, Slide(0, 100, 100), 0) == 0);
    REQUIRE_FALSE(animator.Any());
    REQUIRE_FALSE(animator.Active());
    animator.SetReduceMotion(false);
    REQUIRE(animator.Start(1, Slide(0, 100, 0), 0) == 0);
    REQUIRE(animator.Start(1, Slide(0, 100, -5), 0) == 0);
    REQUIRE_FALSE(animator.Any());
    REQUIRE(animator.Start(1, Slide(0, 100, 1), 0) != 0);
}

TEST_CASE("a hold stops every timeline at its time and keeps it until it is ended",
          "[wm][animation]")
{
    Wm::Animator animator;
    animator.SetHold(60);
    const Wm::Timeline timeline = Slide(0, 100, 120);
    animator.Start(1, timeline, 1000);
    animator.SetHold(0);
    // One started with no hold runs to its end whatever the other does.
    animator.Start(2, Slide(0, 10, 90, "free"), 1000);

    std::vector<Wm::Step> steps = Advanced(animator, 1030);
    REQUIRE_FALSE(steps[0].held_now);
    REQUIRE_FALSE(animator.Held());
    steps = Advanced(animator, 1060);
    const int32_t eased = UI::Ease(500, Wm::EasingOf(Wm::Curve::Standard));
    REQUIRE(steps[0].held_now);
    REQUIRE_FALSE(steps[0].ended);
    REQUIRE(steps[0].pose == Wm::Interpolate(timeline.from, timeline.to, eased));
    REQUIRE(animator.Held());
    REQUIRE(animator.Active());

    steps = Advanced(animator, 1500);
    // The other one ran out its 90 ms meanwhile.
    REQUIRE(steps.size() == 2);
    REQUIRE(steps[1].owner == 2);
    REQUIRE(steps[1].ended);
    REQUIRE(steps[0].owner == 1);
    REQUIRE_FALSE(steps[0].held_now);
    REQUIRE_FALSE(steps[0].ended);
    REQUIRE(steps[0].pose == Wm::Interpolate(timeline.from, timeline.to, eased));
    REQUIRE_FALSE(animator.Active());
    REQUIRE(animator.Held());
    REQUIRE(animator.Any());
    REQUIRE(animator.NextWake(1500) == -1);

    std::vector<Wm::Step> ended;
    animator.EndAll(&ended);
    REQUIRE(ended.size() == 1);
    REQUIRE(ended[0].pose == timeline.to);
    REQUIRE_FALSE(animator.Any());
}

TEST_CASE("a hold longer than the timeline holds its end pose and does not end it",
          "[wm][animation]")
{
    Wm::Animator animator;
    animator.SetHold(200);
    const Wm::Timeline timeline = Slide(0, 100, 80);
    animator.Start(1, timeline, 0);
    std::vector<Wm::Step> steps = Advanced(animator, 150);
    REQUIRE_FALSE(steps[0].ended);
    REQUIRE_FALSE(steps[0].held_now);
    REQUIRE(steps[0].pose == timeline.to);
    steps = Advanced(animator, 200);
    REQUIRE(steps[0].held_now);
    REQUIRE(steps[0].pose == timeline.to);
    REQUIRE(animator.Held());
}

TEST_CASE("NextWake is the earliest end of a running timeline after now", "[wm][animation]")
{
    Wm::Animator animator;
    REQUIRE(animator.NextWake(0) == -1);
    animator.Start(1, Slide(0, 1, 100), 1000);
    animator.Start(2, Slide(0, 1, 40), 1010);
    REQUIRE(animator.NextWake(1000) == 1050);
    REQUIRE(animator.NextWake(1049) == 1050);
    REQUIRE(animator.NextWake(1050) == 1100);
    REQUIRE(animator.NextWake(1100) == -1);
}

TEST_CASE("the budget: two slow frames in a row while something runs end everything",
          "[wm][animation]")
{
    Wm::Animator animator;
    std::vector<Wm::Step> ended;
    animator.Start(1, Slide(0, 1, 1000), 0);
    animator.Start(2, Slide(0, 1, 1000), 0);

    REQUIRE_FALSE(animator.FrameDone(true, Wm::BudgetFrameMs - 1, &ended));
    REQUIRE_FALSE(animator.FrameDone(true, Wm::BudgetFrameMs, &ended));
    REQUIRE_FALSE(animator.FrameDone(true, 5, &ended));
    REQUIRE_FALSE(animator.FrameDone(true, 500, &ended));
    // A frame in which nothing ran does not count, and breaks the row.
    REQUIRE_FALSE(animator.FrameDone(false, 500, &ended));
    REQUIRE_FALSE(animator.FrameDone(true, 500, &ended));
    REQUIRE(ended.empty());
    REQUIRE(animator.BudgetEnds() == 0);

    REQUIRE(animator.FrameDone(true, Wm::BudgetFrameMs, &ended));
    REQUIRE(ended.size() == 2);
    REQUIRE(ended[0].ended);
    REQUIRE(ended[0].pose == Slide(0, 1, 1000).to);
    REQUIRE_FALSE(animator.Any());
    REQUIRE(animator.BudgetEnds() == 1);

    // With nothing left to end the rule does not fire, and does not count.
    ended.clear();
    REQUIRE_FALSE(animator.FrameDone(true, 500, &ended));
    REQUIRE_FALSE(animator.FrameDone(true, 500, &ended));
    REQUIRE(animator.BudgetEnds() == 1);
}

TEST_CASE("the budget is off while a hold is set", "[wm][animation]")
{
    Wm::Animator animator;
    animator.SetHold(60);
    animator.Start(1, Slide(0, 1, 1000), 0);
    std::vector<Wm::Step> ended;
    for (int frame = 0; frame < 10; ++frame)
    {
        REQUIRE_FALSE(animator.FrameDone(true, 500, &ended));
    }
    REQUIRE(animator.Any());
    REQUIRE(animator.BudgetEnds() == 0);
}

TEST_CASE("I11: ending all at any moment gives the poses no animation would have given",
          "[wm][animation]")
{
    std::mt19937 random(0x13);
    for (int round = 0; round < 3000; ++round)
    {
        Wm::Animator animator;
        std::map<uint32_t, Wm::Pose> finals;
        std::map<uint32_t, uint32_t> owners;
        int64_t now = 0;
        const auto Drain = [&finals](const std::vector<Wm::Step>& steps)
        {
            for (const Wm::Step& step : steps)
            {
                if (step.ended)
                {
                    REQUIRE(step.pose == finals[step.id]);
                    finals.erase(step.id);
                }
            }
        };
        const int moves = 1 + static_cast<int>(random() % 12);
        for (int move = 0; move < moves; ++move)
        {
            now += static_cast<int64_t>(random() % 60);
            switch (random() % 4)
            {
            case 0:
            {
                Wm::Timeline timeline = Slide(static_cast<int32_t>(random() % 400) - 200,
                                              static_cast<int32_t>(random() % 400) - 200,
                                              1 + static_cast<int64_t>(random() % 200));
                timeline.curve = static_cast<Wm::Curve>(random() % 3);
                const uint32_t owner = random() % 4;
                const uint32_t id = animator.Start(owner, timeline, now);
                REQUIRE(id != 0);
                finals[id] = timeline.to;
                owners[id] = owner;
                break;
            }
            case 1:
                Drain(Advanced(animator, now));
                break;
            case 2:
            {
                const uint32_t owner = random() % 4;
                std::vector<Wm::Step> ended;
                animator.End(owner, &ended);
                for (const Wm::Step& step : ended)
                {
                    REQUIRE(owners[step.id] == owner);
                    REQUIRE(step.pose == finals[step.id]);
                    finals.erase(step.id);
                }
                break;
            }
            default:
                // Time going backwards, and a long silence.
                Drain(Advanced(animator, now - static_cast<int64_t>(random() % 100)));
                now += static_cast<int64_t>(random() % 500);
                break;
            }
        }
        std::vector<Wm::Step> ended;
        animator.EndAll(&ended);
        // Whatever the clock did, what is left ends at its own target, once.
        REQUIRE(ended.size() == finals.size());
        for (const Wm::Step& step : ended)
        {
            REQUIRE(step.ended);
            REQUIRE(finals.count(step.id) == 1);
            REQUIRE(step.pose == finals[step.id]);
        }
        REQUIRE_FALSE(animator.Any());
        REQUIRE_FALSE(animator.Active());
        REQUIRE(animator.NextWake(0) == -1);
    }
}

TEST_CASE("the Working spinner: 8 drawings every 90 ms for 500 ms from the start", "[wm][animation]")
{
    Wm::Spinner spinner;
    REQUIRE_FALSE(spinner.Running(0));
    REQUIRE(spinner.NextWake(0) == -1);
    spinner.Start(1000);
    for (int64_t offset = 0; offset < 500; ++offset)
    {
        REQUIRE(spinner.Running(1000 + offset));
        REQUIRE(spinner.Frame(1000 + offset) == static_cast<uint32_t>(offset / 90 % 8));
        const int64_t wake = spinner.NextWake(1000 + offset);
        REQUIRE(wake == 1000 + std::min<int64_t>(500, (offset / 90 + 1) * 90));
        REQUIRE(wake > 1000 + offset);
    }
    REQUIRE_FALSE(spinner.Running(1500));
    REQUIRE(spinner.NextWake(1500) == -1);
    // A time before the start is the start.
    spinner.Start(2000);
    REQUIRE(spinner.Frame(1000) == 0);
    // Frames 0 to 5 are all there is in 500 ms.
    REQUIRE(spinner.Frame(2499) == 5);
    spinner.End();
    REQUIRE_FALSE(spinner.Running(2100));
}

TEST_CASE("the Working spinner stays on its first drawing with reduce motion", "[wm][animation]")
{
    Wm::Spinner spinner;
    spinner.SetReduceMotion(true);
    spinner.Start(0);
    for (const int64_t now : {0, 89, 90, 400, 499})
    {
        REQUIRE(spinner.Running(now));
        REQUIRE(spinner.Frame(now) == 0);
        REQUIRE(spinner.NextWake(now) == 500);
    }
    REQUIRE_FALSE(spinner.Running(500));
}

TEST_CASE("a held spinner stops at its time, reports once and runs until ended", "[wm][animation]")
{
    Wm::Spinner spinner;
    spinner.SetHold(200);
    spinner.Start(100);
    REQUIRE_FALSE(spinner.HoldDue(299));
    REQUIRE_FALSE(spinner.TakeHeld(299));
    REQUIRE(spinner.NextWake(299) == 300);
    REQUIRE(spinner.HoldDue(300));
    REQUIRE(spinner.TakeHeld(300));
    REQUIRE_FALSE(spinner.TakeHeld(300));
    REQUIRE_FALSE(spinner.HoldDue(9000));
    for (const int64_t now : {300, 700, 9000})
    {
        REQUIRE(spinner.Running(now));
        REQUIRE(spinner.Frame(now) == 2);
        REQUIRE(spinner.NextWake(now) == -1);
    }
    // A new start reports again.
    spinner.Start(10000);
    REQUIRE(spinner.HoldDue(10200));
    spinner.End();
    REQUIRE_FALSE(spinner.Running(10200));
    REQUIRE_FALSE(spinner.HoldDue(10200));
}

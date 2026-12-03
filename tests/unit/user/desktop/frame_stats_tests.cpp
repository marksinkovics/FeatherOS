#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/frame_stats.h"

#include <cstdint>
#include <string>

using namespace FeatherOS::Desktop;

namespace
{

FrameSample Sample(uint32_t frame, bool slipped = false, uint32_t input = NoInput,
                   uint32_t timeout = NoTimeout)
{
    return {frame, frame / 2, frame / 4, 7, timeout, input, frame * 10, slipped};
}

} // namespace

TEST_CASE("an empty stretch summarizes to zeros", "[frame_stats]")
{
    FrameStats stats(8);
    const Summary summary = stats.Summarize(Metric::Frame);
    CHECK(summary.count == 0);
    CHECK(summary.median == 0);
    CHECK(summary.p95 == 0);
    CHECK(summary.max == 0);
}

TEST_CASE("a single sample is every percentile", "[frame_stats]")
{
    FrameStats stats(8);
    stats.Record(Sample(42));
    const Summary summary = stats.Summarize(Metric::Frame);
    CHECK(summary.count == 1);
    CHECK(summary.median == 42);
    CHECK(summary.p95 == 42);
    CHECK(summary.max == 42);
}

TEST_CASE("percentiles are nearest rank on the sorted values", "[frame_stats]")
{
    FrameStats stats(256);
    // Recorded out of order: 100, 99, ..., 1.
    for (uint32_t value = 100; value >= 1; --value)
    {
        stats.Record(Sample(value));
    }
    Summary summary = stats.Summarize(Metric::Frame);
    CHECK(summary.count == 100);
    CHECK(summary.median == 50);
    CHECK(summary.p95 == 95);
    CHECK(summary.max == 100);

    FrameStats four(8);
    for (const uint32_t value : {10U, 40U, 20U, 30U})
    {
        four.Record(Sample(value));
    }
    summary = four.Summarize(Metric::Frame);
    CHECK(summary.median == 20);
    CHECK(summary.p95 == 40);
    CHECK(summary.max == 40);
}

TEST_CASE("each metric reads its own field", "[frame_stats]")
{
    FrameStats stats(4);
    stats.Record(Sample(80));
    CHECK(stats.Summarize(Metric::Frame).max == 80);
    CHECK(stats.Summarize(Metric::Paint).max == 40);
    CHECK(stats.Summarize(Metric::Present).max == 20);
    CHECK(stats.Summarize(Metric::Late).max == 7);
    CHECK(stats.Summarize(Metric::Timeout).count == 0);
    CHECK(stats.Summarize(Metric::Pixels).max == 800);
}

TEST_CASE("frames without input are left out of the input summary", "[frame_stats]")
{
    FrameStats stats(8);
    stats.Record(Sample(10, false, 5000));
    stats.Record(Sample(10));
    stats.Record(Sample(10, false, 9000));
    const Summary summary = stats.Summarize(Metric::Input);
    CHECK(summary.count == 2);
    CHECK(summary.median == 5000);
    CHECK(summary.max == 9000);
    CHECK(stats.Summarize(Metric::Frame).count == 3);
}

TEST_CASE("frames whose poll did not time out are left out of the timeout summary", "[frame_stats]")
{
    FrameStats stats(8);
    stats.Record(Sample(10, false, NoInput, 300));
    stats.Record(Sample(10));
    stats.Record(Sample(10, false, NoInput, 0));
    stats.Record(Sample(10, false, 5000, 1200));
    const Summary summary = stats.Summarize(Metric::Timeout);
    CHECK(summary.count == 3);
    CHECK(summary.median == 300);
    CHECK(summary.p95 == 1200);
    CHECK(summary.max == 1200);
    CHECK(stats.Summarize(Metric::Late).count == 4);
    CHECK(stats.Summarize(Metric::Input).count == 1);
}

TEST_CASE("grid ticks between the due times of two frames in a row beyond the first are skipped",
          "[frame_stats]")
{
    FrameStats stats(8);
    CHECK(stats.Skipped() == 0);
    stats.CountDue(20);
    CHECK(stats.Skipped() == 0);
    stats.CountDue(40);
    CHECK(stats.Skipped() == 0);
    stats.CountDue(80);
    CHECK(stats.Skipped() == 1);
    stats.CountDue(80);
    CHECK(stats.Skipped() == 1);
    stats.CountDue(200);
    CHECK(stats.Skipped() == 6);
    SECTION("a due time that goes back counts nothing")
    {
        stats.CountDue(100);
        CHECK(stats.Skipped() == 6);
        stats.CountDue(120);
        CHECK(stats.Skipped() == 6);
    }
    SECTION("a reset forgets the last due time and the count")
    {
        stats.Reset();
        CHECK(stats.Skipped() == 0);
        stats.CountDue(1000);
        CHECK(stats.Skipped() == 0);
    }
}

TEST_CASE("frames past the capacity are counted but not stored", "[frame_stats]")
{
    FrameStats stats(3);
    for (uint32_t value = 1; value <= 5; ++value)
    {
        stats.Record(Sample(value * 10, value == 5));
    }
    CHECK(stats.Frames() == 5);
    CHECK(stats.Stored() == 3);
    CHECK(stats.Overflow() == 2);
    CHECK(stats.Slipped() == 1);
    const Summary summary = stats.Summarize(Metric::Frame);
    CHECK(summary.count == 3);
    CHECK(summary.max == 30);
}

TEST_CASE("a reset empties the stretch and keeps the capacity", "[frame_stats]")
{
    FrameStats stats(2);
    stats.Record(Sample(1, true));
    stats.Record(Sample(2));
    stats.Record(Sample(3));
    stats.CountInput();
    stats.Reset();
    CHECK(stats.Frames() == 0);
    CHECK(stats.Slipped() == 0);
    CHECK(stats.Inputs() == 0);
    CHECK(stats.Stored() == 0);
    stats.Record(Sample(4));
    stats.Record(Sample(5));
    CHECK(stats.Stored() == 2);
    CHECK(stats.Overflow() == 0);
}

TEST_CASE("inputs are counted apart from frames", "[frame_stats]")
{
    FrameStats stats(2);
    for (int count = 0; count < 200; ++count)
    {
        stats.CountInput();
    }
    CHECK(stats.Inputs() == 200);
    CHECK(stats.Frames() == 0);
}

TEST_CASE("frames are counted and summarized by activity, and the busiest names the stretch",
          "[frame_stats]")
{
    FrameStats stats(16);
    CHECK(stats.Busiest() == Activity::None);
    const Activity pattern[] = {Activity::Drag,   Activity::Drag,       Activity::Drag,
                                Activity::Resize, Activity::Transition, Activity::Transition};
    uint32_t frame = 100;
    for (const Activity activity : pattern)
    {
        FrameSample sample = Sample(frame);
        sample.activity = activity;
        stats.Record(sample);
        frame += 100;
    }
    CHECK(stats.Frames() == 6);
    CHECK(stats.FramesOf(Activity::Drag) == 3);
    CHECK(stats.FramesOf(Activity::Resize) == 1);
    CHECK(stats.FramesOf(Activity::Overview) == 0);
    CHECK(stats.Busiest() == Activity::Drag);
    const Summary drag = stats.Summarize(Metric::Frame, Activity::Drag);
    CHECK(drag.count == 3);
    CHECK(drag.median == 200);
    CHECK(drag.max == 300);
    CHECK(stats.Summarize(Metric::Frame, Activity::Transition).median == 500);
    CHECK(stats.Summarize(Metric::Frame, Activity::Switcher).count == 0);
    CHECK(std::string(ActivityName(Activity::Overview)) == "overview");
    stats.Reset();
    CHECK(stats.FramesOf(Activity::Drag) == 0);
    CHECK(stats.Busiest() == Activity::None);
}

TEST_CASE("size requests are summarized, counted past their room and cleared by a reset",
          "[frame_stats]")
{
    FrameStats stats(4);
    CHECK(stats.SummarizeResizes().count == 0);
    for (uint32_t value : {40000u, 10000u, 30000u, 20000u, 50000u})
    {
        stats.RecordResize(value);
    }
    CHECK(stats.Resizes() == 5);
    const Summary summary = stats.SummarizeResizes();
    CHECK(summary.count == 5);
    CHECK(summary.median == 30000);
    CHECK(summary.max == 50000);
    for (size_t index = 0; index < FrameStats::ResizeCapacity + 10; ++index)
    {
        stats.RecordResize(1);
    }
    CHECK(stats.Resizes() == FrameStats::ResizeCapacity + 15);
    CHECK(stats.SummarizeResizes().count == FrameStats::ResizeCapacity);
    stats.Reset();
    CHECK(stats.Resizes() == 0);
    CHECK(stats.SummarizeResizes().count == 0);
}

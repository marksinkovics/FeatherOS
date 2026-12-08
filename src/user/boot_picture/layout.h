#ifndef FEATHEROS_USER_BOOT_PICTURE_LAYOUT_H
#define FEATHEROS_USER_BOOT_PICTURE_LAYOUT_H

#include <stdint.h>

#include "user/boot_picture/frame_file.h"

namespace FeatherOS::BootPicture
{

// The column of docs/design/M38.md 1.1 on a screen, and the state the picture is a function of.
// Integers only, no allocation, no clock: time is an argument of the player (kernel/splash).

enum class Stage : uint8_t
{
    Processors,
    Disk,
    Services,
    Desktop,
};

constexpr uint32_t StageCount = 4;

// Prototype boot(): `stages`' percentages 12, 38, 64 and 88; the fifth entry (100) is `done`.
constexpr uint32_t StagePercent(Stage stage)
{
    constexpr uint32_t percents[StageCount] = {12, 38, 64, 88};
    return percents[static_cast<uint32_t>(stage)];
}

// The last sample of the animation: 2300 ms at 20 ms (`wordmark`'s delay 1.9 s plus 0.4 s).
constexpr uint32_t LastSample = SampleCount - 1;
static_assert(LastSample * SampleMs == 2300);

// `#bpbar i{transition:width 260ms linear}`.
constexpr uint32_t BarTransitionMs = 260;

// `#boot{padding:16px}` and `#bpbar{width:min(220px,70%)}`: 70% of the width less the padding.
constexpr int32_t BootPadding = 16;
constexpr int32_t TrackMaximum = 220;
constexpr int32_t TrackPercent = 70;

// `#blog{left:16px;right:16px;bottom:44px;max-height:44%;font:13px/16px}`, starting 16 px below
// the stage line (design 1.1, "Differences").
constexpr int32_t LogLeft = 16;
constexpr int32_t LogBottom = 44;
constexpr int32_t LogMaxPercent = 44;
constexpr int32_t LogLineHeight = 16;
constexpr int32_t LogGap = 16;

// The column's height: the stage line ends the column (design 1.1: 197).
constexpr int32_t ColumnHeight = StageTop + static_cast<int32_t>(StageLine);
static_assert(ColumnHeight == 197);

// Largest screen side the painter computes with; a bigger screen is treated as this size, so no
// product or sum leaves 32 bits.
constexpr uint32_t MaximumScreenSide = 1U << 20;

// x, top: the feather box's corner (negative on a screen smaller than the box); the track's width
// (0 when the screen is not wider than the padding); where the log's first row is and how many
// rows fit above `bottom: 44px` within 44% of the height (design 1.6.4 ends the splash on Esc
// instead of opening a log when that is under 3).
struct Layout
{
    int32_t x;
    int32_t top;
    int32_t track_width;
    int32_t log_top;
    int32_t log_rows;
};

// `bar` is in pixels of the track.
struct State
{
    uint32_t sample;
    uint32_t bar;
    Stage stage;
};

constexpr bool operator==(const State& a, const State& b)
{
    return a.sample == b.sample && a.bar == b.bar && a.stage == b.stage;
}

// Floor of value / 2 for a negative value too, which a browser's layout rounds to half pixels and
// this one to whole ones.
constexpr int32_t FloorHalf(int32_t value)
{
    return value >> 1;
}

Layout MakeLayout(uint32_t width, uint32_t height);

// Sample LastSample, the bar full, stage Desktop: the picture the handover leaves (design 1.7).
State FinalState(const Layout& layout);

// The bar's width `since_ms` after a transition began at width `from` toward `stage`'s percentage
// (`done`: toward 100%), linear over BarTransitionMs, to the nearest pixel. Never below `from`,
// never above the target, and the target (track * percent + 50) / 100 for any larger time.
uint32_t BarWidth(uint32_t track, uint32_t from, Stage stage, bool done, uint64_t since_ms);

} // namespace FeatherOS::BootPicture

#endif

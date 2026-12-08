#include "user/boot_picture/layout.h"

namespace FeatherOS::BootPicture
{

namespace
{

int32_t Clamp(uint32_t side)
{
    return static_cast<int32_t>(side > MaximumScreenSide ? MaximumScreenSide : side);
}

} // namespace

Layout MakeLayout(uint32_t width, uint32_t height)
{
    const int32_t w = Clamp(width);
    const int32_t h = Clamp(height);
    Layout layout{};
    layout.x = FloorHalf(w - static_cast<int32_t>(BoxSize));
    layout.top = FloorHalf(h - ColumnHeight);
    const int32_t inner = w - 2 * BootPadding;
    layout.track_width = inner <= 0 ? 0 : inner * TrackPercent / 100;
    if (layout.track_width > TrackMaximum)
    {
        layout.track_width = TrackMaximum;
    }
    layout.log_top = layout.top + ColumnHeight + LogGap;
    const int32_t room = h - LogBottom - layout.log_top;
    const int32_t limit = h * LogMaxPercent / 100;
    const int32_t height_px = room < limit ? room : limit;
    layout.log_rows = height_px <= 0 ? 0 : height_px / LogLineHeight;
    return layout;
}

State FinalState(const Layout& layout)
{
    return State{LastSample, static_cast<uint32_t>(layout.track_width), Stage::Desktop};
}

uint32_t BarWidth(uint32_t track, uint32_t from, Stage stage, bool done, uint64_t since_ms)
{
    const uint64_t percent = done ? 100 : StagePercent(stage);
    const uint64_t target = (static_cast<uint64_t>(track) * percent + 50) / 100;
    if (target <= from)
    {
        return from;
    }
    if (since_ms >= BarTransitionMs)
    {
        return static_cast<uint32_t>(target);
    }
    const uint64_t distance = target - from;
    return from +
           static_cast<uint32_t>((distance * since_ms + BarTransitionMs / 2) / BarTransitionMs);
}

} // namespace FeatherOS::BootPicture

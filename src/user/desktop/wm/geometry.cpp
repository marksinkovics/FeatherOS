#include "user/desktop/wm/geometry.h"

#include <algorithm>

namespace FeatherOS::Desktop::Wm
{

namespace
{

constexpr int64_t ClampedBorderMinimum = 1;
constexpr int64_t ClampedBorderMaximum = 4;
// Handles reach this far past the padding edge on both sides of it (the prototype's `.hd`).
constexpr int32_t HandleReach = 3;
constexpr int32_t HandleBand = 6;
constexpr int32_t HandleCorner = 10;
// The cascade of openApp(): where window n starts, and how much of the area it leaves.
constexpr int32_t CascadeX = 24;
constexpr int32_t CascadeY = 12;
constexpr int32_t CascadeStepX = 26;
constexpr int32_t CascadeStepY = 22;
constexpr int32_t PlaceMarginX = 16;
constexpr int32_t PlaceMarginY = 12;

struct Box
{
    int64_t x;
    int64_t y;
    int64_t width;
    int64_t height;
};

Box BoxOf(const Rectangle& rectangle)
{
    return {rectangle.x, rectangle.y, std::max<int64_t>(0, rectangle.width),
            std::max<int64_t>(0, rectangle.height)};
}

Rectangle RectangleOf(int64_t x, int64_t y, int64_t width, int64_t height)
{
    return {UI::Saturate(x), UI::Saturate(y), UI::Saturate(std::max<int64_t>(0, width)),
            UI::Saturate(std::max<int64_t>(0, height))};
}

bool Inside(int64_t x, int64_t y, int64_t left, int64_t top, int64_t right, int64_t bottom)
{
    return x >= left && x < right && y >= top && y < bottom;
}

int64_t Clamp(int64_t value, int64_t low, int64_t high)
{
    return std::max(low, std::min(value, high));
}

int64_t Magnitude(int64_t value)
{
    return value < 0 ? -value : value;
}

int64_t Cap(uint32_t value)
{
    return std::min<int64_t>(value, LimitCap);
}

int64_t P(int32_t design, const FrameStyle& style)
{
    return Px(design, style.scale);
}

int64_t LayoutWidth(Size frame, const FrameStyle& style)
{
    return std::max<int64_t>(frame.width, MinimumFrame(style).width);
}

} // namespace

int32_t Px(int32_t design, int32_t scale)
{
    return UI::ScalePx(design, scale);
}

int32_t BorderOf(const FrameStyle& style)
{
    return Px(static_cast<int32_t>(Clamp(style.border, ClampedBorderMinimum, ClampedBorderMaximum)),
              style.scale);
}

Size MinimumFrame(const FrameStyle& style)
{
    const int32_t border = BorderOf(style);
    return {Px(138, style.scale) + 2 * border,
            Px(TitleHeight, style.scale) + Px(1, style.scale) + 2 * border};
}

Size FrameSize(Size content, const FrameStyle& style)
{
    const int64_t border = BorderOf(style);
    return {
        UI::Saturate(std::max<int64_t>(0, content.width) + 2 * border),
        UI::Saturate(std::max<int64_t>(0, content.height) + P(TitleHeight, style) + 2 * border)};
}

Size ContentSize(Size frame, const FrameStyle& style)
{
    const int64_t border = BorderOf(style);
    return {UI::Saturate(std::max<int64_t>(0, frame.width - 2 * border)),
            UI::Saturate(std::max<int64_t>(0, static_cast<int64_t>(frame.height) -
                                                  P(TitleHeight, style) - 2 * border))};
}

namespace
{

// The most that may be reserved along one axis of `length`.
int64_t ReservableOf(int32_t length, int32_t minimum)
{
    return std::max<int64_t>(0, static_cast<int64_t>(length) - std::min(length, minimum));
}

} // namespace

bool ReservedFits(Size output, const Reserved& reserved)
{
    const int64_t horizontal = int64_t{std::max(reserved.left, 0)} + std::max(reserved.right, 0);
    const int64_t vertical = int64_t{std::max(reserved.top, 0)} + std::max(reserved.bottom, 0);
    return horizontal <= ReservableOf(output.width, MinimumAreaWidth) &&
           vertical <= ReservableOf(output.height, MinimumAreaHeight);
}

Reserved ClampReserved(Size output, const Reserved& reserved)
{
    const int64_t across = ReservableOf(output.width, MinimumAreaWidth);
    const int64_t down = ReservableOf(output.height, MinimumAreaHeight);
    Reserved result;
    result.right = static_cast<int32_t>(std::min<int64_t>(std::max(reserved.right, 0), across));
    result.left =
        static_cast<int32_t>(std::min<int64_t>(std::max(reserved.left, 0), across - result.right));
    result.bottom = static_cast<int32_t>(std::min<int64_t>(std::max(reserved.bottom, 0), down));
    result.top =
        static_cast<int32_t>(std::min<int64_t>(std::max(reserved.top, 0), down - result.bottom));
    return result;
}

Rectangle Area(Size output, const Reserved& reserved)
{
    const int64_t top = std::max(0, reserved.top);
    const int64_t right = std::max(0, reserved.right);
    const int64_t bottom = std::max(0, reserved.bottom);
    const int64_t left = std::max(0, reserved.left);
    return RectangleOf(left, top, static_cast<int64_t>(output.width) - left - right,
                       static_cast<int64_t>(output.height) - top - bottom);
}

Rectangle ZoneRect(Zone zone, const Rectangle& area)
{
    const Box a = BoxOf(area);
    const int64_t half_width = (a.width + 1) / 2;
    const int64_t half_height = (a.height + 1) / 2;
    switch (zone)
    {
    case Zone::Left:
        return RectangleOf(a.x, a.y, half_width, a.height);
    case Zone::Right:
        return RectangleOf(a.x + half_width, a.y, a.width - half_width, a.height);
    case Zone::TopLeft:
        return RectangleOf(a.x, a.y, half_width, half_height);
    case Zone::TopRight:
        return RectangleOf(a.x + half_width, a.y, a.width - half_width, half_height);
    case Zone::BottomLeft:
        return RectangleOf(a.x, a.y + half_height, half_width, a.height - half_height);
    case Zone::BottomRight:
        return RectangleOf(a.x + half_width, a.y + half_height, a.width - half_width,
                           a.height - half_height);
    case Zone::None:
    case Zone::Max:
        break;
    }
    return RectangleOf(a.x, a.y, a.width, a.height);
}

Zone DetectZone(int32_t x, int32_t y, const Rectangle& area, int32_t scale)
{
    const Box a = BoxOf(area);
    const int64_t band = Px(ZoneBand, scale);
    const bool left = x <= a.x + band;
    const bool right = x >= a.x + a.width - band;
    const bool top = y <= a.y + band;
    const bool bottom = y >= a.y + a.height - band;
    if (left && top)
    {
        return Zone::TopLeft;
    }
    if (right && top)
    {
        return Zone::TopRight;
    }
    if (left && bottom)
    {
        return Zone::BottomLeft;
    }
    if (right && bottom)
    {
        return Zone::BottomRight;
    }
    if (top)
    {
        return Zone::Max;
    }
    if (left)
    {
        return Zone::Left;
    }
    if (right)
    {
        return Zone::Right;
    }
    return Zone::None;
}

Rectangle ClampToArea(const Rectangle& rectangle, const Rectangle& area)
{
    const Box a = BoxOf(area);
    const Box r = BoxOf(rectangle);
    const int64_t width = std::min(r.width, a.width);
    const int64_t height = std::min(r.height, a.height);
    const int64_t x = std::max(a.x, std::min(r.x, a.x + a.width - width));
    const int64_t y = std::max(a.y, std::min(r.y, a.y + a.height - height));
    return RectangleOf(x, y, width, height);
}

Rectangle PlaceAt(Size wanted, int32_t x, int32_t y, const Rectangle& area, int32_t scale)
{
    const Box a = BoxOf(area);
    const int64_t width =
        std::min<int64_t>(std::max(0, wanted.width), a.width - Px(PlaceMarginX, scale));
    const int64_t height =
        std::min<int64_t>(std::max(0, wanted.height), a.height - Px(PlaceMarginY, scale));
    return ClampToArea(RectangleOf(x, y, width, height), area);
}

Rectangle Place(Size wanted, uint32_t window_count, const Rectangle& area, int32_t scale)
{
    const Box a = BoxOf(area);
    const int64_t n = window_count;
    return PlaceAt(wanted, UI::Saturate(a.x + Px(CascadeX, scale) + n * Px(CascadeStepX, scale)),
                   UI::Saturate(a.y + Px(CascadeY, scale) + n * Px(CascadeStepY, scale)), area,
                   scale);
}

Rectangle Reachable(const Rectangle& rectangle, const Rectangle& area, int32_t scale)
{
    const Box a = BoxOf(area);
    const Box r = BoxOf(rectangle);
    const int64_t reach_width = Px(ReachableWidth, scale);
    const int64_t x =
        std::max(a.x - r.width + reach_width, std::min(r.x, a.x + a.width - reach_width));
    const int64_t y = std::max(a.y, std::min(r.y, a.y + a.height - Px(ReachableHeight, scale)));
    return RectangleOf(x, y, r.width, r.height);
}

bool MoveStarted(int32_t dx, int32_t dy, int32_t scale)
{
    const int64_t x = Magnitude(int64_t{dx});
    const int64_t y = Magnitude(int64_t{dy});
    const int64_t threshold = Px(MoveThreshold, scale);
    return x >= threshold || y >= threshold || x * x + y * y >= threshold * threshold;
}

Rectangle MovedFrame(const Rectangle& frame, int32_t offset_x, int32_t offset_y, int32_t x,
                     int32_t y, const Rectangle& area)
{
    const Box f = BoxOf(frame);
    return RectangleOf(int64_t{x} - offset_x, std::max<int64_t>(area.y, int64_t{y} - offset_y),
                       f.width, f.height);
}

Rectangle LeaveZone(const Rectangle& floating, const Rectangle& zone_frame, int32_t press_x,
                    int32_t x, int32_t y, int32_t scale)
{
    const Box f = BoxOf(floating);
    const Box z = BoxOf(zone_frame);
    int64_t across = 0;
    if (z.width > 0)
    {
        // Widths beyond any frame the policy keeps are cut so that the products fit; the press is
        // on the frame.
        const int64_t zone_width = std::min<int64_t>(z.width, 1 << 24);
        const int64_t floating_width = std::min<int64_t>(f.width, 1 << 24);
        const int64_t press = Clamp(int64_t{press_x} - z.x, 0, zone_width);
        // floor((2n + d) / 2d) is Math.round(n / d), which rounds half up.
        across = (2 * floating_width * press + zone_width) / (2 * zone_width);
    }
    return RectangleOf(int64_t{x} - across, int64_t{y} - Px(LeaveZoneOffsetY, scale), f.width,
                       f.height);
}

bool DoubleClick(uint32_t earlier_ms, int32_t earlier_x, int32_t earlier_y, uint32_t now_ms,
                 int32_t x, int32_t y, int32_t scale)
{
    const int64_t distance = Px(DoubleClickDistance, scale);
    const int64_t dx = Magnitude(int64_t{x} - earlier_x);
    const int64_t dy = Magnitude(int64_t{y} - earlier_y);
    return now_ms >= earlier_ms && now_ms - earlier_ms <= DoubleClickMilliseconds &&
           dx <= distance && dy <= distance && dx * dx + dy * dy <= distance * distance;
}

FrameLimits LimitsOf(const ContentLimits& limits, const FrameStyle& style, const Rectangle& area)
{
    const int64_t border = BorderOf(style);
    const int64_t extra_width = 2 * border;
    const int64_t extra_height = P(TitleHeight, style) + 2 * border;
    const Box a = BoxOf(area);
    const Size hard = MinimumFrame(style);

    int64_t minimum_width = hard.width;
    int64_t minimum_height = hard.height;
    if (limits.min_width != 0)
    {
        minimum_width =
            std::max(minimum_width, std::min(Cap(limits.min_width) + extra_width, a.width));
    }
    if (limits.min_height != 0)
    {
        minimum_height =
            std::max(minimum_height, std::min(Cap(limits.min_height) + extra_height, a.height));
    }

    // A maximum below the minimum, as the client declared them or as they end up, is ignored.
    int64_t maximum_width = LimitCap + extra_width;
    int64_t maximum_height = LimitCap + extra_height;
    const bool width_ordered = limits.min_width == 0 || limits.max_width == 0 ||
                               Cap(limits.max_width) >= Cap(limits.min_width);
    const bool height_ordered = limits.min_height == 0 || limits.max_height == 0 ||
                                Cap(limits.max_height) >= Cap(limits.min_height);
    if (limits.max_width != 0 && width_ordered &&
        Cap(limits.max_width) + extra_width >= minimum_width)
    {
        maximum_width = Cap(limits.max_width) + extra_width;
    }
    if (limits.max_height != 0 && height_ordered &&
        Cap(limits.max_height) + extra_height >= minimum_height)
    {
        maximum_height = Cap(limits.max_height) + extra_height;
    }
    return {{UI::Saturate(minimum_width), UI::Saturate(minimum_height)},
            {UI::Saturate(maximum_width), UI::Saturate(maximum_height)}};
}

Size ClampFrameSize(Size wanted, const FrameLimits& limits, const Rectangle& area)
{
    const Box a = BoxOf(area);
    const int64_t width = Clamp(wanted.width, limits.minimum.width,
                                std::max(limits.minimum.width, limits.maximum.width));
    const int64_t height = Clamp(wanted.height, limits.minimum.height,
                                 std::max(limits.minimum.height, limits.maximum.height));
    return {UI::Saturate(std::max<int64_t>(0, std::min(width, a.width))),
            UI::Saturate(std::max<int64_t>(0, std::min(height, a.height)))};
}

bool IsHandle(Part part)
{
    switch (part)
    {
    case Part::North:
    case Part::South:
    case Part::East:
    case Part::West:
    case Part::NorthEast:
    case Part::NorthWest:
    case Part::SouthEast:
    case Part::SouthWest:
        return true;
    default:
        return false;
    }
}

Size ResizeFloor(const FrameLimits& limits, int32_t scale)
{
    const int64_t width =
        std::min<int64_t>(std::max(Px(ResizeMinimumWidth, scale), limits.minimum.width),
                          std::max(limits.minimum.width, limits.maximum.width));
    const int64_t height =
        std::min<int64_t>(std::max(Px(ResizeMinimumHeight, scale), limits.minimum.height),
                          std::max(limits.minimum.height, limits.maximum.height));
    return {UI::Saturate(width), UI::Saturate(height)};
}

Rectangle Resize(Part part, const Rectangle& start, int32_t dx, int32_t dy,
                 const FrameLimits& limits, const Rectangle& area, int32_t scale)
{
    const bool west = part == Part::West || part == Part::NorthWest || part == Part::SouthWest;
    const bool east = part == Part::East || part == Part::NorthEast || part == Part::SouthEast;
    const bool north = part == Part::North || part == Part::NorthEast || part == Part::NorthWest;
    const bool south = part == Part::South || part == Part::SouthEast || part == Part::SouthWest;
    const Box s = BoxOf(start);
    const Box a = BoxOf(area);
    const Size floor = ResizeFloor(limits, scale);
    const FrameLimits inside{floor,
                             {std::max(floor.width, limits.maximum.width),
                              std::max(floor.height, limits.maximum.height)}};
    int64_t x = s.x;
    int64_t y = s.y;
    int64_t width = s.width;
    int64_t height = s.height;
    if (east || west)
    {
        const Size size =
            ClampFrameSize({UI::Saturate(east ? s.width + dx : s.width - dx), 0}, inside, area);
        width = size.width;
        x = west ? s.x + s.width - width : s.x;
    }
    if (north || south)
    {
        const Size size =
            ClampFrameSize({0, UI::Saturate(south ? s.height + dy : s.height - dy)}, inside, area);
        height = size.height;
        if (north)
        {
            // The top stops at the area's, or at the frame's own when that is already higher; the
            // bottom edge stays, so the frame gets lower, not lower down.
            const int64_t bottom = s.y + s.height;
            y = std::max(bottom - height, std::min(a.y, s.y));
            height = bottom - y;
        }
    }
    return RectangleOf(x, y, width, height);
}

Rectangle TitleBarRect(Size frame, const FrameStyle& style)
{
    const int64_t border = BorderOf(style);
    return RectangleOf(border, border, static_cast<int64_t>(frame.width) - 2 * border,
                       P(TitleHeight, style));
}

Rectangle ContentRect(Size frame, const FrameStyle& style)
{
    const int64_t border = BorderOf(style);
    const int64_t title = P(TitleHeight, style);
    return RectangleOf(border, border + title, static_cast<int64_t>(frame.width) - 2 * border,
                       static_cast<int64_t>(frame.height) - title - 2 * border);
}

Rectangle ButtonRect(Part button, Size frame, const FrameStyle& style)
{
    const int64_t border = BorderOf(style);
    const int64_t width = LayoutWidth(frame, style);
    const bool left = style.layout == ButtonLayout::Left;
    int64_t x = 0;
    switch (button)
    {
    case Part::Close:
        x = left ? border + P(6, style) : width - border - P(30, style);
        break;
    case Part::Minimize:
        x = left ? border + P(38, style) : width - border - P(94, style);
        break;
    case Part::Maximize:
        x = left ? border + P(70, style) : width - border - P(62, style);
        break;
    case Part::Menu:
        x = left ? width - border - P(30, style) : border + P(6, style);
        break;
    default:
        return {0, 0, 0, 0};
    }
    return RectangleOf(x, border + P(4, style), P(ButtonWidth, style), P(ButtonHeight, style));
}

Rectangle TitleTextRect(Size frame, const FrameStyle& style)
{
    const int64_t border = BorderOf(style);
    const int64_t width = LayoutWidth(frame, style);
    const int64_t left =
        style.layout == ButtonLayout::Left ? border + P(102, style) : border + P(38, style);
    return RectangleOf(left, border + P(8, style), width - border - P(100, style) - left,
                       P(16, style));
}

Part PartAt(int32_t px, int32_t py, Size frame, const FrameStyle& style)
{
    const int64_t x = px;
    const int64_t y = py;
    const int64_t border = BorderOf(style);
    const int64_t width = std::max(0, frame.width);
    const int64_t height = std::max(0, frame.height);
    const int64_t reach = P(HandleReach, style);
    const int64_t band = P(HandleBand, style);
    const int64_t corner = P(HandleCorner, style);

    // The handles in the order of the prototype's DOM, last drawn first: the corners over the
    // edges, and among each the later one over the earlier.
    const int64_t near_x = border - reach;
    const int64_t far_x = width - border - corner + reach;
    const int64_t near_y = border - reach;
    const int64_t far_y = height - border - corner + reach;
    if (Inside(x, y, near_x, far_y, near_x + corner, far_y + corner))
    {
        return Part::SouthWest;
    }
    if (Inside(x, y, far_x, far_y, far_x + corner, far_y + corner))
    {
        return Part::SouthEast;
    }
    if (Inside(x, y, near_x, near_y, near_x + corner, near_y + corner))
    {
        return Part::NorthWest;
    }
    if (Inside(x, y, far_x, near_y, far_x + corner, near_y + corner))
    {
        return Part::NorthEast;
    }
    const int64_t side_from = border + band;
    if (Inside(x, y, near_x, side_from, near_x + band, height - border - band))
    {
        return Part::West;
    }
    if (Inside(x, y, width - border - reach, side_from, width - border + reach,
               height - border - band))
    {
        return Part::East;
    }
    if (Inside(x, y, side_from, height - border - reach, width - border - band,
               height - border + reach))
    {
        return Part::South;
    }
    if (Inside(x, y, side_from, near_y, width - border - band, near_y + band))
    {
        return Part::North;
    }

    const Rectangle bar = TitleBarRect(frame, style);
    for (const Part button : {Part::Close, Part::Minimize, Part::Maximize, Part::Menu})
    {
        const Rectangle rectangle = ButtonRect(button, frame, style);
        const int64_t left = std::max<int64_t>(rectangle.x, bar.x);
        const int64_t right = std::min<int64_t>(static_cast<int64_t>(rectangle.x) + rectangle.width,
                                                static_cast<int64_t>(bar.x) + bar.width);
        if (Inside(x, y, left, rectangle.y, right,
                   static_cast<int64_t>(rectangle.y) + rectangle.height))
        {
            return button;
        }
    }
    if (Inside(x, y, bar.x, bar.y, static_cast<int64_t>(bar.x) + bar.width,
               static_cast<int64_t>(bar.y) + bar.height))
    {
        return Part::Title;
    }
    const Rectangle content = ContentRect(frame, style);
    if (Inside(x, y, content.x, content.y, static_cast<int64_t>(content.x) + content.width,
               static_cast<int64_t>(content.y) + content.height))
    {
        return Part::Content;
    }
    return Part::None;
}

} // namespace FeatherOS::Desktop::Wm

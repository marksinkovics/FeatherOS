#ifndef FEATHEROS_USER_DESKTOP_WM_GEOMETRY_H
#define FEATHEROS_USER_DESKTOP_WM_GEOMETRY_H

#include "user/ui/geometry.h"
#include "user/ui/tokens.h"

#include <stdint.h>

// The window policy's rectangles (design M40 1.3, D1, D5). Pure: integers, no scene, server,
// clock or system header. Every rectangle here is a frame's (content plus the border and the title
// bar), in the coordinates of the output unless a function says "relative". Sums are done in 64
// bits and saturate, so any 32-bit input is safe.
//
// The names after the prototype's functions (docs/design/gui/prototype.html) are in the comments.
namespace FeatherOS::Desktop::Wm
{

using Rectangle = Graphics::Rectangle;
using UI::Size;

enum class Zone : uint8_t
{
    None,
    Max,
    Left,
    Right,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
};

enum class Part : uint8_t
{
    None,
    Content,
    Title,
    Close,
    Minimize,
    Maximize,
    Menu,
    North,
    South,
    East,
    West,
    NorthEast,
    NorthWest,
    SouthEast,
    SouthWest,
};

enum class ButtonLayout : uint8_t
{
    Left,
    Right,
};

// `border` is 1, or 2 in the high-contrast themes (UI::ContrastBorderWidth), in design pixels; a
// value outside 1 to 4 is cut to it. `scale` is the interface scale in thousandths (M45 D35): every
// number below is a design pixel that passes through Px once, and BorderOf gives device pixels.
struct FrameStyle
{
    int32_t border = 1;
    ButtonLayout layout = ButtonLayout::Left;
    int32_t scale = 1000;

    bool operator==(const FrameStyle&) const = default;
};

// What a shell reserves on each side of the output (D15); a negative side counts as 0.
struct Reserved
{
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    int32_t left = 0;

    bool operator==(const Reserved&) const = default;
};

// SetSizeLimits' fields as they arrive: the content's, 0 for none.
struct ContentLimits
{
    uint32_t min_width = 0;
    uint32_t min_height = 0;
    uint32_t max_width = 0;
    uint32_t max_height = 0;
};

// The same as frame sizes, both always set.
struct FrameLimits
{
    Size minimum;
    Size maximum;
};

// The constants below are design pixels; the functions that take a scale (or a FrameStyle) give
// device pixels.
constexpr int32_t TitleHeight = 32;
constexpr int32_t ButtonWidth = 26;
constexpr int32_t ButtonHeight = 24;
// A side of a client's limits is cut to this (design 1.3).
constexpr int32_t LimitCap = 4096;
// `Reachable`: the width of a window that stays inside the area, and the height below its top.
constexpr int32_t ReachableWidth = 90;
constexpr int32_t ReachableHeight = 40;
// `DetectZone`'s band along the area's edges.
constexpr int32_t ZoneBand = 10;
// A title press becomes a move at this distance (Euclidean) from where it began.
constexpr int32_t MoveThreshold = 4;
// A window taken out of a zone is put with its title bar's middle under the pointer.
constexpr int32_t LeaveZoneOffsetY = 14;
// Two title presses within this time and distance are a double click.
constexpr uint32_t DoubleClickMilliseconds = 400;
constexpr int32_t DoubleClickDistance = 4;
// The prototype's MW and MH: no handle makes a window smaller than this, or than the client's
// own minimum if that is larger.
constexpr int32_t ResizeMinimumWidth = 240;
constexpr int32_t ResizeMinimumHeight = 160;

// UI::ScalePx: rounded half up, at least 1 for a value above 0.
int32_t Px(int32_t design, int32_t scale);
int32_t BorderOf(const FrameStyle& style);

// The frame is never drawn narrower than the four buttons (138 + 2b) nor lower than a title bar
// and one row (33 + 2b).
Size MinimumFrame(const FrameStyle& style);
Size FrameSize(Size content, const FrameStyle& style);
// 0 where the frame is smaller than its insets.
Size ContentSize(Size frame, const FrameStyle& style);

// A shell may not leave a work area smaller than this (cut to the output): a window needs its
// ReachableWidth and a title bar's reach to be inside it.
constexpr int32_t MinimumAreaWidth = 200;
constexpr int32_t MinimumAreaHeight = 100;
// True when `reserved` leaves at least the minimum area of `output`.
bool ReservedFits(Size output, const Reserved& reserved);
// The reserved sides cut until the work area is the minimum: the bottom and the right first, then
// the top and the left. A negative side counts as 0.
Reserved ClampReserved(Size output, const Reserved& reserved);
// area(): the output less the reserved sides, never negative.
Rectangle Area(Size output, const Reserved& reserved);
// zoneRect(): the second half takes the rest; an unknown zone is the area.
Rectangle ZoneRect(Zone zone, const Rectangle& area);
// detectZone(): corners, then the top, then the sides; the bottom edge alone is nothing.
Zone DetectZone(int32_t x, int32_t y, const Rectangle& area, int32_t scale = 1000);
// openApp(): the size less 16 and 12 of the area, at a cascade by the number of windows, then
// clampWin().
Rectangle Place(Size wanted, uint32_t window_count, const Rectangle& area, int32_t scale = 1000);
// openApp() with the position given (seed()).
Rectangle PlaceAt(Size wanted, int32_t x, int32_t y, const Rectangle& area, int32_t scale = 1000);
// clampWin(): the size cut to the area, then the position moved inside it.
Rectangle ClampToArea(const Rectangle& rectangle, const Rectangle& area);
// The end of a move: ReachableWidth of the width inside the area, and the top between the area's
// top and its bottom less ReachableHeight. The lower bound wins when the area is too small for
// both.
Rectangle Reachable(const Rectangle& rectangle, const Rectangle& area, int32_t scale = 1000);
// The move starts at MoveThreshold from the press: (dx, dy) is the pointer less the press.
bool MoveStarted(int32_t dx, int32_t dy, int32_t scale = 1000);
// During a move: the frame's size at the pointer less where in the frame the press was, x free and
// y never above the area's top.
Rectangle MovedFrame(const Rectangle& frame, int32_t offset_x, int32_t offset_y, int32_t x,
                     int32_t y, const Rectangle& area);
// The first step of a move that begins in a zone: the floating size, as far across the pointer as
// the press was across the zone's frame (rounded half up) and LeaveZoneOffsetY above it. Not cut
// to the area: MovedFrame does that.
Rectangle LeaveZone(const Rectangle& floating, const Rectangle& zone_frame, int32_t press_x,
                    int32_t x, int32_t y, int32_t scale = 1000);
// Two presses: the second counts when no more than DoubleClickMilliseconds and
// DoubleClickDistance (Euclidean) lie between them. A clock that went back is no double click.
bool DoubleClick(uint32_t earlier_ms, int32_t earlier_x, int32_t earlier_y, uint32_t now_ms,
                 int32_t x, int32_t y, int32_t scale = 1000);

// The client's limits as frame limits: each side cut to LimitCap, the insets added, a minimum
// above the area counted as the area, a maximum below the minimum ignored (then the cap), and
// never a minimum below MinimumFrame.
FrameLimits LimitsOf(const ContentLimits& limits, const FrameStyle& style, const Rectangle& area);
// The size inside the limits, then cut to the area; never below 0.
Size ClampFrameSize(Size wanted, const FrameLimits& limits, const Rectangle& area);

// True for the eight handles.
bool IsHandle(Part part);
// The size no handle goes below: ResizeMinimumWidth x ResizeMinimumHeight or the limits' minimum,
// whichever is larger, then at most the limits' maximum.
Size ResizeFloor(const FrameLimits& limits, int32_t scale = 1000);
// The handle's drag, from the frame as it was when the press began and the pointer's distance from
// it: the sides the part names follow the pointer, inside ResizeFloor, the limits' maximum and the
// area; the other sides stay. West keeps the right edge and north the bottom edge, and north stops
// at the area's top (or the frame's own if that is higher) with the bottom edge where it was. A
// part that is not a handle gives the start.
Rectangle Resize(Part part, const Rectangle& start, int32_t dx, int32_t dy,
                 const FrameLimits& limits, const Rectangle& area, int32_t scale = 1000);

// The rest are relative to the frame's top-left.
Rectangle TitleBarRect(Size frame, const FrameStyle& style);
Rectangle ContentRect(Size frame, const FrameStyle& style);
// Empty for a part that is not a button. Buttons are laid out for a frame of at least
// MinimumFrame's width.
Rectangle ButtonRect(Part button, Size frame, const FrameStyle& style);
// Where the title's text goes (16 high), as far as the title's content box reaches; the layout
// decides its alignment.
Rectangle TitleTextRect(Size frame, const FrameStyle& style);
// The handles first (corners before edges, reaching 3 px past the padding edge), then the buttons,
// the title bar and the content. None outside all of them. (x, y) may be negative.
Part PartAt(int32_t x, int32_t y, Size frame, const FrameStyle& style);

} // namespace FeatherOS::Desktop::Wm

#endif

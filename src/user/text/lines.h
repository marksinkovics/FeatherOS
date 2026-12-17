#ifndef FEATHEROS_USER_TEXT_LINES_H
#define FEATHEROS_USER_TEXT_LINES_H

#include "../graphics/color.h"
#include "../graphics/dirty_region.h"
#include "face.h"
#include "shape.h"

#include <stddef.h>
#include <stdint.h>

#include <string_view>

namespace FeatherOS::Graphics
{
class Canvas;
}

namespace FeatherOS::Text
{

using Graphics::Rectangle;

struct Point
{
    int32_t x;
    int32_t y;
};

struct Size
{
    int32_t width;
    int32_t height;

    bool operator==(const Size&) const = default;
};

// The width of a layout that does not wrap or cut.
constexpr int32_t Unbounded = -1;

// A caret is an offset and the side it is drawn on: `upstream` is the end of the line before when
// the offset is where a soft wrap ended that line.
struct Caret
{
    uint32_t offset;
    bool upstream;

    bool operator==(const Caret&) const = default;
};

enum class Motion : uint8_t
{
    Left,
    Right,
    WordLeft,
    WordRight,
    LineStart,
    LineEnd,
    Up,
    Down,
};

enum class Unit : uint8_t
{
    Cluster,
    Word,
    // The visual line.
    Line,
    // The hard line: up to and including its newline.
    Paragraph,
};

// Offsets [begin, end) of the text drawn in `color` instead of the line's own.
struct ColorRun
{
    size_t begin;
    size_t end;
    Graphics::Color color;
};

// Text laid out in lines that tile it: line n holds [LineBegin(n), LineStop(n)), a newline that
// ends it included. The queries here read the clusters the lines draw from, so measuring, hit
// testing, the caret and drawing cannot disagree. A Layout holds one text's clusters, a Flow
// shapes the line a query asks about.
class Lines
{
public:
    virtual ~Lines() = default;

    virtual std::string_view Content() const = 0;
    virtual size_t LineCount() const = 0;
    virtual size_t LineBegin(size_t line) const = 0;
    virtual size_t LineStop(size_t line) const = 0;
    virtual int32_t LineHeight() const = 0;
    // The width of a space.
    virtual int32_t SpaceWidth() const = 0;

    // The end of the line's text, before the newline that ends it.
    size_t LineEnd(size_t line) const;
    // True when a newline ends the line.
    bool LineEndsHard(size_t line) const;
    // The line's pen travel, with or without the spaces that end it.
    int32_t LineWidth(size_t line, bool with_trailing_spaces) const;
    // The line that holds the offset, a wrapped line's end offset belonging to the next.
    size_t LineHolding(size_t offset) const;
    // The line a caret is drawn on.
    size_t LineOf(Caret caret) const;

    // The caret stop nearest to the point (relative to the top-left of the first line): the line
    // by y, the nearer edge of a cluster by x.
    Caret HitTest(Point point) const;
    // The same on one line, by x alone.
    Caret HitTestLine(size_t line, int64_t x) const;
    // 1 px wide, a line high.
    Rectangle CaretRectangle(Caret caret) const;
    // The x of a caret on its line.
    int32_t CaretX(Caret caret) const;
    // One rectangle per line the range touches, at most `capacity`; when there are more, the last
    // holds the bounding box of the rest. A line holding only the range's newline gets an empty
    // rectangle. Returns the count.
    size_t SelectionRectangles(size_t begin, size_t end, Rectangle* out, size_t capacity) const;
    // `goal_x` keeps the column through Up and Down: below 0 it is taken from `from`, and it is
    // set to -1 by any other motion.
    Caret Move(Caret from, Motion motion, int32_t* goal_x) const;
    // The unit holding `offset`, as [result, *end).
    size_t Range(size_t offset, Unit unit, size_t* end) const;

    // Draws one line with its top-left at `origin`.
    void DrawLine(Graphics::Canvas& canvas, size_t line, Point origin, Graphics::Color color) const;
    // As DrawLine, with the clusters inside a run in the run's color; `runs` is sorted and does not
    // overlap.
    void DrawLineRuns(Graphics::Canvas& canvas, size_t line, Point origin, Graphics::Color color,
                      const ColorRun* runs, size_t run_count) const;
    // Draws every line below `origin`, those outside the canvas's clip left out.
    void Draw(Graphics::Canvas& canvas, Point origin, Graphics::Color color) const;

protected:
    // The shaped clusters of the line's text, valid until the next call; none for an empty line.
    virtual const Cluster* LineClusters(size_t line, size_t* count) const = 0;
    virtual const FontSet& Fonts() const = 0;
    // The text an ellipsis stands for in a line; both 0 when nothing is cut.
    virtual void Hidden(uint32_t* begin, uint32_t* end) const;
    // Whether a newline ends a line.
    virtual bool HardBreaks() const;

private:
    int32_t PenAt(size_t line, size_t offset) const;
};

} // namespace FeatherOS::Text

#endif

#ifndef FEATHEROS_USER_TEXT_LAYOUT_H
#define FEATHEROS_USER_TEXT_LAYOUT_H

#include "face.h"
#include "foreign.h"
#include "lines.h"
#include "shape.h"
#include "style.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Text
{

enum class Overflow : uint8_t
{
    Clip,
    EllipsisEnd,
    EllipsisMiddle,
};

enum class DecorationKind : uint8_t
{
    None,
    // A 1 px underline under uncommitted typed text.
    Preedit,
    // A 2 px underline under the part of it being converted.
    Segment,
};

// Unused until typing is built: a layout stores them and draws nothing for them.
struct Decoration
{
    uint32_t begin = 0;
    uint32_t end = 0;
    DecorationKind kind = DecorationKind::None;

    bool operator==(const Decoration&) const = default;
};

// Where the next line of `text` starts when this one starts at `start` and the pen may not pass
// `width` (Unbounded: only a newline ends it), by the rule TextArea has always had: a line breaks
// after its last space, a space that would overflow hangs instead, a word wider than the line
// breaks before the cluster that does not fit, and a line holds at least one cluster. With
// `hard_breaks` a newline ends the line and belongs to it. `work` counts the clusters examined. The
// clusters of the line, newline left out, are appended to `collect` when it is not null. With
// `leading_spaces_stay` the spaces that begin the line are not a place to break after: a first word
// too wide for the line keeps them and breaks inside (Label's rule).
size_t NextLineStart(std::string_view text, size_t start, int32_t width, bool hard_breaks,
                     const FontSet& fonts, const Style& style, Policy policy,
                     std::vector<Cluster>* collect, uint64_t* work,
                     bool leading_spaces_stay = false);

// Whether a line begins at `next` after the one that began at `current`: at the end of the text
// only after a newline that ended a line.
bool LineBeginsAt(std::string_view text, size_t next, size_t current, bool hard_breaks);

// One text, shaped once into lines. It copies the text; a long text is a Flow's job.
class Layout : public Lines
{
public:
    struct Options
    {
        // Unbounded, or the width lines wrap at (`wrap`) or are cut to (`overflow`).
        int32_t width = Unbounded;
        // Several lines: a newline ends a line (not under Policy::Untrusted) and a bounded width
        // breaks lines. Without it the text is one line, a newline being a control with no width.
        bool wrap = false;
        // Applies to a bounded one-line layout only.
        Overflow overflow = Overflow::Clip;
        Policy policy = Policy::Own;
        // One bullet per cluster; positions and offsets stay those of the real text.
        bool protect = false;
        // Wrapping only: see NextLineStart.
        bool leading_spaces_stay = false;
        // Begin and end of the typed text being composed and the part being converted.
        Decoration decorations[2];

        bool operator==(const Options&) const = default;
    };

    void Set(std::string_view text, const FontSet& fonts, const Style& style,
             const Options& options);
    // Applies Policy::Untrusted whatever the options say.
    void Set(const Foreign& text, const FontSet& fonts, const Style& style, Options options);

    const std::string& Text() const;
    const Options& GetOptions() const;
    // The widest line and the lines' height. A line's trailing spaces count except where they
    // hang: in a wrapping layout of bounded width.
    Size Extent() const;
    // Clusters examined to break and shape the text since the last Set.
    uint64_t Work() const;

    std::string_view Content() const override;
    size_t LineCount() const override;
    size_t LineBegin(size_t line) const override;
    size_t LineStop(size_t line) const override;
    int32_t LineHeight() const override;
    int32_t SpaceWidth() const override;

protected:
    const Cluster* LineClusters(size_t line, size_t* count) const override;
    const FontSet& Fonts() const override;
    void Hidden(uint32_t* begin, uint32_t* end) const override;
    bool HardBreaks() const override;

private:
    struct Line
    {
        uint32_t first;
        uint32_t count;
        uint32_t begin;
        uint32_t stop;
    };

    void Build();
    void CutEnd(int32_t width);
    void CutMiddle(int32_t width);
    // Replaces the clusters of the single line from `keep_begin` (prefix length) and puts the
    // ellipsis after them, then the last `suffix` clusters of the old line.
    void Splice(size_t prefix, size_t suffix, const std::vector<Cluster>& dots);
    std::vector<Cluster> Dots() const;

    std::string m_text;
    Options m_options;
    FontSet m_fonts;
    Style m_style;
    std::vector<Cluster> m_clusters;
    std::vector<Line> m_lines;
    int32_t m_line_height = 0;
    int32_t m_space = 0;
    uint32_t m_hidden_begin = 0;
    uint32_t m_hidden_end = 0;
    uint64_t m_work = 0;
};

} // namespace FeatherOS::Text

#endif

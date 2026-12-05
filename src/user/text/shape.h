#ifndef FEATHEROS_USER_TEXT_SHAPE_H
#define FEATHEROS_USER_TEXT_SHAPE_H

#include "face.h"
#include "foreign.h"
#include "style.h"

#include <stddef.h>
#include <stdint.h>

#include <string_view>

namespace FeatherOS::Text
{

constexpr uint16_t NoGlyph = 0xFFFF;

namespace ClusterFlag
{
// Which face of the set the glyph is from.
constexpr uint8_t FontMask = 0x03;
// Bits 2 and 3 are for the line breaker's verdict after the cluster; nothing sets them yet.
constexpr uint8_t BreakMask = 0x0C;
constexpr uint8_t Space = 0x10;
constexpr uint8_t WordStart = 0x20;
constexpr uint8_t MarksLeft = 0x40;
// Not from the text: an ellipsis or a hyphen a layout added.
constexpr uint8_t Synthetic = 0x80;
} // namespace ClusterFlag

struct Cluster
{
    // In the text shaped, in bytes; `length` bytes from there.
    uint32_t offset;
    uint16_t length;
    // Pixels, the kerning towards the next cluster included.
    int16_t advance;
    // The record in the face the flags name; 0 is the missing box and NoGlyph draws nothing.
    uint16_t glyph;
    // The bidirectional embedding level; 0 until right-to-left text is built.
    uint8_t level;
    uint8_t flags;
};
static_assert(sizeof(Cluster) == 12);

// Shapes clusters from `offset` (floored to a cluster boundary) until `capacity` is used or the
// text ends, and returns how many. Today a cluster is one code point, and a control is a cluster
// with no glyph and no advance (under Policy::Untrusted it is the replacement character). A
// cluster no face of the set holds is the missing box of the first face. With `style.tabular`
// each glyph is replaced by its equal-width form. A cluster's advance carries the kerning towards
// the next cluster of the same face, found by shaping one cluster past `capacity`; the last
// cluster of the text has none.
size_t Shape(std::string_view text, size_t offset, const FontSet& fonts, const Style& style,
             Cluster* out, size_t capacity, Policy policy = Policy::Own);

// The kerning folded into cluster.advance: the advance minus the record's own. 0 for NoGlyph,
// record 0 and Synthetic clusters.
int32_t KerningOf(const FontSet& fonts, const Cluster& cluster);

// The pen travel of a cluster list, saturated.
int32_t TotalAdvance(const Cluster* clusters, size_t count);

} // namespace FeatherOS::Text

#endif

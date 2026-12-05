#include "shape.h"

#include "segment.h"
#include "utf8.h"

namespace FeatherOS::Text
{

namespace
{

enum class Treatment : uint8_t
{
    Normal,
    Control,
    Replacement,
    Box,
};

constexpr bool IsC0OrDelete(char32_t code_point)
{
    return code_point < 0x20 || code_point == 0x7F;
}

bool IsInvisibleOrDirectional(char32_t code_point)
{
    return code_point == 0x00AD || code_point == 0x061C ||
           (code_point >= 0x200B && code_point <= 0x200F) ||
           (code_point >= 0x2028 && code_point <= 0x202E) ||
           (code_point >= 0x2060 && code_point <= 0x206F) ||
           (code_point >= 0xFE00 && code_point <= 0xFE0F) || code_point == 0xFEFF ||
           (code_point >= 0xFFF9 && code_point <= 0xFFFB) || code_point == 0xE0001 ||
           (code_point >= 0xE0020 && code_point <= 0xE007F) ||
           (code_point >= 0xE0100 && code_point <= 0xE01EF);
}

// Private use and noncharacters, which have no assigned meaning to draw.
bool IsUnassignable(char32_t code_point)
{
    return (code_point >= 0xE000 && code_point <= 0xF8FF) ||
           (code_point >= 0xFDD0 && code_point <= 0xFDEF) || (code_point & 0xFFFE) == 0xFFFE ||
           code_point >= 0xF0000;
}

Treatment Classify(char32_t code_point, Policy policy)
{
    if (policy != Policy::Untrusted)
    {
        return IsC0OrDelete(code_point) ? Treatment::Control : Treatment::Normal;
    }
    if (IsC0OrDelete(code_point) || (code_point >= 0x80 && code_point <= 0x9F))
    {
        return Treatment::Replacement;
    }
    if (IsInvisibleOrDirectional(code_point) || IsUnassignable(code_point))
    {
        return Treatment::Box;
    }
    return Treatment::Normal;
}

struct Pick
{
    uint8_t face = 0;
    uint16_t glyph = 0;
};

Pick Find(const FontSet& fonts, const uint8_t* order, size_t order_count, char32_t code_point)
{
    for (size_t position = 0; position < order_count; ++position)
    {
        uint32_t record = 0;
        if (fonts.At(order[position]).Locate(code_point, &record) && record < NoGlyph)
        {
            return {order[position], static_cast<uint16_t>(record)};
        }
    }
    return {0, 0};
}

int16_t AdvanceOf(const FontSet& fonts, const Pick& pick)
{
    const uint32_t advance = fonts.At(pick.face).View().GlyphAt(pick.glyph).advance;
    return static_cast<int16_t>(advance > INT16_MAX ? INT16_MAX : advance);
}

// Shapes the cluster at `offset` into *cluster, kerning excluded; returns the bytes it covers.
size_t ShapeOne(std::string_view text, size_t offset, const FontSet& fonts, const Style& style,
                const uint8_t* order, size_t order_count, Policy policy, Cluster* cluster)
{
    size_t used = 0;
    const char32_t code_point = DecodeNext(text.data() + offset, text.size() - offset, &used);
    *cluster = {static_cast<uint32_t>(offset), static_cast<uint16_t>(used), 0, NoGlyph, 0, 0};
    if (order_count == 0)
    {
        return used;
    }
    Pick pick;
    switch (Classify(code_point, policy))
    {
    case Treatment::Control:
        return used;
    case Treatment::Replacement:
        pick = Find(fonts, order, order_count, ReplacementCharacter);
        break;
    case Treatment::Box:
        break;
    case Treatment::Normal:
        pick = Find(fonts, order, order_count, code_point);
        break;
    }
    if (style.tabular && pick.glyph != 0)
    {
        const uint32_t record = fonts.At(pick.face).View().Substitute(Feature::Tabular, pick.glyph);
        pick.glyph = record < NoGlyph ? static_cast<uint16_t>(record) : pick.glyph;
    }
    cluster->glyph = pick.glyph;
    cluster->advance = AdvanceOf(fonts, pick);
    cluster->flags = static_cast<uint8_t>(pick.face & ClusterFlag::FontMask);
    if (code_point == U' ')
    {
        cluster->flags |= ClusterFlag::Space;
    }
    return used;
}

void AddKerning(const FontSet& fonts, Cluster* current, const Cluster& next)
{
    const uint8_t face = current->flags & ClusterFlag::FontMask;
    if (current->glyph == NoGlyph || current->glyph == 0 || next.glyph == NoGlyph ||
        next.glyph == 0 || face != (next.flags & ClusterFlag::FontMask))
    {
        return;
    }
    const int32_t sum =
        current->advance + fonts.At(face).View().Kerning(current->glyph, next.glyph);
    current->advance =
        static_cast<int16_t>(sum > INT16_MAX ? INT16_MAX : (sum < INT16_MIN ? INT16_MIN : sum));
}

} // namespace

size_t Shape(std::string_view text, size_t offset, const FontSet& fonts, const Style& style,
             Cluster* out, size_t capacity, Policy policy)
{
    uint8_t order[FontSet::MaximumFaces];
    const size_t order_count = fonts.Order(style.language, order);
    size_t count = 0;
    offset = ClusterStart(text, offset);
    Cluster pending;
    bool have = false;
    while (capacity != 0 && offset < text.size())
    {
        Cluster next;
        offset += ShapeOne(text, offset, fonts, style, order, order_count, policy, &next);
        if (have)
        {
            AddKerning(fonts, &pending, next);
            out[count++] = pending;
        }
        pending = next;
        have = true;
        if (count == capacity)
        {
            return count;
        }
    }
    if (have)
    {
        out[count++] = pending;
    }
    return count;
}

int32_t KerningOf(const FontSet& fonts, const Cluster& cluster)
{
    if (cluster.glyph == NoGlyph || cluster.glyph == 0 || (cluster.flags & ClusterFlag::Synthetic))
    {
        return 0;
    }
    const uint32_t advance =
        fonts.At(cluster.flags & ClusterFlag::FontMask).View().GlyphAt(cluster.glyph).advance;
    return cluster.advance - static_cast<int32_t>(advance > INT16_MAX ? INT16_MAX : advance);
}

int32_t TotalAdvance(const Cluster* clusters, size_t count)
{
    int64_t total = 0;
    for (size_t index = 0; index < count; ++index)
    {
        total += clusters[index].advance;
    }
    return total > INT32_MAX ? INT32_MAX : static_cast<int32_t>(total);
}

} // namespace FeatherOS::Text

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

} // namespace

size_t Shape(std::string_view text, size_t offset, const FontSet& fonts, const Style& style,
             Cluster* out, size_t capacity, Policy policy)
{
    uint8_t order[FontSet::MaximumFaces];
    const size_t order_count = fonts.Order(style.language, order);
    size_t count = 0;
    offset = ClusterStart(text, offset);
    while (offset < text.size() && count < capacity)
    {
        size_t used = 0;
        const char32_t code_point = DecodeNext(text.data() + offset, text.size() - offset, &used);
        Cluster& cluster = out[count++];
        cluster = {static_cast<uint32_t>(offset), static_cast<uint16_t>(used), 0, NoGlyph, 0, 0};
        offset += used;
        if (order_count == 0)
        {
            continue;
        }
        Pick pick;
        switch (Classify(code_point, policy))
        {
        case Treatment::Control:
            continue;
        case Treatment::Replacement:
            pick = Find(fonts, order, order_count, ReplacementCharacter);
            break;
        case Treatment::Box:
            break;
        case Treatment::Normal:
            pick = Find(fonts, order, order_count, code_point);
            break;
        }
        cluster.glyph = pick.glyph;
        cluster.advance = AdvanceOf(fonts, pick);
        cluster.flags = static_cast<uint8_t>(pick.face & ClusterFlag::FontMask);
        if (code_point == U' ')
        {
            cluster.flags |= ClusterFlag::Space;
        }
    }
    return count;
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

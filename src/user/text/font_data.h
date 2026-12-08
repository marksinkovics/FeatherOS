#ifndef FEATHEROS_USER_TEXT_FONT_DATA_H
#define FEATHEROS_USER_TEXT_FONT_DATA_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Text
{

enum class FontStatus : int32_t
{
    Ok = 0,
    Size,
    Short,
    Magic,
    Version,
    Header,
    Reserved,
    Length,
    Checksum,
    Layout,
    Order,
    Range,
    Missing,
    Text,
};

const char* FontStatusName(FontStatus status);

struct Glyph
{
    char32_t code_point;
    uint32_t bitmap_offset;
    uint16_t width;
    uint16_t height;
    int16_t left;
    int16_t top;
    uint16_t advance;
    uint8_t first_class;
    uint8_t second_class;
};

enum class Feature : uint8_t
{
    Tabular = 1,
};

class FontView
{
public:
    static constexpr size_t MaximumFileSize = size_t{4} << 20;
    static constexpr size_t HeaderSize = 96;
    static constexpr size_t RecordSize = 20;
    static constexpr uint16_t FormatVersion = 2;
    static constexpr char32_t Unencoded = 0xFFFFFFFF;
    static constexpr uint32_t MaximumRecords = 65535;

    static FontStatus Parse(const uint8_t* bytes, size_t size, FontView* view);

    bool Valid() const;
    bool Monospace() const;
    uint16_t EmSize() const;
    uint16_t LineHeight() const;
    int16_t Ascent() const;
    int16_t Descent() const;
    uint16_t CellWidth() const;
    uint32_t GlyphCount() const;
    // Records [0, EncodedCount()) are sorted by code point; the rest are reached only by
    // Substitute.
    uint32_t EncodedCount() const;
    uint16_t XHeight() const;
    uint16_t CapHeight() const;
    const char* Name() const;
    const char* Notice() const;

    Glyph GlyphAt(uint32_t index) const;
    bool Contains(char32_t code_point) const;
    // Record 0, the missing-glyph box, for a code point the font lacks.
    Glyph Find(char32_t code_point) const;
    // Coverage 0 to 15; 0 outside the bitmap.
    uint8_t Coverage(const Glyph& glyph, int32_t x, int32_t y) const;
    // The glyph's rows of packed coverage, BitmapStride(width) bytes each, the high nibble first.
    const uint8_t* Bitmap(const Glyph& glyph) const;
    static size_t BitmapStride(uint32_t width);

    // The record number of the code point; false, with *index untouched, when the font lacks it.
    bool Locate(char32_t code_point, uint32_t* index) const;

    bool HasKerning() const;
    // Pixels after record `first` before record `second`; 0 with no matrix or a record >= count.
    int32_t Kerning(uint32_t first, uint32_t second) const;
    // The record `feature` turns `record` into; `record` itself when none.
    uint32_t Substitute(Feature feature, uint32_t record) const;

private:
    const uint8_t* m_table = nullptr;
    const uint8_t* m_bitmaps = nullptr;
    const char* m_name = nullptr;
    const char* m_notice = nullptr;
    uint32_t m_count = 0;
    const uint8_t* m_matrix = nullptr;
    const uint8_t* m_substitutions = nullptr;
    uint32_t m_encoded = 0;
    uint32_t m_substitution_count = 0;
    uint32_t m_dense = 0;
    uint16_t m_x_height = 0;
    uint16_t m_cap_height = 0;
    uint8_t m_rows = 0;
    uint8_t m_columns = 0;
    uint16_t m_em = 0;
    uint16_t m_line_height = 0;
    int16_t m_ascent = 0;
    int16_t m_descent = 0;
    uint16_t m_cell_width = 0;
    bool m_monospace = false;
};

// Per channel, in sRGB with no gamma: (f * a + b * (255 - a) + 127) / 255 with a = coverage * 17.
uint32_t Blend(uint32_t background, uint32_t foreground, uint32_t coverage);

} // namespace FeatherOS::Text

#endif

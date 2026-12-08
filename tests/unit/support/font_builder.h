#ifndef FEATHEROS_TESTS_SUPPORT_FONT_BUILDER_H
#define FEATHEROS_TESTS_SUPPORT_FONT_BUILDER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::TestSupport
{

struct TestGlyph
{
    uint32_t code_point = 0;
    int16_t left = 0;
    int16_t top = 0;
    uint16_t advance = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    // width * height values of 0 to 15, row by row.
    std::vector<uint8_t> coverage;
    uint8_t first_class = 0;
    uint8_t second_class = 0;
};

constexpr uint32_t UnencodedCodePoint = 0xFFFFFFFF;

struct TestSubstitution
{
    uint8_t feature = 1;
    uint16_t source = 0;
    uint16_t target = 0;
};

struct TestFont
{
    std::string name = "test 16";
    std::string notice = "Made for the tests. SIL Open Font License 1.1.";
    std::string text_suffix;
    bool monospace = false;
    uint16_t em = 13;
    uint16_t line_height = 16;
    int16_t ascent = 13;
    int16_t descent = 3;
    uint16_t cell_width = 0;
    // 2 writes the current format; 1 writes the old 64-byte header (which the parser refuses).
    uint16_t version = 2;
    uint16_t x_height = 8;
    uint16_t cap_height = 11;
    std::vector<TestGlyph> glyphs;
    // Glyphs with code point UnencodedCodePoint must come last; the encoded count is derived.
    uint8_t kerning_rows = 0;
    uint8_t kerning_columns = 0;
    // kerning_rows * kerning_columns values, row by row; empty for no kerning section.
    std::vector<int8_t> kerning;
    std::vector<TestSubstitution> substitutions;
};

namespace FontOffset
{
constexpr size_t Magic = 0;
constexpr size_t Version = 4;
constexpr size_t HeaderSize = 6;
constexpr size_t FileSize = 8;
constexpr size_t Flags = 12;
constexpr size_t Em = 16;
constexpr size_t LineHeight = 18;
constexpr size_t Ascent = 20;
constexpr size_t Descent = 22;
constexpr size_t CellWidth = 24;
constexpr size_t CoverageBits = 26;
constexpr size_t Reserved = 27;
constexpr size_t GlyphCount = 28;
constexpr size_t TableOffset = 32;
constexpr size_t TableSize = 36;
constexpr size_t BitmapsOffset = 40;
constexpr size_t BitmapsSize = 44;
constexpr size_t TextOffset = 48;
constexpr size_t TextSize = 52;
constexpr size_t Checksum = 56;
constexpr size_t XHeight = 64;
constexpr size_t CapHeight = 66;
constexpr size_t EncodedCount = 68;
constexpr size_t KerningOffset = 72;
constexpr size_t KerningSize = 76;
constexpr size_t SubstitutionsOffset = 80;
constexpr size_t SubstitutionsSize = 84;
constexpr size_t ReservedTail = 88;
constexpr size_t RecordSize = 20;
constexpr size_t FirstClass = 18;
constexpr size_t SecondClass = 19;
} // namespace FontOffset

uint8_t SampleCoverage(uint32_t code_point, int x, int y);

// Record 0 (a hollow box), U+0020-007E, U+00A0 (with hand-written coverage), U+00E9, U+0391,
// U+2500 and U+10FFFF.
TestFont SampleFont();

// SampleFont with two unencoded records at the end, classes (A first 1, T first 2; V second 1,
// A second 2), a 3 x 3 matrix (A V -2, T A -1) and tabular substitutions of '1' and '2' to them.
TestFont KerningFont();

// The record number of a code point in SampleFont or KerningFont.
size_t SampleRecord(uint32_t code_point);

std::vector<uint8_t> BuildFont(const TestFont& font);

void Seal(std::vector<uint8_t>& bytes);

uint16_t Get16(const std::vector<uint8_t>& bytes, size_t offset);
uint32_t Get32(const std::vector<uint8_t>& bytes, size_t offset);
void Put16(std::vector<uint8_t>& bytes, size_t offset, uint16_t value);
void Put32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value);

size_t RecordOffset(const std::vector<uint8_t>& bytes, size_t index);
// The offset in the file of the first byte of record `index`'s bitmap.
size_t BitmapOffset(const std::vector<uint8_t>& bytes, size_t index);

} // namespace FeatherOS::TestSupport

#endif

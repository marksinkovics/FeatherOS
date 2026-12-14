#include <catch2/catch_test_macros.hpp>

#include "kernel/framebuffer/console_font.h"
#include "support/font_builder.h"
#include "user/text/font_data.h"
#include "user/text/utf8.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace Text = FeatherOS::Text;
namespace Support = FeatherOS::TestSupport;
using Support::BitmapOffset;
using Support::Get16;
using Support::Get32;
using Support::Put16;
using Support::Put32;
using Support::RecordOffset;
using Support::FontOffset::Ascent;
using Support::FontOffset::BitmapsOffset;
using Support::FontOffset::BitmapsSize;
using Support::FontOffset::CellWidth;
using Support::FontOffset::CapHeight;
using Support::FontOffset::CoverageBits;
using Support::FontOffset::EncodedCount;
using Support::FontOffset::FirstClass;
using Support::FontOffset::KerningOffset;
using Support::FontOffset::KerningSize;
using Support::FontOffset::ReservedTail;
using Support::FontOffset::SecondClass;
using Support::FontOffset::SubstitutionsOffset;
using Support::FontOffset::SubstitutionsSize;
using Support::FontOffset::XHeight;
using Support::FontOffset::FileSize;
using Support::FontOffset::Flags;
using Support::FontOffset::GlyphCount;
using Support::FontOffset::HeaderSize;
using Support::FontOffset::Reserved;
using Support::FontOffset::TableOffset;
using Support::FontOffset::TableSize;
using Support::FontOffset::TextOffset;
using Support::FontOffset::TextSize;
using Support::FontOffset::Version;
using Text::FontStatus;
using Text::FontView;

namespace
{

using Bytes = std::vector<uint8_t>;

FontStatus Parse(const Bytes& bytes, FontView* view = nullptr)
{
    FontView local;
    return FontView::Parse(bytes.data(), bytes.size(), view != nullptr ? view : &local);
}

Bytes Sealed(const std::function<void(Bytes&)>& edit)
{
    Bytes bytes = Support::BuildFont(Support::SampleFont());
    edit(bytes);
    Support::Seal(bytes);
    return bytes;
}

Bytes Unsealed(const std::function<void(Bytes&)>& edit)
{
    Bytes bytes = Support::BuildFont(Support::SampleFont());
    edit(bytes);
    return bytes;
}

size_t IndexOf(uint32_t code_point)
{
    const Support::TestFont font = Support::SampleFont();
    for (size_t index = 0; index < font.glyphs.size(); ++index)
    {
        if (font.glyphs[index].code_point == code_point)
        {
            return index;
        }
    }
    FAIL("code point " << code_point << " is not in the sample font");
    return 0;
}

Bytes ReadFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    return Bytes(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

std::string FontPath(const std::string& name)
{
    return std::string(FEATHEROS_FONT_DIRECTORY) + "/" + name;
}

} // namespace

TEST_CASE("a well-formed font parses and reports its header", "[font]")
{
    const Bytes bytes = Support::BuildFont(Support::SampleFont());
    FontView view;
    REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
    CHECK(view.Valid());
    CHECK_FALSE(view.Monospace());
    CHECK(view.EmSize() == 13);
    CHECK(view.LineHeight() == 16);
    CHECK(view.Ascent() == 13);
    CHECK(view.Descent() == 3);
    CHECK(view.CellWidth() == 0);
    CHECK(view.GlyphCount() == 1 + 95 + 5);
    CHECK(view.EncodedCount() == view.GlyphCount());
    CHECK(view.XHeight() == 8);
    CHECK(view.CapHeight() == 11);
    CHECK_FALSE(view.HasKerning());
    CHECK(view.Kerning(1, 2) == 0);
    CHECK(view.Substitute(Text::Feature::Tabular, 5) == 5);
    CHECK(std::string(view.Name()) == "test 16");
    CHECK(std::string(view.Notice()) == "Made for the tests. SIL Open Font License 1.1.");
    CHECK_FALSE(FontView().Valid());
}

TEST_CASE("zero padding after the text is accepted", "[font]")
{
    Support::TestFont font = Support::SampleFont();
    font.text_suffix = std::string(3, '\0');
    CHECK(Parse(Support::BuildFont(font)) == FontStatus::Ok);
    font.text_suffix = "x";
    CHECK(Parse(Support::BuildFont(font)) == FontStatus::Text);
}

TEST_CASE("a monospace font parses when every advance is the cell width", "[font]")
{
    Support::TestFont font = Support::SampleFont();
    font.monospace = true;
    font.cell_width = 7;
    for (Support::TestGlyph& glyph : font.glyphs)
    {
        glyph.advance = 7;
    }
    FontView view;
    REQUIRE(Parse(Support::BuildFont(font), &view) == FontStatus::Ok);
    CHECK(view.Monospace());
    CHECK(view.CellWidth() == 7);
}

TEST_CASE("lookup finds records at both ends, in the dense run and by search", "[font]")
{
    const Bytes bytes = Support::BuildFont(Support::SampleFont());
    FontView view;
    REQUIRE(Parse(bytes, &view) == FontStatus::Ok);

    CHECK(view.Find(0).code_point == 0);
    CHECK(view.Find(0x20).code_point == 0x20);
    CHECK(view.Find('A').code_point == 'A');
    CHECK(view.Find(0x7E).code_point == 0x7E);
    CHECK(view.Find(0xA0).code_point == 0xA0);
    CHECK(view.Find(0xE9).code_point == 0xE9);
    CHECK(view.Find(0x391).code_point == 0x391);
    CHECK(view.Find(0x2500).code_point == 0x2500);
    CHECK(view.Find(0x10FFFF).code_point == 0x10FFFF);
    for (char32_t code_point = 0x20; code_point <= 0x7E; ++code_point)
    {
        CHECK(view.Find(code_point).code_point == code_point);
        CHECK(view.Contains(code_point));
    }

    CHECK_FALSE(view.Contains(0x1F));
    CHECK_FALSE(view.Contains(0x7F));
    CHECK_FALSE(view.Contains(0xA1));
    CHECK_FALSE(view.Contains(0x2501));
    CHECK_FALSE(view.Contains(0x110000));
    CHECK(view.Find(0x7F).code_point == 0);
    CHECK(view.Find(0xA1).code_point == 0);
    CHECK(view.Find(0x10FFFE).code_point == 0);
    CHECK(view.Find(0xFFFFFFFF).code_point == 0);
    CHECK(view.Find(0x7F).advance == 7);
}

TEST_CASE("lookup works without a dense ASCII run", "[font]")
{
    Support::TestFont font = Support::SampleFont();
    font.glyphs.erase(font.glyphs.begin() + 1 + 10);
    const Bytes bytes = Support::BuildFont(font);
    FontView view;
    REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
    CHECK(view.Find('A').code_point == 'A');
    CHECK(view.Find(0x20 + 10).code_point == 0);
    CHECK(view.Find(0x7E).code_point == 0x7E);
    CHECK(view.Find(0x391).code_point == 0x391);
}

TEST_CASE("coverage reads the packed nibbles of a glyph written in the test", "[font]")
{
    const Bytes bytes = Support::BuildFont(Support::SampleFont());
    const size_t offset = BitmapOffset(bytes, IndexOf(0xA0));
    CHECK(bytes[offset + 0] == 0x12);
    CHECK(bytes[offset + 1] == 0x30);
    CHECK(bytes[offset + 2] == 0xF0);
    CHECK(bytes[offset + 3] == 0x70);

    FontView view;
    REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
    const Text::Glyph glyph = view.Find(0xA0);
    CHECK(glyph.width == 3);
    CHECK(glyph.height == 2);
    CHECK(glyph.left == -1);
    CHECK(glyph.top == 2);
    CHECK(glyph.advance == 5);
    const uint8_t expected[2][3] = {{1, 2, 3}, {15, 0, 7}};
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 3; ++x)
        {
            CHECK(view.Coverage(glyph, x, y) == expected[y][x]);
        }
    }
    CHECK(view.Coverage(glyph, 3, 0) == 0);
    CHECK(view.Coverage(glyph, 0, 2) == 0);
    CHECK(view.Coverage(glyph, -1, 0) == 0);
    CHECK(view.Coverage(glyph, 0, -1) == 0);
}

TEST_CASE("coverage of every sample glyph matches what was written", "[font]")
{
    const Support::TestFont font = Support::SampleFont();
    FontView view;
    const Bytes bytes = Support::BuildFont(font);
    REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
    for (const Support::TestGlyph& written : font.glyphs)
    {
        const Text::Glyph glyph = view.Find(written.code_point);
        REQUIRE(glyph.code_point == written.code_point);
        REQUIRE(glyph.width == written.width);
        REQUIRE(glyph.height == written.height);
        for (int y = 0; y < glyph.height; ++y)
        {
            for (int x = 0; x < glyph.width; ++x)
            {
                REQUIRE(view.Coverage(glyph, x, y) ==
                        written.coverage[static_cast<size_t>(y * glyph.width + x)]);
            }
        }
    }
}

TEST_CASE("a file over 4 MiB or under the header is refused first", "[font]")
{
    const Bytes bytes = Support::BuildFont(Support::SampleFont());
    FontView view;
    CHECK(FontView::Parse(bytes.data(), 4U * 1024U * 1024U + 1, &view) == FontStatus::Size);
    CHECK(FontView::Parse(bytes.data(), 95, &view) == FontStatus::Short);
    CHECK(FontView::Parse(bytes.data(), 0, &view) == FontStatus::Short);
    CHECK_FALSE(view.Valid());
}

namespace
{

struct Refusal
{
    const char* name;
    FontStatus expected;
    std::function<Bytes()> make;
};

} // namespace

TEST_CASE("every refusal of the format is reported", "[font]")
{
    const size_t last = Support::SampleFont().glyphs.size() - 1;
    const size_t empty = IndexOf(0x20);
    const std::vector<Refusal> cases = {
        {"magic", FontStatus::Magic, [] { return Sealed([](Bytes& b) { b[0] = 'X'; }); }},
        {"version", FontStatus::Version,
         [] { return Sealed([](Bytes& b) { Put16(b, Version, 3); }); }},
        {"version 1 file", FontStatus::Version,
         []
         {
             Support::TestFont font = Support::SampleFont();
             font.version = 1;
             return Support::BuildFont(font);
         }},
        {"header size", FontStatus::Header,
         [] { return Sealed([](Bytes& b) { Put16(b, HeaderSize, 97); }); }},
        {"coverage bits", FontStatus::Header,
         [] { return Sealed([](Bytes& b) { b[CoverageBits] = 8; }); }},
        {"unknown flag", FontStatus::Header,
         [] { return Sealed([](Bytes& b) { Put32(b, Flags, 2); }); }},
        {"reserved byte", FontStatus::Reserved,
         [] { return Sealed([](Bytes& b) { b[Reserved] = 1; }); }},
        {"reserved tail", FontStatus::Reserved,
         [] { return Sealed([](Bytes& b) { b[ReservedTail + 7] = 1; }); }},
        {"record class without kerning", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { b[RecordOffset(b, 5) + FirstClass] = 1; }); }},
        {"padding nibble", FontStatus::Reserved,
         []
         {
             return Sealed(
                 [](Bytes& b)
                 {
                     const size_t index = IndexOf('A');
                     const uint16_t width = Get16(b, RecordOffset(b, index) + 8);
                     REQUIRE(width % 2 == 1);
                     b[BitmapOffset(b, index) + (width + 1) / 2 - 1] |= 0x01;
                 });
         }},
        {"length larger", FontStatus::Length,
         [] { return Sealed([](Bytes& b) { Put32(b, FileSize, Get32(b, FileSize) + 1); }); }},
        {"length smaller", FontStatus::Length,
         [] { return Sealed([](Bytes& b) { Put32(b, FileSize, Get32(b, FileSize) - 1); }); }},
        {"appended byte", FontStatus::Length,
         [] { return Sealed([](Bytes& b) { b.push_back(0); }); }},
        {"checksum field", FontStatus::Checksum,
         [] { return Unsealed([](Bytes& b) { b[Support::FontOffset::Checksum] ^= 1; }); }},
        {"checksum header", FontStatus::Checksum,
         [] { return Unsealed([](Bytes& b) { Put16(b, Support::FontOffset::Em, 14); }); }},
        {"table unaligned", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, TableOffset, 66); }); }},
        {"bitmaps unaligned", FontStatus::Layout,
         []
         {
             return Sealed([](Bytes& b) { Put32(b, BitmapsOffset, Get32(b, BitmapsOffset) + 1); });
         }},
        {"text unaligned", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, TextOffset, Get32(b, TextOffset) + 1); }); }},
        {"table inside the header", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, TableOffset, 92); }); }},
        {"table size", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, TableSize, Get32(b, TableSize) - 20); }); }},
        {"glyph count", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, GlyphCount, Get32(b, GlyphCount) + 1); }); }},
        {"table over bitmaps", FontStatus::Layout,
         []
         {
             return Sealed([](Bytes& b) { Put32(b, BitmapsOffset, Get32(b, BitmapsOffset) - 20); });
         }},
        {"bitmaps over text", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, BitmapsSize, Get32(b, BitmapsSize) + 4); }); }},
        {"text out of order", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, TextOffset, Get32(b, BitmapsOffset)); }); }},
        {"text past the end", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, TextSize, Get32(b, TextSize) + 1); }); }},
        {"text size wraps", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, TextSize, 0xFFFFFFFFU); }); }},
        {"duplicate code point", FontStatus::Order,
         [=]
         {
             return Sealed([=](Bytes& b)
                           { Put32(b, RecordOffset(b, 5), Get32(b, RecordOffset(b, 4))); });
         }},
        {"descending code points", FontStatus::Order,
         [=]
         {
             return Sealed([=](Bytes& b)
                           { Put32(b, RecordOffset(b, 5), Get32(b, RecordOffset(b, 3))); });
         }},
        {"code point past U+10FFFF", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put32(b, RecordOffset(b, last), 0x110000); }); }},
        {"surrogate", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put32(b, RecordOffset(b, last - 1), 0xD800); }); }},
        {"last surrogate", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put32(b, RecordOffset(b, last - 1), 0xDFFF); }); }},
        {"bitmap one byte past its section", FontStatus::Range,
         [=]
         {
             return Sealed(
                 [=](Bytes& b)
                 { Put32(b, RecordOffset(b, last) + 4, Get32(b, RecordOffset(b, last) + 4) + 1); });
         }},
        {"bitmap far past its section", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put32(b, RecordOffset(b, 5) + 4, 0xFFFFFFF0U); }); }},
        {"width over 256", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put16(b, RecordOffset(b, empty) + 8, 257); }); }},
        {"height over 256", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put16(b, RecordOffset(b, empty) + 10, 257); }); }},
        {"left bearing over 4 lines", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put16(b, RecordOffset(b, 5) + 12, 65); }); }},
        {"left bearing under -4 lines", FontStatus::Range,
         [=]
         {
             return Sealed([=](Bytes& b)
                           { Put16(b, RecordOffset(b, 5) + 12, static_cast<uint16_t>(-65)); });
         }},
        {"top over 4 lines", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put16(b, RecordOffset(b, 5) + 14, 65); }); }},
        {"advance over 4 lines", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put16(b, RecordOffset(b, 5) + 16, 65); }); }},
        {"monospace advance", FontStatus::Range,
         []
         {
             return Sealed(
                 [](Bytes& b)
                 {
                     Put32(b, Flags, 1);
                     Put16(b, CellWidth, 6);
                 });
         }},
        {"monospace without a cell", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put32(b, Flags, 1); }); }},
        {"proportional with a cell", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put16(b, CellWidth, 6); }); }},
        {"ascent plus descent", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put16(b, Ascent, 14); }); }},
        {"negative ascent", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put16(b, Ascent, static_cast<uint16_t>(-1)); }); }},
        {"no record 0", FontStatus::Missing,
         [=] { return Sealed([=](Bytes& b) { Put32(b, RecordOffset(b, 0), 1); }); }},
        {"glyph count without a table", FontStatus::Layout,
         [] { return Sealed([](Bytes& b) { Put32(b, GlyphCount, 0); }); }},
        {"no records", FontStatus::Missing,
         []
         {
             return Sealed(
                 [](Bytes& b)
                 {
                     Put32(b, GlyphCount, 0);
                     Put32(b, TableSize, 0);
                     Put32(b, EncodedCount, 0);
                 });
         }},
        {"encoded count over the record count", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put32(b, EncodedCount, Get32(b, GlyphCount) + 1); }); }},
        {"x-height over the line", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put16(b, XHeight, 17); }); }},
        {"cap height over the line", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put16(b, CapHeight, 17); }); }},
        {"encoded record without a code point", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put32(b, RecordOffset(b, last), 0xFFFFFFFF); }); }},
        {"unencoded record with a code point", FontStatus::Range,
         [=] { return Sealed([=](Bytes& b) { Put32(b, EncodedCount, last); }); }},
        {"encoded count zero, record 0 not unencoded", FontStatus::Range,
         [] { return Sealed([](Bytes& b) { Put32(b, EncodedCount, 0); }); }},
        {"unterminated text", FontStatus::Text,
         [] { return Sealed([](Bytes& b) { b[b.size() - 1] = 'x'; }); }},
        {"name runs into notice", FontStatus::Text,
         [] { return Sealed([](Bytes& b) { b[Get32(b, TextOffset) + 7] = 'x'; }); }},
        {"overlong name", FontStatus::Text,
         []
         {
             return Sealed(
                 [](Bytes& b)
                 {
                     b[Get32(b, TextOffset)] = 0xC0;
                     b[Get32(b, TextOffset) + 1] = 0x80;
                 });
         }},
        {"surrogate in notice", FontStatus::Text,
         []
         {
             return Sealed(
                 [](Bytes& b)
                 {
                     const size_t at = Get32(b, TextOffset) + 8;
                     b[at] = 0xED;
                     b[at + 1] = 0xA0;
                     b[at + 2] = 0x80;
                 });
         }},
    };
    for (const Refusal& refusal : cases)
    {
        INFO(refusal.name);
        const Bytes bytes = refusal.make();
        FontView view;
        const FontStatus status = Parse(bytes, &view);
        CHECK(Text::FontStatusName(status) == std::string(Text::FontStatusName(refusal.expected)));
        CHECK_FALSE(view.Valid());
    }
}

TEST_CASE("limits are accepted at the boundary", "[font]")
{
    const auto accepted = [](const std::function<void(Bytes&)>& edit)
    { return Parse(Sealed(edit)) == FontStatus::Ok; };
    CHECK(accepted([](Bytes& b) { Put16(b, RecordOffset(b, 5) + 12, 64); }));
    CHECK(
        accepted([](Bytes& b) { Put16(b, RecordOffset(b, 5) + 12, static_cast<uint16_t>(-64)); }));
    CHECK(accepted([](Bytes& b) { Put16(b, RecordOffset(b, 5) + 14, 64); }));
    CHECK(accepted([](Bytes& b) { Put16(b, RecordOffset(b, 5) + 16, 64); }));
    CHECK(accepted(
        [](Bytes& b)
        {
            Put16(b, Ascent, 16);
            Put16(b, Ascent + 2, 0);
        }));
    CHECK(accepted(
        [](Bytes& b)
        {
            const size_t index = IndexOf(0x20);
            Put16(b, RecordOffset(b, index) + 8, 256);
            Put16(b, RecordOffset(b, index) + 10, 0);
        }));
}

TEST_CASE("when a file has two defects the earlier refusal wins", "[font]")
{
    const auto status = [](const std::function<void(Bytes&)>& edit, bool seal)
    {
        Bytes bytes = Support::BuildFont(Support::SampleFont());
        edit(bytes);
        if (seal)
        {
            Support::Seal(bytes);
        }
        return std::string(Text::FontStatusName(Parse(bytes)));
    };
    CHECK(status(
              [](Bytes& b)
              {
                  b[0] = 'X';
                  Put16(b, Version, 9);
              },
              true) == "magic");
    CHECK(status(
              [](Bytes& b)
              {
                  Put16(b, Version, 9);
                  Put16(b, HeaderSize, 1);
              },
              true) == "version");
    CHECK(status(
              [](Bytes& b)
              {
                  Put16(b, HeaderSize, 1);
                  b[Reserved] = 1;
              },
              true) == "header");
    CHECK(status(
              [](Bytes& b)
              {
                  b[Reserved] = 1;
                  Put32(b, FileSize, 1);
              },
              true) == "reserved");
    CHECK(status(
              [](Bytes& b)
              {
                  Put32(b, FileSize, 1);
                  b[100] ^= 1;
              },
              false) == "length");
    CHECK(status([](Bytes& b) { Put32(b, TableOffset, 66); }, false) == "checksum");
    CHECK(status([](Bytes& b) { Put32(b, TableOffset, 66); }, true) == "layout");
    CHECK(status(
              [](Bytes& b)
              {
                  Put32(b, TextOffset, Get32(b, BitmapsOffset));
                  Put32(b, RecordOffset(b, 5), 0);
              },
              true) == "layout");
    CHECK(status(
              [](Bytes& b)
              {
                  b[BitmapOffset(b, IndexOf('A'))] |= 0x01;
                  Put32(b, RecordOffset(b, 5), Get32(b, RecordOffset(b, 3)));
              },
              true) == "reserved");
    CHECK(status(
              [](Bytes& b)
              {
                  Put32(b, RecordOffset(b, 5), Get32(b, RecordOffset(b, 4)));
                  Put16(b, RecordOffset(b, 6) + 8, 300);
              },
              true) == "order");
    CHECK(status(
              [](Bytes& b)
              {
                  Put32(b, RecordOffset(b, 0), 1);
                  Put16(b, RecordOffset(b, 6) + 12, 300);
              },
              true) == "range");
    CHECK(status(
              [](Bytes& b)
              {
                  Put32(b, RecordOffset(b, 0), 1);
                  b[b.size() - 1] = 'x';
              },
              true) == "missing");
}

TEST_CASE("every truncation and an appended byte is refused", "[font]")
{
    const Bytes bytes = Support::BuildFont(Support::SampleFont());
    for (size_t length = 0; length < bytes.size(); ++length)
    {
        FontView view;
        const FontStatus status = FontView::Parse(bytes.data(), length, &view);
        INFO("length " << length);
        CHECK(status != FontStatus::Ok);
        if (length < 96)
        {
            CHECK(status == FontStatus::Short);
        }
        else
        {
            CHECK(status == FontStatus::Length);
        }
    }
    Bytes longer = bytes;
    longer.push_back(0);
    CHECK(Parse(longer) == FontStatus::Length);
}

TEST_CASE("a flipped byte anywhere past the header's own checks is a checksum failure", "[font]")
{
    const Bytes bytes = Support::BuildFont(Support::SampleFont());
    for (size_t index = 0; index < bytes.size(); ++index)
    {
        Bytes damaged = bytes;
        damaged[index] ^= 0x55;
        INFO("byte " << index);
        const FontStatus status = Parse(damaged);
        CHECK(status != FontStatus::Ok);
        if (index >= Support::FontOffset::Checksum && (index < ReservedTail || index >= 96))
        {
            CHECK(status == FontStatus::Checksum);
        }
    }
}

namespace
{

Bytes KernedSealed(const std::function<void(Bytes&)>& edit)
{
    Bytes bytes = Support::BuildFont(Support::KerningFont());
    edit(bytes);
    Support::Seal(bytes);
    return bytes;
}

std::string StatusOf(const Bytes& bytes)
{
    return Text::FontStatusName(Parse(bytes));
}

size_t KerningAt(const Bytes& bytes)
{
    return Get32(bytes, KerningOffset);
}

size_t SubstitutionAt(const Bytes& bytes, size_t index)
{
    return Get32(bytes, SubstitutionsOffset) + 4 + index * 8;
}

} // namespace

TEST_CASE("a font with kerning and substitutions parses and answers its queries", "[font]")
{
    const Bytes bytes = Support::BuildFont(Support::KerningFont());
    FontView view;
    REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
    const uint32_t a = Support::SampleRecord('A');
    const uint32_t v = Support::SampleRecord('V');
    const uint32_t t = Support::SampleRecord('T');
    CHECK(view.HasKerning());
    CHECK(view.GlyphCount() == 1 + 95 + 5 + 2);
    CHECK(view.EncodedCount() == 1 + 95 + 5);
    CHECK(view.Kerning(a, v) == -2);
    CHECK(view.Kerning(t, a) == -1);
    CHECK(view.Kerning(v, a) == 0);
    CHECK(view.Kerning(a, a) == 0);
    CHECK(view.Kerning(0, v) == 0);
    CHECK(view.Kerning(a, view.GlyphCount()) == 0);
    CHECK(view.Kerning(view.GlyphCount(), v) == 0);
    CHECK(view.Kerning(0xFFFFFFFF, 0xFFFFFFFF) == 0);
    CHECK(view.GlyphAt(a).first_class == 1);
    CHECK(view.GlyphAt(a).second_class == 2);
    const uint32_t one = Support::SampleRecord('1');
    const uint32_t two = Support::SampleRecord('2');
    CHECK(view.Substitute(Text::Feature::Tabular, one) == view.GlyphCount() - 2);
    CHECK(view.Substitute(Text::Feature::Tabular, two) == view.GlyphCount() - 1);
    CHECK(view.Substitute(Text::Feature::Tabular, Support::SampleRecord('3')) ==
          Support::SampleRecord('3'));
    CHECK(view.Substitute(Text::Feature::Tabular, 0) == 0);
    CHECK(view.Substitute(Text::Feature::Tabular, 0xFFFF) == 0xFFFF);
    CHECK_FALSE(view.Contains(0xFFFFFFFF));
    uint32_t index = 0;
    CHECK_FALSE(view.Locate(0xFFFFFFFF, &index));
    CHECK(view.Find(0xFFFFFFFF).code_point == 0);
}

TEST_CASE("every refusal of the version 2 sections is reported", "[font]")
{
    const std::vector<Refusal> cases = {
        {"reserved tail byte", FontStatus::Reserved,
         [] { return KernedSealed([](Bytes& b) { b[ReservedTail] = 1; }); }},
        {"kerning offset unaligned", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, KerningOffset, KerningAt(b) + 1); }); }},
        {"substitutions offset unaligned", FontStatus::Layout,
         [] {
             return KernedSealed([](Bytes& b)
                                 { Put32(b, SubstitutionsOffset, Get32(b, SubstitutionsOffset) + 1); });
         }},
        {"kerning size without an offset", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, KerningOffset, 0); }); }},
        {"kerning offset without a size", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, KerningSize, 0); }); }},
        {"substitutions size without an offset", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, SubstitutionsOffset, 0); }); }},
        {"substitutions offset without a size", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, SubstitutionsSize, 0); }); }},
        {"kerning over the bitmaps", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, KerningOffset, Get32(b, BitmapsOffset)); }); }},
        {"kerning over the substitutions", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, KerningSize, Get32(b, KerningSize) + 4); }); }},
        {"substitutions over the text", FontStatus::Layout,
         [] {
             return KernedSealed([](Bytes& b)
                                 { Put32(b, SubstitutionsSize, Get32(b, SubstitutionsSize) + 4); });
         }},
        {"substitutions before the kerning", FontStatus::Layout,
         [] {
             return KernedSealed([](Bytes& b)
                                 { Put32(b, SubstitutionsOffset, Get32(b, KerningOffset)); });
         }},
        {"kerning size wraps", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, KerningSize, 0xFFFFFFFCU); }); }},
        {"substitutions size wraps", FontStatus::Layout,
         [] { return KernedSealed([](Bytes& b) { Put32(b, SubstitutionsSize, 0xFFFFFFFCU); }); }},
        {"kerning two bytes", FontStatus::Reserved,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b) + 2] = 1; }); }},
        {"kerning padding", FontStatus::Reserved,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 9] = 1; }); }},
        {"substitution spare byte", FontStatus::Reserved,
         [] { return KernedSealed([](Bytes& b) { b[SubstitutionAt(b, 1) + 1] = 1; }); }},
        {"substitution spare word", FontStatus::Reserved,
         [] { return KernedSealed([](Bytes& b) { b[SubstitutionAt(b, 1) + 7] = 1; }); }},
        {"first class not below the rows", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[RecordOffset(b, 5) + FirstClass] = 3; }); }},
        {"second class not below the columns", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[RecordOffset(b, 5) + SecondClass] = 3; }); }},
        {"second class far past the columns", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[RecordOffset(b, 5) + SecondClass] = 255; }); }},
        {"record 0 first class", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[RecordOffset(b, 0) + FirstClass] = 1; }); }},
        {"record 0 second class", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[RecordOffset(b, 0) + SecondClass] = 1; }); }},
        {"no rows", FontStatus::Range,
         []
         {
             return KernedSealed(
                 [](Bytes& b)
                 {
                     b[KerningAt(b)] = 0;
                     std::fill(b.begin() + static_cast<long>(KerningAt(b)) + 4,
                               b.begin() + static_cast<long>(KerningAt(b)) + 16, 0);
                 });
         }},
        {"rows with a matrix that reads as padding", FontStatus::Reserved,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b)] = 0; }); }},
        {"no columns", FontStatus::Range,
         []
         {
             return KernedSealed(
                 [](Bytes& b)
                 {
                     b[KerningAt(b) + 1] = 0;
                     std::fill(b.begin() + static_cast<long>(KerningAt(b)) + 4,
                               b.begin() + static_cast<long>(KerningAt(b)) + 16, 0);
                 });
         }},
        {"more rows than the size holds", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b)] = 5; }); }},
        {"row 0 value", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 1] = 1; }); }},
        {"column 0 value", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 3] = 1; }); }},
        {"kerning over half a line", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 4] = 9; }); }},
        {"kerning under minus half a line", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 4] = 0xF7; }); }},
        {"kerning minus 128", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 4] = 0x80; }); }},
        {"substitution count", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { Put32(b, SubstitutionAt(b, 0) - 4, 3); }); }},
        {"substitution count zero", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { Put32(b, SubstitutionAt(b, 0) - 4, 0); }); }},
        {"substitution feature", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { b[SubstitutionAt(b, 0)] = 2; }); }},
        {"substitution source not encoded", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { Put16(b, SubstitutionAt(b, 1) + 2, 101); }); }},
        {"substitution target past the records", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { Put16(b, SubstitutionAt(b, 0) + 4, 103); }); }},
        {"substitutions unsorted", FontStatus::Range,
         [] { return KernedSealed([](Bytes& b) { Put16(b, SubstitutionAt(b, 0) + 2, 90); }); }},
        {"substitution repeated", FontStatus::Range,
         [] {
             return KernedSealed(
                 [](Bytes& b)
                 { Put16(b, SubstitutionAt(b, 1) + 2, Get16(b, SubstitutionAt(b, 0) + 2)); });
         }},
        {"kerning in a monospace file", FontStatus::Range,
         []
         {
             Support::TestFont font = Support::KerningFont();
             font.monospace = true;
             font.cell_width = 7;
             for (Support::TestGlyph& glyph : font.glyphs)
             {
                 glyph.advance = 7;
             }
             return Support::BuildFont(font);
         }},
        {"monospace advance of 1.5 cells", FontStatus::Range,
         []
         {
             Support::TestFont font = Support::SampleFont();
             font.monospace = true;
             font.cell_width = 4;
             for (Support::TestGlyph& glyph : font.glyphs)
             {
                 glyph.advance = 4;
             }
             font.glyphs[5].advance = 6;
             return Support::BuildFont(font);
         }},
        {"all records unencoded", FontStatus::Missing,
         []
         {
             Support::TestFont font = Support::SampleFont();
             font.glyphs.resize(1);
             font.glyphs[0].code_point = Support::UnencodedCodePoint;
             return Support::BuildFont(font);
         }},
    };
    REQUIRE(Support::KerningFont().glyphs.size() == 103);
    for (const Refusal& refusal : cases)
    {
        INFO(refusal.name);
        const Bytes bytes = refusal.make();
        FontView view;
        const FontStatus status = Parse(bytes, &view);
        CHECK(Text::FontStatusName(status) == std::string(Text::FontStatusName(refusal.expected)));
        CHECK_FALSE(view.Valid());
    }
}

TEST_CASE("the limits of the version 2 sections are accepted", "[font]")
{
    CHECK(StatusOf(KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 4] = 8; })) == "ok");
    CHECK(StatusOf(KernedSealed([](Bytes& b) { b[KerningAt(b) + 4 + 4] = 0xF8; })) == "ok");
    CHECK(StatusOf(KernedSealed([](Bytes& b) { Put16(b, XHeight, 16); })) == "ok");
    CHECK(StatusOf(KernedSealed([](Bytes& b) { Put16(b, CapHeight, 16); })) == "ok");
    CHECK(StatusOf(KernedSealed([](Bytes& b) { b[RecordOffset(b, 5) + FirstClass] = 2; })) == "ok");
    CHECK(StatusOf(KernedSealed([](Bytes& b) { b[RecordOffset(b, 5) + SecondClass] = 2; })) == "ok");

    Support::TestFont mono = Support::SampleFont();
    mono.monospace = true;
    mono.cell_width = 4;
    for (Support::TestGlyph& glyph : mono.glyphs)
    {
        glyph.advance = 4;
    }
    mono.glyphs[5].advance = 0;
    mono.glyphs[6].advance = 8;
    CHECK(StatusOf(Support::BuildFont(mono)) == "ok");

    Support::TestFont many;
    many.glyphs.resize(65535);
    for (uint32_t index = 0; index < many.glyphs.size(); ++index)
    {
        many.glyphs[index].code_point = index < 0xD800 ? index : index + 0x800;
    }
    CHECK(StatusOf(Support::BuildFont(many)) == "ok");
    many.glyphs.emplace_back();
    many.glyphs.back().code_point = 65535 + 0x800;
    CHECK(StatusOf(Support::BuildFont(many)) == "range");
}

TEST_CASE("a file with two defects gets the earlier refusal of version 2", "[font]")
{
    const auto status = [](const std::function<void(Bytes&)>& edit, bool seal)
    {
        Bytes bytes = Support::BuildFont(Support::KerningFont());
        edit(bytes);
        if (seal)
        {
            Support::Seal(bytes);
        }
        return StatusOf(bytes);
    };
    CHECK(status(
              [](Bytes& b)
              {
                  Put16(b, Version, 1);
                  b[ReservedTail] = 1;
              },
              true) == "version");
    CHECK(status(
              [](Bytes& b)
              {
                  b[ReservedTail] = 1;
                  Put32(b, FileSize, 1);
              },
              true) == "reserved");
    CHECK(status(
              [](Bytes& b)
              {
                  Put32(b, KerningOffset, KerningAt(b) + 1);
                  b[10] ^= 1;
              },
              false) == "length");
    CHECK(status(
              [](Bytes& b)
              {
                  b[KerningAt(b) + 2] = 1;
                  Put32(b, SubstitutionsOffset, Get32(b, SubstitutionsOffset) + 1);
              },
              true) == "layout");
    CHECK(status(
              [](Bytes& b)
              {
                  b[KerningAt(b) + 2] = 1;
                  Put32(b, RecordOffset(b, 5), Get32(b, RecordOffset(b, 3)));
              },
              true) == "reserved");
    CHECK(status(
              [](Bytes& b)
              {
                  b[KerningAt(b) + 4 + 4] = 99;
                  Put32(b, RecordOffset(b, 5), Get32(b, RecordOffset(b, 3)));
              },
              true) == "order");
    CHECK(status(
              [](Bytes& b)
              {
                  b[KerningAt(b) + 4 + 4] = 99;
                  Put32(b, RecordOffset(b, 0), 1);
              },
              true) == "range");
    CHECK(status(
              [](Bytes& b)
              {
                  b[SubstitutionAt(b, 0) + 1] = 1;
                  Put32(b, EncodedCount, 0xFFFFFFFF);
              },
              true) == "reserved");
}

namespace
{

volatile uint64_t sink = 0;

uint64_t Next(uint64_t& state)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

void Exercise(const Bytes& bytes, const FontView& view, uint64_t& state, size_t pairs)
{
    REQUIRE(view.Valid());
    const uint32_t count = view.GlyphCount();
    REQUIRE(view.EncodedCount() <= count);
    uint32_t rows = 0;
    uint32_t columns = 0;
    const size_t kerning_at = Get32(bytes, KerningOffset);
    const bool has = Get32(bytes, KerningSize) != 0;
    if (has)
    {
        rows = bytes[kerning_at];
        columns = bytes[kerning_at + 1];
    }
    uint64_t seen = 0;
    for (uint32_t index = 0; index < count; ++index)
    {
        const Text::Glyph glyph = view.GlyphAt(index);
        if (has)
        {
            REQUIRE(glyph.first_class < rows);
            REQUIRE(glyph.second_class < columns);
        }
        else
        {
            REQUIRE(glyph.first_class == 0);
            REQUIRE(glyph.second_class == 0);
        }
        for (int y = 0; y < glyph.height; ++y)
        {
            for (int x = 0; x < glyph.width; ++x)
            {
                seen += view.Coverage(glyph, x, y);
            }
        }
        const uint32_t target = view.Substitute(Text::Feature::Tabular, index);
        REQUIRE((target == index || target < count));
        if (index < view.EncodedCount())
        {
            uint32_t found = 0;
            REQUIRE(view.Locate(glyph.code_point, &found));
            REQUIRE(found == index);
        }
    }
    REQUIRE(has == view.HasKerning());
    for (size_t pair = 0; pair < pairs; ++pair)
    {
        const uint32_t first = static_cast<uint32_t>(Next(state) % (count + 2));
        const uint32_t second = static_cast<uint32_t>(Next(state) % (count + 2));
        const int32_t value = view.Kerning(first, second);
        REQUIRE(value >= -128);
        REQUIRE(value <= 127);
        if (!has || first >= count || second >= count)
        {
            REQUIRE(value == 0);
        }
    }
    sink = sink + seen;
}

} // namespace

TEST_CASE("mutated files are refused or read only inside the buffer", "[font]")
{
    const Bytes base = Support::BuildFont(Support::KerningFont());
    const size_t hot_begin = Get32(base, KerningOffset);
    const size_t hot_end = Get32(base, SubstitutionsOffset) + Get32(base, SubstitutionsSize);
    uint64_t state = 0x9E3779B97F4A7C15ULL;
    size_t accepted = 0;
    for (int round = 0; round < 200000; ++round)
    {
        Bytes bytes = base;
        const size_t flips = 1 + Next(state) % 4;
        for (size_t flip = 0; flip < flips; ++flip)
        {
            const size_t region = Next(state) % 4;
            size_t at = Next(state) % bytes.size();
            if (region == 1)
            {
                at = Next(state) % 96;
            }
            else if (region == 2)
            {
                at = 96 + Next(state) % 80;
            }
            else if (region == 3)
            {
                at = hot_begin + Next(state) % (hot_end - hot_begin);
            }
            bytes[at] = static_cast<uint8_t>(Next(state));
        }
        Support::Seal(bytes);
        FontView view;
        if (FontView::Parse(bytes.data(), bytes.size(), &view) != FontStatus::Ok)
        {
            CHECK_FALSE(view.Valid());
            continue;
        }
        ++accepted;
        Exercise(bytes, view, state, accepted % 50 == 0 ? 10000 : 64);
    }
    CHECK(accepted > 1000);
}

TEST_CASE("blending is exact at both ends and per channel between", "[font]")
{
    CHECK(Text::Blend(0x204060, 0xE0A000, 0) == 0x204060);
    CHECK(Text::Blend(0x204060, 0xE0A000, 15) == 0xE0A000);
    CHECK(Text::Blend(0x000000, 0xFFFFFF, 1) == 0x111111);
    CHECK(Text::Blend(0x000000, 0xFFFFFF, 7) == 0x777777);
    CHECK(Text::Blend(0x000000, 0xFFFFFF, 8) == 0x888888);
    CHECK(Text::Blend(0xFFFFFF, 0x000000, 8) == 0x777777);
    CHECK(Text::Blend(0x204060, 0xE0A000, 5) == 0x606040);
    CHECK(Text::Blend(0x102030, 0xF0E0D0, 14) == 0xE1D3C5);
    CHECK(Text::Blend(0x204060, 0xE0A000, 16) == 0xE0A000);
    for (uint32_t color = 0; color < 0x1000000; color += 0x010305)
    {
        CHECK(Text::Blend(color, color, 9) == color);
    }
}

TEST_CASE("every committed font parses and has its family's shape", "[font]")
{
    const std::vector<std::pair<std::string, bool>> families = {
        {"mono", true}, {"sans", false}, {"sans-bold", false}};
    const std::vector<int> sizes = {16, 20, 24, 32, 48, 64};
    for (const auto& [family, monospace] : families)
    {
        for (const int size : sizes)
        {
            if ((monospace && size > 32) || (family == "sans-bold" && (size < 20 || size > 48)))
            {
                continue;
            }
            const std::string name = family + "-" + std::to_string(size);
            INFO(name);
            const Bytes bytes = ReadFile(FontPath(name + ".ffnt"));
            REQUIRE(bytes.size() <= FontView::MaximumFileSize);
            FontView view;
            REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
            CHECK(std::string(view.Name()) == family + " " + std::to_string(size));
            CHECK(std::string(view.Notice()).find("SIL Open Font License 1.1") !=
                  std::string::npos);
            CHECK(std::string(view.Name()).find("Inter") == std::string::npos);
            CHECK(std::string(view.Name()).find("JetBrains") == std::string::npos);
            CHECK(view.Monospace() == monospace);
            CHECK(view.LineHeight() == size);
            CHECK(view.Ascent() + view.Descent() == size);
            CHECK(view.CellWidth() == (monospace ? size / 2 : 0));
            CHECK(view.Find(0).code_point == 0);
            for (char32_t code_point = 0x20; code_point <= 0x7E; ++code_point)
            {
                CHECK(view.Contains(code_point));
            }
            for (const char32_t code_point :
                 {0xE9, 0x151, 0x3B1, 0x416, 0x2192, 0x2500, 0x2588, 0x20AC, 0xFFFD})
            {
                CHECK(view.Contains(code_point));
            }
            CHECK_FALSE(view.Contains(0x378));
            CHECK_FALSE(view.Contains(0x1F));
            CHECK_FALSE(view.Contains(0x4E2D));
            CHECK(view.GlyphCount() > 600);
            if (!monospace)
            {
                const Text::Glyph replacement = view.Find(0xFFFD);
                const Text::Glyph missing = view.Find(0);
                CHECK(replacement.width > missing.width);
                CHECK(replacement.height > missing.height);
                CHECK(replacement.top <= view.Ascent());
                CHECK(replacement.height - replacement.top <= view.Descent());
                CHECK(replacement.left >= 0);
                CHECK(replacement.left + replacement.width <= replacement.advance);
            }
        }
    }
}

TEST_CASE("the console font fits its 8x16 cell and equals mono-16.ffnt", "[font]")
{
    const Bytes bytes = ReadFile(FontPath("mono-16.ffnt"));
    REQUIRE(ConsoleFontSize == bytes.size());
    CHECK(std::memcmp(ConsoleFontData, bytes.data(), bytes.size()) == 0);

    FontView view;
    REQUIRE(FontView::Parse(ConsoleFontData, ConsoleFontSize, &view) == FontStatus::Ok);
    CHECK(view.CellWidth() == ConsoleFontCellWidth);
    CHECK(view.LineHeight() == ConsoleFontCellHeight);
    for (uint32_t index = 0; index < view.GlyphCount(); ++index)
    {
        const Text::Glyph glyph = view.GlyphAt(index);
        INFO("code point " << static_cast<uint32_t>(glyph.code_point));
        if (glyph.advance == 0)
        {
            // A mark keeps its ink to the left of the pen for the toolkit; the console's clip to
            // the cell draws nothing for it.
            CHECK(glyph.code_point >= 0x300);
            CHECK(glyph.code_point <= 0x328);
            continue;
        }
        CHECK(glyph.advance == ConsoleFontCellWidth);
        if (glyph.width == 0)
        {
            continue;
        }
        const int top = view.Ascent() - glyph.top;
        CHECK(glyph.left >= 0);
        CHECK(glyph.left + glyph.width <= ConsoleFontCellWidth);
        CHECK(top >= 0);
        CHECK(top + glyph.height <= ConsoleFontCellHeight);
    }
}

namespace
{

struct Rendering
{
    int width;
    int height;
    uint32_t checksum;
};

Rendering Render(const FontView& view, const std::string& text, uint32_t background,
                 uint32_t foreground, bool tabular = false)
{
    constexpr uint32_t Control = 0xFFFFFFFFU;
    std::vector<uint32_t> records;
    size_t offset = 0;
    while (offset < text.size())
    {
        size_t used = 0;
        const char32_t code_point =
            Text::DecodeNext(text.data() + offset, text.size() - offset, &used);
        offset += used;
        if (code_point < 0x20 || code_point == 0x7F)
        {
            records.push_back(Control);
            continue;
        }
        uint32_t record = 0;
        if (!view.Locate(code_point, &record))
        {
            record = 0;
        }
        if (tabular && record != 0)
        {
            record = view.Substitute(Text::Feature::Tabular, record);
        }
        records.push_back(record);
    }
    // The kerning towards the next record, none across a control, the box or the end.
    std::vector<int> advances(records.size(), 0);
    int advance = 0;
    for (size_t index = 0; index < records.size(); ++index)
    {
        if (records[index] == Control)
        {
            continue;
        }
        advances[index] = static_cast<int>(view.GlyphAt(records[index]).advance);
        const bool next = index + 1 < records.size() && records[index + 1] != Control;
        if (next && records[index] != 0 && records[index + 1] != 0)
        {
            advances[index] += view.Kerning(records[index], records[index + 1]);
        }
        advance += advances[index];
    }
    constexpr int Margin = 4;
    const int width = advance + 2 * Margin;
    const int height = view.LineHeight() + 2 * Margin;
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height),
                                 background);
    int pen = Margin;
    const int baseline = Margin + view.Ascent();
    for (size_t index = 0; index < records.size(); ++index)
    {
        if (records[index] == Control)
        {
            continue;
        }
        const Text::Glyph glyph = view.GlyphAt(records[index]);
        for (int y = 0; y < glyph.height; ++y)
        {
            for (int x = 0; x < glyph.width; ++x)
            {
                const int px = pen + glyph.left + x;
                const int py = baseline - glyph.top + y;
                const uint32_t coverage = view.Coverage(glyph, x, y);
                if (coverage != 0 && px >= 0 && px < width && py >= 0 && py < height)
                {
                    uint32_t& pixel = pixels[static_cast<size_t>(py * width + px)];
                    pixel = Text::Blend(pixel, foreground, coverage);
                }
            }
        }
        pen += advances[index];
    }
    uint32_t hash = 2166136261U;
    for (const uint32_t pixel : pixels)
    {
        for (int shift = 0; shift < 32; shift += 8)
        {
            hash = (hash ^ ((pixel & 0xFFFFFF) >> shift & 0xFF)) * 16777619U;
        }
    }
    return {width, height, hash};
}

} // namespace

TEST_CASE("renderings match the checksums written by tools/fonts/ffnt.py", "[font]")
{
    const Bytes reference = ReadFile(FEATHEROS_FONT_REFERENCE);
    std::istringstream lines(std::string(reference.begin(), reference.end()));
    std::string line;
    int checked = 0;
    while (std::getline(lines, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::vector<std::string> fields;
        size_t start = 0;
        for (int field = 0; field < 4; ++field)
        {
            const size_t tab = line.find('\t', start);
            REQUIRE(tab != std::string::npos);
            fields.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        const std::string text = line.substr(start);
        const size_t colon = fields[0].find(':');
        const bool tabular = colon != std::string::npos && fields[0].substr(colon) == ":tnum";
        const Bytes bytes = ReadFile(FontPath(fields[0].substr(0, colon) + ".ffnt"));
        FontView view;
        REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
        const Rendering rendering = Render(view, text, 0x203050, 0xF0E0C0, tabular);
        INFO(fields[0] << ": " << text);
        CHECK(rendering.width == std::stoi(fields[2]));
        CHECK(rendering.height == std::stoi(fields[3]));
        std::ostringstream checksum;
        checksum << std::hex << std::nouppercase;
        checksum.width(8);
        checksum.fill('0');
        checksum << rendering.checksum;
        CHECK(checksum.str() == fields[1]);
        ++checked;
    }
    CHECK(checked == 216);
}

namespace
{

constexpr char32_t Marks[] = {0x300, 0x301, 0x302, 0x303, 0x304, 0x306, 0x307,
                              0x308, 0x30A, 0x30B, 0x30C, 0x327, 0x328};

} // namespace

TEST_CASE("the 13 combining marks are in every committed font with no advance and no class",
          "[font]")
{
    for (const std::string family : {"mono", "sans", "sans-bold"})
    {
        for (const int size : {16, 20, 24, 32, 48, 64})
        {
            if ((family == "mono" && size > 32) ||
                (family == "sans-bold" && (size < 20 || size > 48)))
            {
                continue;
            }
            const std::string name = family + "-" + std::to_string(size);
            INFO(name);
            const Bytes bytes = ReadFile(FontPath(name + ".ffnt"));
            FontView view;
            REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
            const int reference = family == "mono" ? view.CellWidth() : view.Find('o').advance;
            for (const char32_t mark : Marks)
            {
                INFO("U+" << std::hex << static_cast<uint32_t>(mark));
                REQUIRE(view.Contains(mark));
                const Text::Glyph glyph = view.Find(mark);
                CHECK(glyph.advance == 0);
                CHECK(glyph.first_class == 0);
                CHECK(glyph.second_class == 0);
                bool ink = false;
                for (int y = 0; y < glyph.height; ++y)
                {
                    for (int x = 0; x < glyph.width; ++x)
                    {
                        ink = ink || view.Coverage(glyph, x, y) != 0;
                    }
                }
                CHECK(ink);
                CHECK(glyph.left == -((reference + glyph.width) / 2));
            }
            for (const char32_t space : {0x20, 0xA0, 0xFFFD})
            {
                CHECK(view.Find(space).first_class == 0);
                CHECK(view.Find(space).second_class == 0);
            }
            CHECK(view.XHeight() > 0);
            CHECK(view.XHeight() <= view.CapHeight());
            CHECK(view.CapHeight() <= view.LineHeight());
            CHECK(view.XHeight() == view.Find('x').top);
            CHECK(view.CapHeight() == view.Find('H').top);
        }
    }
}

TEST_CASE("the committed sans fonts have equal-width tabular digits and mono fonts none",
          "[font]")
{
    for (const char* file : {"sans-16", "sans-20", "sans-24", "sans-30", "sans-32", "sans-36",
                             "sans-48", "sans-64", "sans-bold-20", "sans-bold-24", "sans-bold-30",
                             "sans-bold-32", "sans-bold-36", "sans-bold-48"})
    {
        const std::string name = file;
        INFO(name);
        const Bytes bytes = ReadFile(FontPath(name + ".ffnt"));
        FontView view;
        REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
        REQUIRE(view.EncodedCount() < view.GlyphCount());
        uint32_t advance = 0;
        for (char32_t digit = '0'; digit <= '9'; ++digit)
        {
            uint32_t record = 0;
            REQUIRE(view.Locate(digit, &record));
            const uint32_t form = view.Substitute(Text::Feature::Tabular, record);
            CHECK(form != record);
            CHECK(form >= view.EncodedCount());
            const uint32_t width = view.GlyphAt(form).advance;
            CHECK(width != 0);
            advance = digit == '0' ? width : advance;
            CHECK(width == advance);
        }
        // Everything a substitution reaches is a record of the file, and a letter has none.
        for (uint32_t record = 0; record < view.EncodedCount(); ++record)
        {
            CHECK(view.Substitute(Text::Feature::Tabular, record) < view.GlyphCount());
        }
        uint32_t letter = 0;
        REQUIRE(view.Locate('A', &letter));
        CHECK(view.Substitute(Text::Feature::Tabular, letter) == letter);
        CHECK(view.Substitute(Text::Feature::Tabular, 0) == 0);
    }
    for (const int size : {16, 20, 24, 32})
    {
        const Bytes bytes = ReadFile(FontPath("mono-" + std::to_string(size) + ".ffnt"));
        FontView view;
        REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
        CHECK(view.EncodedCount() == view.GlyphCount());
        CHECK_FALSE(view.HasKerning());
        uint32_t record = 0;
        REQUIRE(view.Locate('1', &record));
        CHECK(view.Substitute(Text::Feature::Tabular, record) == record);
    }
}

TEST_CASE("the committed sans fonts kern AV by Inter's -140 units rounded to pixels", "[font]")
{
    // sans-N: units * round(N * 5/6 * 64) / (2048 * 64), half away from zero.
    const std::vector<std::pair<int, int>> expected = {{16, -1}, {20, -1}, {24, -1},
                                                       {32, -2}, {48, -3}, {64, -4}};
    for (const auto& [size, pixels] : expected)
    {
        const std::string name = "sans-" + std::to_string(size);
        INFO(name);
        const Bytes bytes = ReadFile(FontPath(name + ".ffnt"));
        FontView view;
        REQUIRE(Parse(bytes, &view) == FontStatus::Ok);
        REQUIRE(view.HasKerning());
        uint32_t a = 0;
        uint32_t v = 0;
        uint32_t space = 0;
        uint32_t period = 0;
        REQUIRE(view.Locate('A', &a));
        REQUIRE(view.Locate('V', &v));
        REQUIRE(view.Locate(' ', &space));
        REQUIRE(view.Locate('.', &period));
        CHECK(view.Kerning(a, v) == pixels);
        CHECK(view.Kerning(a, space) == 0);
        CHECK(view.Kerning(space, v) == 0);
        CHECK(view.Kerning(0, v) == 0);
        CHECK(view.Kerning(a, 0) == 0);
        CHECK(view.Kerning(v, a) < 0);
        CHECK(view.Kerning(period, a) == 0);
    }
}

namespace
{

Bytes FromHex(const std::string& hex)
{
    Bytes bytes;
    for (size_t at = 0; at + 1 < hex.size(); at += 2)
    {
        bytes.push_back(static_cast<uint8_t>(std::stoi(hex.substr(at, 2), nullptr, 16)));
    }
    return bytes;
}

void ApplyEdit(Bytes& bytes, const std::string& edit)
{
    const std::string rest = edit.substr(1);
    switch (edit[0])
    {
    case 'p':
    {
        const size_t colon = rest.find(':');
        REQUIRE(colon != std::string::npos);
        const size_t offset = std::stoul(rest.substr(0, colon));
        const Bytes patch = FromHex(rest.substr(colon + 1));
        REQUIRE(offset + patch.size() <= bytes.size());
        std::copy(patch.begin(), patch.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
        break;
    }
    case 't':
        bytes.resize(std::min(bytes.size(), static_cast<size_t>(std::stoul(rest))));
        break;
    case 'a':
    {
        const Bytes tail = FromHex(rest);
        bytes.insert(bytes.end(), tail.begin(), tail.end());
        break;
    }
    case 's':
        if (bytes.size() >= 64)
        {
            Support::Seal(bytes);
        }
        break;
    default:
        FAIL("unknown edit " << edit);
    }
}

} // namespace

TEST_CASE("the parser gives ffnt.py's status for each mutated file of ffnt_cases.txt", "[font]")
{
    const Bytes file = ReadFile(FEATHEROS_FONT_CASES);
    std::istringstream lines(std::string(file.begin(), file.end()));
    std::string line;
    std::vector<std::pair<std::string, Bytes>> bases;
    std::vector<std::pair<std::string, size_t>> statuses;
    size_t checked = 0;
    while (std::getline(lines, line))
    {
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::istringstream words(line);
        std::string kind;
        std::string name;
        words >> kind >> name;
        if (kind == "base")
        {
            std::string how;
            words >> how;
            Bytes bytes;
            if (how == "file")
            {
                std::string path;
                size_t size = 0;
                words >> path >> size;
                bytes = ReadFile(FontPath(path));
                REQUIRE(bytes.size() == size);
            }
            else
            {
                std::string hex;
                words >> hex;
                bytes = FromHex(hex);
            }
            INFO(name);
            REQUIRE(Parse(bytes) == FontStatus::Ok);
            bases.emplace_back(name, bytes);
            continue;
        }
        REQUIRE(kind == "case");
        std::string expected;
        words >> expected;
        const auto base = std::find_if(bases.begin(), bases.end(),
                                       [&](const auto& entry) { return entry.first == name; });
        REQUIRE(base != bases.end());
        Bytes bytes = base->second;
        std::string edit;
        while (words >> edit)
        {
            ApplyEdit(bytes, edit);
        }
        INFO("case " << checked << ": " << line);
        FontView view;
        const FontStatus status = FontView::Parse(bytes.data(), bytes.size(), &view);
        CHECK(std::string(Text::FontStatusName(status)) == expected);
        CHECK(view.Valid() == (status == FontStatus::Ok));
        ++checked;
    }
    CHECK(checked == 2000);
    CHECK(bases.size() == 3);
}

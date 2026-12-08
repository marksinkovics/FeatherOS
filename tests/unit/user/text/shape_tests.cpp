#include <catch2/catch_test_macros.hpp>

#include "support/font_builder.h"
#include "text_support.h"
#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/surface.h"
#include "user/text/face.h"
#include "user/text/foreign.h"
#include "user/text/shape.h"
#include "user/text/utf8.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace Text = FeatherOS::Text;
namespace Support = FeatherOS::TestSupport;

namespace
{

std::vector<Text::Cluster> ShapeAll(std::string_view text, const Text::FontSet& fonts,
                                    const Text::Style& style = {},
                                    Text::Policy policy = Text::Policy::Own)
{
    std::vector<Text::Cluster> clusters(text.size() + 1);
    clusters.resize(Text::Shape(text, 0, fonts, style, clusters.data(), clusters.size(), policy));
    return clusters;
}

int64_t Total(const std::vector<Text::Cluster>& clusters)
{
    int64_t total = 0;
    for (const Text::Cluster& cluster : clusters)
    {
        total += cluster.advance;
    }
    return total;
}

// Draw as the code did before the shaper, straight from the font's records.
// With `kerned`, the pen also moves by the matrix's value for the glyph and the one after it.
int32_t LegacyDraw(Graphics::Surface& surface, const Graphics::Font& font, int32_t x, int32_t y,
                   std::string_view text, uint32_t color, bool kerned = false)
{
    const Text::FontView& view = font.View();
    int64_t pen = x;
    const int64_t baseline = int64_t{y} + view.Ascent();
    for (size_t offset = 0; offset < text.size();)
    {
        size_t used = 0;
        const char32_t code_point =
            Text::DecodeNext(text.data() + offset, text.size() - offset, &used);
        offset += used;
        if (code_point < 0x20 || code_point == 0x7F)
        {
            continue;
        }
        const Text::Glyph glyph = view.Find(code_point);
        for (int32_t row = 0; row < glyph.height; ++row)
        {
            for (int32_t column = 0; column < glyph.width; ++column)
            {
                const int64_t px = pen + glyph.left + column;
                const int64_t py = baseline - glyph.top + row;
                const uint32_t coverage = view.Coverage(glyph, column, row);
                if (coverage == 0 || px < 0 || py < 0 || px >= surface.Width() ||
                    py >= surface.Height())
                {
                    continue;
                }
                const uint32_t before =
                    surface.PixelAt(static_cast<int32_t>(px), static_cast<int32_t>(py));
                surface.FillRectangle(static_cast<int32_t>(px), static_cast<int32_t>(py), 1, 1,
                                      Text::Blend(before & Graphics::ColorMask, color, coverage));
            }
        }
        pen += glyph.advance;
        if (kerned && offset < text.size())
        {
            size_t next_used = 0;
            const char32_t next =
                Text::DecodeNext(text.data() + offset, text.size() - offset, &next_used);
            uint32_t first = 0;
            uint32_t second = 0;
            if (next >= 0x20 && next != 0x7F && view.Locate(code_point, &first) &&
                view.Locate(next, &second))
            {
                pen += view.Kerning(first, second);
            }
        }
    }
    return static_cast<int32_t>(pen);
}

const std::vector<std::string>& Mixed()
{
    static const std::vector<std::string> alphabet = {
        "a",
        "b",
        "T",
        ".",
        "V",
        "W",
        " ",
        "\t",
        "\n",
        "\x7F",
        "\xC3\xA9",
        "\xC5\x91",
        "\xCE\xA9",
        "\xE4\xB8\xAD",
        "\xF0\x9F\x98\x80",
        "\xCC\x8B",
        "\xE2\x80\xAE",
        "\xC2\x80",
        "\xEF\xBF\xBD",
        "\xE2\x80\xA6",
    };
    return alphabet;
}

} // namespace

TEST_CASE("text shape: advances are the font's, a cluster is a code point", "[text]")
{
    for (const Graphics::Font* font : {&TextTest::Sans(), &TextTest::Mono()})
    {
        const Text::FontSet fonts(font->View());
        std::mt19937 random(17);
        for (int round = 0; round < 100000; ++round)
        {
            const std::string text = round % 5 == 0
                                         ? TextTest::RandomBytes(random, random() % 12)
                                         : TextTest::RandomText(random, Mixed(), random() % 12);
            const std::vector<Text::Cluster> clusters = ShapeAll(text, fonts);
            // I3, the measuring half: the pen's travel is what Font::MeasureText says, and both
            // are the sum the code took before the shaper.
            const int64_t old = TextTest::OldWidth(*font, text);
            REQUIRE(Total(clusters) == old);
            REQUIRE(font->MeasureText(text.c_str()) == old);
            REQUIRE(clusters.size() == Text::CellCount(text.data(), text.size()));
            size_t offset = 0;
            for (const Text::Cluster& cluster : clusters)
            {
                REQUIRE(cluster.offset == offset);
                REQUIRE(cluster.length >= 1);
                offset += cluster.length;
            }
            REQUIRE(offset == text.size());
        }
    }
}

TEST_CASE("text shape: Canvas and Surface draw what they drew before and end where the pen ends",
          "[text]")
{
    std::mt19937 random(23);
    for (const Graphics::Font* font : {&TextTest::Sans(), &TextTest::Mono()})
    {
        for (int round = 0; round < 400; ++round)
        {
            const std::string text = TextTest::RandomText(random, Mixed(), random() % 14);
            const int32_t x = static_cast<int32_t>(random() % 12) - 3;
            const int32_t y = static_cast<int32_t>(random() % 8) - 2;
            Graphics::Surface legacy(220, 40);
            Graphics::Surface surface(220, 40);
            Graphics::Surface painted(220, 40);
            legacy.Fill(0x203050);
            surface.Fill(0x203050);
            painted.Fill(0x203050);
            const int32_t legacy_end = LegacyDraw(legacy, *font, x, y, text, 0xF0E0C0, true);
            const int32_t surface_end = surface.DrawText(font, x, y, text.c_str(), 0xF0E0C0);
            Graphics::Canvas canvas(painted);
            const int32_t canvas_end = canvas.DrawText(*font, x, y, text.c_str(), 0xFFF0E0C0);
            INFO("round " << round);
            REQUIRE(surface_end == legacy_end);
            REQUIRE(canvas_end == legacy_end);
            REQUIRE(legacy_end == x + font->MeasureText(text.c_str()));
            REQUIRE(surface.Checksum() == legacy.Checksum());
            REQUIRE(painted.Checksum() == legacy.Checksum());
        }
    }
}

TEST_CASE("text shape: no ink falls outside the extent grown by one line height", "[text]")
{
    std::mt19937 random(29);
    const Graphics::Font& font = TextTest::Sans();
    const int32_t margin = font.LineHeight();
    for (int round = 0; round < 600; ++round)
    {
        const std::string text = TextTest::RandomText(random, Mixed(), random() % 12);
        const int32_t width = font.MeasureText(text.c_str());
        Graphics::Surface surface(width + 4 * margin + 8, 3 * margin);
        surface.Fill(0);
        surface.DrawText(&font, 2 * margin, margin, text.c_str(), 0xFFFFFF);
        for (int32_t y = 0; y < surface.Height(); ++y)
        {
            for (int32_t x = 0; x < surface.Width(); ++x)
            {
                if (surface.PixelAt(x, y) != 0)
                {
                    REQUIRE(x >= 2 * margin - margin);
                    REQUIRE(x < 2 * margin + width + margin);
                    REQUIRE(y >= 0);
                    REQUIRE(y < margin + font.LineHeight() + margin);
                }
            }
        }
    }
}

TEST_CASE("text shape: a cluster's advance depends on its right neighbour only by the matrix",
          "[text]")
{
    const Graphics::Font& font = TextTest::Sans();
    const Text::FontSet fonts(font.View());
    const std::vector<Text::Cluster> pair = ShapeAll("AV", fonts);
    REQUIRE(pair.size() == 2);
    REQUIRE(TextTest::KerningAfter(font, "AV", 0) < 0);
    CHECK(pair[0].advance ==
          ShapeAll("A", fonts)[0].advance + TextTest::KerningAfter(font, "AV", 0));
    CHECK(pair[1].advance == ShapeAll("V", fonts)[0].advance);
    std::mt19937 random(5);
    for (int round = 0; round < 2000; ++round)
    {
        const std::string left = TextTest::RandomText(random, Mixed(), 1 + random() % 6);
        const std::string right = TextTest::RandomText(random, Mixed(), 1 + random() % 6);
        const std::vector<Text::Cluster> together = ShapeAll(left + right, fonts);
        const std::vector<Text::Cluster> first = ShapeAll(left, fonts);
        const std::vector<Text::Cluster> second = ShapeAll(right, fonts);
        // Valid UTF-8 never joins across the seam; the others may, so compare the sums only then.
        if (Text::IsValidUtf8(left.data(), left.size()) &&
            Text::IsValidUtf8(right.data(), right.size()))
        {
            REQUIRE(together.size() == first.size() + second.size());
            const size_t last = first.back().offset;
            REQUIRE(Total(together) == Total(first) + Total(second) +
                                           TextTest::KerningAfter(font, left + right, last));
        }
    }
}

TEST_CASE("text shape: every unknown cluster is one box, controls draw nothing", "[text]")
{
    const Text::FontSet fonts(TextTest::Sans().View());
    // Four code points no font here holds, one of them four bytes long.
    const std::string unknown = "\xE4\xB8\xAD\xE4\xB8\x80\xF0\x9F\x98\x80\xEA\xB0\x80";
    const std::vector<Text::Cluster> boxes = ShapeAll(unknown, fonts);
    REQUIRE(boxes.size() == 4);
    const int16_t box_advance = static_cast<int16_t>(TextTest::Sans().View().GlyphAt(0).advance);
    for (const Text::Cluster& box : boxes)
    {
        CHECK(box.glyph == 0);
        CHECK(box.advance == box_advance);
    }
    CHECK(boxes[2].length == 4);
    const std::vector<Text::Cluster> controls = ShapeAll("a\tb\n\x7F", fonts);
    REQUIRE(controls.size() == 5);
    CHECK(controls[1].glyph == Text::NoGlyph);
    CHECK(controls[1].advance == 0);
    CHECK(controls[3].glyph == Text::NoGlyph);
    CHECK(controls[4].advance == 0);
    // One box for each maximal invalid subpart.
    CHECK(ShapeAll("\xE2\x82"
                   "A\xFF\x80",
                   fonts)
              .size() == 4);
}

TEST_CASE("text shape: spaces are marked and a tabular style gives the digits one width", "[text]")
{
    const Text::FontSet fonts(TextTest::Sans().View());
    const std::vector<Text::Cluster> plain = ShapeAll("1 2 3", fonts);
    Text::Style tabular;
    tabular.tabular = true;
    const std::vector<Text::Cluster> tab = ShapeAll("1 2 3", fonts, tabular);
    REQUIRE(plain.size() == tab.size());
    const uint32_t encoded = TextTest::Sans().View().EncodedCount();
    for (size_t index = 0; index < plain.size(); ++index)
    {
        const bool space = index % 2 == 1;
        CHECK(((plain[index].flags & Text::ClusterFlag::Space) != 0) == space);
        CHECK(((tab[index].flags & Text::ClusterFlag::Space) != 0) == space);
        if (!space)
        {
            CHECK(plain[index].glyph < encoded);
            CHECK(tab[index].glyph >= encoded);
            CHECK(tab[index].advance == tab[0].advance);
        }
    }
}

TEST_CASE("text shape: resuming from an offset and a small capacity give the same clusters",
          "[text]")
{
    const Text::FontSet fonts(TextTest::Sans().View());
    std::mt19937 random(41);
    for (int round = 0; round < 500; ++round)
    {
        const std::string text = TextTest::RandomText(random, Mixed(), random() % 20);
        const std::vector<Text::Cluster> whole = ShapeAll(text, fonts);
        std::vector<Text::Cluster> pieces;
        for (size_t offset = 0; offset < text.size();)
        {
            Text::Cluster batch[3];
            const size_t count = Text::Shape(text, offset, fonts, {}, batch, 3);
            REQUIRE(count >= 1);
            REQUIRE(count <= 3);
            pieces.insert(pieces.end(), batch, batch + count);
            offset = size_t{batch[count - 1].offset} + batch[count - 1].length;
        }
        REQUIRE(pieces.size() == whole.size());
        for (size_t index = 0; index < whole.size(); ++index)
        {
            REQUIRE(pieces[index].offset == whole[index].offset);
            REQUIRE(pieces[index].glyph == whole[index].glyph);
            REQUIRE(pieces[index].advance == whole[index].advance);
        }
        // An offset inside a code point is floored to its start.
        for (size_t offset = 0; offset < text.size(); ++offset)
        {
            Text::Cluster one;
            REQUIRE(Text::Shape(text, offset, fonts, {}, &one, 1) == 1);
            REQUIRE(one.offset <= offset);
        }
    }
    Text::Cluster none[1];
    CHECK(Text::Shape("abc", 3, fonts, {}, none, 1) == 0);
    CHECK(Text::Shape("abc", 0, fonts, {}, none, 0) == 0);
}

namespace
{

// A two-font chain: the first lacks Greek capital omega and 'Z', the second has them and U+2500
// and also an 'a' of its own that must never be used.
struct Chain
{
    std::vector<uint8_t> first_bytes;
    std::vector<uint8_t> second_bytes;
    Graphics::Font first;
    Graphics::Font second;

    Chain()
    {
        Support::TestFont base = Support::SampleFont();
        std::erase_if(base.glyphs, [](const Support::TestGlyph& glyph)
                      { return glyph.code_point == 'Z' || glyph.code_point == 0x391; });
        first_bytes = Support::BuildFont(base);
        Support::TestFont extra = Support::SampleFont();
        extra.name = "second 16";
        for (Support::TestGlyph& glyph : extra.glyphs)
        {
            if (glyph.code_point == 'a')
            {
                glyph.advance = 11;
            }
        }
        second_bytes = Support::BuildFont(extra);
        REQUIRE(first.LoadMemory(first_bytes.data(), first_bytes.size()) == Text::FontStatus::Ok);
        REQUIRE(second.LoadMemory(second_bytes.data(), second_bytes.size()) ==
                Text::FontStatus::Ok);
    }
};

} // namespace

TEST_CASE("text shape: a cluster comes from the first font of the chain that holds it", "[text]")
{
    Chain chain;
    Text::FontSet fonts(chain.first.View());
    REQUIRE(fonts.Add(Text::Face(&chain.second.View(), 7)));
    CHECK(fonts.Count() == 2);
    // "aZ\xCE\x91" is a, Z (only the second font), Alpha (only the second), then a code point
    // neither has.
    const std::vector<Text::Cluster> clusters = ShapeAll("aZ\xCE\x91\xE4\xB8\xAD", fonts);
    REQUIRE(clusters.size() == 4);
    CHECK((clusters[0].flags & Text::ClusterFlag::FontMask) == 0);
    CHECK(clusters[0].advance == chain.first.Advance('a'));
    CHECK((clusters[1].flags & Text::ClusterFlag::FontMask) == 1);
    CHECK(clusters[1].advance == chain.second.Advance('Z'));
    CHECK((clusters[2].flags & Text::ClusterFlag::FontMask) == 1);
    // Nobody has it: the first font's box.
    CHECK(clusters[3].glyph == 0);
    CHECK((clusters[3].flags & Text::ClusterFlag::FontMask) == 0);
    CHECK(clusters[3].advance == chain.first.Advance(0x4E2D));

    // The language orders the fallbacks and never the first font.
    uint8_t order[Text::FontSet::MaximumFaces];
    CHECK(fonts.Order(0, order) == 2);
    CHECK((order[0] == 0 && order[1] == 1));
    Text::FontSet three(chain.first.View());
    REQUIRE(three.Add(Text::Face(&chain.second.View(), 7)));
    REQUIRE(three.Add(Text::Face(&chain.second.View(), 9)));
    CHECK(three.Order(9, order) == 3);
    CHECK((order[0] == 0 && order[1] == 2 && order[2] == 1));
    CHECK(three.Order(7, order) == 3);
    CHECK((order[0] == 0 && order[1] == 1 && order[2] == 2));
    CHECK(three.Order(3, order) == 3);
    CHECK((order[1] == 1 && order[2] == 2));
    Text::FontSet full(chain.first.View());
    CHECK(full.Add(Text::Face(&chain.second.View())));
    CHECK(full.Add(Text::Face(&chain.second.View())));
    CHECK(full.Add(Text::Face(&chain.second.View())));
    CHECK_FALSE(full.Add(Text::Face(&chain.second.View())));
    CHECK_FALSE(full.Add(Text::Face()));
}

TEST_CASE("text shape: a style's language chooses between fallbacks that both hold a cluster",
          "[text]")
{
    Chain chain;
    Text::FontSet fonts(chain.first.View());
    REQUIRE(fonts.Add(Text::Face(&chain.second.View(), 7)));
    Support::TestFont other_font = Support::SampleFont();
    for (Support::TestGlyph& glyph : other_font.glyphs)
    {
        if (glyph.code_point == 0x391)
        {
            glyph.advance = 13;
        }
    }
    const std::vector<uint8_t> other_bytes = Support::BuildFont(other_font);
    Graphics::Font other;
    REQUIRE(other.LoadMemory(other_bytes.data(), other_bytes.size()) == Text::FontStatus::Ok);
    REQUIRE(fonts.Add(Text::Face(&other.View(), 9)));
    Text::Style seven;
    seven.language = 7;
    Text::Style nine;
    nine.language = 9;
    const int16_t from_seven = ShapeAll("\xCE\x91", fonts, seven)[0].advance;
    const int16_t from_nine = ShapeAll("\xCE\x91", fonts, nine)[0].advance;
    CHECK(from_seven == chain.second.Advance(0x391));
    CHECK(from_nine == 13);
    CHECK(from_seven != from_nine);
}

TEST_CASE("text shape: untrusted text never draws a control and never acts", "[text]")
{
    const Text::FontSet fonts(TextTest::Sans().View());
    const int16_t replacement = ShapeAll("\xEF\xBF\xBD", fonts)[0].advance;
    const uint16_t replacement_glyph = ShapeAll("\xEF\xBF\xBD", fonts)[0].glyph;
    const std::vector<Text::Cluster> controls =
        ShapeAll("\x1B\n\t\x7F\xC2\x85", fonts, {}, Text::Policy::Untrusted);
    for (const Text::Cluster& cluster : controls)
    {
        CHECK(cluster.glyph == replacement_glyph);
        CHECK(cluster.advance == replacement);
        CHECK((cluster.flags & Text::ClusterFlag::Space) == 0);
    }
    // Bidi controls, invisible characters, private use and noncharacters are the missing box.
    for (const char* text :
         {"\xE2\x80\xAE", "\xE2\x80\xAA", "\xE2\x81\xA6", "\xE2\x80\x8E", "\xE2\x80\x8B",
          "\xC2\xAD", "\xEF\xBB\xBF", "\xE2\x80\xA8", "\xEE\x80\x80", "\xEF\xB7\x90",
          "\xEF\xBF\xBF", "\xF3\xB0\x80\x80", "\xE2\x81\xA0", "\xEF\xB8\x8F"})
    {
        const std::vector<Text::Cluster> box = ShapeAll(text, fonts, {}, Text::Policy::Untrusted);
        REQUIRE(box.size() == 1);
        CHECK(box[0].glyph == 0);
        CHECK(box[0].advance == TextTest::Sans().View().GlyphAt(0).advance);
    }
    // Own text keeps its controls as they were, and an ordinary letter is itself either way.
    CHECK(ShapeAll("\x1B", fonts)[0].glyph == Text::NoGlyph);
    CHECK(ShapeAll("a", fonts, {}, Text::Policy::Untrusted)[0].glyph ==
          ShapeAll("a", fonts)[0].glyph);
    CHECK((ShapeAll(" ", fonts, {}, Text::Policy::Untrusted)[0].flags & Text::ClusterFlag::Space) !=
          0);
}

namespace
{

// The pair advances of TextTest::Kerned(): A before V -2, T before A -1.
int32_t Adv(const Graphics::Font& font, char32_t code_point)
{
    return font.Advance(code_point);
}

} // namespace

TEST_CASE("text shape: the kerning of a pair is folded into the first cluster's advance", "[text]")
{
    const Graphics::Font& font = TextTest::Kerned();
    const Text::FontSet fonts(font.View());
    const std::vector<Text::Cluster> av = ShapeAll("AV", fonts);
    REQUIRE(av.size() == 2);
    CHECK(av[0].advance == Adv(font, 'A') - 2);
    CHECK(av[1].advance == Adv(font, 'V'));
    CHECK(Text::KerningOf(fonts, av[0]) == -2);
    CHECK(Text::KerningOf(fonts, av[1]) == 0);
    const std::vector<Text::Cluster> ta = ShapeAll("TA", fonts);
    CHECK(ta[0].advance == Adv(font, 'T') - 1);
    CHECK(Text::KerningOf(fonts, ta[0]) == -1);
    // A pair the matrix lists as zero, and the reverse of a listed pair.
    CHECK(ShapeAll("AA", fonts)[0].advance == Adv(font, 'A'));
    CHECK(ShapeAll("VA", fonts)[0].advance == Adv(font, 'V'));
    CHECK(ShapeAll("TV", fonts)[0].advance == Adv(font, 'T'));
    // The class-0 glyphs (a space) kern with nothing.
    CHECK(ShapeAll("A ", fonts)[0].advance == Adv(font, 'A'));
    CHECK(ShapeAll(" V", fonts)[0].advance == Adv(font, ' '));
    // A synthetic cluster has no kerning of its own.
    Text::Cluster dots = av[0];
    dots.flags |= Text::ClusterFlag::Synthetic;
    CHECK(Text::KerningOf(fonts, dots) == 0);
}

TEST_CASE("text shape: nothing kerns across a face, a control, a box or the end", "[text]")
{
    const Graphics::Font& font = TextTest::Kerned();
    const Text::FontSet fonts(font.View());
    CHECK(ShapeAll("A", fonts)[0].advance == Adv(font, 'A'));
    CHECK(ShapeAll("A\x01V", fonts)[0].advance == Adv(font, 'A'));
    CHECK(ShapeAll("A\xE4\xB8\xAD", fonts)[0].advance == Adv(font, 'A'));
    CHECK(ShapeAll("\xE4\xB8\xAD"
                   "V",
                   fonts)[0]
              .advance == Adv(font, 0x4E2D));
    // A monospace file has no matrix.
    const Text::FontSet mono(TextTest::Mono().View());
    CHECK(!TextTest::Mono().View().HasKerning());
    CHECK(ShapeAll("AV", mono)[0].advance == TextTest::Mono().Advance('A'));

    // The first face has no V, so the V is the second face's and the pair crosses faces.
    Support::TestFont first = Support::KerningFont();
    first.substitutions.clear();
    first.glyphs.resize(first.glyphs.size() - 2);
    std::erase_if(first.glyphs,
                  [](const Support::TestGlyph& glyph) { return glyph.code_point == 'V'; });
    first.name = "first 16";
    const std::vector<uint8_t> first_bytes = Support::BuildFont(first);
    Graphics::Font first_font;
    REQUIRE(first_font.LoadMemory(first_bytes.data(), first_bytes.size()) == Text::FontStatus::Ok);
    Text::FontSet chain(first_font.View());
    REQUIRE(chain.Add(Text::Face(&font.View())));
    const std::vector<Text::Cluster> crossed = ShapeAll("AV", chain);
    REQUIRE(crossed.size() == 2);
    CHECK((crossed[0].flags & Text::ClusterFlag::FontMask) == 0);
    CHECK((crossed[1].flags & Text::ClusterFlag::FontMask) == 1);
    CHECK(crossed[0].advance == Adv(first_font, 'A'));
    CHECK(Text::KerningOf(chain, crossed[0]) == 0);
    CHECK(ShapeAll("AA", chain)[0].advance == Adv(first_font, 'A'));
}

TEST_CASE("text shape: kerning does not depend on the capacity or the starting offset", "[text]")
{
    for (const Graphics::Font* font : {&TextTest::Kerned(), &TextTest::KernedPositive()})
    {
        const Text::FontSet fonts(font->View());
        std::mt19937 random(8);
        for (int round = 0; round < 300; ++round)
        {
            const std::string text =
                TextTest::RandomText(random, TextTest::KernAlphabet(), random() % 24);
            const std::vector<Text::Cluster> whole = ShapeAll(text, fonts);
            for (size_t capacity = 1; capacity <= whole.size() + 1; ++capacity)
            {
                std::vector<Text::Cluster> pieces;
                for (size_t offset = 0; offset < text.size();)
                {
                    std::vector<Text::Cluster> batch(capacity);
                    const size_t count =
                        Text::Shape(text, offset, fonts, {}, batch.data(), capacity);
                    REQUIRE(count >= 1);
                    pieces.insert(pieces.end(), batch.begin(),
                                  batch.begin() + static_cast<std::ptrdiff_t>(count));
                    offset = size_t{batch[count - 1].offset} + batch[count - 1].length;
                    // The first `count` clusters of a longer run are the same.
                }
                REQUIRE(pieces.size() == whole.size());
                for (size_t index = 0; index < whole.size(); ++index)
                {
                    REQUIRE(pieces[index].advance == whole[index].advance);
                    REQUIRE(pieces[index].glyph == whole[index].glyph);
                }
            }
            for (size_t index = 0; index < whole.size(); ++index)
            {
                std::vector<Text::Cluster> tail(whole.size());
                const size_t count =
                    Text::Shape(text, whole[index].offset, fonts, {}, tail.data(), tail.size());
                REQUIRE(count == whole.size() - index);
                for (size_t at = 0; at < count; ++at)
                {
                    REQUIRE(tail[at].advance == whole[index + at].advance);
                }
            }
            // A prefix of the clusters is what a smaller capacity gives.
            for (size_t capacity = 0; capacity <= whole.size(); ++capacity)
            {
                std::vector<Text::Cluster> few(capacity + 1);
                const size_t count = Text::Shape(text, 0, fonts, {}, few.data(), capacity);
                REQUIRE(count == capacity);
                for (size_t index = 0; index < count; ++index)
                {
                    REQUIRE(few[index].advance == whole[index].advance);
                }
            }
        }
    }
}

TEST_CASE("text shape: untrusted text kerns its letters and nothing it replaces", "[text]")
{
    const Graphics::Font& font = TextTest::Kerned();
    const Text::FontSet fonts(font.View());
    const auto untrusted = [&](std::string_view text)
    { return ShapeAll(text, fonts, {}, Text::Policy::Untrusted); };
    CHECK(untrusted("AV")[0].advance == Adv(font, 'A') - 2);
    // A control becomes the replacement character, which has class 0, and an invisible code point
    // a box.
    CHECK(untrusted("A\x01V")[0].advance == Adv(font, 'A'));
    CHECK(untrusted("A\xE2\x80\x8BV")[0].advance == Adv(font, 'A'));
    CHECK(untrusted("A\xC2\x85V")[0].advance == Adv(font, 'A'));
}

TEST_CASE("text shape: a tabular style takes the equal-width forms and kerns by their classes",
          "[text]")
{
    const Graphics::Font& font = TextTest::Kerned();
    const Text::FontSet fonts(font.View());
    Text::Style tabular;
    tabular.tabular = true;
    const std::vector<Text::Cluster> plain = ShapeAll("12A3", fonts);
    const std::vector<Text::Cluster> forms = ShapeAll("12A3", fonts, tabular);
    REQUIRE(forms.size() == 4);
    CHECK(forms[0].advance == 7);
    CHECK(forms[1].advance == 7);
    CHECK(forms[0].glyph != plain[0].glyph);
    CHECK(forms[0].glyph >= font.View().EncodedCount());
    // Letters and a digit without a form stay.
    CHECK(forms[2].glyph == plain[2].glyph);
    CHECK(forms[3].glyph == plain[3].glyph);
    CHECK(forms[3].advance == plain[3].advance);
    // The default style leaves the digits alone; a font with no substitution too.
    CHECK(plain[0].advance == Adv(font, '1'));
    const Text::FontSet mono(TextTest::Mono().View());
    const std::vector<Text::Cluster> mono_plain = ShapeAll("0123456789", mono);
    const std::vector<Text::Cluster> mono_forms = ShapeAll("0123456789", mono, tabular);
    REQUIRE(mono_plain.size() == mono_forms.size());
    for (size_t index = 0; index < mono_plain.size(); ++index)
    {
        CHECK(mono_plain[index].glyph == mono_forms[index].glyph);
        CHECK(mono_plain[index].advance == mono_forms[index].advance);
    }
    // The committed sans fonts: ten digits, one advance (T11).
    const Text::FontSet sans(TextTest::Sans().View());
    const std::vector<Text::Cluster> sans_plain = ShapeAll("0123456789", sans);
    const std::vector<Text::Cluster> sans_forms = ShapeAll("0123456789", sans, tabular);
    REQUIRE(sans_plain.size() == 10);
    REQUIRE(sans_forms.size() == 10);
    for (size_t index = 0; index < sans_forms.size(); ++index)
    {
        CHECK(sans_forms[index].advance == sans_forms[0].advance);
        CHECK(sans_forms[index].glyph != sans_plain[index].glyph);
    }
}

TEST_CASE("text shape: Canvas and Surface draw kerned text as the matrix says", "[text]")
{
    std::mt19937 random(29);
    for (const Graphics::Font* font : {&TextTest::Kerned(), &TextTest::KernedPositive()})
    {
        for (int round = 0; round < 400; ++round)
        {
            const std::string text =
                TextTest::RandomText(random, TextTest::KernAlphabet(), random() % 14);
            const int32_t x = static_cast<int32_t>(random() % 12) - 3;
            Graphics::Surface legacy(220, 40);
            Graphics::Surface surface(220, 40);
            Graphics::Surface painted(220, 40);
            legacy.Fill(0x203050);
            surface.Fill(0x203050);
            painted.Fill(0x203050);
            const int32_t legacy_end = LegacyDraw(legacy, *font, x, 2, text, 0xF0E0C0, true);
            const int32_t surface_end = surface.DrawText(font, x, 2, text.c_str(), 0xF0E0C0);
            Graphics::Canvas canvas(painted);
            const int32_t canvas_end = canvas.DrawText(*font, x, 2, text.c_str(), 0xFFF0E0C0);
            INFO("text " << text);
            REQUIRE(surface_end == legacy_end);
            REQUIRE(canvas_end == legacy_end);
            REQUIRE(legacy_end == x + font->MeasureText(text.c_str()));
            REQUIRE(surface.Checksum() == legacy.Checksum());
            REQUIRE(painted.Checksum() == legacy.Checksum());
        }
    }
}

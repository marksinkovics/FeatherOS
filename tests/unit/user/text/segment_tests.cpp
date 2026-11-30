#include <catch2/catch_test_macros.hpp>

#include "text_support.h"
#include "user/text/foreign.h"
#include "user/text/segment.h"
#include "user/text/utf8.h"
#include "user/ui/text_buffer.h"

#include <random>
#include <string>
#include <vector>

namespace Text = FeatherOS::Text;
namespace UI = FeatherOS::UI;

TEST_CASE("text clusters: a cluster is a code point and the boundaries equal the decoder's",
          "[text]")
{
    std::mt19937 random(31);
    for (int round = 0; round < 3000; ++round)
    {
        const std::string bytes = TextTest::RandomBytes(random, 1 + random() % 24);
        for (size_t offset = 0; offset <= bytes.size() + 2; ++offset)
        {
            INFO("round " << round << " offset " << offset);
            CHECK(Text::PreviousCluster(bytes, offset) ==
                  Text::PreviousBoundary(bytes.data(), bytes.size(), offset));
            CHECK(Text::NextCluster(bytes, offset) ==
                  Text::NextBoundary(bytes.data(), bytes.size(), offset));
            CHECK(Text::ClusterStart(bytes, offset) ==
                  Text::FloorBoundary(bytes.data(), bytes.size(), offset));
        }
    }
}

TEST_CASE("text clusters: a long run of continuation bytes costs no more than a short one",
          "[text]")
{
    const std::string run = "a\xE2" + std::string(200000, '\x82') + "b";
    // The lead takes two continuation bytes of the run; every byte after them stands alone.
    CHECK(Text::ClusterStart(run, 1) == 1);
    CHECK(Text::NextCluster(run, 1) == 4);
    CHECK(Text::ClusterStart(run, 3) == 1);
    CHECK(Text::ClusterStart(run, 100000) == 100000);
    CHECK(Text::PreviousCluster(run, 100000) == 99999);
    CHECK(Text::PreviousCluster(run, 4) == 1);
    CHECK(Text::PreviousCluster(run, run.size()) == run.size() - 1);
    const std::string stray(100, '\x80');
    CHECK(Text::PreviousCluster(stray, 100) == 99);
    CHECK(Text::NextCluster(stray, 0) == 1);
}

TEST_CASE("text clusters: a decomposed letter is two clusters today", "[text]")
{
    const std::string text = "o\xCC\x8B";
    CHECK(Text::NextCluster(text, 0) == 1);
    CHECK(Text::NextCluster(text, 1) == 3);
    CHECK(Text::PreviousCluster(text, 3) == 1);
}

namespace
{

const std::vector<std::string>& WordAlphabet()
{
    static const std::vector<std::string> alphabet = {
        "a",
        "b",
        "Z",
        "_",
        "7",
        " ",
        " ",
        "\t",
        "\n",
        ".",
        ",",
        "'",
        "-",
        "\xC3\xA9",
        "\xC5\x91",
        "\xCE\xB1",
        "\xD0\x96",
        "\xC2\xA0",
        "\xE2\x80\x94",
        "\xE2\x9C\x93",
        "\xE4\xB8\xAD",
        "\xE3\x80\x80",
    };
    return alphabet;
}

} // namespace

TEST_CASE("text words: the word moves equal TextBuffer's", "[text]")
{
    std::mt19937 random(8);
    for (int round = 0; round < 1500; ++round)
    {
        UI::TextBuffer buffer(4096, true);
        REQUIRE(buffer.SetText(TextTest::RandomText(random, WordAlphabet(), random() % 30)));
        const std::string& text = buffer.Text();
        for (size_t offset = 0; offset <= text.size();
             offset = Text::NextCluster(text, offset) + (offset == text.size() ? 1 : 0))
        {
            INFO("text size " << text.size() << " offset " << offset);
            CHECK(Text::NextWord(text, offset) == buffer.WordRight(offset));
            CHECK(Text::PreviousWord(text, offset) == buffer.WordLeft(offset));
            buffer.SelectWordAt(offset);
            size_t begin = 0;
            size_t end = 0;
            Text::WordAt(text, offset, &begin, &end);
            CHECK(begin == buffer.SelectionBegin());
            CHECK(end == buffer.SelectionEnd());
        }
    }
}

TEST_CASE("text words: pinned moves", "[text]")
{
    const std::string text = "foo_bar a.b  l'\xC3\xA9t\xC3\xA9";
    CHECK(Text::NextWord(text, 0) == 7);
    CHECK(Text::NextWord(text, 7) == 9);
    CHECK(Text::NextWord(text, 9) == 10);
    CHECK(Text::PreviousWord(text, 7) == 0);
    CHECK(Text::PreviousWord(text, 10) == 9);
    size_t begin = 0;
    size_t end = 0;
    Text::WordAt("", 0, &begin, &end);
    CHECK((begin == 0 && end == 0));
    Text::WordAt("ab\ncd", 2, &begin, &end);
    CHECK((begin == 2 && end == 3));
}

TEST_CASE("text foreign: bytes are kept whole or cut at a cluster boundary", "[text]")
{
    const Text::Foreign whole("h\xC3\xA9llo");
    CHECK(whole.Bytes() == "h\xC3\xA9llo");
    CHECK(whole.Size() == 6);
    CHECK_FALSE(whole.Empty());
    // A cap inside the two bytes of the accented letter drops the letter.
    CHECK(Text::Foreign("h\xC3\xA9llo", 2).Bytes() == "h");
    CHECK(Text::Foreign("h\xC3\xA9llo", 3).Bytes() == "h\xC3\xA9");
    CHECK(Text::Foreign("hello", 0).Empty());
    std::mt19937 random(2);
    for (int round = 0; round < 2000; ++round)
    {
        const std::string bytes = TextTest::RandomBytes(random, random() % 40);
        const size_t cap = random() % 45;
        const Text::Foreign cut(bytes, cap);
        CHECK(cut.Size() <= cap);
        CHECK(bytes.compare(0, cut.Size(), cut.Bytes()) == 0);
        // The cut is on a boundary of the original, and nothing more would have fitted.
        CHECK(Text::ClusterStart(bytes, cut.Size()) == cut.Size());
        if (cut.Size() < bytes.size())
        {
            CHECK(Text::NextCluster(bytes, cut.Size()) > cap);
        }
    }
}

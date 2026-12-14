#include <catch2/catch_test_macros.hpp>

#include "support/font_builder.h"
#include "user/graphics/canvas.h"
#include "user/graphics/font.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/card.h"
#include "user/ui/fonts.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace fs = std::filesystem;
using Graphics::Font;

namespace
{

const std::string SystemFonts = std::string(FEATHEROS_FONT_DIRECTORY) + "/";

// Puts the real fonts back when a test ends, whatever it set.
struct RestoreFonts
{
    ~RestoreFonts()
    {
        UI::SetFontDirectory(SystemFonts.c_str());
    }
};

struct TemporaryDirectory
{
    fs::path path;

    TemporaryDirectory()
    {
        static int counter = 0;
        path = fs::temp_directory_path() /
               ("featheros-fonts-test-" + std::to_string(::getpid()) + "-" +
                std::to_string(counter++));
        fs::create_directories(path);
    }
    ~TemporaryDirectory()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

    std::string Directory() const
    {
        return path.string() + "/";
    }
};

constexpr UI::TypeRole Roles[] = {UI::TypeRole::Body,  UI::TypeRole::Heading, UI::TypeRole::Title,
                                  UI::TypeRole::Display, UI::TypeRole::Clock, UI::TypeRole::Mono,
                                  UI::TypeRole::Large};

bool IsConsole(const Font& font)
{
    return &font == Font::Console();
}

Graphics::Surface RenderCard(uint32_t page)
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    Graphics::Surface surface(1024, 768);
    Graphics::Canvas canvas(surface);
    UI::DrawCard(canvas, 1024, 768, page, UI::ThemeId::Dusk, UI::AccentId::Default);
    return surface;
}

} // namespace

TEST_CASE("ui fonts: every role loads its file once and keeps it", "[ui]")
{
    const RestoreFonts restore;
    UI::SetFontDirectory(SystemFonts.c_str());
    for (const UI::TypeRole role : Roles)
    {
        const Font& first = UI::FontOf(role);
        INFO("role " << static_cast<int>(role) << " " << UI::FontName(role));
        CHECK_FALSE(IsConsole(first));
        CHECK(first.Valid());
        CHECK(&UI::FontOf(role) == &first);
        Font direct;
        REQUIRE(direct.Load((SystemFonts + UI::FontName(role) + ".ffnt").c_str()) ==
                FeatherOS::Text::FontStatus::Ok);
        CHECK(first.LineHeight() == direct.LineHeight());
        CHECK(first.MeasureText("Hamburgefonstiv") == direct.MeasureText("Hamburgefonstiv"));
    }
}

TEST_CASE("ui fonts: a missing or malformed file gives the console font", "[ui]")
{
    const RestoreFonts restore;
    TemporaryDirectory directory;
    UI::SetFontDirectory(directory.Directory().c_str());
    for (const UI::TypeRole role : Roles)
    {
        CHECK(IsConsole(UI::FontOf(role)));
    }

    TemporaryDirectory partial;
    {
        std::ofstream garbage(partial.path / "sans-16.ffnt", std::ios::binary);
        garbage << "this is not a font";
        std::ofstream empty(partial.path / "sans-20.ffnt", std::ios::binary);
        fs::copy_file(SystemFonts + "mono-16.ffnt", partial.path / "mono-16.ffnt");
        std::ofstream truncated(partial.path / "sans-24.ffnt", std::ios::binary);
        std::ifstream whole(SystemFonts + "sans-24.ffnt", std::ios::binary);
        std::vector<char> bytes(100);
        whole.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        truncated.write(bytes.data(), whole.gcount());
    }
    UI::SetFontDirectory(partial.Directory().c_str());
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Body)));
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Heading)));
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Title)));
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Display)));
    CHECK_FALSE(IsConsole(UI::FontOf(UI::TypeRole::Mono)));
    CHECK(UI::FontOf(UI::TypeRole::Mono).Valid());
}

TEST_CASE("ui fonts: a new directory loads again and old references stay valid", "[ui]")
{
    const RestoreFonts restore;
    UI::SetFontDirectory(SystemFonts.c_str());
    const Font& before = UI::FontOf(UI::TypeRole::Body);
    UI::SetFontDirectory(SystemFonts.c_str());
    std::string copy = SystemFonts;
    UI::SetFontDirectory(copy.c_str());
    CHECK(&UI::FontOf(UI::TypeRole::Body) == &before);

    TemporaryDirectory empty;
    UI::SetFontDirectory(empty.Directory().c_str());
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Body)));
    CHECK(before.Valid());
    CHECK(before.LineHeight() > 0);
    CHECK(before.MeasureText("text") > 0);

    UI::SetFontDirectory(SystemFonts.c_str());
    const Font& after = UI::FontOf(UI::TypeRole::Body);
    CHECK_FALSE(IsConsole(after));
    CHECK(after.LineHeight() == before.LineHeight());
    CHECK(before.MeasureText("text") == after.MeasureText("text"));
}

TEST_CASE("ui fonts: a null or too long directory gives the console font", "[ui]")
{
    const RestoreFonts restore;
    UI::SetFontDirectory(nullptr);
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Mono)));
    UI::SetFontDirectory(SystemFonts.c_str());
    CHECK_FALSE(IsConsole(UI::FontOf(UI::TypeRole::Mono)));
    UI::SetFontDirectory((std::string(200, 'a') + "/").c_str());
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Mono)));
    UI::SetFontDirectory(SystemFonts.c_str());
    CHECK_FALSE(IsConsole(UI::FontOf(UI::TypeRole::Mono)));
}

TEST_CASE("ui fonts: SetCardFontDirectory is SetFontDirectory", "[ui]")
{
    const RestoreFonts restore;
    TemporaryDirectory directory;
    fs::copy_file(SystemFonts + "mono-16.ffnt", directory.path / "mono-16.ffnt");
    UI::SetCardFontDirectory(directory.Directory().c_str());
    CHECK_FALSE(IsConsole(UI::FontOf(UI::TypeRole::Mono)));
    CHECK(IsConsole(UI::FontOf(UI::TypeRole::Body)));
    UI::SetCardFontDirectory(SystemFonts.c_str());
    CHECK_FALSE(IsConsole(UI::FontOf(UI::TypeRole::Body)));
}

TEST_CASE("ui fonts: the card draws the same through either call, and with the fonts it names",
          "[ui]")
{
    const RestoreFonts restore;
    for (uint32_t page = 1; page <= UI::CardPageCount; ++page)
    {
        UI::SetCardFontDirectory(SystemFonts.c_str());
        const uint32_t through_card = RenderCard(page).Checksum();
        UI::SetFontDirectory(SystemFonts.c_str());
        CHECK(RenderCard(page).Checksum() == through_card);
        CHECK(RenderCard(page).Checksum() == through_card);

        TemporaryDirectory empty;
        UI::SetFontDirectory(empty.Directory().c_str());
        if (page == 1)
        {
            CHECK(RenderCard(page).Checksum() != through_card);
        }
        UI::SetFontDirectory(SystemFonts.c_str());
        CHECK(RenderCard(page).Checksum() == through_card);
    }
}

TEST_CASE("ui fonts: threads asking at once get one font", "[ui][concurrency]")
{
    const RestoreFonts restore;
    TemporaryDirectory empty;
    UI::SetFontDirectory(empty.Directory().c_str());
    UI::SetFontDirectory(SystemFonts.c_str());
    constexpr size_t ThreadCount = 8;
    const Font* seen[ThreadCount][UI::TypeRoleCount] = {};
    std::vector<std::thread> threads;
    for (size_t index = 0; index < ThreadCount; ++index)
    {
        threads.emplace_back(
            [&seen, index]
            {
                for (size_t role = 0; role < UI::TypeRoleCount; ++role)
                {
                    seen[index][role] = &UI::FontOf(static_cast<UI::TypeRole>(role));
                }
            });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    for (size_t index = 1; index < ThreadCount; ++index)
    {
        for (size_t role = 0; role < UI::TypeRoleCount; ++role)
        {
            CHECK(seen[index][role] == seen[0][role]);
        }
    }
}

TEST_CASE("ui fonts: a role's style at a scale is the nearest size not above it", "[ui]")
{
    namespace Text = FeatherOS::Text;
    struct Case
    {
        UI::TypeRole role;
        int32_t scale;
        Text::Family family;
        uint16_t line_px;
    };
    const Case cases[] = {
        {UI::TypeRole::Body, 1000, Text::Family::Sans, 16},
        {UI::TypeRole::Body, 0, Text::Family::Sans, 16},
        {UI::TypeRole::Body, -5, Text::Family::Sans, 16},
        {UI::TypeRole::Body, 500, Text::Family::Sans, 16},
        {UI::TypeRole::Body, 1250, Text::Family::Sans, 20},
        {UI::TypeRole::Body, 1500, Text::Family::Sans, 24},
        {UI::TypeRole::Body, 2000, Text::Family::Sans, 32},
        {UI::TypeRole::Body, 3000, Text::Family::Sans, 48},
        {UI::TypeRole::Body, 4000, Text::Family::Sans, 64},
        {UI::TypeRole::Body, 9000, Text::Family::Sans, 64},
        {UI::TypeRole::Heading, 1000, Text::Family::Sans, 20},
        {UI::TypeRole::Title, 1000, Text::Family::Sans, 24},
        {UI::TypeRole::Display, 1000, Text::Family::Sans, 32},
        {UI::TypeRole::Display, 1500, Text::Family::Sans, 48},
        {UI::TypeRole::Clock, 1000, Text::Family::Sans, 64},
        {UI::TypeRole::Mono, 1000, Text::Family::Mono, 16},
        {UI::TypeRole::Mono, 1250, Text::Family::Mono, 20},
        {UI::TypeRole::Mono, 3000, Text::Family::Mono, 32},
        {UI::TypeRole::Heading, 2000, Text::Family::Sans, 40},
        {UI::TypeRole::Heading, 1250, Text::Family::Sans, 24},
        {UI::TypeRole::Heading, 1500, Text::Family::Sans, 30},
        {UI::TypeRole::Title, 1250, Text::Family::Sans, 30},
        {UI::TypeRole::Title, 1500, Text::Family::Sans, 36},
        {UI::TypeRole::Large, 1500, Text::Family::Sans, 36},
        {UI::TypeRole::Clock, 1500, Text::Family::Sans, 64},
        {UI::TypeRole::Large, 1000, Text::Family::Sans, 24},
    };
    for (const Case& test : cases)
    {
        const Text::Style style = UI::StyleOf(test.role, test.scale);
        INFO("role " << UI::FontName(test.role) << " at " << test.scale);
        CHECK(style.family == test.family);
        CHECK(style.line_px == test.line_px);
        const bool bold =
            test.role == UI::TypeRole::Heading || test.role == UI::TypeRole::Title;
        CHECK(style.weight == (bold ? Text::Weight::Bold : Text::Weight::Regular));
        CHECK(style.language == 0);
        CHECK_FALSE(style.tabular);
    }
}

TEST_CASE("ui fonts: every role at 100% and 200% is design 1.9's table, Clock on sans-64", "[ui]")
{
    namespace Text = FeatherOS::Text;
    struct Row
    {
        UI::TypeRole role;
        Text::Family family;
        uint16_t at_100;
        uint16_t at_200;
    };
    const Row table[] = {
        {UI::TypeRole::Body, Text::Family::Sans, 16, 32},
        {UI::TypeRole::Heading, Text::Family::Sans, 20, 40},
        {UI::TypeRole::Title, Text::Family::Sans, 24, 48},
        {UI::TypeRole::Display, Text::Family::Sans, 32, 64},
        // 128 would need an outline face; the largest file is the answer.
        {UI::TypeRole::Clock, Text::Family::Sans, 64, 64},
        {UI::TypeRole::Mono, Text::Family::Mono, 16, 32},
    };
    const RestoreFonts restore;
    UI::SetFontDirectory(SystemFonts.c_str());
    for (const Row& row : table)
    {
        INFO("role " << UI::FontName(row.role));
        const Text::Style one = UI::StyleOf(row.role, 1000);
        const Text::Style two = UI::StyleOf(row.role, 2000);
        CHECK(one.family == row.family);
        CHECK(one.line_px == row.at_100);
        CHECK(two.family == row.family);
        CHECK(two.line_px == row.at_200);
        // Each size has its own file, not the console font and not a smaller neighbour's.
        for (const Text::Style& style : {one, two})
        {
            const Text::FontSet& set = UI::FontSetOf(style);
            CHECK_FALSE(&set.Primary().View() == &Font::Console()->View());
            CHECK(set.LineHeight() == style.line_px);
        }
    }
}

TEST_CASE("ui fonts: bold has its own file where there is one, else regular", "[ui]")
{
    namespace Text = FeatherOS::Text;
    const RestoreFonts restore;
    UI::SetFontDirectory(SystemFonts.c_str());
    for (const uint16_t size : {16, 20, 24, 32, 40, 48, 64})
    {
        INFO("size " << size);
        Text::Style regular;
        regular.line_px = size;
        Text::Style bold = regular;
        bold.weight = Text::Weight::Bold;
        const Text::FontSet& set = UI::FontSetOf(bold);
        CHECK(set.LineHeight() == size);
        CHECK((&set != &UI::FontSetOf(regular)) == (size >= 20 && size <= 48));
    }
}

TEST_CASE("ui fonts: a style's font set is its file, found by size and kept", "[ui]")
{
    namespace Text = FeatherOS::Text;
    const RestoreFonts restore;
    UI::SetFontDirectory(SystemFonts.c_str());
    for (const UI::TypeRole role : Roles)
    {
        const Text::FontSet& set = UI::FontSetOf(UI::StyleOf(role));
        CHECK(set.Count() == 1);
        CHECK(&set.Primary().View() == &UI::FontOf(role).View());
        CHECK(&UI::FontSetOf(UI::StyleOf(role)) == &set);
    }
    // A size with no file is the nearest below it, and two styles of one file share a set.
    Text::Style odd;
    odd.line_px = 28;
    Text::Style exact;
    exact.line_px = 24;
    CHECK(&UI::FontSetOf(odd) == &UI::FontSetOf(exact));
    odd.line_px = 3;
    exact.line_px = 16;
    CHECK(&UI::FontSetOf(odd) == &UI::FontSetOf(exact));
    Text::Style mono;
    mono.family = Text::Family::Mono;
    mono.line_px = 64;
    CHECK(UI::FontSetOf(mono).Primary().View().Monospace());
    Text::Style mono_32 = mono;
    mono_32.line_px = 32;
    CHECK(&UI::FontSetOf(mono) == &UI::FontSetOf(mono_32));
    // Another folder makes the sets load again, and an old one stays valid.
    TemporaryDirectory directory;
    const Text::FontSet& before = UI::FontSetOf(UI::StyleOf(UI::TypeRole::Body));
    UI::SetFontDirectory(directory.Directory().c_str());
    const Text::FontSet& after = UI::FontSetOf(UI::StyleOf(UI::TypeRole::Body));
    CHECK(&before != &after);
    CHECK(&after.Primary().View() == &Font::Console()->View());
    CHECK(before.Primary().View().Valid());
}

TEST_CASE("ui fonts: a version 1 file is refused and the console font draws instead", "[ui]")
{
    namespace Text = FeatherOS::Text;
    const RestoreFonts restore;
    Text::Style body;
    body.line_px = 16;
    for (const uint16_t version : {1, 2})
    {
        TemporaryDirectory folder;
        FeatherOS::TestSupport::TestFont font = FeatherOS::TestSupport::SampleFont();
        font.version = version;
        const std::vector<uint8_t> bytes = FeatherOS::TestSupport::BuildFont(font);
        {
            std::ofstream file(folder.path / "sans-16.ffnt", std::ios::binary);
            file.write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
        }
        UI::SetFontDirectory(folder.Directory().c_str());
        const Text::FontSet& set = UI::FontSetOf(body);
        INFO("version " << version);
        CHECK((&set.Primary().View() == &Font::Console()->View()) == (version == 1));
        CHECK(IsConsole(UI::FontOf(UI::TypeRole::Body)) == (version == 1));
    }
}

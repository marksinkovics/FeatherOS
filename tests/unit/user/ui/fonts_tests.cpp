#include <catch2/catch_test_macros.hpp>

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
                                  UI::TypeRole::Display, UI::TypeRole::Clock, UI::TypeRole::Mono};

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

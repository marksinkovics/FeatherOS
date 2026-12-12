#include <catch2/catch_test_macros.hpp>

#include "user/screenshot/note.h"

#include <string>

namespace S = FeatherOS::Screenshot;
namespace W = FeatherOS::Desktop::Wire;

TEST_CASE("screenshot.note: what to capture", "[screenshot][note]")
{
    S::Note note;
    for (const char* screen : {"", "   ", "screen", " screen "})
    {
        CAPTURE(screen);
        REQUIRE(S::ParseNote(screen, &note));
        CHECK(note.what.kind == W::CaptureScreen);
        CHECK(note.folder == S::Folder::Screenshots);
    }
    REQUIRE(S::ParseNote("rect -5 10 300 200 to=home", &note));
    CHECK(note.what.kind == W::CaptureRectangle);
    CHECK(note.what.x == -5);
    CHECK(note.what.y == 10);
    CHECK(note.what.width == 300);
    CHECK(note.what.height == 200);
    CHECK(note.folder == S::Folder::Home);
    REQUIRE(S::ParseNote("window 4294967295", &note));
    CHECK(note.what.kind == W::CaptureWindow);
    CHECK(note.what.window == 4294967295U);
    CHECK(note.what.flags == 0);
    REQUIRE(S::ParseNote("window 7 noshadow to=pictures", &note));
    CHECK(note.what.window == 7);
    CHECK(note.what.flags == W::CaptureNoShadow);
    CHECK(note.folder == S::Folder::Pictures);
}

TEST_CASE("screenshot.note: anything else is refused", "[screenshot][note]")
{
    S::Note note;
    note.what.kind = 99;
    for (const char* bad :
         {"screens", "SCREEN", "to=home", "screen now", "screen to=home extra", "rect", "rect 1 2 3",
          "rect 1 2 0 4", "rect 1 2 -3 4", "rect 1 2 3 4097", "rect 1 2 3 4x", "rect 1 2 3 +4",
          "rect 99999999999 0 1 1", "rect 3000000000 0 1 1", "rect - 0 1 1", "window",
          "window -1", "window 4294967296", "window 7 shadow", "window noshadow",
          "screen noshadow"})
    {
        CAPTURE(bad);
        CHECK_FALSE(S::ParseNote(bad, &note));
        CHECK(note.what.kind == 99);
    }
}

TEST_CASE("screenshot.note: to= can only name one of the four folders", "[screenshot][note]")
{
    const std::string home = "/home/u";
    const auto folder_of = [&](const std::string& text)
    {
        S::Note note;
        REQUIRE(S::ParseNote(text, &note));
        return S::FolderPath(home, note.folder);
    };
    CHECK(folder_of("screen") == "/home/u/Screenshots");
    CHECK(folder_of("screen to=screenshots") == "/home/u/Screenshots");
    CHECK(folder_of("screen to=pictures") == "/home/u/Pictures");
    CHECK(folder_of("screen to=documents") == "/home/u/Documents");
    CHECK(folder_of("screen to=home") == "/home/u");
    for (const char* place : {"", "/etc", "/", "..", "../..", "home/..", "Pictures", "~",
                              "pictures/../..", "/home/other/Pictures", "tmp"})
    {
        CAPTURE(place);
        CHECK(folder_of(std::string("screen to=") + place) == "/home/u/Screenshots");
    }
    CHECK(S::FolderPath("", S::Folder::Home).empty());
    CHECK(S::FolderPath("u", S::Folder::Pictures).empty());
}

TEST_CASE("screenshot.note: only the saver's own names are screenshot names", "[screenshot][note]")
{
    for (const char* good :
         {"Screenshot 2026-01-01 at 00.00.00.png", "Screenshot 2026-12-11 at 23.59.59.png",
          "Screenshot 2026-12-11 at 23.59.59 (2).png", "Screenshot 2026-12-11 at 23.59.59 (99).png"})
    {
        CAPTURE(good);
        CHECK(S::IsScreenshotName(good));
    }
    for (const char* bad :
         {"", ".png", "Screenshot.png", "shot.png", "Screenshot 2026-01-01 at 00.00.00",
          "Screenshot 2026-01-01 at 00.00.00.PNG", "Screenshot 2026-01-01 at 00.00.00.png ",
          " Screenshot 2026-01-01 at 00.00.00.png", "screenshot 2026-01-01 at 00.00.00.png",
          "Screenshot 2026-01-01 at 00:00:00.png", "Screenshot 2026-1-01 at 00.00.00.png",
          "Screenshot 2026-01-01 at 00.00.000.png", "Screenshot 2026-01-01 at 00.00.0a.png",
          "Screenshot 2026-01-01 at 00.00.00 (1).png", "Screenshot 2026-01-01 at 00.00.00 (0).png",
          "Screenshot 2026-01-01 at 00.00.00 (02).png", "Screenshot 2026-01-01 at 00.00.00 (100).png",
          "Screenshot 2026-01-01 at 00.00.00 (a).png", "Screenshot 2026-01-01 at 00.00.00 ().png",
          "Screenshot 2026-01-01 at 00.00.00 (2)).png", "Screenshot 2026-01-01 at 00.00.00(2).png",
          "Screenshot 2026-01-01 at 00.00.00.png.png", "Screenshot 2026-01-01 at 00.00.00.png\n",
          "/Screenshot 2026-01-01 at 00.00.00.png", "../Screenshot 2026-01-01 at 00.00.00.png",
          "x/Screenshot 2026-01-01 at 00.00.00.png", "Screenshot 2026-01-01 at 00.00.00.png/",
          "Screenshot 2026-01-01 at 00.00.00/../x.png", "Screenshot 2026-01-01 at 00.00.00 (2)/.png",
          "Screenshot 2026-01-01 at 00.00.00.pn\xC3\xA9", "Screenshot \xC3\xA9" "026-01-01 at 00.00.00.png",
          "Screenshot 2026-01-01 at 00.00.00\x1B.png", ".."})
    {
        CAPTURE(bad);
        CHECK_FALSE(S::IsScreenshotName(bad));
    }
    const std::string with_nul("Screenshot 2026-01-01 at 00.00.00\0.png", 38);
    CHECK_FALSE(S::IsScreenshotName(with_nul));
    const std::string good_then_nul("Screenshot 2026-01-01 at 00.00.00.png\0", 39);
    CHECK_FALSE(S::IsScreenshotName(good_then_nul));
}

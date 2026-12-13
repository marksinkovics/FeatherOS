#include <catch2/catch_test_macros.hpp>

#include "user/apps/files/open_with.h"

#include <string>

using namespace FeatherOS::FilesApp;

TEST_CASE("files T14: text extensions open in Notes in any case", "[files]")
{
    for (const char* name : {"a.txt", "a.TXT", "x.conf", "x.Md", "boot.log", "a.b.txt"})
    {
        CHECK(Classify(name, "\xff\x00") == OpenKind::Text);
    }
    CHECK(Classify(".txt", "") == OpenKind::None);
}

TEST_CASE("files T14: other extensions have no app whatever they hold", "[files]")
{
    for (const char* name : {"a.png", "a.bin", "a.txt.gz", "a.", ".hidden"})
    {
        CHECK(Classify(name, "plain text") == OpenKind::None);
    }
}

TEST_CASE("files T14: a name without a dot is text when its head is UTF-8 without NUL", "[files]")
{
    CHECK(Classify("README", "hello\nworld\n") == OpenKind::Text);
    CHECK(Classify("README", "") == OpenKind::Text);
    CHECK(Classify("README", "caf\xc3\xa9") == OpenKind::Text);
    CHECK(Classify("data", std::string("ab\0cd", 5)) == OpenKind::None);
    CHECK(Classify("data", "ab\xff") == OpenKind::None);
    CHECK(Classify("data", "ab\xc3") == OpenKind::None);
}

TEST_CASE("files T14: a sequence cut by the end of a full head is allowed", "[files]")
{
    std::string head(HeadBytes - 1, 'a');
    head += '\xc3';
    CHECK(Classify("data", head) == OpenKind::Text);
}

TEST_CASE("files V2: .png and .bmp are images when the head has the signature", "[files]")
{
    const std::string png("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
    for (const char* name : {"a.png", "A.PNG", "x.y.Png"})
    {
        CHECK(Classify(name, png) == OpenKind::Image);
        CHECK(Classify(name, "BM") == OpenKind::None);
        CHECK(Classify(name, png.substr(0, 7)) == OpenKind::None);
        CHECK(Classify(name, "") == OpenKind::None);
    }
    for (const char* name : {"a.bmp", "A.BMP", "x.y.Bmp"})
    {
        CHECK(Classify(name, std::string("BM\x36\0\0", 5)) == OpenKind::Image);
        CHECK(Classify(name, "B") == OpenKind::None);
        CHECK(Classify(name, png) == OpenKind::None);
    }
    for (const char* name : {"a.jpg", "A.JPG", "x.y.Jpeg"})
    {
        CHECK(Classify(name, "\xff\xd8\xff\xe0") == OpenKind::Image);
        CHECK(Classify(name, "\xff\xd8") == OpenKind::None);
        CHECK(Classify(name, png) == OpenKind::None);
    }
    CHECK(Classify(".jpeg", "\xff\xd8\xff") == OpenKind::None);
    CHECK(Classify(".png", png) == OpenKind::None);
    CHECK(Classify("a.bin", png) == OpenKind::None);
    CHECK(Classify("pic", png) == OpenKind::None);
}

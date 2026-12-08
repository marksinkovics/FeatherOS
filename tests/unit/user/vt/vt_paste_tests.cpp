#include <catch2/catch_test_macros.hpp>

#include "user/text/utf8.h"
#include "user/vt/paste.h"

#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace Vt = FeatherOS::Vt;

namespace
{

std::string Filter(const std::string& text, bool bracketed, size_t capacity)
{
    // Exactly the capacity, so that the sanitizer sees a byte past it.
    std::vector<char> out(capacity);
    const size_t length =
        Vt::FilterPaste(text.data(), text.size(), bracketed, out.data(), out.size());
    REQUIRE(length <= capacity);
    return {out.data(), length};
}

std::string Filter(const std::string& text, bool bracketed = false)
{
    return Filter(text, bracketed, Vt::PasteCapacity(text.size()));
}

} // namespace

TEST_CASE("pasted text keeps no control but tab, and a line break is one carriage return", "[vt]")
{
    CHECK(Filter("ls -l\n") == "ls -l\r");
    CHECK(Filter("one\r\ntwo\rthree\n\nfour\r\r\nfive") == "one\rtwo\rthree\r\rfour\r\rfive");
    CHECK(Filter(std::string("a\0b\tc", 5)) == "ab\tc");
    CHECK(Filter("a\x03\x04\x08\x1a\x1b\x7f\xc2\x9b\xc2\x85z") == "az");
    CHECK(Filter("é€😀") == "é€😀");
    CHECK(Filter("a\xff\x9b" "b\xe2") == "a\xef\xbf\xbd\xef\xbf\xbd" "b\xef\xbf\xbd");
}

TEST_CASE("pasted text cannot end the bracketed mode itself", "[vt]")
{
    CHECK(Filter("a\x1b[201~rm\n", true) == "\x1b[200~a[201~rm\r\x1b[201~");
    CHECK(Filter("\xc2\x9b" "201~", true) == "\x1b[200~201~\x1b[201~");
    CHECK(Filter("", true) == "\x1b[200~\x1b[201~");
}

TEST_CASE("a paste that does not fit is cut at a character and stays closed", "[vt]")
{
    CHECK(Filter("ab€cd", false, 4) == "ab");
    CHECK(Filter("ab€cd", false, 5) == "ab€");
    CHECK(Filter("abc", false, 0).empty());
    CHECK(Filter("ab€cd", true, 16) == "\x1b[200~ab\x1b[201~");
    CHECK(Filter("abc", true, 12) == "\x1b[200~\x1b[201~");
    CHECK(Filter("abc", true, 11).empty());
}

TEST_CASE("any bytes pasted give clean UTF-8", "[vt]")
{
    std::mt19937 random(844);
    for (uint32_t step = 0; step < 20000; ++step)
    {
        std::string text(random() % 64, '\0');
        for (char& byte : text)
        {
            byte = static_cast<char>(random() % 4 == 0 ? random() % 32 : random());
        }
        const std::string filtered = Filter(text);
        REQUIRE(FeatherOS::Text::IsValidUtf8(filtered.data(), filtered.size()));
        for (const char byte : filtered)
        {
            const auto value = static_cast<uint8_t>(byte);
            REQUIRE((value >= 0x20 || value == '\t' || value == '\r'));
            REQUIRE(value != 0x7F);
        }
    }
}

#include <catch2/catch_test_macros.hpp>

#include "user/ui/file_list.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace UI = FeatherOS::UI;
using UI::DecodeFileList;
using UI::EncodeFileList;
using UI::FileListEntry;

namespace
{

std::vector<FileListEntry> Sentinel()
{
    return {FileListEntry{7, 8, "/keep"}};
}

void RefusedWhole(std::string_view text)
{
    std::vector<FileListEntry> entries = Sentinel();
    CHECK_FALSE(DecodeFileList(text, &entries));
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].volume == 7);
    CHECK(entries[0].node == 8);
    CHECK(entries[0].path == "/keep");
}

// A line of exactly `bytes` bytes with its newline.
std::string LineOf(size_t bytes)
{
    const std::string head = "1:2 ";
    std::string path = "/";
    while (head.size() + path.size() + 1 < bytes)
    {
        const size_t room = bytes - head.size() - path.size() - 1;
        path += std::string(room > 255 ? 255 : room, 'a');
        if (head.size() + path.size() + 1 < bytes)
        {
            path += '/';
        }
    }
    return head + path + "\n";
}

}

TEST_CASE("file list: round trip", "[files][file_list]")
{
    const std::vector<FileListEntry> entries = {
        {0, 0, "/"},
        {1, 22, "/home/me/a file.txt"},
        {UINT64_MAX, UINT64_MAX, "/media/stick/ünï cødé/x y"},
    };
    const std::string text = EncodeFileList(entries);
    CHECK(text == "0:0 /\n1:22 /home/me/a file.txt\n" +
                      std::to_string(UINT64_MAX) + ":" + std::to_string(UINT64_MAX) +
                      " /media/stick/ünï cødé/x y\n");

    std::vector<FileListEntry> back;
    REQUIRE(DecodeFileList(text, &back));
    REQUIRE(back.size() == entries.size());
    for (size_t i = 0; i < entries.size(); ++i)
    {
        CHECK(back[i].volume == entries[i].volume);
        CHECK(back[i].node == entries[i].node);
        CHECK(back[i].path == entries[i].path);
    }
}

TEST_CASE("file list: decode replaces the old entries", "[files][file_list]")
{
    std::vector<FileListEntry> entries = Sentinel();
    entries.push_back({1, 1, "/also"});
    REQUIRE(DecodeFileList("3:4 /new\n", &entries));
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].path == "/new");
}

TEST_CASE("file list: 64 lines and 16 KiB are accepted, more is refused", "[files][file_list]")
{
    std::vector<FileListEntry> entries;
    for (size_t i = 0; i < 64; ++i)
    {
        entries.push_back({1, i, "/f" + std::to_string(i)});
    }
    const std::string text = EncodeFileList(entries);
    std::vector<FileListEntry> back;
    REQUIRE(DecodeFileList(text, &back));
    CHECK(back.size() == 64);

    entries.push_back({1, 64, "/f64"});
    CHECK(EncodeFileList(entries).empty());
    RefusedWhole(text + "1:64 /f64\n");

    std::string full;
    for (size_t i = 0; i < 16; ++i)
    {
        full += LineOf(1024);
    }
    REQUIRE(full.size() == 16384);
    REQUIRE(DecodeFileList(full, &back));
    CHECK(back.size() == 16);
    RefusedWhole(full + "\n");
    RefusedWhole(full.substr(0, 16383) + "a\n");

    std::string over = full.substr(0, 16384 - 1024) + LineOf(1025);
    REQUIRE(over.size() == 16385);
    RefusedWhole(over);

    std::vector<FileListEntry> big;
    for (size_t i = 0; i < 17; ++i)
    {
        big.push_back({1, 2, LineOf(1024).substr(4, 1019)});
    }
    CHECK(EncodeFileList(big).empty());
    big.resize(16);
    CHECK(EncodeFileList(big).size() == 16 * 1024);
}

TEST_CASE("file list: a path that is not absolute and normal is refused", "[files][file_list]")
{
    RefusedWhole("1:2 relative/path\n");
    RefusedWhole("1:2 \n");
    RefusedWhole("1:2 ./x\n");
    RefusedWhole("1:2 /a/../b\n");
    RefusedWhole("1:2 /..\n");
    RefusedWhole("1:2 /a/.\n");
    RefusedWhole("1:2 /a//b\n");
    RefusedWhole("1:2 /a/\n");
    RefusedWhole("1:2 //\n");
    RefusedWhole("1:2 /a\tb\n");
    RefusedWhole("1:2 /a\x1B[0m\n");
    RefusedWhole("1:2 /a\x7F\n");
    RefusedWhole(std::string("1:2 /a\0b\n", 9));
    RefusedWhole("1:2 /a\rb\n");
    RefusedWhole("1:2 /ok\n1:2 /a\x01\n");
    RefusedWhole("1:2 /" + std::string(256, 'a') + "\n");
    RefusedWhole("1:2 /" + std::string(1023, 'a') + "\n");

    std::vector<FileListEntry> back;
    CHECK(DecodeFileList("1:2 /" + std::string(255, 'a') + "\n", &back));
    CHECK_FALSE(DecodeFileList("1:2 /" + std::string(255, 'a') + "/" + std::string(255, 'b') +
                                   "/" + std::string(255, 'c') + "/" + std::string(255, 'd') +
                                   "/e\n",
                               &back));
}

TEST_CASE("file list: encode writes nothing for a path decode would refuse",
          "[files][file_list]")
{
    CHECK(EncodeFileList({}).empty());
    CHECK(EncodeFileList({{1, 2, "/ok"}, {1, 3, "/bad\nname"}}).empty());
    CHECK(EncodeFileList({{1, 2, "/ok"}, {1, 3, "/bad\x01"}}).empty());
    CHECK(EncodeFileList({{1, 2, "relative"}}).empty());
    CHECK(EncodeFileList({{1, 2, "/a/../b"}}).empty());
    CHECK(EncodeFileList({{1, 2, ""}}).empty());
}

TEST_CASE("file list: bad numbers and a bad shape are refused", "[files][file_list]")
{
    RefusedWhole("");
    RefusedWhole("\n");
    RefusedWhole("1:2 /a");
    RefusedWhole("1:2 /a\n1:3 /b");
    RefusedWhole("1:2 /a\n\n");
    RefusedWhole("12 /a\n");
    RefusedWhole(":2 /a\n");
    RefusedWhole("1: /a\n");
    RefusedWhole("1:2/a\n");
    RefusedWhole("1:2  /a\n");
    RefusedWhole(" 1:2 /a\n");
    RefusedWhole("-1:2 /a\n");
    RefusedWhole("+1:2 /a\n");
    RefusedWhole("1:-2 /a\n");
    RefusedWhole("1:2x /a\n");
    RefusedWhole("0x1:2 /a\n");
    RefusedWhole("1.5:2 /a\n");
    RefusedWhole("1:2:3 /a\n");
    RefusedWhole("1:2 /a\r\n");
    RefusedWhole("18446744073709551616:2 /a\n");
    RefusedWhole("1:18446744073709551616 /a\n");
    RefusedWhole("99999999999999999999999:2 /a\n");
    RefusedWhole("1 :2 /a\n");
    RefusedWhole("some other text that was copied\n");

    std::vector<FileListEntry> back;
    REQUIRE(DecodeFileList("18446744073709551615:0 /a\n", &back));
    CHECK(back[0].volume == UINT64_MAX);
    REQUIRE(DecodeFileList("00:007 /a\n", &back));
    CHECK(back[0].node == 7);
}

TEST_CASE("file list: no output pointer is a refusal", "[files][file_list]")
{
    CHECK_FALSE(DecodeFileList("1:2 /a\n", nullptr));
}

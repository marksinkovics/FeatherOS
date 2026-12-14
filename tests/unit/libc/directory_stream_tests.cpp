#include <catch2/catch_test_macros.hpp>

#include "libc/directory_stream.h"

#include <cstring>
#include <vector>

namespace
{

using namespace FeatherOS;

// A folder of `names` entries, then `failure` (0 for the end); the cursor is the index.
struct Folder
{
    uint64_t names = 0;
    uint64_t failure = 0;
    uint64_t claimed = 0;
    int calls = 0;
};

Folder folder;

uint64_t Read(const char* /*path*/, User::DirectoryRead* read)
{
    ++folder.calls;
    auto* entries = reinterpret_cast<User::DirectoryEntry*>(read->entries);
    if (folder.claimed != 0)
    {
        return folder.claimed;
    }
    uint64_t count = 0;
    while (count < read->capacity && read->cursor < folder.names)
    {
        entries[count] = {};
        entries[count++].node = ++read->cursor;
    }
    return count == 0 ? folder.failure : count;
}

// The nodes read until the end or an error, which goes into *error.
std::vector<uint64_t> ReadAll(LibC::DirectoryStream& stream, uint64_t* error)
{
    std::vector<uint64_t> nodes;
    const User::DirectoryEntry* entry = nullptr;
    do
    {
        *error = LibC::NextDirectoryEntry(stream, "/d", Read, &entry);
        if (entry != nullptr)
        {
            nodes.push_back(entry->node);
        }
    } while (entry != nullptr);
    return nodes;
}

} // namespace

TEST_CASE("readdir's batches give every entry once and then the end", "[libc]")
{
    for (const uint64_t names : {0U, 1U, 15U, 16U, 17U, 64U, 65U})
    {
        INFO("names " << names);
        folder = {.names = names};
        LibC::DirectoryStream stream{};
        uint64_t error = 1;
        const std::vector<uint64_t> nodes = ReadAll(stream, &error);
        CHECK(error == 0);
        REQUIRE(nodes.size() == names);
        for (uint64_t index = 0; index < names; ++index)
        {
            CHECK(nodes[index] == index + 1);
        }
        stream = {};
        CHECK(ReadAll(stream, &error).size() == names);
    }
}

TEST_CASE("readdir reports an error apart from the end", "[libc]")
{
    for (const uint64_t failure :
         {User::SyscallErrorInputOutput, User::SyscallErrorNoMemory,
          User::SyscallErrorNotDirectory, User::SyscallErrorBadAddress})
    {
        folder = {.names = 20, .failure = failure};
        LibC::DirectoryStream stream{};
        uint64_t error = 0;
        CHECK(ReadAll(stream, &error).size() == 20);
        CHECK(error == failure);
        // The failure stays: the next call meets it again instead of an end.
        CHECK(ReadAll(stream, &error).empty());
        CHECK(error == failure);
    }
}

TEST_CASE("a directory removed during a walk ends it", "[libc]")
{
    folder = {.names = 3, .failure = User::SyscallErrorNotFound};
    LibC::DirectoryStream stream{};
    uint64_t error = 1;
    CHECK(ReadAll(stream, &error).size() == 3);
    CHECK(error == 0);
}

TEST_CASE("a count above the batch is refused", "[libc]")
{
    folder = {.claimed = LibC::DirectoryBatch + 1};
    LibC::DirectoryStream stream{};
    const User::DirectoryEntry* entry = nullptr;
    CHECK(LibC::NextDirectoryEntry(stream, "/d", Read, &entry) == User::SyscallErrorInputOutput);
    CHECK(entry == nullptr);
}

TEST_CASE("opendir fails on a folder the first batch cannot list", "[libc]")
{
    for (const uint64_t failure : {User::SyscallErrorNotFound, User::SyscallErrorAccessDenied})
    {
        folder = {.claimed = failure};
        LibC::DirectoryStream stream{};
        CHECK(LibC::OpenDirectoryStream(stream, "/d", Read) == failure);
    }
}

TEST_CASE("opendir's first batch is read once and then given out", "[libc]")
{
    folder = {.names = 20};
    LibC::DirectoryStream stream{};
    REQUIRE(LibC::OpenDirectoryStream(stream, "/d", Read) == 0);
    CHECK(folder.calls == 1);
    uint64_t error = 1;
    const std::vector<uint64_t> nodes = ReadAll(stream, &error);
    CHECK(error == 0);
    REQUIRE(nodes.size() == 20);
    CHECK(nodes.front() == 1);
    CHECK(nodes.back() == 20);

    folder = {};
    LibC::DirectoryStream empty{};
    CHECK(LibC::OpenDirectoryStream(empty, "/d", Read) == 0);
    CHECK(ReadAll(empty, &error).empty());
    CHECK(error == 0);
}

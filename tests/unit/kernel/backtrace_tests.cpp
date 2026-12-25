#include <catch2/catch_test_macros.hpp>

#include "kernel/backtrace.h"
#include "kernel/symbol_table.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace FeatherOS;

namespace
{

struct Symbol
{
    uint32_t address;
    uint32_t size;
    std::string name;
};

std::vector<uint8_t> BuildTable(uint64_t base, const std::vector<Symbol>& symbols)
{
    std::vector<uint8_t> names;
    std::vector<Symbols::Entry> entries;
    for (const Symbol& symbol : symbols)
    {
        entries.push_back({symbol.address, symbol.size, static_cast<uint32_t>(names.size())});
        names.insert(names.end(), symbol.name.begin(), symbol.name.end());
        names.push_back(0);
    }
    Symbols::Header header{Symbols::Magic, static_cast<uint32_t>(symbols.size()), base,
                           static_cast<uint32_t>(sizeof(Symbols::Header) +
                                                 entries.size() * sizeof(Symbols::Entry)),
                           0};
    std::vector<uint8_t> table(header.strings_offset + names.size());
    std::memcpy(table.data(), &header, sizeof(header));
    std::memcpy(table.data() + sizeof(header), entries.data(),
                entries.size() * sizeof(Symbols::Entry));
    std::memcpy(table.data() + header.strings_offset, names.data(), names.size());
    return table;
}

bool Find(const std::vector<uint8_t>& table, uint64_t address, std::string* name,
          uint64_t* offset)
{
    const char* text = nullptr;
    if (!Symbols::Lookup(table.data(), table.size(), address, &text, offset))
    {
        return false;
    }
    *name = text;
    return true;
}

} // namespace

TEST_CASE("symbol lookup finds the covering symbol", "[backtrace]")
{
    const uint64_t base = 0xFFFFFFFF80000000;
    const auto table =
        BuildTable(base, {{0x0, 0x10, "first"}, {0x10, 0, "second"}, {0x40, 0x20, "third"}});
    std::string name;
    uint64_t offset = 0;

    REQUIRE(Find(table, base, &name, &offset));
    CHECK(name == "first");
    CHECK(offset == 0);
    REQUIRE(Find(table, base + 0xF, &name, &offset));
    CHECK(name == "first");
    CHECK(offset == 0xF);
    REQUIRE(Find(table, base + 0x3F, &name, &offset));
    CHECK(name == "second");
    CHECK(offset == 0x2F);
    REQUIRE(Find(table, base + 0x5F, &name, &offset));
    CHECK(name == "third");
    CHECK(offset == 0x1F);
}

TEST_CASE("symbol lookup rejects what no symbol covers", "[backtrace]")
{
    const uint64_t base = 0x1000;
    const auto table = BuildTable(base, {{0x0, 0x10, "only"}, {0x20, 0x10, "gap"}});
    std::string name;
    uint64_t offset = 0;

    CHECK_FALSE(Find(table, base - 1, &name, &offset));
    CHECK_FALSE(Find(table, base + 0x10, &name, &offset));
    CHECK_FALSE(Find(table, base + 0x30, &name, &offset));
    CHECK_FALSE(Find(table, base + 0x5000, &name, &offset));
}

TEST_CASE("symbol lookup survives a corrupt table", "[backtrace]")
{
    auto table = BuildTable(0x1000, {{0x0, 0x10, "name"}});
    std::string name;
    uint64_t offset = 0;

    const std::vector<uint8_t> empty(Symbols::SymbolTableCapacity, 0);
    CHECK_FALSE(Find(empty, 0x1000, &name, &offset));
    CHECK_FALSE(Symbols::Lookup(nullptr, 0, 0x1000, nullptr, &offset));

    auto no_terminator = table;
    no_terminator.back() = 'x';
    CHECK_FALSE(Find(no_terminator, 0x1000, &name, &offset));

    auto bad_count = table;
    const uint32_t huge = 0x7FFFFFFF;
    std::memcpy(bad_count.data() + 4, &huge, sizeof(huge));
    CHECK_FALSE(Find(bad_count, 0x1000, &name, &offset));

    auto bad_name = table;
    const uint32_t far_name = 0x100000;
    std::memcpy(bad_name.data() + sizeof(Symbols::Header) + 8, &far_name, sizeof(far_name));
    CHECK_FALSE(Find(bad_name, 0x1000, &name, &offset));

    table.resize(10);
    CHECK_FALSE(Find(table, 0x1000, &name, &offset));
}

TEST_CASE("frame walker follows a frame-pointer chain", "[backtrace]")
{
    uint64_t stack[16] = {};
    const auto address = [&](size_t index) { return reinterpret_cast<uint64_t>(&stack[index]); };
    stack[0] = address(4);
    stack[1] = 0x1111;
    stack[4] = address(8);
    stack[5] = 0x2222;
    stack[8] = address(12);
    stack[9] = 0x3333;
    stack[12] = 0;
    stack[13] = 0;

    const Backtrace::StackWindow window{address(0), address(16)};
    uint64_t frames[8];
    CHECK(Backtrace::WalkFrames(address(0), window, frames, 8) == 3);
    CHECK(frames[0] == 0x1111);
    CHECK(frames[1] == 0x2222);
    CHECK(frames[2] == 0x3333);
    CHECK(Backtrace::WalkFrames(address(0), window, frames, 2) == 2);
}

TEST_CASE("frame walker stops at bad pointers", "[backtrace]")
{
    uint64_t stack[16] = {};
    const auto address = [&](size_t index) { return reinterpret_cast<uint64_t>(&stack[index]); };
    const Backtrace::StackWindow window{address(0), address(16)};
    uint64_t frames[8];

    stack[0] = address(0);
    stack[1] = 0x1111;
    CHECK(Backtrace::WalkFrames(address(0), window, frames, 8) == 1);

    stack[0] = address(2);
    stack[2] = address(0);
    stack[3] = 0x2222;
    CHECK(Backtrace::WalkFrames(address(0), window, frames, 8) == 2);

    stack[0] = address(0) + 40 * sizeof(uint64_t);
    CHECK(Backtrace::WalkFrames(address(0), window, frames, 8) == 1);

    CHECK(Backtrace::WalkFrames(address(0) + 4, window, frames, 8) == 0);
    CHECK(Backtrace::WalkFrames(address(15), window, frames, 8) == 0);
    CHECK(Backtrace::WalkFrames(address(0) - 16, window, frames, 8) == 0);
    CHECK(Backtrace::WalkFrames(0, window, frames, 8) == 0);
}

#include <catch2/catch_test_macros.hpp>

#include "user/debug/debugger.h"
#include "user/debug/dwarf.h"
#include "user/debug/expression.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Debug;

constexpr uint64_t ArenaStart = 0x400000;
constexpr uint64_t ArenaEnd = 0x600000;
constexpr uint64_t Heap = 0x500000;

class Memory : public EvalContext
{
public:
    bool ReadMemory(uint64_t address, void* buffer, size_t length) override
    {
        for (size_t index = 0; index < length; ++index)
        {
            const uint64_t at = address + index;
            if (at < ArenaStart || at >= ArenaEnd)
            {
                return false;
            }
            auto found = bytes.find(at);
            static_cast<uint8_t*>(buffer)[index] = found != bytes.end() ? found->second : 0;
        }
        return true;
    }
    bool ReadRegister(uint32_t, uint64_t*) override
    {
        return false;
    }
    bool NamedRegister(const std::string&, uint64_t*) override
    {
        return false;
    }
    std::string Describe(uint64_t) const override
    {
        return "";
    }
    void Poke(uint64_t address, uint64_t value, size_t width = 8)
    {
        for (size_t index = 0; index < width; ++index)
        {
            bytes[address + index] = static_cast<uint8_t>(value >> (8 * index));
        }
    }
    std::map<uint64_t, uint8_t> bytes;
};

struct Rig
{
    DwarfInfo dwarf;
    Memory memory;
    uint64_t pc = 0;

    explicit Rig(const char* fixture = "formatters_gcc_x86_64.fixture")
    {
        std::ifstream file(std::string(FEATHEROS_DWARF_FIXTURES) + "/" + fixture, std::ios::binary);
        REQUIRE(dwarf.Load(std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {})));
        if (const Function* main = dwarf.FindFunction("main"); main != nullptr)
        {
            pc = main->low;
        }
    }
    Scope Where()
    {
        return Scope{&dwarf, dwarf.FunctionAt(pc), pc, 0, &memory};
    }
    // The globals sit in the fixture's data; the rig relocates them into the readable arena.
    uint64_t Address(const std::string& name)
    {
        const Variable* global = dwarf.FindGlobal(name);
        REQUIRE(global != nullptr);
        REQUIRE(global->location.size() == 9);
        uint64_t address = 0;
        std::memcpy(&address, global->location.data() + 1, 8);
        return address;
    }
    std::string Print(const std::string& expression)
    {
        Value value;
        std::string error;
        if (!Evaluate(expression, Where(), &value, &error))
        {
            return "error: " + error;
        }
        return FormatValue(Where(), value, 0, false);
    }
    bool Expandable(const std::string& expression)
    {
        Value value;
        std::string error;
        REQUIRE(Evaluate(expression, Where(), &value, &error));
        return ExpandableValue(Where(), value);
    }
};

} // namespace

TEST_CASE("formatters: custom types", "[formatters]")
{
    Rig rig;
    const uint64_t point = rig.Address("g_point");
    rig.memory.Poke(point, 1, 4);
    rig.memory.Poke(point + 4, 2, 4);
    CHECK(rig.Print("g_point") == "{x = 1, y = 2}");

    const uint64_t derived = rig.Address("g_derived");
    rig.memory.Poke(derived, 5, 4);
    const double weight = 2.5;
    uint64_t weight_bits;
    std::memcpy(&weight_bits, &weight, 8);
    rig.memory.Poke(derived + 8, weight_bits);
    CHECK(rig.Print("g_derived") == "{<Base> = {id = 5}, weight = 2.5}");
    CHECK(rig.Print("g_derived.id") == "5");
    CHECK(rig.Print("g_derived.Base") == "{id = 5}");

    const uint64_t flags = rig.Address("g_flags");
    rig.memory.Poke(flags, 5 | (29 << 3), 1);
    rig.memory.Poke(flags + 4, 9, 4);
    CHECK(rig.Print("g_flags") == "{low = 5, signed_field = -3, whole = 9}");

    const uint64_t mixed = rig.Address("g_mixed");
    rig.memory.Poke(mixed, 1, 4);
    rig.memory.Poke(mixed + 4, 3, 4);
    rig.memory.Poke(mixed + 8, 4, 4);
    rig.memory.Poke(mixed + 12, 6, 4);
    CHECK(rig.Print("g_mixed") ==
          "{kind = 1, {as_int = 3, as_float = 4.20389539e-45}, {left = 4, right = 6}}");
    CHECK(rig.Print("g_mixed.right") == "6");
    CHECK(rig.Print("g_mixed.as_int") == "3");

    rig.memory.Poke(rig.Address("g_mode"), 1, 1);
    CHECK(rig.Print("g_mode") == "On");

    const uint64_t grid = rig.Address("g_grid");
    for (uint64_t index = 0; index < 6; ++index)
    {
        rig.memory.Poke(grid + index * 4, index + 1, 4);
    }
    CHECK(rig.Print("g_grid") == "{{1, 2, 3}, {4, 5, 6}}");
    CHECK(rig.Print("g_grid[1]") == "{4, 5, 6}");
    CHECK(rig.Print("g_grid[1][2]") == "6");
    CHECK(rig.Expandable("g_grid"));

    const uint64_t holder = rig.Address("g_holder");
    rig.memory.Poke(holder, 1, 1);
    CHECK(rig.Print("g_holder").find("opaque = 0x0") != std::string::npos);
    CHECK(rig.Print("g_holder").find("unsupported: pointer to member") != std::string::npos);
    CHECK(rig.Print("g_holder").find("mode = On") != std::string::npos);
}

TEST_CASE("formatters: vector", "[formatters]")
{
    Rig rig;
    const uint64_t vector = rig.Address("g_vector");
    CHECK(rig.Print("g_vector") == "size=0");
    CHECK_FALSE(rig.Expandable("g_vector"));
    for (uint64_t index = 0; index < 3; ++index)
    {
        rig.memory.Poke(Heap + index * 4, index + 1, 4);
    }
    rig.memory.Poke(vector, Heap);
    rig.memory.Poke(vector + 8, Heap + 12);
    rig.memory.Poke(vector + 16, Heap + 16);
    CHECK(rig.Print("g_vector") == "size=3 {1, 2, 3}");
    CHECK(rig.Print("g_vector.__child_1") == "2");
    CHECK(rig.Print("g_vector.__child_3") == "error: The value has no such element.");
    CHECK(rig.Expandable("g_vector"));

    const uint64_t points = rig.Address("g_points");
    rig.memory.Poke(Heap + 0x100, 1, 4);
    rig.memory.Poke(Heap + 0x104, 2, 4);
    rig.memory.Poke(points, Heap + 0x100);
    rig.memory.Poke(points + 8, Heap + 0x108);
    CHECK(rig.Print("g_points") == "size=1 {{x = 1, y = 2}}");
    CHECK(rig.Print("g_points.__child_0.y") == "2");

    SECTION("hostile images are bounded")
    {
        rig.memory.Poke(vector + 8, Heap + 13);
        CHECK(rig.Print("g_vector") == "<invalid>");
        rig.memory.Poke(vector + 8, Heap - 4);
        CHECK(rig.Print("g_vector") == "<invalid>");
        rig.memory.Poke(vector + 8, 0xfffffffffffff000ULL);
        CHECK(rig.Print("g_vector") == "<invalid>");
        CHECK_FALSE(rig.Expandable("g_vector"));
        rig.memory.Poke(vector + 8, ArenaEnd + 4);
        rig.memory.Poke(vector, ArenaEnd - 4);
        CHECK(rig.Print("g_vector") == "size=2 {0, <invalid>}");
    }
}

TEST_CASE("formatters: smart pointers and optional", "[formatters]")
{
    Rig rig;
    CHECK(rig.Print("g_unique") == "nullptr");
    CHECK_FALSE(rig.Expandable("g_unique"));
    rig.memory.Poke(Heap, 42, 4);
    rig.memory.Poke(rig.Address("g_unique"), Heap);
    CHECK(rig.Print("g_unique") == "0x500000");
    CHECK(rig.Expandable("g_unique"));
    CHECK(rig.Print("g_unique.__child_0") == "42");

    CHECK(rig.Print("g_shared") == "nullptr");
    const uint64_t shared = rig.Address("g_shared");
    rig.memory.Poke(shared, Heap);
    rig.memory.Poke(shared + 8, Heap + 0x40);
    rig.memory.Poke(Heap + 0x48, 2);
    CHECK(rig.Print("g_shared") == "use_count=2, 0x500000");
    CHECK(rig.Print("g_shared.__child_0") == "42");
    rig.memory.Poke(shared + 8, 0);
    CHECK(rig.Print("g_shared") == "0x500000");
    rig.memory.Poke(Heap + 0x48, 1ULL << 40);
    rig.memory.Poke(shared + 8, Heap + 0x40);
    CHECK(rig.Print("g_shared") == "0x500000");

    CHECK(rig.Print("g_optional") == "nullopt");
    const uint64_t optional = rig.Address("g_optional");
    rig.memory.Poke(optional, 9, 4);
    rig.memory.Poke(optional + 4, 1, 1);
    CHECK(rig.Print("g_optional") == "engaged {9}");
    CHECK(rig.Print("g_optional.__child_0") == "9");
}

TEST_CASE("formatters: map and unordered_map", "[formatters]")
{
    Rig rig;
    const uint64_t map = rig.Address("g_map");
    const uint64_t first = Heap;
    const uint64_t second = Heap + 0x40;
    rig.memory.Poke(map, first);
    rig.memory.Poke(map + 8, first);
    rig.memory.Poke(map + 16, second);
    rig.memory.Poke(map + 32, 2);
    rig.memory.Poke(first, map);
    rig.memory.Poke(first + 16, second);
    rig.memory.Poke(first + 32, 1, 4);
    rig.memory.Poke(first + 36, 10, 4);
    rig.memory.Poke(second, first);
    rig.memory.Poke(second + 32, 3, 4);
    rig.memory.Poke(second + 36, 30, 4);
    CHECK(rig.Print("g_map") == "size=2");
    CHECK(rig.Print("g_map.__child_0") == "{first = 1, second = 10}");
    CHECK(rig.Print("g_map.__child_1.second") == "30");
    CHECK(rig.Print("g_map.__child_2") == "error: The value has no such element.");

    SECTION("a cyclic tree and a huge size stay bounded")
    {
        rig.memory.Poke(first + 16, first);
        rig.memory.Poke(first + 8, first);
        CHECK(rig.Print("g_map.__child_1") != "");
        rig.memory.Poke(map + 32, 1ULL << 40);
        CHECK(rig.Print("g_map") == "<invalid>");
    }

    const uint64_t hash = rig.Address("g_hash");
    rig.memory.Poke(hash, first);
    rig.memory.Poke(hash + 32, 2);
    rig.memory.Poke(first, second);
    rig.memory.Poke(first + 16, 5, 4);
    rig.memory.Poke(first + 20, 50, 4);
    rig.memory.Poke(second, 0);
    rig.memory.Poke(second + 16, 6, 4);
    rig.memory.Poke(second + 20, 60, 4);
    CHECK(rig.Print("g_hash") == "size=2");
    CHECK(rig.Print("g_hash.__child_1") == "{first = 6, second = 60}");
    CHECK(rig.Print("g_hash.__child_2") == "error: The value has no such element.");
}

TEST_CASE("formatters: string", "[formatters]")
{
    Rig rig;
    const uint64_t text = rig.Address("g_string");
    rig.memory.Poke(text, 0x6968, 2);
    rig.memory.Poke(text + 16, 2);
    rig.memory.Poke(text + 24, 15);
    CHECK(rig.Print("g_string") == "\"hi\"");

    const char* const longer = "heap string";
    for (size_t index = 0; index < 12; ++index)
    {
        rig.memory.Poke(Heap + index, static_cast<uint8_t>(longer[index]), 1);
    }
    rig.memory.Poke(text, Heap);
    rig.memory.Poke(text + 16, 11);
    rig.memory.Poke(text + 24, 40);
    CHECK(rig.Print("g_string") == "\"heap string\"");

    rig.memory.Poke(text, 0x10);
    rig.memory.Poke(text + 16, 1ULL << 40);
    CHECK(rig.Print("g_string").size() < 400);
}

namespace
{

constexpr uint64_t SmallString(uint64_t count)
{
    return 0xE000000000000000ULL | (count << 56);
}

void PokeText(Memory& memory, uint64_t address, const char* text)
{
    for (size_t index = 0; text[index] != 0; ++index)
    {
        memory.Poke(address + index, static_cast<uint8_t>(text[index]), 1);
    }
}

// A Swift small string: the first eight bytes in the count word, the rest in the object word.
void PokeSmall(Memory& memory, uint64_t address, const char* text)
{
    size_t length = 0;
    while (text[length] != 0)
    {
        ++length;
    }
    PokeText(memory, address, text);
    if (length > 8)
    {
        memory.Poke(address + 8, 0);
        PokeText(memory, address + 8, text + 8);
    }
    memory.Poke(address + 8 + 7, 0xE0 | length, 1);
}

} // namespace

TEST_CASE("formatters: swift scalars and strings", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    rig.memory.Poke(rig.Address("gInt"), 42);
    CHECK(rig.Print("gInt") == "42");
    const double number = 2.5;
    uint64_t bits;
    std::memcpy(&bits, &number, 8);
    rig.memory.Poke(rig.Address("gDouble"), bits);
    CHECK(rig.Print("gDouble") == "2.5");
    CHECK(rig.Print("gBool") == "false");
    rig.memory.Poke(rig.Address("gBool"), 1, 1);
    CHECK(rig.Print("gBool") == "true");
    rig.memory.Poke(rig.Address("gSmall"), 0xfd, 1);
    CHECK(rig.Print("gSmall") == "-3");

    const uint64_t text = rig.Address("gString");
    CHECK(rig.Print("gString") == "\"\"");
    PokeSmall(rig.memory, text, "hi");
    CHECK(rig.Print("gString") == "\"hi\"");
    PokeSmall(rig.memory, text, "fifteen chars!!");
    CHECK(rig.Print("gString") == "\"fifteen chars!!\"");

    PokeText(rig.memory, Heap + 32, "this string is on the heap");
    rig.memory.Poke(text, 26);
    rig.memory.Poke(text + 8, Heap);
    CHECK(rig.Print("gString") == "\"this string is on the heap\"");
    for (uint64_t index = 0; index < 300; ++index)
    {
        rig.memory.Poke(Heap + 32 + index, 'a', 1);
    }
    rig.memory.Poke(text, 1ULL << 40);
    CHECK(rig.Print("gString").back() == '.');
    CHECK(rig.Print("gString").size() < 260);
    rig.memory.Poke(text, 4);
    rig.memory.Poke(text + 8, ArenaEnd);
    CHECK(rig.Print("gString") == "<invalid>");
    rig.memory.Poke(text + 8, 0x1000000000000000ULL);
    CHECK(rig.Print("gString") == "unsupported: foreign String");
}

TEST_CASE("formatters: swift containers", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t array = rig.Address("gArray");
    CHECK(rig.Print("gArray") == "count=0");
    CHECK_FALSE(rig.Expandable("gArray"));
    rig.memory.Poke(array, Heap);
    rig.memory.Poke(Heap + 16, 3);
    for (uint64_t index = 0; index < 3; ++index)
    {
        rig.memory.Poke(Heap + 32 + index * 8, (index + 1) * 10);
    }
    CHECK(rig.Print("gArray") == "count=3 {10, 20, 30}");
    CHECK(rig.Print("gArray.__child_2") == "30");
    CHECK(rig.Expandable("gArray"));
    rig.memory.Poke(Heap + 16, 1ULL << 40);
    CHECK(rig.Print("gArray") == "<invalid>");
    rig.memory.Poke(array, ArenaEnd + 8);
    CHECK(rig.Print("gArray") == "<invalid>");

    const uint64_t strings = rig.Address("gStrings");
    rig.memory.Poke(strings, Heap + 0x100);
    rig.memory.Poke(Heap + 0x100 + 16, 2);
    PokeSmall(rig.memory, Heap + 0x100 + 32, "a");
    PokeSmall(rig.memory, Heap + 0x100 + 48, "b");
    CHECK(rig.Print("gStrings") == "count=2 {\"a\", \"b\"}");

    const uint64_t optional = rig.Address("gOptional");
    rig.memory.Poke(optional + 8, 1, 1);
    CHECK(rig.Print("gOptional") == "nil");
    rig.memory.Poke(optional, 5);
    rig.memory.Poke(optional + 8, 0, 1);
    CHECK(rig.Print("gOptional") == "some {5}");
    CHECK(rig.Print("gOptional.__child_0") == "5");
    rig.memory.Poke(optional + 8, 7, 1);
    CHECK(rig.Print("gOptional") == "<invalid>");

    const uint64_t optional_string = rig.Address("gOptionalString");
    CHECK(rig.Print("gOptionalString") == "nil");
    PokeSmall(rig.memory, optional_string, "x");
    CHECK(rig.Print("gOptionalString") == "some {\"x\"}");

    const uint64_t dictionary = rig.Address("gDictionary");
    rig.memory.Poke(dictionary, Heap);
    rig.memory.Poke(Heap + 16, 2);
    CHECK(rig.Print("gDictionary") == "count=2 (unsupported: Dictionary entries)");

    CHECK(rig.Print("gBox") == "nil");
    rig.memory.Poke(rig.Address("gBox"), Heap);
    CHECK(rig.Print("gBox") == "some {unsupported: Swift class Box}");
}

TEST_CASE("formatters: swift types without field information", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    CHECK(rig.Print("gPoint") == "unsupported: Swift struct Point");
    CHECK(rig.Print("gMode") == "unsupported: Swift enum Mode");
    CHECK(rig.Print("gTuple") == "unsupported: tuple");
    CHECK(rig.Print("gClosure").find("unsupported") != std::string::npos);
    CHECK(rig.Print("gShape").find("unsupported") != std::string::npos);
    CHECK(rig.Print("gPair").find("unsupported") != std::string::npos);
    CHECK_FALSE(rig.Expandable("gPoint"));
}

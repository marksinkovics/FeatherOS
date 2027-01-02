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
        return symbol;
    }
    void Poke(uint64_t address, uint64_t value, size_t width = 8)
    {
        for (size_t index = 0; index < width; ++index)
        {
            bytes[address + index] = static_cast<uint8_t>(value >> (8 * index));
        }
    }
    std::map<uint64_t, uint8_t> bytes;
    std::string symbol;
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
    CHECK(rig.Print("gDictionary") == "count=2");

    CHECK(rig.Print("gBox") == "nil");
    rig.memory.Poke(rig.Address("gBox"), Heap);
    CHECK(rig.Print("gBox") == "some {Box 0x500000}");
}

TEST_CASE("formatters: swift struct, enum and tuple fields", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t point = rig.Address("gPoint");
    rig.memory.Poke(point, 7);
    const double ratio = 1.5;
    uint64_t bits;
    std::memcpy(&bits, &ratio, 8);
    rig.memory.Poke(point + 8, bits);
    CHECK(rig.Print("gPoint") == "{x = 7, y = 1.5}");
    CHECK(rig.Print("gPoint.x") == "7");
    CHECK(rig.Expandable("gPoint"));

    CHECK(rig.Print("gMode") == "on");
    rig.memory.Poke(rig.Address("gMode"), 1, 1);
    CHECK(rig.Print("gMode") == "off");
    rig.memory.Poke(rig.Address("gMode"), 2, 1);
    CHECK(rig.Print("gMode") == "<invalid>");

    rig.memory.Poke(rig.Address("gTuple"), 4);
    PokeSmall(rig.memory, rig.Address("gTuple") + 8, "ab");
    CHECK(rig.Print("gTuple") == "{0 = 4, 1 = \"ab\"}");

    CHECK(rig.Print("gClosure") == "nil");
    rig.memory.Poke(rig.Address("gClosure"), 0x401000);
    CHECK(rig.Print("gClosure") == "some {closure {fn 0x401000, context 0x0}}");
    rig.memory.Poke(rig.Address("gFn"), 0x401000);
    rig.memory.Poke(rig.Address("gFn") + 8, Heap);
    CHECK(rig.Print("gFn") == "closure {fn 0x401000, context 0x500000}");
    const std::pair<const char*, const char*> symbols[] = {
        {"<$s5helloS2icfU_>", "<closure #1 in hello>"},
        {"<$s5hello3runyS2iFS2icfU_+12>", "<closure #1 in hello.run+12>"},
        {"<$s5hello1TV2goSiyFSiycfU0_>", "<closure #2 in hello.T.go>"},
        {"<$s5hello1TV2goSiyFSiycfU11_>", "<closure #13 in hello.T.go>"},
        {"<$s5helloS2icfu_>", "<implicit closure #1 in hello>"},
        {"<$s5hello3fooyyFyycfu0_>", "<implicit closure #2 in hello.foo>"},
        {"<$sS2iIegyd_TR>", "<reabstraction thunk>"},
        {"<$s5hello1fyyFSiycfU_TA>", "<partial apply forwarder>"},
        {"<$s5hello3runyS2iF>", "<$s5hello3runyS2iF>"},
        {"<$s5hello99runfU_>", "<$s5hello99runfU_>"},
        {"<main+4>", "<main+4>"},
        {"<$sfU_>", "<$sfU_>"},
    };
    for (const auto& [raw, readable] : symbols)
    {
        rig.memory.symbol = raw;
        CHECK(rig.Print("gFn") == std::string("closure {fn ") + readable + ", context 0x500000}");
    }
    rig.memory.symbol.clear();
    CHECK(rig.Print("gShape") == "nil");
}

TEST_CASE("formatters: swift nested fields, classes and payload enums", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t rec = rig.Address("gRec");
    rig.memory.Poke(rec, 3);
    PokeSmall(rig.memory, rec + 24, "nm");
    rig.memory.Poke(rec + 48, 9);
    rig.memory.Poke(rec + 58, 1, 1);
    const std::string text = rig.Print("gRec");
    INFO(text);
    CHECK(text.find("count = 3") != std::string::npos);
    CHECK(text.find("name = \"nm\"") != std::string::npos);
    CHECK(text.find("inner = {a = ") != std::string::npos);
    CHECK(text.find("maybe = some {9}") != std::string::npos);
    CHECK(rig.Print("gRec.name") == "\"nm\"");
    CHECK(rig.Print("gRec.inner.b").find("true") != std::string::npos);
    CHECK(rig.Print("gRec.pair") == "{0 = 0, 1 = \"\"}");

    const uint64_t object = rig.Address("gDerived");
    CHECK(rig.Print("gDerived") == "Derived 0x0");
    rig.memory.Poke(object, Heap);
    rig.memory.Poke(Heap + 16, 11);
    PokeSmall(rig.memory, Heap + 24, "lbl");
    CHECK(rig.Print("gDerived") == "Derived 0x500000 {id = 11, label = \"lbl\", next = nil}");
    CHECK(rig.Expandable("gDerived"));
    CHECK(rig.Print("gDerived.id") == "11");
    CHECK(rig.Print("gDerived.label") == "\"lbl\"");
    CHECK(rig.Print("gDerived.__child_0") == "11");
    CHECK(rig.Print("gDerived.next") == "nil");
    rig.memory.Poke(Heap + 40, Heap);
    CHECK(rig.Print("gDerived.next") == "some {Derived 0x500000}");
    CHECK(rig.Print("gDerived.next.__child_0") ==
          "Derived 0x500000 {id = 11, label = \"lbl\", next = some {Derived 0x500000}}");

    CHECK(rig.Print("gColor") == "red");
    rig.memory.Poke(rig.Address("gColor"), 2, 1);
    CHECK(rig.Print("gColor") == "blue");
    rig.memory.Poke(rig.Address("gColor"), 3, 1);
    CHECK(rig.Print("gColor") == "<invalid>");

    const uint64_t reply = rig.Address("gReply");
    rig.memory.Poke(reply + 8, 1, 1);
    CHECK(rig.Print("gReply") == "none");
    rig.memory.Poke(reply, 1);
    CHECK(rig.Print("gReply") == "other");
    rig.memory.Poke(reply + 8, 0, 1);
    rig.memory.Poke(reply, 12);
    CHECK(rig.Print("gReply") == "value {12}");
    rig.memory.Poke(reply + 8, 2, 1);
    CHECK(rig.Print("gReply") == "<invalid>");
}

TEST_CASE("formatters: swift generic user types", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    CHECK(rig.Print("gPair") == "{item = 0}");
    rig.memory.Poke(rig.Address("gPair"), 5);
    CHECK(rig.Print("gPair") == "{item = 5}");
    CHECK(rig.Print("gPair.item") == "5");

    const uint64_t pair2 = rig.Address("gPair2");
    rig.memory.Poke(pair2, 3);
    PokeSmall(rig.memory, pair2 + 8, "ab");
    CHECK(rig.Print("gPair2") == "{first = 3, second = \"ab\"}");

    PokeSmall(rig.memory, rig.Address("gPairString"), "hi");
    CHECK(rig.Print("gPairString") == "{item = \"hi\"}");

    const uint64_t wrap = rig.Address("gWrap");
    rig.memory.Poke(wrap + 8, 7, 1);
    rig.memory.Poke(wrap + 16, 2);
    const std::string wrapped = rig.Print("gWrap");
    INFO(wrapped);
    CHECK(wrapped.find("maybe = some {7}") != std::string::npos);
    CHECK(wrapped.find("count = 2") != std::string::npos);
    CHECK(wrapped.find("items = ") != std::string::npos);

    const uint64_t nest = rig.Address("gNest");
    const double half = 0.5;
    uint64_t bits;
    std::memcpy(&bits, &half, 8);
    rig.memory.Poke(nest, bits);
    rig.memory.Poke(nest + 8, 4, 1);
    CHECK(rig.Print("gNest") == "{inner = {item = 0.5}, tag = 4}");
    CHECK(rig.Print("gNest.inner.item") == "0.5");

    CHECK(rig.Print("gMaybe") == "some {0}");
    rig.memory.Poke(rig.Address("gMaybe") + 8, 1, 1);
    CHECK(rig.Print("gMaybe") == "none");
    rig.memory.Poke(rig.Address("gMaybe") + 8, 0, 1);
    rig.memory.Poke(rig.Address("gMaybe"), 9);
    CHECK(rig.Print("gMaybe") == "some {9}");

    const uint64_t holder = rig.Address("gHolder");
    rig.memory.Poke(holder, Heap);
    rig.memory.Poke(Heap + 16, 21);
    rig.memory.Poke(Heap + 24, 2);
    CHECK(rig.Print("gHolder") == "Holder 0x500000 {value = 21, count = 2}");
    CHECK(rig.Print("gHolder.value") == "21");
    CHECK(rig.Print("gHolder.count") == "2");

    const uint64_t point = rig.Address("gPairPoint");
    rig.memory.Poke(point, 1);
    rig.memory.Poke(point + 8, 0);
    CHECK(rig.Print("gPairPoint") == "{item = {x = 1, y = 0.0}}");

    CHECK(rig.Print("gPairBox") == "{item = Box 0x0}");
    CHECK(rig.Print("gNested") == "{item = {item = 0}}");

    rig.memory.Poke(rig.Address("gNested"), 8);
    CHECK(rig.Print("gNested.item.item") == "8");
}

TEST_CASE("formatters: swift class preview and dynamic type", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t base = rig.Address("gBase");
    const uint64_t metadata = Heap + 0x1000;
    rig.memory.Poke(base, Heap);
    rig.memory.Poke(Heap + 16, 3);
    PokeSmall(rig.memory, Heap + 24, "ab");
    CHECK(rig.Print("gBase") == "Base 0x500000 {id = 3}");

    const uint64_t derived = rig.dwarf.SwiftContext("7swiftfx7DerivedC");
    REQUIRE(derived != 0);
    rig.memory.Poke(Heap, metadata);
    rig.memory.Poke(metadata + 40, derived);
    CHECK(rig.Print("gBase") == "Derived 0x500000 {id = 3, label = \"ab\", next = nil}");
    CHECK(rig.Print("gBase.label") == "\"ab\"");
    CHECK(rig.Print("gBase.id") == "3");

    rig.memory.Poke(metadata + 40, 0x1234);
    CHECK(rig.Print("gBase") == "Base 0x500000 {id = 3}");
    rig.memory.Poke(Heap, 0x10);
    CHECK(rig.Print("gBase") == "Base 0x500000 {id = 3}");
    rig.memory.Poke(Heap, 0);
    CHECK(rig.Print("gBase") == "Base 0x500000 {id = 3}");
    rig.memory.Poke(base, 0);
    CHECK(rig.Print("gBase") == "Base 0x0");

    const uint64_t record = rig.dwarf.SwiftContext("7swiftfx3RecV");
    rig.memory.Poke(base, Heap);
    rig.memory.Poke(Heap, metadata);
    rig.memory.Poke(metadata + 40, record);
    CHECK(rig.Print("gBase") == "Base 0x500000 {id = 3}");
}

TEST_CASE("formatters: swift existentials", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t container = rig.Address("gAnyShape");
    const uint64_t metadata = Heap + 0x1000;
    const uint64_t point = rig.dwarf.SwiftContext("7swiftfx5PointV");
    const uint64_t wide = rig.dwarf.SwiftContext("7swiftfx4WideV");
    REQUIRE(point != 0);
    REQUIRE(wide != 0);

    rig.memory.Poke(metadata, 0x200);
    rig.memory.Poke(metadata + 8, point);
    rig.memory.Poke(container, 5);
    const double ratio = 1.5;
    uint64_t bits;
    std::memcpy(&bits, &ratio, 8);
    rig.memory.Poke(container + 8, bits);
    rig.memory.Poke(container + 24, metadata);
    CHECK(rig.Print("gAnyShape") == "Point {x = 5, y = 1.5}");
    CHECK(rig.Expandable("gAnyShape"));

    rig.memory.Poke(metadata + 8, wide);
    rig.memory.Poke(container, Heap);
    for (uint64_t index = 0; index < 4; ++index)
    {
        rig.memory.Poke(Heap + 16 + 8 * index, index + 1);
    }
    CHECK(rig.Print("gAnyShape") == "Wide {a = 1, b = 2, c = 3, d = 4}");
    rig.memory.Poke(container, 0);
    CHECK(rig.Print("gAnyShape") == "<invalid>");

    rig.memory.Poke(container, Heap);
    rig.memory.Poke(metadata, 0x300);
    CHECK(rig.Print("gAnyShape").find("unsupported") != std::string::npos);
    rig.memory.Poke(metadata, 0x200);
    rig.memory.Poke(metadata + 8, 0x1234);
    CHECK(rig.Print("gAnyShape") == "<invalid>");
    rig.memory.Poke(container + 24, 0);
    CHECK(rig.Print("gAnyShape") == "<invalid>");
    rig.memory.Poke(container + 24, 0x10);
    CHECK(rig.Print("gAnyShape") == "<invalid>");

    const uint64_t tagged = rig.dwarf.SwiftContext("7swiftfx6TaggedC");
    REQUIRE(tagged != 0);
    rig.memory.Poke(metadata, 0);
    rig.memory.Poke(metadata + 40, tagged);
    rig.memory.Poke(Heap, metadata);
    rig.memory.Poke(Heap + 0x100, metadata);
    rig.memory.Poke(rig.Address("gNamed"), Heap + 0x100);
    CHECK(rig.Print("gNamed") == "Tagged 0x500100 {tag = 0, title = \"\"}");
    rig.memory.Poke(rig.Address("gAnyObject"), Heap + 0x100);
    CHECK(rig.Print("gAnyObject") == "Tagged 0x500100 {tag = 0, title = \"\"}");
    rig.memory.Poke(rig.Address("gAnyObject"), 0);
    CHECK(rig.Print("gAnyObject") == "<invalid>");
}

TEST_CASE("formatters: swift multi-payload and indirect enums", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t figure = rig.Address("gFigure");
    CHECK(rig.Print("gFigure") == "circle {0}");
    rig.memory.Poke(figure + 16, 2, 1);
    CHECK(rig.Print("gFigure") == "none");
    rig.memory.Poke(figure, 1);
    CHECK(rig.Print("gFigure") == "point");
    rig.memory.Poke(figure, 2);
    CHECK(rig.Print("gFigure") == "<invalid>");
    rig.memory.Poke(figure + 16, 0, 1);
    rig.memory.Poke(figure, 3);
    CHECK(rig.Print("gFigure") == "circle {3}");
    rig.memory.Poke(figure + 8, 4);
    rig.memory.Poke(figure + 16, 1, 1);
    const std::string rect = rig.Print("gFigure");
    INFO(rect);
    CHECK(rect.find("rect {") == 0);
    CHECK(rect.find("3") != std::string::npos);
    CHECK(rect.find("4") != std::string::npos);
    rig.memory.Poke(figure + 16, 3, 1);
    CHECK(rig.Print("gFigure") == "<invalid>");

    const uint64_t chain = rig.Address("gChain");
    CHECK(rig.Print("gChain") == "end");
    rig.memory.Poke(chain, Heap);
    rig.memory.Poke(Heap + 16, 7);
    const std::string link = rig.Print("gChain");
    INFO(link);
    CHECK(link.find("link {") == 0);
    CHECK(link.find("7") != std::string::npos);
    CHECK(link.find("end") != std::string::npos);
    CHECK(rig.Expandable("gChain"));
}

TEST_CASE("formatters: swift spare-bit multi-payload enums", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    // Payloads Int8 and AnyObject share the top byte as spare bits; the tag takes the two highest.
    const uint64_t a = rig.Address("gSpareA");
    rig.memory.Poke(a, 0x2a);
    CHECK(rig.Print("gSpareA") == "a {42}");
    rig.memory.Poke(a, 0x8000000000000000ULL);
    CHECK(rig.Print("gSpareA") == "c");
    rig.memory.Poke(a, 0xC000000000000000ULL);
    CHECK(rig.Print("gSpareA") == "<invalid>");
    rig.memory.Poke(a, 0x4000000000000000ULL | Heap);
    CHECK(rig.Print("gSpareA").find("b {") == 0);

    // Two class payloads: spare bits 0-2 and 56-63, the empty cases number the other bits.
    const uint64_t b = rig.Address("gSpareB");
    rig.memory.Poke(b, 0x8000000000000000ULL);
    CHECK(rig.Print("gSpareB") == "r");
    rig.memory.Poke(b, 0x8000000000000008ULL);
    CHECK(rig.Print("gSpareB") == "s");
    rig.memory.Poke(b, 0x8000000000000018ULL);
    CHECK(rig.Print("gSpareB") == "u");
    rig.memory.Poke(b, 0x8000000000000050ULL);
    CHECK(rig.Print("gSpareB") == "<invalid>");
    rig.memory.Poke(b, 0x4000000000000000ULL | Heap);
    rig.memory.Poke(Heap + 16, 5);
    const std::string second = rig.Print("gSpareB");
    INFO(second);
    CHECK(second.find("q {Base 0x500000") == 0);
    CHECK(rig.Expandable("gSpareB"));

    const uint64_t optional = rig.Address("gSpareOptional");
    rig.memory.Poke(optional, 0xFF00000000000000ULL);
    CHECK(rig.Print("gSpareOptional") == "nil");
    rig.memory.Poke(optional, 7);
    CHECK(rig.Print("gSpareOptional").find("some {a {7}}") == 0);
}

TEST_CASE("formatters: swift optional and tuple existentials", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t metadata = Heap + 0x1000;
    const uint64_t point = rig.dwarf.SwiftContext("7swiftfx5PointV");
    REQUIRE(point != 0);
    rig.memory.Poke(metadata, 0x200);
    rig.memory.Poke(metadata + 8, point);

    CHECK(rig.Print("gAnyOptional") == "nil");
    CHECK(rig.Print("gNamedOptional") == "nil");
    CHECK(rig.Print("gShape") == "nil");
    CHECK(rig.Print("gShapeTuple") == "{0 = 0, 1 = <invalid>}");

    const uint64_t tuple = rig.Address("gShapeTuple");
    rig.memory.Poke(tuple, 9);
    rig.memory.Poke(tuple + 8 + 0, 5);
    rig.memory.Poke(tuple + 8 + 24, metadata);
    CHECK(rig.Print("gShapeTuple") == "{0 = 9, 1 = Point {x = 5, y = 0.0}}");

    rig.memory.Poke(rig.Address("gShape") + 24, metadata);
    rig.memory.Poke(rig.Address("gShape"), 6);
    CHECK(rig.Print("gShape") == "some {Point {x = 6, y = 0.0}}");

    const uint64_t array = rig.Address("gShapeArray");
    rig.memory.Poke(array, Heap);
    rig.memory.Poke(Heap + 16, 2);
    rig.memory.Poke(Heap + 32, 1);
    rig.memory.Poke(Heap + 32 + 24, metadata);
    rig.memory.Poke(Heap + 32 + 40, 2);
    rig.memory.Poke(Heap + 32 + 40 + 24, metadata);
    CHECK(rig.Print("gShapeArray") == "count=2 {Point {x = 1, y = 0.0}, Point {x = 2, y = 0.0}}");

    rig.memory.Poke(rig.Address("gHolds") + 24, metadata);
    const std::string holds = rig.Print("gHolds");
    INFO(holds);
    CHECK(holds.find("a = Point {x = 0, y = 0.0}") != std::string::npos);
    CHECK(holds.find("d = nil") != std::string::npos);
    CHECK(holds.find("e = {x = 0, y = 0}") != std::string::npos);
    CHECK(rig.Print("gLabeled") == "{a = 0, b = \"\"}");
    CHECK(rig.Print("gNestedOptional") == "some {some {0}}");
}

TEST_CASE("formatters: swift weak and unowned references", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t object = Heap;
    const uint64_t side = Heap + 0x800;
    const uint64_t target = Heap + 0x1000;
    rig.memory.Poke(rig.Address("gLink"), object);
    rig.memory.Poke(object + 16, 1);
    rig.memory.Poke(object + 40, 2);
    rig.memory.Poke(target + 16, 9);
    CHECK(rig.Print("gLink") == "Link 0x500000 {count = 1, next = nil, up = nil, spare = 2}");
    rig.memory.Poke(object + 24, side);
    rig.memory.Poke(side, target);
    CHECK(rig.Print("gLink.next") == "Link 0x501000 {count = 9, next = nil, up = nil, spare = 0}");
    rig.memory.Poke(side, 0);
    CHECK(rig.Print("gLink.next") == "nil");
    rig.memory.Poke(object + 24, 0x10);
    CHECK(rig.Print("gLink.next") == "<invalid>");
    rig.memory.Poke(object + 32, target);
    CHECK(rig.Print("gLink.up") == "some {Link 0x501000}");
}

TEST_CASE("formatters: swift reflection survives corrupt metadata", "[formatters][swift]")
{
    std::ifstream file(std::string(FEATHEROS_DWARF_FIXTURES) + "/swift_formatters_x86_64.fixture",
                       std::ios::binary);
    const std::vector<uint8_t> original((std::istreambuf_iterator<char>(file)), {});
    REQUIRE_FALSE(original.empty());
    DwarfInfo clean;
    REQUIRE(clean.Load(original));
    uint64_t seed = 12345;
    auto next = [&seed]
    {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<uint32_t>(seed >> 33);
    };
    // The allocated swift5_* sections sit between the first page and the debug sections.
    for (int round = 0; round < 60; ++round)
    {
        std::vector<uint8_t> image = original;
        for (int flips = 0; flips < 40; ++flips)
        {
            const size_t at = 0x1000 + next() % 0x2000;
            image[at] = round % 3 == 0 ? 0xff : static_cast<uint8_t>(next());
        }
        DwarfInfo dwarf;
        if (!dwarf.Load(image))
        {
            continue;
        }
        Rig rig("swift_formatters_x86_64.fixture");
        rig.dwarf = dwarf;
        for (const char* name :
             {"gBase", "gFn", "gClosure", "gPoint", "gRec", "gDerived", "gMode", "gColor", "gReply",
              "gTuple", "gPair", "gPair2", "gWrap", "gNest", "gMaybe", "gHolder", "gNested"})
        {
            const std::string text = rig.Print(name);
            CHECK(text.size() < 4096);
        }
    }
}

TEST_CASE("formatters: swift string-like and range types", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t substring = rig.Address("gSubstring");
    CHECK(rig.Print("gSubstring") == "\"\"");
    PokeSmall(rig.memory, substring + 16, "hello world");
    rig.memory.Poke(substring, 6ULL << 16);
    rig.memory.Poke(substring + 8, 11ULL << 16);
    CHECK(rig.Print("gSubstring") == "\"world\"");
    rig.memory.Poke(substring + 8, 40ULL << 16);
    CHECK(rig.Print("gSubstring") == "\"world\"");
    rig.memory.Poke(substring, 9ULL << 16);
    rig.memory.Poke(substring + 8, 3ULL << 16);
    CHECK(rig.Print("gSubstring") == "<invalid>");
    PokeText(rig.memory, Heap + 32, "a heap string for slices");
    rig.memory.Poke(substring + 16, 24);
    rig.memory.Poke(substring + 24, Heap);
    rig.memory.Poke(substring, 2ULL << 16);
    rig.memory.Poke(substring + 8, 8ULL << 16);
    CHECK(rig.Print("gSubstring") == "\"heap s\"");

    PokeSmall(rig.memory, rig.Address("gCharacter"), "e");
    CHECK(rig.Print("gCharacter") == "\"e\"");
    rig.memory.Poke(rig.Address("gScalar"), 0x41, 4);
    CHECK(rig.Print("gScalar") == "U+0041 \"A\"");
    rig.memory.Poke(rig.Address("gScalar"), 0x0A, 4);
    CHECK(rig.Print("gScalar") == "U+000A");
    rig.memory.Poke(rig.Address("gScalar"), 0xE9, 4);
    CHECK(rig.Print("gScalar") == "U+00E9 \"\xc3\xa9\"");
    rig.memory.Poke(rig.Address("gScalar"), 0xD800, 4);
    CHECK(rig.Print("gScalar") == "<invalid>");

    const uint64_t literal = rig.Address("gStatic");
    PokeText(rig.memory, Heap + 0x200, "static text");
    rig.memory.Poke(literal, Heap + 0x200);
    rig.memory.Poke(literal + 8, 11);
    rig.memory.Poke(literal + 16, 2, 1);
    CHECK(rig.Print("gStatic") == "\"static text\"");
    rig.memory.Poke(literal, 0x42);
    rig.memory.Poke(literal + 16, 1, 1);
    CHECK(rig.Print("gStatic") == "\"B\"");

    const uint64_t range = rig.Address("gRange");
    rig.memory.Poke(range, 3);
    rig.memory.Poke(range + 8, 9);
    CHECK(rig.Print("gRange") == "3..<9");
    rig.memory.Poke(rig.Address("gClosedRange"), static_cast<uint64_t>(-2));
    rig.memory.Poke(rig.Address("gClosedRange") + 8, 4);
    CHECK(rig.Print("gClosedRange") == "-2...4");
    rig.memory.Poke(rig.Address("gRangeFrom"), 7);
    CHECK(rig.Print("gRangeFrom") == "7...");
    rig.memory.Poke(rig.Address("gRangeUpTo"), 7);
    CHECK(rig.Print("gRangeUpTo") == "..<7");
    rig.memory.Poke(rig.Address("gRangeThrough"), 7);
    CHECK(rig.Print("gRangeThrough") == "...7");
    const double half = 0.5;
    uint64_t bits;
    std::memcpy(&bits, &half, 8);
    rig.memory.Poke(rig.Address("gRangeDouble") + 8, bits);
    CHECK(rig.Print("gRangeDouble") == "0.0..<0.5");
    CHECK(rig.Print("gRangeOptional").find("some") == 0);
}

TEST_CASE("formatters: swift slices, pointers, results and floats", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t contiguous = rig.Address("gContiguous");
    rig.memory.Poke(contiguous, Heap);
    rig.memory.Poke(Heap + 16, 2);
    rig.memory.Poke(Heap + 32, 5);
    rig.memory.Poke(Heap + 40, 6);
    CHECK(rig.Print("gContiguous") == "count=2 {5, 6}");

    const uint64_t slice = rig.Address("gArraySlice");
    rig.memory.Poke(slice, Heap);
    rig.memory.Poke(slice + 8, Heap + 32);
    rig.memory.Poke(slice + 16, 1);
    rig.memory.Poke(slice + 24, 3ULL << 1);
    CHECK(rig.Print("gArraySlice") == "count=2 {6, 0}");
    CHECK(rig.Print("gArraySlice.__child_0") == "6");
    rig.memory.Poke(slice + 24, 0);
    CHECK(rig.Print("gArraySlice") == "<invalid>");
    CHECK(rig.Print("gSliceOptional") == "nil");

    CHECK(rig.Print("gObjectId") == "ObjectIdentifier(0x0)");
    rig.memory.Poke(rig.Address("gObjectId"), 0x1234);
    CHECK(rig.Print("gObjectId") == "ObjectIdentifier(0x1234)");
    rig.memory.Poke(rig.Address("gRawPlain"), 0x1000);
    CHECK(rig.Print("gRawPlain") == "0x1000");
    CHECK(rig.Print("gRawPointer") == "nil");
    rig.memory.Poke(rig.Address("gRawPointer"), 0x20);
    CHECK(rig.Print("gRawPointer") == "some {0x20}");
    CHECK(rig.Print("gPointer") == "nil");
    rig.memory.Poke(rig.Address("gPointer"), Heap + 32);
    CHECK(rig.Print("gPointer") == "some {0x500020}");
    rig.memory.Poke(rig.Address("gPointerPlain"), Heap + 32);
    CHECK(rig.Print("gPointerPlain") == "0x500020 {5}");
    const uint64_t buffer = rig.Address("gBuffer");
    CHECK(rig.Print("gBuffer") == "count=0");
    rig.memory.Poke(buffer, Heap + 32);
    rig.memory.Poke(buffer + 8, 2);
    CHECK(rig.Print("gBuffer") == "count=2 {5, 6}");
    rig.memory.Poke(buffer + 8, 1ULL << 40);
    CHECK(rig.Print("gBuffer") == "<invalid>");

    const uint64_t result = rig.Address("gResult");
    rig.memory.Poke(result, 11);
    CHECK(rig.Print("gResult") == "success {11}");
    rig.memory.Poke(result + 8, 1, 1);
    CHECK(rig.Print("gResult") == "failure");
    rig.memory.Poke(result + 8, 2, 1);
    CHECK(rig.Print("gResult") == "<invalid>");

    const struct
    {
        double value;
        const char* text;
    } doubles[] = {{1.0, "1.0"},        {-0.0, "-0.0"},    {0.1, "0.1"},        {1e20, "1e+20"},
                   {1.5e-7, "1.5e-07"}, {INFINITY, "inf"}, {-INFINITY, "-inf"}, {NAN, "nan"}};
    for (const auto& one : doubles)
    {
        uint64_t bits;
        std::memcpy(&bits, &one.value, 8);
        rig.memory.Poke(rig.Address("gDouble"), bits);
        CHECK(rig.Print("gDouble") == one.text);
    }
    const float single = 0.1f;
    uint32_t single_bits;
    std::memcpy(&single_bits, &single, 4);
    rig.memory.Poke(rig.Address("gFloat"), single_bits, 4);
    CHECK(rig.Print("gFloat") == "0.1");
}

TEST_CASE("formatters: swift set and dictionary entries", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    // Storage: count at 16, scale at 32, keys at 48 (values at 56), occupancy bitmap after.
    const uint64_t set = Heap;
    const uint64_t keys = Heap + 0x100;
    rig.memory.Poke(rig.Address("gSetInts"), set);
    rig.memory.Poke(set + 16, 3);
    rig.memory.Poke(set + 32, 2);
    rig.memory.Poke(set + 48, keys);
    rig.memory.Poke(set + 56, ~0ULL ^ 0x8);
    rig.memory.Poke(keys, 10);
    rig.memory.Poke(keys + 8, 20);
    rig.memory.Poke(keys + 16, 30);
    CHECK(rig.Print("gSetInts") == "count=3 {10, 20, 30}");
    CHECK(rig.Print("gSetInts.__child_2") == "30");
    CHECK(rig.Expandable("gSetInts"));
    rig.memory.Poke(set + 56, ~0ULL ^ 0x2);
    CHECK(rig.Print("gSetInts") == "count=3 {10, 30, 0}");
    rig.memory.Poke(set + 32, 70);
    CHECK(rig.Print("gSetInts") == "<invalid>");
    rig.memory.Poke(set + 32, 1);
    CHECK(rig.Print("gSetInts") == "<invalid>");

    const uint64_t dictionary = Heap + 0x400;
    const uint64_t key_words = Heap + 0x500;
    const uint64_t value_words = Heap + 0x600;
    rig.memory.Poke(rig.Address("gDictionaryStrings"), dictionary);
    rig.memory.Poke(dictionary + 16, 2);
    rig.memory.Poke(dictionary + 32, 2);
    rig.memory.Poke(dictionary + 48, key_words);
    rig.memory.Poke(dictionary + 56, value_words);
    rig.memory.Poke(dictionary + 64, ~0ULL ^ 0x5);
    PokeSmall(rig.memory, key_words + 16, "b");
    PokeSmall(rig.memory, key_words + 48, "d");
    rig.memory.Poke(value_words + 8, 7);
    rig.memory.Poke(value_words + 24, 9);
    CHECK(rig.Print("gDictionaryStrings") == "count=2 {\"b\": 7, \"d\": 9}");
    CHECK(rig.Print("gDictionaryStrings.__child_1") == "9");
    rig.memory.Poke(dictionary + 16, 5);
    CHECK(rig.Print("gDictionaryStrings") == "<invalid>");
    CHECK(rig.Print("gDictionary") == "count=0");
}

TEST_CASE("formatters: swift generic dynamic class", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t holder = rig.dwarf.SwiftContext("7swiftfx6HolderC");
    const uint64_t point = rig.dwarf.SwiftContext("7swiftfx5PointV");
    REQUIRE(holder != 0);
    REQUIRE(point != 0);
    uint32_t parameters = 0;
    uint32_t offset = 0;
    REQUIRE(rig.dwarf.SwiftGenericShape(holder, &parameters, &offset));
    CHECK(parameters == 1);

    const uint64_t object = Heap;
    const uint64_t metadata = Heap + 0x1000;
    const uint64_t argument = Heap + 0x2000;
    rig.memory.Poke(rig.Address("gBase"), object);
    rig.memory.Poke(object, metadata);
    const double half = 2.5;
    uint64_t bits;
    std::memcpy(&bits, &half, 8);
    rig.memory.Poke(object + 16, 5);
    rig.memory.Poke(object + 24, bits);
    rig.memory.Poke(object + 32, 2);
    rig.memory.Poke(metadata + 40, holder);
    rig.memory.Poke(metadata + offset * 8ULL, argument);
    rig.memory.Poke(argument, 0x200);
    rig.memory.Poke(argument + 8, point);
    CHECK(rig.Print("gBase") == "Holder 0x500000 {value = {x = 5, y = 2.5}, count = 2}");
    rig.memory.Poke(argument, 0x1234);
    CHECK(rig.Print("gBase") == "Base 0x500000 {id = 5}");
}

TEST_CASE("formatters: swift optional of a multi-word standard library value",
          "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t optional = rig.Address("gSubstringOptional");
    CHECK(rig.Print("gSubstringOptional") == "nil");
    PokeSmall(rig.memory, optional + 16, "hello world");
    rig.memory.Poke(optional, 6ULL << 16);
    rig.memory.Poke(optional + 8, 11ULL << 16);
    CHECK(rig.Print("gSubstringOptional") == "some {\"world\"}");
}

TEST_CASE("formatters: swift slots of a PIE read through the relative relocation",
          "[formatters][swift]")
{
    const uint64_t table[] = {0x2000, 8, 0x1234, 0x2008, 1, 0x99, 0x2010, 1027, 0x5678};
    const auto* bytes = reinterpret_cast<const uint8_t*>(table);
    uint64_t value = 0;
    CHECK(DwarfInfo::RelativeAddend(bytes, sizeof(table), 0x2000, &value));
    CHECK(value == 0x1234);
    CHECK_FALSE(DwarfInfo::RelativeAddend(bytes, sizeof(table), 0x2008, &value));
    CHECK(DwarfInfo::RelativeAddend(bytes, sizeof(table), 0x2010, &value));
    CHECK(value == 0x5678);
    CHECK_FALSE(DwarfInfo::RelativeAddend(bytes, sizeof(table) - 1, 0x2010, &value));
    CHECK_FALSE(DwarfInfo::RelativeAddend(nullptr, 0, 0x2000, &value));
}

TEST_CASE("formatters: swift result of two references decodes both layouts",
          "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    // The compiler lays the pair out with a tag byte after the pointer ...
    const uint64_t padded = rig.Address("gResultNodeBad");
    rig.memory.Poke(padded, Heap);
    CHECK(rig.Print("gResultNodeBad") == "success {ResNode 0x500000}");
    rig.memory.Poke(padded + 8, 1, 1);
    CHECK(rig.Print("gResultNodeBad") == "failure {ResBad 0x500000}");
    rig.memory.Poke(padded + 8, 2, 1);
    CHECK(rig.Print("gResultNodeBad") == "<invalid>");

    // ... or, when the pair is one word, in the top spare bit of the pointer.
    const uint64_t packed = rig.Address("gResultBoth");
    const Variable* variable = rig.dwarf.FindGlobal("gResultBoth");
    REQUIRE(variable != nullptr);
    auto* type = const_cast<TypeInfo*>(rig.dwarf.Strip(variable->type));
    REQUIRE(type != nullptr);
    REQUIRE(type->size == 9);
    type->size = 8;
    rig.memory.Poke(packed, Heap);
    CHECK(rig.Print("gResultBoth") == "success {ResBad 0x500000}");
    rig.memory.Poke(packed, Heap | (1ULL << 63));
    CHECK(rig.Print("gResultBoth") == "failure {0x500000}");
    rig.memory.Poke(packed, Heap | (1ULL << 50));
    CHECK(rig.Print("gResultBoth") == "<invalid>");
}

TEST_CASE("formatters: swift result of a wide payload and an existential", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t wide = rig.Address("gResultStrBad");
    rig.memory.Poke(wide + 16, 1, 1);
    CHECK(rig.Print("gResultStrBad") == "failure {ResBad 0x0}");
    const uint64_t small = rig.Address("gResultInt8Bad");
    rig.memory.Poke(small, 5, 1);
    CHECK(rig.Print("gResultInt8Bad") == "success {5}");
    const uint64_t any = rig.Address("gResultNodeErr");
    rig.memory.Poke(any + 8, 1, 1);
    CHECK(rig.Print("gResultNodeErr") == "failure");
}

TEST_CASE("formatters: swift large hashed collection shows the first entries",
          "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t set = Heap;
    const uint64_t keys = Heap + 0x10000;
    rig.memory.Poke(rig.Address("gSetInts"), set);
    rig.memory.Poke(set + 16, 100000);
    rig.memory.Poke(set + 32, 20);
    rig.memory.Poke(set + 48, keys);
    for (uint64_t word = 0; word < 1024; ++word)
    {
        rig.memory.Poke(set + 56 + word * 8, 0x5555555555555555ULL);
    }
    for (uint64_t index = 0; index < 4096; ++index)
    {
        rig.memory.Poke(keys + index * 8, index + 1);
    }
    CHECK(rig.Print("gSetInts") ==
          "count=100000 (64 shown, ... 99936 more) "
          "{1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, ...}");
    CHECK(rig.Print("gSetInts.__child_63") == "127");
    CHECK(rig.Print("gSetInts.__child_64").find("error") == 0);
    CHECK(rig.Expandable("gSetInts"));
}

TEST_CASE("formatters: swift pointer to a struct expands one nested level",
          "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t leaf = Heap + 32;
    rig.memory.Poke(rig.Address("gPtrNode"), Heap);
    rig.memory.Poke(Heap, 7);
    rig.memory.Poke(Heap + 8, leaf);
    rig.memory.Poke(leaf, 8);
    CHECK(rig.Print("gPtrNode") == "0x500000 {{tag = 7, leaf = some {0x500020}}}");
    CHECK(rig.Expandable("gPtrNode"));
    CHECK(rig.Print("gPtrNode.__child_0.leaf") == "some {0x500020}");
    CHECK(rig.Expandable("gPtrNode.__child_0.leaf"));
    CHECK(rig.Expandable("gPtrNode.__child_0.leaf.__child_0"));
    CHECK(rig.Print("gPtrNode.__child_0.leaf.__child_0->value") == "8");
    rig.memory.Poke(Heap + 8, 0);
    CHECK(rig.Print("gPtrNode.__child_0.leaf") == "nil");
}

TEST_CASE("formatters: swift generic arguments that are themselves generic", "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");

    const uint64_t array = Heap + 0x100;
    rig.memory.Poke(rig.Address("gPairArray"), array);
    rig.memory.Poke(array + 16, 2);
    rig.memory.Poke(array + 32, 1);
    rig.memory.Poke(array + 40, 2);
    CHECK(rig.Print("gPairArray") == "{item = count=2 {1, 2}}");
    CHECK(rig.Print("gPairArray.item.__child_1") == "2");

    const uint64_t points = Heap + 0x200;
    rig.memory.Poke(rig.Address("gPairArrayPoint"), points);
    rig.memory.Poke(points + 16, 1);
    rig.memory.Poke(points + 32, 3);
    CHECK(rig.Print("gPairArrayPoint") == "{item = count=1 {{x = 3, y = 0.0}}}");

    CHECK(rig.Print("gPairOptInt") == "{item = some {0}}");
    rig.memory.Poke(rig.Address("gPairOptInt") + 8, 1, 1);
    CHECK(rig.Print("gPairOptInt") == "{item = nil}");
    CHECK(rig.Print("gPairOptBox") == "{item = nil}");
    rig.memory.Poke(rig.Address("gPairOptBox"), Heap);
    CHECK(rig.Print("gPairOptBox") == "{item = some {Box 0x500000}}");

    CHECK(rig.Print("gPairDict") == "{item = count=0}");
    CHECK(rig.Print("gPairSet") == "{item = count=0}");
    CHECK(rig.Print("gArrayPoint") == "count=0");
    CHECK(rig.Print("gArrayBox") == "count=0");

    const uint64_t pairs = Heap + 0x300;
    rig.memory.Poke(rig.Address("gArrayPairInt"), pairs);
    rig.memory.Poke(pairs + 16, 2);
    rig.memory.Poke(pairs + 32, 7);
    rig.memory.Poke(pairs + 40, 8);
    CHECK(rig.Print("gArrayPairInt") == "count=2 {{item = 7}, {item = 8}}");

    CHECK(rig.Print("gOptHolder") == "nil");
    const uint64_t holder = Heap + 0x400;
    rig.memory.Poke(rig.Address("gOptHolder"), holder);
    rig.memory.Poke(holder + 16, 21);
    rig.memory.Poke(holder + 24, 2);
    CHECK(rig.Print("gOptHolder") == "some {Holder 0x500400}");

    rig.memory.Poke(rig.Address("gHolderArray"), holder);
    rig.memory.Poke(holder + 16, array);
    const std::string held = rig.Print("gHolderArray");
    INFO(held);
    CHECK(held.find("value = count=2 {1, 2}") != std::string::npos);
    CHECK(rig.Print("gHolderArray.value") == "count=2 {1, 2}");

    rig.memory.Poke(rig.Address("gHolderPoint"), holder);
    rig.memory.Poke(holder + 16, 1);
    rig.memory.Poke(holder + 24, 0);
    CHECK(rig.Print("gHolderPoint.value") == "{x = 1, y = 0.0}");
    const uint64_t other = Heap + 0x500;
    for (const char* name : {"gHolderPair", "gHolderDict", "gHolderOptHolder"})
        rig.memory.Poke(rig.Address(name), other);
    rig.memory.Poke(other + 16, 1);
    CHECK(rig.Print("gHolderPair.value") == "{item = 1}");
    rig.memory.Poke(other + 16, 0);
    CHECK(rig.Print("gHolderDict.value") == "count=0");
    CHECK(rig.Print("gHolderOptHolder.value") == "nil");
}

TEST_CASE("formatters: swift optional of an enum and nested optionals of references",
          "[formatters][swift]")
{
    Rig rig("swift_formatters_x86_64.fixture");
    const uint64_t mode = rig.Address("gOptMode");
    rig.memory.Poke(mode, 1, 1);
    CHECK(rig.Print("gOptMode") == "some {off}");
    rig.memory.Poke(mode, 2, 1);
    CHECK(rig.Print("gOptMode") == "nil");

    const uint64_t box = rig.Address("gNestedOptBox");
    rig.memory.Poke(box, 0);
    CHECK(rig.Print("gNestedOptBox") == "some {nil}");
    rig.memory.Poke(box, 1);
    CHECK(rig.Print("gNestedOptBox") == "nil");
    rig.memory.Poke(box, Heap);
    CHECK(rig.Print("gNestedOptBox") == "some {some {Box 0x500000}}");

    const uint64_t array = rig.Address("gOptArrayOpt");
    rig.memory.Poke(array, 1);
    CHECK(rig.Print("gOptArrayOpt") == "nil");
    rig.memory.Poke(array, 0);
    CHECK(rig.Print("gOptArrayOpt") == "some");
}

TEST_CASE("formatters: custom classes, pointers, references and members", "[formatters]")
{
    Rig rig;
    const uint64_t head = rig.Address("g_head");
    const uint64_t tail = rig.Address("g_tail");
    rig.memory.Poke(head, 1, 4);
    rig.memory.Poke(head + 8, tail);
    rig.memory.Poke(tail, 2, 4);
    rig.memory.Poke(rig.Address("g_node"), head);
    char expected[64];
    std::snprintf(expected, sizeof expected, "{value = 1, next = 0x%llx}",
                  static_cast<unsigned long long>(tail));
    CHECK(rig.Print("*g_node") == expected);
    CHECK(rig.Print("g_node->next->value") == "2");
    CHECK(rig.Print("*g_node->next") == "{value = 2, next = 0x0}");
    CHECK(rig.Expandable("g_node"));

    const uint64_t point = rig.Address("g_point");
    rig.memory.Poke(point, 3, 4);
    rig.memory.Poke(rig.Address("g_point_ref"), point);
    std::snprintf(expected, sizeof expected, "@0x%llx: {x = 3, y = 0}",
                  static_cast<unsigned long long>(point));
    CHECK(rig.Print("g_point_ref") == expected);
    CHECK(rig.Print("g_point_ref.x") == "3");
    rig.memory.Poke(rig.Address("g_point_ref"), 0);
    CHECK(rig.Print("g_point_ref") == "0x0");

    const uint64_t named = rig.Address("g_named");
    rig.memory.Poke(named, 0x636261, 3);
    rig.memory.Poke(named + 16, 3);
    rig.memory.Poke(named + 24, 15);
    CHECK(rig.Print("g_named.name") == "\"abc\"");
    CHECK(rig.Print("g_named").find("name = \"abc\", items = size=0, where = {x = 0, y = 0}") !=
          std::string::npos);

    CHECK(rig.Print("g_square") == "{<Shape> = {_vptr.Shape = 0x0, id = 0}, side = 0}");
    const std::string diamond = rig.Print("g_diamond");
    CHECK(diamond.find("<VLeft> = {<VBase> = {v = 0}") != std::string::npos);
    CHECK(diamond.find("top = 0}") != std::string::npos);

    CHECK(rig.Print("g_array") == "{0, 0, 0}");
    rig.memory.Poke(rig.Address("g_cstr"), Heap);
    rig.memory.Poke(Heap, 0x646c726f77ULL);
    CHECK(rig.Print("g_cstr") == "0x500000 \"world\"");
}

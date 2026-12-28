#include <catch2/catch_test_macros.hpp>

#include "user/debug/dwarf.h"
#include "user/debug/expression.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Debug;

constexpr uint64_t Base = 0x1000;
constexpr uint64_t FramePointer = 0x7000;

std::vector<uint8_t> ReadFixture(const std::string& name)
{
    std::ifstream file(std::string(FEATHEROS_DWARF_FIXTURES) + "/" + name, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), {});
}

uint32_t LineOf(const std::string& marker)
{
    std::ifstream file(std::string(FEATHEROS_DWARF_FIXTURES) + "/fixture.c");
    std::string text;
    uint32_t number = 0;
    while (std::getline(file, text))
    {
        ++number;
        if (text.find(marker) != std::string::npos)
        {
            return number;
        }
    }
    return 0;
}

class FakeContext : public EvalContext
{
public:
    bool ReadMemory(uint64_t address, void* buffer, size_t length) override
    {
        for (size_t index = 0; index < length; ++index)
        {
            auto found = bytes.find(address + index);
            uint8_t value = 0;
            if (found != bytes.end())
            {
                value = found->second;
            }
            else if (address + index < FramePointer - 0x1000 || address + index >= FramePointer + 0x1800)
            {
                return false;
            }
            static_cast<uint8_t*>(buffer)[index] = value;
        }
        return true;
    }
    bool ReadRegister(uint32_t number, uint64_t* value) override
    {
        if (number == 6 || number == 29 || number == 7 || number == 31)
        {
            *value = frame;
            return true;
        }
        return false;
    }
    bool NamedRegister(const std::string& name, uint64_t* value) override
    {
        *value = name == "pc" ? 0x1234 : 0;
        return name == "pc";
    }
    std::string Describe(uint64_t) const override
    {
        return "";
    }
    void Poke(uint64_t address, const void* data, size_t length)
    {
        for (size_t index = 0; index < length; ++index)
        {
            bytes[address + index] = static_cast<const uint8_t*>(data)[index];
        }
    }
    uint64_t frame = FramePointer;
    std::map<uint64_t, uint8_t> bytes;
};

struct Loaded
{
    DwarfInfo dwarf;
    FakeContext context;
    bool ok;

    explicit Loaded(const std::string& name)
    {
        ok = dwarf.Load(ReadFixture(name));
    }
    std::string Print(const std::string& expression, uint64_t pc, char format = 0)
    {
        const Scope scope{&dwarf, dwarf.FunctionAt(pc), pc, Base, &context};
        Value value;
        std::string error;
        if (!Evaluate(expression, scope, &value, &error))
        {
            return "error: " + error;
        }
        return FormatValue(scope, value, format, true);
    }
    uint64_t AddressOf(const std::string& name, uint64_t pc)
    {
        const Scope scope{&dwarf, dwarf.FunctionAt(pc), pc, Base, &context};
        Value value;
        std::string error;
        if (!Evaluate(name, scope, &value, &error) || !value.in_memory)
        {
            return 0;
        }
        return value.address;
    }
    uint64_t LineAddress(const std::string& marker)
    {
        LineLocation location;
        REQUIRE(dwarf.FindLine("fixture.c", LineOf(marker), &location));
        return location.address;
    }
};

const char* const Fixtures[] = {"fixture_clang_x86_64.fixture", "fixture_clang_aarch64.fixture",
                                "fixture_gcc_x86_64.fixture", "fixture_gcc_aarch64.fixture"};

} // namespace

TEST_CASE("DWARF reader finds functions, lines and files", "[dwarf]")
{
    for (const char* name : Fixtures)
    {
        INFO(name);
        Loaded loaded(name);
        REQUIRE(loaded.ok);
        REQUIRE(loaded.dwarf.Loaded());
        const Function* add = loaded.dwarf.FindFunction("add");
        const Function* compute = loaded.dwarf.FindFunction("compute");
        const Function* main = loaded.dwarf.FindFunction("main");
        REQUIRE(add != nullptr);
        REQUIRE(compute != nullptr);
        REQUIRE(main != nullptr);
        CHECK(add->low < add->high);
        CHECK(loaded.dwarf.FunctionAt(add->low + 1) == add);
        CHECK(loaded.dwarf.FunctionAt(compute->high - 1) == compute);
        CHECK(loaded.dwarf.FindFunction("nothing") == nullptr);

        LineLocation location;
        REQUIRE(loaded.dwarf.FindLine("fixture.c", LineOf("int sum = left + right;"), &location));
        CHECK(location.line == LineOf("int sum = left + right;"));
        CHECK(loaded.dwarf.FunctionAt(location.address) == add);
        CHECK(DwarfInfo::BaseName(loaded.dwarf.FilePath(location.file)) == "fixture.c");

        LineInfo info;
        REQUIRE(loaded.dwarf.LookupLine(location.address, &info));
        CHECK(info.line == location.line);
        CHECK(info.begin == location.address);
        CHECK(info.end > info.begin);
        REQUIRE(loaded.dwarf.LineRange(location.address, &info));
        CHECK(info.line == location.line);

        CHECK_FALSE(loaded.dwarf.FindLine("fixture.c", 9999, &location));
        CHECK_FALSE(loaded.dwarf.FindLine("other.c", LineOf("int sum"), &location));
        CHECK_FALSE(loaded.dwarf.LookupLine(0x10, &info));
    }
}

TEST_CASE("DWARF breakpoint on a function's first line skips the prologue", "[dwarf]")
{
    for (const char* name : Fixtures)
    {
        INFO(name);
        Loaded loaded(name);
        REQUIRE(loaded.ok);
        LineLocation location;
        REQUIRE(loaded.dwarf.FindLine("fixture.c", LineOf("int add(int left"), &location));
        const Function* add = loaded.dwarf.FindFunction("add");
        CHECK(location.address > add->low);
        CHECK(location.line > LineOf("int add(int left"));
    }
}

TEST_CASE("DWARF reader lists parameters and the locals of the enclosing blocks", "[dwarf]")
{
    for (const char* name : Fixtures)
    {
        INFO(name);
        Loaded loaded(name);
        REQUIRE(loaded.ok);
        const Function* add = loaded.dwarf.FindFunction("add");
        const uint64_t inside = loaded.LineAddress("counter += scoped;");
        std::string names;
        for (const Variable& variable : loaded.dwarf.Variables(*add, inside))
        {
            names += variable.name + (variable.parameter ? "*" : "") + " ";
        }
        CHECK(names == "left* right* scoped sum ");
        names.clear();
        for (const Variable& variable : loaded.dwarf.Variables(*add, add->low))
        {
            names += variable.name + " ";
        }
        CHECK(names == "left right sum ");
        REQUIRE(loaded.dwarf.FindGlobal("counter") != nullptr);
        REQUIRE(loaded.dwarf.FindGlobal("values") != nullptr);
        CHECK(loaded.dwarf.FindGlobal("nothing") == nullptr);
    }
}

TEST_CASE("DWARF types describe structs, arrays, pointers and enums", "[dwarf]")
{
    for (const char* name : Fixtures)
    {
        INFO(name);
        Loaded loaded(name);
        REQUIRE(loaded.ok);
        const Function* compute = loaded.dwarf.FindFunction("compute");
        const std::vector<Variable> variables = loaded.dwarf.Variables(*compute, compute->low);
        REQUIRE(variables.size() >= 2);
        CHECK(variables[0].name == "shape");
        CHECK(TypeName(loaded.dwarf, variables[0].type) == "struct shape *");
        CHECK(TypeName(loaded.dwarf, variables[1].type) == "enum color");
        const TypeInfo* pointer = loaded.dwarf.Type(variables[0].type);
        REQUIRE(pointer != nullptr);
        const TypeInfo* shape = loaded.dwarf.Strip(pointer->target);
        REQUIRE(shape != nullptr);
        CHECK(shape->size == 40);
        REQUIRE(shape->members.size() == 6);
        CHECK(shape->members[1].name == "origin");
        CHECK(shape->members[1].offset == 8);
        CHECK(shape->members[5].offset == 36);
        CHECK(TypeName(loaded.dwarf, loaded.dwarf.FindGlobal("values")->type) == "int [4]");
        CHECK(TypeName(loaded.dwarf, loaded.dwarf.FindGlobal("greeting")->type) == "const char *");
        CHECK(loaded.dwarf.SizeOf(loaded.dwarf.FindGlobal("values")->type) == 16);
    }
}

TEST_CASE("DWARF call frame rules follow the prologue", "[dwarf]")
{
    for (const char* name : Fixtures)
    {
        INFO(name);
        Loaded loaded(name);
        REQUIRE(loaded.ok);
        const bool arm = std::string(name).find("aarch64") != std::string::npos;
        const Function* add = loaded.dwarf.FindFunction("add");
        uint32_t reg = 0;
        int64_t offset = 0;
        REQUIRE(loaded.dwarf.FrameRule(add->low, &reg, &offset));
        CHECK(reg == (arm ? 31U : 7U));
        CHECK(offset == (arm ? 0 : 8));
        REQUIRE(loaded.dwarf.FrameRule(loaded.LineAddress("int sum = left + right;"), &reg, &offset));
        CHECK((reg == 6U || reg == 29U || (arm && reg == 31U)));
        CHECK(offset > 0);
        CHECK_FALSE(loaded.dwarf.FrameRule(0x10, &reg, &offset));
    }
}

TEST_CASE("print evaluates globals, arithmetic and arrays", "[dwarf]")
{
    for (const char* name : Fixtures)
    {
        INFO(name);
        Loaded loaded(name);
        REQUIRE(loaded.ok);
        const Function* main = loaded.dwarf.FindFunction("main");
        const uint64_t pc = main->low;
        auto global_address = [&](const std::string& variable)
        {
            const Variable* global = loaded.dwarf.FindGlobal(variable);
            uint64_t address = 0;
            std::memcpy(&address, global->location.data() + 1, 8);
            return address + Base;
        };
        const int32_t seven = 7;
        const int32_t values[4] = {10, 20, 30, 40};
        loaded.context.Poke(global_address("counter"), &seven, 4);
        loaded.context.Poke(global_address("values"), values, 16);
        const uint64_t text = 0x500000;
        loaded.context.Poke(text, "hello", 6);
        loaded.context.Poke(global_address("greeting"), &text, 8);

        CHECK(loaded.Print("counter", pc) == "7");
        CHECK(loaded.Print("values", pc) == "{10, 20, 30, 40}");
        CHECK(loaded.Print("values[2]", pc) == "30");
        CHECK(loaded.Print("values[1] + values[2] * 2", pc) == "80");
        CHECK(loaded.Print("(values[3] - 10) / 3", pc) == "10");
        CHECK(loaded.Print("counter == 7", pc) == "1");
        CHECK(loaded.Print("-counter", pc) == "-7");
        CHECK(loaded.Print("!counter", pc) == "0");
        CHECK(loaded.Print("0x10 + 1", pc) == "17");
        CHECK(loaded.Print("counter", pc, 'x') == "0x7");
        CHECK(loaded.Print("greeting", pc) == "0x500000 \"hello\"");
        CHECK(loaded.Print("*greeting", pc) == "104 'h'");
        CHECK(loaded.Print("greeting[1]", pc) == "101 'e'");
        CHECK(loaded.Print("&counter", pc).find("(int *) 0x") == 0);
        CHECK(loaded.Print("*&counter", pc) == "7");
        CHECK(loaded.Print("*values", pc) == "10");
        CHECK(loaded.Print("*(values + 3)", pc) == "40");
        CHECK(loaded.Print("$pc", pc) == "4660");
        CHECK(loaded.Print("1 / 0", pc) == "error: Division by zero");
        CHECK(loaded.Print("nothing", pc) == "error: No symbol \"nothing\" in current context.");
        CHECK(loaded.Print("counter +", pc).find("error:") == 0);
        CHECK(loaded.Print("*counter", pc) == "error: Attempt to take contents of a non-pointer value.");
        CHECK(loaded.Print("", pc).find("error:") == 0);
    }
}

TEST_CASE("print reads locals and parameters through the frame base", "[dwarf]")
{
    for (const char* name : Fixtures)
    {
        INFO(name);
        Loaded loaded(name);
        REQUIRE(loaded.ok);
        const uint64_t add_pc = loaded.LineAddress("counter += scoped;");
        const uint64_t left = loaded.AddressOf("left", add_pc);
        const uint64_t sum = loaded.AddressOf("sum", add_pc);
        REQUIRE(left != 0);
        REQUIRE(sum != 0);
        CHECK(left >= FramePointer - 256);
        CHECK(left < FramePointer + 256);
        const int32_t three = 3;
        const int32_t nine = 9;
        loaded.context.Poke(left, &three, 4);
        loaded.context.Poke(sum, &nine, 4);
        CHECK(loaded.Print("left", add_pc) == "3");
        CHECK(loaded.Print("sum * left", add_pc) == "27");

        const uint64_t main_pc = loaded.LineAddress("int result = compute");
        const uint64_t shape = loaded.AddressOf("shape", main_pc);
        REQUIRE(shape != 0);
        uint8_t image[40] = {'b', 'o', 'x'};
        const int32_t origin[2] = {1, 2};
        const double scale = 1.5;
        const uint32_t flags = 3;
        std::memcpy(image + 8, origin, 8);
        std::memcpy(image + 16, &scale, 8);
        std::memcpy(image + 32, &flags, 4);
        image[36] = 1;
        loaded.context.Poke(shape, image, sizeof(image));
        CHECK(loaded.Print("shape", main_pc) ==
              "{name = \"box\", origin = {x = 1, y = 2}, scale = 1.5, next = 0x0, flags = 3, "
              "visible = true}");
        CHECK(loaded.Print("shape.origin.y", main_pc) == "2");
        CHECK(loaded.Print("shape.name[1]", main_pc) == "111 'o'");
        CHECK(loaded.Print("shape.scale * 2", main_pc) == "3");
        CHECK(loaded.Print("&shape.origin", main_pc).find("(struct point *) 0x") == 0);
        CHECK(loaded.Print("shape.missing", main_pc) == "error: There is no member named missing.");

        loaded.context.frame = FramePointer + 0x800;
        const uint64_t compute_pc = loaded.LineAddress("shape->origin.x = total;");
        const uint64_t parameter = loaded.AddressOf("shape", compute_pc);
        const uint64_t color = loaded.AddressOf("color", compute_pc);
        REQUIRE(parameter != 0);
        loaded.context.Poke(parameter, &shape, 8);
        const int32_t green = 5;
        loaded.context.Poke(color, &green, 4);
        CHECK(loaded.Print("shape->origin.x", compute_pc) == "1");
        CHECK(loaded.Print("*shape", compute_pc).find("{name = \"box\"") == 0);
        CHECK(loaded.Print("color", compute_pc) == "Green");
        CHECK(loaded.Print("color == 5", compute_pc) == "1");
        CHECK(loaded.Print("shape", compute_pc).find("(struct shape *) 0x") == 0);
    }
}

TEST_CASE("our std::string decodes from a local and a heap object", "[dwarf]")
{
    FakeContext context;
    auto object = [](const char* local, uint64_t heap, uint64_t size, uint64_t capacity)
    {
        std::vector<uint8_t> bytes(32, 0);
        if (local != nullptr)
        {
            std::memcpy(bytes.data(), local, std::strlen(local));
        }
        std::memcpy(bytes.data(), &heap, heap != 0 ? 8 : 0);
        std::memcpy(bytes.data() + 16, &size, 8);
        std::memcpy(bytes.data() + 24, &capacity, 8);
        return bytes;
    };
    std::string text;
    bool truncated = false;

    auto local = object("hello", 0, 5, 15);
    REQUIRE(DecodeFeatherString(context, local.data(), local.size(), &text, &truncated));
    CHECK(text == "hello");
    CHECK_FALSE(truncated);

    const std::string long_text(300, 'x');
    context.Poke(0x500000, long_text.data(), long_text.size());
    auto heap = object(nullptr, 0x500000, 300, 300);
    REQUIRE(DecodeFeatherString(context, heap.data(), heap.size(), &text, &truncated));
    CHECK(text == std::string(200, 'x'));
    CHECK(truncated);

    auto bad = object(nullptr, 0x9000000, 8, 8);
    CHECK_FALSE(DecodeFeatherString(context, bad.data(), bad.size(), &text, &truncated));
    CHECK_FALSE(DecodeFeatherString(context, bad.data(), 16, &text, &truncated));
}

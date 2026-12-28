#include <catch2/catch_test_macros.hpp>

#include "user/debug/debugger.h"
#include "user/debug/elf_symbols.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Debug;
namespace User = FeatherOS::User;

constexpr uint64_t Base = 0x10000;

template <typename T> void Put(std::vector<uint8_t>* out, size_t offset, T value)
{
    std::memcpy(out->data() + offset, &value, sizeof(T));
}

std::vector<uint8_t> MakeElf(const std::vector<std::pair<std::string, uint64_t>>& functions)
{
    std::string strings(1, '\0');
    std::vector<uint8_t> symtab(24);
    for (const auto& [name, address] : functions)
    {
        std::vector<uint8_t> entry(24);
        Put<uint32_t>(&entry, 0, static_cast<uint32_t>(strings.size()));
        entry[4] = 0x12; // GLOBAL FUNC
        Put<uint16_t>(&entry, 6, 1);
        Put<uint64_t>(&entry, 8, address);
        Put<uint64_t>(&entry, 16, 0x20);
        symtab.insert(symtab.end(), entry.begin(), entry.end());
        strings += name;
        strings.push_back('\0');
    }
    std::vector<uint8_t> image(64);
    image[0] = 0x7F;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 2;
    image[5] = 1;
    const size_t symtab_offset = image.size();
    image.insert(image.end(), symtab.begin(), symtab.end());
    const size_t strtab_offset = image.size();
    image.insert(image.end(), strings.begin(), strings.end());
    while (image.size() % 8 != 0)
    {
        image.push_back(0);
    }
    const size_t sections = image.size();
    image.resize(sections + 3 * 64);
    Put<uint64_t>(&image, 40, sections);
    Put<uint16_t>(&image, 58, 64);
    Put<uint16_t>(&image, 60, 3);
    const size_t symtab_header = sections + 64;
    Put<uint32_t>(&image, symtab_header + 4, 2);
    Put<uint64_t>(&image, symtab_header + 24, symtab_offset);
    Put<uint64_t>(&image, symtab_header + 32, symtab.size());
    Put<uint32_t>(&image, symtab_header + 40, 2);
    Put<uint64_t>(&image, symtab_header + 56, 24);
    const size_t strtab_header = sections + 128;
    Put<uint32_t>(&image, strtab_header + 4, 3);
    Put<uint64_t>(&image, strtab_header + 24, strtab_offset);
    Put<uint64_t>(&image, strtab_header + 32, strings.size());
    return image;
}

// Runs a scripted list of program counters: each Continue stops at the next one whose byte holds
// a breakpoint, each Step moves to the next one.
class FakeTracee : public Tracee
{
public:
    explicit FakeTracee(const ArchInfo& arch) : arch_(arch) {}

    bool Start(const std::string&) override
    {
        started = true;
        return true;
    }
    uint64_t ImageBase() override { return Base; }
    bool GetRegisters(User::TraceRegisters* registers) override
    {
        *registers = {};
        registers->values[arch_.pc] = Pc();
        registers->values[arch_.sp] = 0x7000;
        registers->values[arch_.fp] = 0x7100;
        if (arch_.link != NoRegister)
        {
            registers->values[arch_.link] = link_value;
        }
        return true;
    }
    bool SetRegisters(const User::TraceRegisters&) override { return true; }
    bool ReadMemory(uint64_t address, void* buffer, size_t length) override
    {
        auto* out = static_cast<uint8_t*>(buffer);
        for (size_t i = 0; i < length; ++i)
        {
            const auto found = memory.find(address + i);
            out[i] = found == memory.end() ? 0x90 : found->second;
        }
        return true;
    }
    bool WriteMemory(uint64_t address, const void* buffer, size_t length, bool force) override
    {
        if (!force)
        {
            return false;
        }
        for (size_t i = 0; i < length; ++i)
        {
            memory[address + i] = static_cast<const uint8_t*>(buffer)[i];
        }
        writes++;
        return true;
    }
    bool Continue() override
    {
        continued++;
        for (index++; index < script.size(); index++)
        {
            if (memory.count(script[index]) != 0 && memory[script[index]] == arch_.breakpoint[0])
            {
                pending = {StopKind::Trap, User::SignalTrap};
                return true;
            }
        }
        pending = {StopKind::Exited, 5};
        return true;
    }
    bool Step() override
    {
        stepped++;
        index++;
        pending = index < script.size() ? StopEvent{StopKind::Trap, User::SignalTrap}
                                        : StopEvent{StopKind::Exited, 5};
        return true;
    }
    StopEvent Wait() override { return pending; }
    void Kill() override {}
    bool Attach(uint64_t process) override
    {
        attached = process;
        return process == 7;
    }
    void Detach() override { detached++; }
    bool Threads(std::vector<uint32_t>* out) override
    {
        *out = {1, 2};
        return true;
    }
    bool SelectThread(uint32_t thread) override
    {
        if (thread != 1 && thread != 2)
        {
            return false;
        }
        selected = thread;
        return true;
    }
    uint32_t SelectedThread() override { return selected; }

    uint64_t Pc() const { return index < script.size() ? script[index] : 0; }

    std::vector<uint64_t> script;
    std::map<uint64_t, uint8_t> memory;
    size_t index = 0;
    uint64_t link_value = 0;
    bool started = false;
    int writes = 0;
    int continued = 0;
    int stepped = 0;
    uint64_t attached = 0;
    int detached = 0;
    uint32_t selected = 1;
    StopEvent pending = {StopKind::Trap, 0};

private:
    const ArchInfo& arch_;
};

std::string All(const std::vector<std::string>& lines)
{
    std::string text;
    for (const auto& line : lines)
    {
        text += line + "\n";
    }
    return text;
}

} // namespace

TEST_CASE("debugger: the symbol table reads function symbols from a .symtab", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}, {"beta", 0x200}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    CHECK(table.Count() == 2);
    REQUIRE(table.Find("beta") != nullptr);
    CHECK(table.Find("beta")->address == 0x200);
    CHECK(table.Find("gamma") == nullptr);
    REQUIRE(table.Lookup(0x110) != nullptr);
    CHECK(table.Lookup(0x110)->name == "alpha");
}

TEST_CASE("debugger: the symbol table caps its size and cuts long names", "[debugger]")
{
    std::vector<std::pair<std::string, uint64_t>> functions;
    const size_t total = SymbolTable::MaximumSymbols + 25;
    for (size_t index = 0; index < total; ++index)
    {
        functions.push_back({std::string(200, 'x'), 0x100 + index * 0x10});
    }
    const auto image = MakeElf(functions);
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    CHECK(table.Count() == SymbolTable::MaximumSymbols);
    CHECK(table.Dropped() == 25);
    REQUIRE(table.Lookup(0x108) != nullptr);
    CHECK(table.Lookup(0x108)->name.size() == SymbolTable::MaximumNameLength);

    const auto small = MakeElf({{"alpha", 0x100}});
    REQUIRE(table.Load(small.data(), small.size()));
    CHECK(table.Dropped() == 0);
}

TEST_CASE("debugger: a file that is not ELF64 does not load", "[debugger]")
{
    SymbolTable table;
    const uint8_t junk[16] = {1, 2, 3};
    CHECK_FALSE(table.Load(junk, sizeof(junk)));
    auto image = MakeElf({{"alpha", 0x100}});
    CHECK_FALSE(table.Load(image.data(), 40));
}

TEST_CASE("debugger: a breakpoint stops the program, then continue runs to the exit", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}, {"beta", 0x200}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    for (const ArchInfo* arch : {&ArchX86_64(), &ArchAArch64()})
    {
        FakeTracee tracee(*arch);
        tracee.script = {Base + 0x50, Base + 0x100, Base + 0x104, Base + 0x200};
        tracee.index = 0;
        std::vector<std::string> lines;
        Debugger debugger(tracee, *arch, table, [&](const std::string& s) { lines.push_back(s); });
        debugger.SetCommandLine("prog");
        REQUIRE(debugger.Execute("break alpha"));
        REQUIRE(debugger.Execute("run"));
        CHECK(All(lines).find("Breakpoint 1, 0x10100 <alpha>") != std::string::npos);
        REQUIRE(debugger.Breakpoints().size() == 1);
        CHECK(debugger.Breakpoints()[0].hits == 1);

        uint8_t seen = 0;
        REQUIRE(debugger.ReadMemory(Base + 0x100, &seen, 1));
        CHECK(seen == 0x90);
        CHECK(tracee.memory[Base + 0x100] == arch->breakpoint[0]);

        lines.clear();
        REQUIRE(debugger.Execute("continue"));
        CHECK(All(lines).find("Program exited with status 5.") != std::string::npos);
        CHECK_FALSE(debugger.Running());
    }
}

TEST_CASE("debugger: continuing from a breakpoint steps over it first", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    FakeTracee tracee(ArchX86_64());
    tracee.script = {Base + 0x50, Base + 0x100, Base + 0x104, Base + 0x100};
    tracee.index = 0;
    std::vector<std::string> lines;
    Debugger debugger(tracee, ArchX86_64(), table, [&](const std::string& s) { lines.push_back(s); });
    debugger.Execute("break alpha");
    debugger.Execute("run");
    REQUIRE(debugger.Breakpoints()[0].hits == 1);
    tracee.stepped = 0;
    debugger.Execute("continue");
    CHECK(tracee.stepped == 1);
    CHECK(debugger.Breakpoints()[0].hits == 2);
}

TEST_CASE("debugger: delete removes the breakpoint instruction", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}, {"beta", 0x200}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    FakeTracee tracee(ArchX86_64());
    tracee.script = {Base + 0x50, Base + 0x100, Base + 0x200};
    tracee.index = 0;
    std::vector<std::string> lines;
    Debugger debugger(tracee, ArchX86_64(), table, [&](const std::string& s) { lines.push_back(s); });
    debugger.Execute("break alpha");
    debugger.Execute("break beta");
    debugger.Execute("run");
    REQUIRE(tracee.memory[Base + 0x100] == 0xCC);
    debugger.Execute("delete 1");
    CHECK(tracee.memory[Base + 0x100] != 0xCC);
    CHECK(debugger.Breakpoints().size() == 1);
    lines.clear();
    debugger.Execute("delete 9");
    CHECK_FALSE(lines.empty());
}

TEST_CASE("debugger: unknown symbols and commands are reported", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    FakeTracee tracee(ArchX86_64());
    std::vector<std::string> lines;
    Debugger debugger(tracee, ArchX86_64(), table, [&](const std::string& s) { lines.push_back(s); });
    debugger.Execute("break nothing");
    CHECK(All(lines).find("No symbol \"nothing\"") != std::string::npos);
    CHECK(debugger.Breakpoints().empty());
    CHECK_FALSE(debugger.Execute("quit"));
}

TEST_CASE("debugger: single step reports the new program counter", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    FakeTracee tracee(ArchAArch64());
    tracee.script = {Base + 0x50, Base + 0x100, Base + 0x104};
    tracee.index = 0;
    std::vector<std::string> lines;
    Debugger debugger(tracee, ArchAArch64(), table, [&](const std::string& s) { lines.push_back(s); });
    debugger.Execute("break alpha");
    debugger.Execute("run");
    lines.clear();
    debugger.Execute("step");
    CHECK(All(lines).find("Stopped at 0x10104 <alpha+4>") != std::string::npos);
}

TEST_CASE("debugger: an AArch64 leaf function's caller comes from x30", "[debugger]")
{
    const auto image = MakeElf({{"leaf", 0x100}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    FakeTracee tracee(ArchAArch64());
    tracee.script = {Base + 0x50, Base + 0x104};
    tracee.link_value = Base + 0x50;
    const uint32_t sub_sp[2] = {0xD10043FF, 0xB9000FE0};
    for (size_t i = 0; i < sizeof(sub_sp); ++i)
    {
        tracee.memory[Base + 0x100 + i] = reinterpret_cast<const uint8_t*>(sub_sp)[i];
    }
    Debugger debugger(tracee, ArchAArch64(), table, [](const std::string&) {});
    debugger.Execute("break 0x10104");
    debugger.Execute("run");
    const std::vector<uint64_t> frames = debugger.Backtrace();
    REQUIRE(frames.size() >= 2);
    CHECK(frames[0] == Base + 0x104);
    CHECK(frames[1] == Base + 0x50);
}

namespace
{

std::string ReadWhole(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
}

uint32_t FixtureLine(const std::string& marker)
{
    std::istringstream stream(ReadWhole(std::string(FEATHEROS_DWARF_FIXTURES) + "/fixture.c"));
    std::string text;
    uint32_t number = 0;
    while (std::getline(stream, text))
    {
        ++number;
        if (text.find(marker) != std::string::npos)
        {
            return number;
        }
    }
    return 0;
}

} // namespace

TEST_CASE("debugger: break file:line, list, info line and print use the DWARF", "[debugger]")
{
    const std::string name = std::string(FEATHEROS_DWARF_FIXTURES) + "/fixture_gcc_x86_64.fixture";
    const std::string bytes = ReadWhole(name);
    std::vector<uint8_t> image(bytes.begin(), bytes.end());
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    DwarfInfo dwarf;
    REQUIRE(dwarf.Load(std::move(image)));
    const uint32_t line = FixtureLine("int sum = left + right;");
    LineLocation location;
    REQUIRE(dwarf.FindLine("fixture.c", line, &location));

    FakeTracee tracee(ArchX86_64());
    tracee.script = {Base + location.address - 4, Base + location.address};
    std::vector<std::string> lines;
    Debugger debugger(tracee, ArchX86_64(), table, [&](const std::string& s) { lines.push_back(s); });
    debugger.SetDebugInfo(&dwarf);
    debugger.SetSourceReader(
        [](const std::string& path, std::string* text)
        {
            if (path != "fixture.c")
            {
                return false;
            }
            *text = ReadWhole(std::string(FEATHEROS_DWARF_FIXTURES) + "/fixture.c");
            return true;
        });
    debugger.SetCommandLine("prog");

    REQUIRE(debugger.Execute("break fixture.c:9999"));
    CHECK(All(lines).find("No line 9999 in file \"fixture.c\".") != std::string::npos);
    lines.clear();
    REQUIRE(debugger.Execute("break fixture.c:" + std::to_string(line)));
    CHECK(All(lines).find("Breakpoint 1 at") != std::string::npos);
    CHECK(All(lines).find("at fixture.c:" + std::to_string(line)) != std::string::npos);
    lines.clear();
    REQUIRE(debugger.Execute("run"));
    const std::string stop = All(lines);
    CHECK(stop.find("Breakpoint 1, ") != std::string::npos);
    CHECK(stop.find("<add+") != std::string::npos);
    CHECK(stop.find("\n" + std::to_string(line) + "\t    int sum = left + right;") !=
          std::string::npos);

    lines.clear();
    REQUIRE(debugger.Execute("list"));
    CHECK(All(lines).find(std::to_string(line - 5) + "\t") == 0);
    CHECK(All(lines).find("int sum = left + right;") != std::string::npos);
    lines.clear();
    REQUIRE(debugger.Execute("list"));
    CHECK(All(lines).find(std::to_string(line + 5) + "\t") == 0);
    lines.clear();
    REQUIRE(debugger.Execute("info line"));
    CHECK(All(lines).find("Line " + std::to_string(line) + " of \"fixture.c\" starts at address") ==
          0);
    lines.clear();
    REQUIRE(debugger.Execute("print 6 * 7"));
    REQUIRE(debugger.Execute("print/x 255"));
    CHECK(All(lines) == "$1 = 42\n\n$2 = 0xff\n\n");
    lines.clear();
    REQUIRE(debugger.Execute("info args"));
    CHECK(All(lines).find("left = ") == 0);
    lines.clear();
    REQUIRE(debugger.Execute("bt"));
    CHECK(All(lines).find("#0  0x") == 0);
    CHECK(All(lines).find("at fixture.c:" + std::to_string(line)) != std::string::npos);
}

TEST_CASE("debugger: a command script runs line by line and stops at quit", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}, {"beta", 0x200}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    FakeTracee tracee(ArchX86_64());
    tracee.script = {Base + 0x50, Base + 0x100, Base + 0x104, Base + 0x200};
    tracee.index = 0;
    std::vector<std::string> lines;
    Debugger debugger(tracee, ArchX86_64(), table, [&](const std::string& s) { lines.push_back(s); });
    debugger.SetCommandLine("prog");
    REQUIRE(debugger.ExecuteScript("# stop in alpha\n\nbreak alpha\nrun\n"));
    const std::string text = All(lines);
    CHECK(text.find("(fdb) break alpha\n") != std::string::npos);
    CHECK(text.find("# stop") == std::string::npos);
    CHECK(text.find("Breakpoint 1, 0x10100 <alpha>") != std::string::npos);
    CHECK(debugger.Running());
    CHECK_FALSE(debugger.ExecuteScript("quit\nbreak beta\n"));
    CHECK(All(lines).find("break beta") == std::string::npos);
}

namespace
{

// Steps in `compute` of the clang fixture: line 43 calls add; its rows run 0x400153-0x400169.
struct StepFixture
{
    StepFixture(std::vector<uint64_t> pcs) : tracee(ArchX86_64())
    {
        const std::string bytes =
            ReadWhole(std::string(FEATHEROS_DWARF_FIXTURES) + "/fixture_clang_x86_64.fixture");
        std::vector<uint8_t> image(bytes.begin(), bytes.end());
        REQUIRE(table.Load(image.data(), image.size()));
        REQUIRE(dwarf.Load(std::move(image)));
        for (uint64_t& pc : pcs)
        {
            pc += Base;
        }
        // Continue skips the first entry: the program's start.
        pcs.insert(pcs.begin(), Base + 0x400130);
        tracee.script = std::move(pcs);
        const uint64_t ret = Base + 0x400166;
        for (size_t i = 0; i < 8; ++i)
        {
            tracee.memory[0x7000 + i] = static_cast<uint8_t>(ret >> (8 * i));
        }
        debugger = std::make_unique<Debugger>(tracee, ArchX86_64(), table,
                                              [&](const std::string& s) { lines.push_back(s); });
        debugger->SetDebugInfo(&dwarf);
        debugger->SetCommandLine("prog");
        REQUIRE(debugger->Execute("break fixture.c:43"));
        REQUIRE(debugger->Execute("run"));
        lines.clear();
        tracee.continued = 0;
    }

    SymbolTable table;
    DwarfInfo dwarf;
    FakeTracee tracee;
    std::vector<std::string> lines;
    std::unique_ptr<Debugger> debugger;
};

} // namespace

TEST_CASE("debugger: step over runs a call to its return address and stops on the next line",
          "[debugger]")
{
    StepFixture fixture({0x400153, 0x400156, 0x400161, 0x4000f0, 0x400166, 0x400169});
    fixture.debugger->StepOver();
    const std::string text = All(fixture.lines);
    CHECK(text.find("fixture.c:41") != std::string::npos);
    CHECK(fixture.debugger->Stop().reason == StopReason::Step);
    CHECK(fixture.debugger->Running());
    CHECK(fixture.tracee.Pc() == Base + 0x400169);
    // One Continue, to the temporary breakpoint at the return address; none past the line.
    CHECK(fixture.tracee.continued == 1);
}

TEST_CASE("debugger: step into enters a call that has line information", "[debugger]")
{
    StepFixture fixture({0x400153, 0x400156, 0x400161, 0x4000f0, 0x4000fa});
    fixture.debugger->StepInto();
    CHECK(All(fixture.lines).find("fixture.c:30") != std::string::npos);
    CHECK(fixture.tracee.Pc() == Base + 0x4000fa);
    CHECK(fixture.tracee.continued == 0);
}

TEST_CASE("debugger: step over does not run on when the program ends mid-line", "[debugger]")
{
    StepFixture fixture({0x400153, 0x400156});
    fixture.debugger->StepOver();
    CHECK(fixture.debugger->Stop().reason == StopReason::Exited);
    CHECK_FALSE(fixture.debugger->Running());
}

TEST_CASE("debugger: attach, threads and detach", "[debugger]")
{
    const auto image = MakeElf({{"alpha", 0x100}});
    SymbolTable table;
    REQUIRE(table.Load(image.data(), image.size()));
    FakeTracee tracee(ArchX86_64());
    tracee.script = {Base + 0x50, Base + 0x100};
    std::vector<std::string> lines;
    Debugger debugger(tracee, ArchX86_64(), table, [&](const std::string& s) { lines.push_back(s); });
    REQUIRE(debugger.Execute("break alpha"));
    REQUIRE(debugger.Execute("attach 9"));
    CHECK(All(lines).find("Cannot attach to process 9.") != std::string::npos);
    CHECK_FALSE(debugger.Running());

    lines.clear();
    REQUIRE(debugger.Execute("attach 7"));
    CHECK(debugger.Running());
    CHECK(All(lines).find("Attached to process 7") != std::string::npos);
    CHECK(tracee.memory[Base + 0x100] == ArchX86_64().breakpoint[0]);

    lines.clear();
    REQUIRE(debugger.Execute("info threads"));
    CHECK(All(lines).find("* 1") != std::string::npos);
    CHECK(All(lines).find("  2") != std::string::npos);
    lines.clear();
    REQUIRE(debugger.Execute("thread 2"));
    CHECK(tracee.selected == 2);
    CHECK(All(lines).find("Switched to thread 2.") != std::string::npos);
    lines.clear();
    REQUIRE(debugger.Execute("thread 5"));
    CHECK(tracee.selected == 2);
    CHECK(All(lines).find("No thread 5.") != std::string::npos);

    REQUIRE(debugger.Execute("detach"));
    CHECK(tracee.detached == 1);
    CHECK_FALSE(debugger.Running());
    CHECK(tracee.memory[Base + 0x100] == 0x90);
    CHECK(debugger.Breakpoints().size() == 1);
}

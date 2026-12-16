#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <sstream>
#include <string>

namespace
{

std::string ProcessSource()
{
    std::ifstream file(FEATHEROS_PROCESS_SOURCE);
    REQUIRE(file.good());
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

// process.cpp is not built on the host, so the charge and uncharge sites are read from the text.
// clang-format may wrap a call anywhere, so the text is compared without its whitespace.
std::string Squash(const std::string& text)
{
    std::string squashed;
    for (const char character : text)
    {
        if (character != ' ' && character != '\n' && character != '\t')
        {
            squashed += character;
        }
    }
    return squashed;
}

std::string Body(const std::string& source, const std::string& start)
{
    const size_t begin = source.find(start);
    REQUIRE(begin != std::string::npos);
    const size_t end = source.find("\n}\n", begin);
    REQUIRE(end != std::string::npos);
    return Squash(source.substr(begin, end - begin));
}

size_t Find(const std::string& text, const std::string& needle)
{
    return text.find(Squash(needle));
}

size_t Count(const std::string& text, const std::string& raw_needle)
{
    const std::string needle = Squash(raw_needle);
    size_t count = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
    {
        ++count;
    }
    return count;
}

} // namespace

TEST_CASE("accounts S5-2 T5: RemoveProcess gives the record's charges back, after the unlink",
          "[accounts][process]")
{
    const std::string source = ProcessSource();
    const std::string remove = Body(source, "\nvoid RemoveProcess(ProcessRecord* process)");
    const size_t unlink = Find(remove, "process->unlinked = true");
    const size_t give_back = Find(remove, "GiveBackProcess(process)");
    REQUIRE(unlink != std::string::npos);
    REQUIRE(give_back != std::string::npos);
    CHECK(unlink < give_back);
    CHECK(Count(remove, "GiveBackProcess(process)") == 1);
    CHECK(give_back < Find(remove, "Memory::Deallocate(process)"));

    const std::string give = Body(source, "\nvoid GiveBackProcess(ProcessRecord* process)");
    CHECK(Count(give, "Accounts::Uncharge(payer, Accounts::Resource::UserPages, pages)") == 1);
    CHECK(Count(give, "Accounts::Uncharge(payer, Accounts::Resource::KernelBytes, sizeof(ProcessRecord))") ==
          1);
    CHECK(Count(give, "Accounts::Uncharge(payer, Accounts::Resource::Processes, 1)") == 1);
    CHECK(Find(give, "mapped_page_count") != std::string::npos);
    CHECK(Find(give, "table_pages") != std::string::npos);
}

TEST_CASE("accounts S5-2 T5: once Spawn has charged, the record only leaves through RemoveProcess",
          "[accounts][process]")
{
    const std::string source = ProcessSource();
    const std::string spawn = Body(source, "\nSpawnStatus Spawn(const char* command_line");
    // The loop only repeats when nothing was linked, so nothing is charged after its end.
    REQUIRE(Find(spawn, "process->program.payer = payer") != std::string::npos);
    const size_t charged = Find(spawn, "// The environment of the caller is kept until the loop ends");
    REQUIRE(charged != std::string::npos);
    const std::string after = spawn.substr(charged);
    CHECK(Find(after, "Memory::Deallocate(process)") == std::string::npos);
    CHECK(Find(after, "RemoveProcess(process)") != std::string::npos);
    const std::string unpin = Body(source, "\nvoid UnpinProcess(");
    CHECK(Find(unpin, "GiveBackProcess") == std::string::npos);
}

TEST_CASE("accounts S5-2 T5: Spawn charges Processes then KernelBytes and undoes in reverse",
          "[accounts][process]")
{
    const std::string source = ProcessSource();
    const std::string spawn = Body(source, "\nSpawnStatus Spawn(const char* command_line");
    const size_t open = Find(spawn, "Accounts::Open(");
    const size_t processes = Find(spawn, "Accounts::Charge(payer, Accounts::Resource::Processes, 1)");
    const size_t bytes =
        Find(spawn, "Accounts::Charge(payer, Accounts::Resource::KernelBytes, sizeof(ProcessRecord))");
    const size_t undo = Find(spawn, "Accounts::Uncharge(payer, Accounts::Resource::Processes, 1)");
    REQUIRE(open != std::string::npos);
    REQUIRE(processes != std::string::npos);
    REQUIRE(bytes != std::string::npos);
    REQUIRE(undo != std::string::npos);
    CHECK(open < processes);
    CHECK(processes < bytes);
    CHECK(bytes < undo);
    CHECK(Count(spawn, "Accounts::Charge(") == 2);
}

TEST_CASE("accounts S5-4: Initialize gives /proc/accounts its lines from Accounts::Format",
          "[accounts][process]")
{
    const std::string initialize = Body(ProcessSource(), "\nvoid Initialize(uint64_t offset)");
    CHECK(Find(initialize, "Network::FormatInterfaceStats, DescribeView, Accounts::Format, "
                           "Power::FormatEvents, Arch::Power::FirmwareTables,") !=
          std::string::npos);
}

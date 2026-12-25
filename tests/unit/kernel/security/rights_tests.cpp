#include <catch2/catch_test_macros.hpp>

#include "kernel/security/credentials.h"
#include "kernel/security/rights.h"
#include "user/syscall_abi.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace
{

namespace Security = FeatherOS::Security;
namespace User = FeatherOS::User;

using Security::Decision;
using User::SyscallNumber;

constexpr uint64_t Last = static_cast<uint64_t>(User::LastSyscallNumber);

Security::Snapshot UserWith(uint64_t rights)
{
    Security::Fields fields{};
    fields.user = fields.real_user = fields.saved_user = 1000;
    fields.group = fields.real_group = fields.saved_group = 1000;
    fields.permitted = rights;
    fields.base = rights;
    return Security::Snapshot(Security::Create(fields));
}

// Parsed from the header, so a syscall added there and not decided in the table is found. Values
// may be decimal, hex or implicit (the previous plus one); anything else fails the parse.
struct HeaderNumbers
{
    std::vector<std::pair<std::string, uint64_t>> numbers;
    bool parsed = true;
};

HeaderNumbers NumbersInHeader()
{
    std::ifstream file(FEATHEROS_SYSCALL_ABI_HEADER);
    HeaderNumbers result;
    std::string line;
    bool inside = false;
    uint64_t next = 0;
    const std::regex named(R"(^\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?:=\s*([^,]*?))?\s*,)");
    while (std::getline(file, line))
    {
        if (line.find("enum class SyscallNumber") != std::string::npos)
        {
            inside = true;
            continue;
        }
        if (!inside)
        {
            continue;
        }
        if (line.rfind("};", 0) == 0)
        {
            break;
        }
        const size_t comment = line.find("//");
        if (comment != std::string::npos)
        {
            line.erase(comment);
        }
        std::smatch match;
        if (!std::regex_search(line, match, named))
        {
            const size_t first = line.find_first_not_of(" \t");
            if (first != std::string::npos && line[first] != '{')
            {
                result.parsed = false;
            }
            continue;
        }
        if (match[2].matched)
        {
            const std::string text = match[2];
            size_t used = 0;
            try
            {
                next = std::stoull(text, &used, 0);
            }
            catch (...)
            {
                used = 0;
            }
            if (used == 0 || used != text.size())
            {
                result.parsed = false;
                continue;
            }
        }
        result.numbers.emplace_back(match[1], next);
        ++next;
    }
    return result;
}

} // namespace

TEST_CASE("rights T6: the bits are the design's fourteen, in its order", "[security][rights]")
{
    const std::vector<uint64_t> in_order = {
        User::RightIdentity, User::RightElevate,   User::RightSignal,    User::RightMount,
        User::RightNetAdmin, User::RightNetClient, User::RightNetServer, User::RightTime,
        User::RightPower,    User::RightSeat,      User::RightService,   User::RightIpc,
        User::RightSound,    User::RightPages};
    uint64_t all = 0;
    for (size_t index = 0; index < in_order.size(); ++index)
    {
        CHECK(in_order[index] == (1ULL << index));
        all |= in_order[index];
    }
    CHECK(all == User::RightsAll);
    CHECK(User::RightCount == in_order.size());
}

TEST_CASE("rights T6: every syscall number has a decision, and nothing past the last",
          "[security][rights]")
{
    for (uint64_t number = 0; number <= Last; ++number)
    {
        INFO("number " << number);
        CHECK(Security::DecisionOf(number) != Decision::Undecided);
    }
    CHECK(Security::DecisionOf(Last + 1) == Decision::Undecided);
    CHECK(Security::DecisionOf(UINT64_MAX) == Decision::Undecided);

    const Security::Snapshot everything = UserWith(User::RightsAll);
    CHECK_FALSE(Security::MayCall(*everything, Last + 1));
    CHECK_FALSE(Security::MayCall(Security::Kernel, UINT64_MAX));
}

TEST_CASE("rights T6: the header's numbers are all in the table", "[security][rights]")
{
    const HeaderNumbers header = NumbersInHeader();
    REQUIRE(header.parsed);
    REQUIRE_FALSE(header.numbers.empty());
    uint64_t highest = 0;
    for (const auto& [name, number] : header.numbers)
    {
        INFO(name);
        highest = std::max(highest, number);
        CHECK(Security::DecisionOf(number) != Decision::Undecided);
    }
    CHECK(highest == Last);
    CHECK(header.numbers.size() == Last + 1);
}

TEST_CASE("rights T6: a table that misses, repeats or overshoots a number is refused",
          "[security][rights]")
{
    uint64_t count = 0;
    const Security::Declaration* declared = Security::Declarations(&count);
    REQUIRE(count == Last + 1);
    const std::vector<Security::Declaration> all(declared, declared + count);
    CHECK(Security::CheckDeclarations(all.data(), all.size(), Last + 1).complete);
    CHECK(Security::CheckDeclarations(all.data(), all.size(), Last + 1).unique);
    CHECK(Security::CheckDeclarations(all.data(), all.size(), Last + 1).in_range);

    for (size_t missing = 0; missing < all.size(); ++missing)
    {
        std::vector<Security::Declaration> fewer = all;
        fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(missing));
        CHECK_FALSE(Security::CheckDeclarations(fewer.data(), fewer.size(), Last + 1).complete);
    }
    std::vector<Security::Declaration> twice = all;
    twice.push_back(all.front());
    CHECK_FALSE(Security::CheckDeclarations(twice.data(), twice.size(), Last + 1).unique);
    std::vector<Security::Declaration> beyond = all;
    beyond.push_back({static_cast<SyscallNumber>(Last + 1), Decision::Free, 0});
    CHECK_FALSE(Security::CheckDeclarations(beyond.data(), beyond.size(), Last + 1).in_range);
    // A table sized for one more number than the declarations cover.
    CHECK_FALSE(Security::CheckDeclarations(all.data(), all.size(), Last + 2).complete);
}

TEST_CASE("rights T6: every number is Gated, Handler or Free as the design says, and nothing else",
          "[security][rights]")
{
    const std::map<SyscallNumber, uint64_t> gated = {
        {SyscallNumber::Shutdown, User::RightPower}, {SyscallNumber::SetClock, User::RightTime},
        {SyscallNumber::Mount, User::RightMount},    {SyscallNumber::Unmount, User::RightMount},
        {SyscallNumber::Eject, User::RightMount},
    };
    // A check that depends on the caller or on what is named, inside the handler.
    const std::set<SyscallNumber> handler = {
        SyscallNumber::WriteCharacter,
        SyscallNumber::ReadLine,
        SyscallNumber::Spawn,
        SyscallNumber::Open,
        SyscallNumber::Read,
        SyscallNumber::Remove,
        SyscallNumber::ReadDirectory,
        SyscallNumber::MakeDirectory,
        SyscallNumber::ReadDirectoryEntries,
        SyscallNumber::RemoveDirectory,
        SyscallNumber::ChangeDirectory,
        SyscallNumber::Stat,
        SyscallNumber::ForegroundGroup,
        SyscallNumber::Kill,
        SyscallNumber::TerminalSize,
        SyscallNumber::TerminalMode,
        SyscallNumber::Rename,
        SyscallNumber::Bind,
        SyscallNumber::SendTo,
        SyscallNumber::NetworkSettings,
        SyscallNumber::Connect,
        SyscallNumber::Listen,
        SyscallNumber::TerminalControl,
        SyscallNumber::LinkStat,
        SyscallNumber::ReadLink,
        SyscallNumber::SymbolicLink,
        SyscallNumber::Link,
        SyscallNumber::ResolvePath,
        SyscallNumber::ResourceLimit,
        SyscallNumber::SetUserIds,
        SyscallNumber::SetGroupIds,
        SyscallNumber::SpawnWith,
        SyscallNumber::ChangeMode,
        SyscallNumber::ChangeOwner,
        SyscallNumber::SetFileMask,
        SyscallNumber::Access,
        SyscallNumber::FileChangeMode,
        SyscallNumber::FileChangeOwner,
        SyscallNumber::SetFileTimes,
        SyscallNumber::FileSetFileTimes,
        SyscallNumber::Trace,
    };
    // Every other number, one by one: a call wrongly Free is a failure here.
    const std::set<SyscallNumber> free = {
        SyscallNumber::Exit,
        SyscallNumber::Wait,
        SyscallNumber::ReadClock,
        SyscallNumber::ExtendHeap,
        SyscallNumber::Sleep,
        SyscallNumber::ReadUptime,
        SyscallNumber::GetRandom,
        SyscallNumber::CurrentCpu,
        SyscallNumber::Write,
        SyscallNumber::Close,
        SyscallNumber::Seek,
        SyscallNumber::CurrentDirectory,
        SyscallNumber::StatDescriptor,
        SyscallNumber::ProcessId,
        SyscallNumber::ParentProcessId,
        SyscallNumber::Duplicate,
        SyscallNumber::DescriptorFlags,
        SyscallNumber::Pipe,
        SyscallNumber::ProcessGroup,
        SyscallNumber::SignalAction,
        SyscallNumber::SignalMask,
        SyscallNumber::SignalReturn,
        SyscallNumber::Pause,
        SyscallNumber::ThreadCreate,
        SyscallNumber::ThreadExit,
        SyscallNumber::ThreadJoin,
        SyscallNumber::ThreadId,
        SyscallNumber::FutexWait,
        SyscallNumber::FutexWake,
        SyscallNumber::ThreadDetach,
        SyscallNumber::Socket,
        SyscallNumber::ReceiveFrom,
        SyscallNumber::SetSocketOption,
        SyscallNumber::Accept,
        SyscallNumber::ShutdownSocket,
        SyscallNumber::SocketName,
        SyscallNumber::Poll,
        SyscallNumber::FileStatusFlags,
        SyscallNumber::GetSocketOption,
        SyscallNumber::CreateSession,
        SyscallNumber::SessionId,
        SyscallNumber::Sync,
        SyscallNumber::DeviceControl,
        SyscallNumber::ReadMonotonic,
        SyscallNumber::MemoryMap,
        SyscallNumber::MemoryUnmap,
        SyscallNumber::MemoryObjectCreate,
        SyscallNumber::Truncate,
        SyscallNumber::SocketPair,
        SyscallNumber::SendMessage,
        SyscallNumber::ReceiveMessage,
        SyscallNumber::Credentials,
        SyscallNumber::Restrict,
    };
    CHECK(gated.size() + handler.size() + free.size() == Last + 1);
    for (uint64_t number = 0; number <= Last; ++number)
    {
        INFO("number " << number);
        const auto which = static_cast<SyscallNumber>(number);
        const auto found = gated.find(which);
        if (found != gated.end())
        {
            CHECK(Security::DecisionOf(number) == Decision::Gated);
            CHECK(Security::RightOf(number) == found->second);
        }
        else if (handler.count(which) != 0)
        {
            CHECK(Security::DecisionOf(number) == Decision::Handler);
            CHECK(Security::RightOf(number) == 0);
        }
        else
        {
            CHECK(free.count(which) == 1);
            CHECK(Security::DecisionOf(number) == Decision::Free);
            CHECK(Security::RightOf(number) == 0);
        }
    }
}

TEST_CASE("rights T6: each gated call is refused without its right and allowed with it",
          "[security][rights]")
{
    const Security::Snapshot none = UserWith(0);
    const Security::Snapshot all = UserWith(User::RightsAll);
    for (uint64_t number = 0; number <= Last; ++number)
    {
        INFO("number " << number);
        CHECK(Security::MayCall(*all, number));
        CHECK(Security::MayCall(Security::Kernel, number));
        if (Security::DecisionOf(number) == Decision::Gated)
        {
            const uint64_t right = Security::RightOf(number);
            CHECK_FALSE(Security::MayCall(*none, number));
            CHECK(Security::MayCall(*UserWith(right), number));
            // Every other right is not enough.
            CHECK_FALSE(Security::MayCall(*UserWith(User::RightsAll & ~right), number));
        }
        else
        {
            CHECK(Security::MayCall(*none, number));
        }
    }
}

TEST_CASE("rights T6: addresses and ports need NetClient or NetServer", "[security][rights]")
{
    using Security::AddressUse;
    constexpr uint64_t Client = User::RightNetClient;
    constexpr uint64_t Server = User::RightNetServer;
    constexpr uint64_t Others = User::RightsAll & ~(Client | Server);
    for (const uint16_t port : {0, 1, 53, 80, 1023, 1024, 40000, 65535})
    {
        INFO("port " << port);
        CHECK(Security::MayUseAddress(Client, AddressUse::Connect, port));
        CHECK(Security::MayUseAddress(Client, AddressUse::SendTo, port));
        CHECK_FALSE(Security::MayUseAddress(Server | Others, AddressUse::Connect, port));
        CHECK_FALSE(Security::MayUseAddress(Server | Others, AddressUse::SendTo, port));
        CHECK_FALSE(Security::MayUseAddress(0, AddressUse::Connect, port));
        CHECK_FALSE(Security::MayUseAddress(0, AddressUse::SendTo, port));

        CHECK(Security::MayUseAddress(Server, AddressUse::Listen, port));
        CHECK_FALSE(Security::MayUseAddress(Client | Others, AddressUse::Listen, port));
        CHECK_FALSE(Security::MayUseAddress(0, AddressUse::Listen, port));
    }
}

TEST_CASE("rights T6: Bind to port 0 needs one of the two rights, any other port NetServer",
          "[security][rights]")
{
    using Security::AddressUse;
    constexpr uint64_t Client = User::RightNetClient;
    constexpr uint64_t Server = User::RightNetServer;
    constexpr uint64_t Others = User::RightsAll & ~(Client | Server);
    CHECK(Security::MayUseAddress(Client, AddressUse::Bind, 0));
    CHECK(Security::MayUseAddress(Server, AddressUse::Bind, 0));
    CHECK_FALSE(Security::MayUseAddress(Others, AddressUse::Bind, 0));
    CHECK_FALSE(Security::MayUseAddress(0, AddressUse::Bind, 0));
    for (const uint16_t port : {1, 80, 1023, 1024, 65535})
    {
        INFO("port " << port);
        CHECK(Security::MayUseAddress(Server, AddressUse::Bind, port));
        CHECK(Security::MayUseAddress(User::RightsAll, AddressUse::Bind, port));
        CHECK_FALSE(Security::MayUseAddress(Client | Others, AddressUse::Bind, port));
        CHECK_FALSE(Security::MayUseAddress(0, AddressUse::Bind, port));
    }
    // No rule by number: a port below 1024 is the same as one above.
    CHECK(Security::MayUseAddress(Server, AddressUse::Bind, 80));
}

TEST_CASE("rights: what checks see", "[security][rights]")
{
    using Security::Effective;
    CHECK(Effective(0xF0, 0x3C, 0) == 0xF0);
    CHECK(Effective(0xF0, 0x3C, 1000) == 0x30);
    CHECK(Effective(0xF0, 0x3C, 1) == 0x30);

    const Security::Snapshot some = UserWith(User::RightTime | User::RightPower);
    CHECK(Security::Has(*some, User::RightTime));
    CHECK(Security::Has(*some, User::RightTime | User::RightPower));
    CHECK_FALSE(Security::Has(*some, User::RightTime | User::RightMount));
    CHECK(Security::Has(*some, 0));
    CHECK(Security::Has(Security::Kernel, User::RightsAll));
}

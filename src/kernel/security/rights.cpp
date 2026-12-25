#include "kernel/security/rights.h"

#include <array>

namespace FeatherOS::Security
{

namespace
{

using User::SyscallNumber;

constexpr Declaration Free(SyscallNumber number)
{
    return {number, Decision::Free, 0};
}

constexpr Declaration Handler(SyscallNumber number)
{
    return {number, Decision::Handler, 0};
}

constexpr Declaration Gated(SyscallNumber number, uint64_t right)
{
    return {number, Decision::Gated, right};
}

// One line per syscall number. Gated: Power, Time and Mount (5.1). Handler: see Decision::Handler
// (Files::Authorized, the signal rule, MayUseAddress, the abstract names, the terminal's session,
// NetworkSettings, ResourceLimit, WriteCharacter, the id calls, whose rule is
// Security::ChangeIds, SpawnWith, whose rule is Security::Derive, ChangeMode and ChangeOwner,
// whose rule is Files::ChangeMode, FileChangeMode and FileChangeOwner, the same on an open file,
// SetFileTimes and FileSetFileTimes, whose rule is Files::SetFileTimes, and Access, whose rule is
// Files::Access, and Trace, whose rule is MayTrace).
constexpr Declaration Table[] = {
    Free(SyscallNumber::Exit),
    Handler(SyscallNumber::WriteCharacter),
    Handler(SyscallNumber::ReadLine),
    Handler(SyscallNumber::Spawn),
    Free(SyscallNumber::Wait),
    Free(SyscallNumber::ReadClock),
    Free(SyscallNumber::ExtendHeap),
    Free(SyscallNumber::Sleep),
    Free(SyscallNumber::ReadUptime),
    Free(SyscallNumber::CurrentCpu),
    Handler(SyscallNumber::Open),
    Handler(SyscallNumber::Read),
    Free(SyscallNumber::Write),
    Free(SyscallNumber::Close),
    Free(SyscallNumber::Seek),
    Handler(SyscallNumber::Remove),
    Handler(SyscallNumber::ReadDirectory),
    Handler(SyscallNumber::MakeDirectory),
    Handler(SyscallNumber::RemoveDirectory),
    Handler(SyscallNumber::ChangeDirectory),
    Free(SyscallNumber::CurrentDirectory),
    Gated(SyscallNumber::Shutdown, User::RightPower),
    Handler(SyscallNumber::Stat),
    Free(SyscallNumber::StatDescriptor),
    Free(SyscallNumber::ProcessId),
    Free(SyscallNumber::ParentProcessId),
    Free(SyscallNumber::Duplicate),
    Free(SyscallNumber::DescriptorFlags),
    Free(SyscallNumber::Pipe),
    Free(SyscallNumber::ProcessGroup),
    Handler(SyscallNumber::ForegroundGroup),
    Handler(SyscallNumber::Kill),
    Free(SyscallNumber::SignalAction),
    Free(SyscallNumber::SignalMask),
    Free(SyscallNumber::SignalReturn),
    Free(SyscallNumber::Pause),
    Handler(SyscallNumber::TerminalSize),
    Handler(SyscallNumber::TerminalMode),
    Free(SyscallNumber::ThreadCreate),
    Free(SyscallNumber::ThreadExit),
    Free(SyscallNumber::ThreadJoin),
    Free(SyscallNumber::ThreadId),
    Free(SyscallNumber::FutexWait),
    Free(SyscallNumber::FutexWake),
    Free(SyscallNumber::ThreadDetach),
    Handler(SyscallNumber::Rename),
    Free(SyscallNumber::Socket),
    Handler(SyscallNumber::Bind),
    Handler(SyscallNumber::SendTo),
    Free(SyscallNumber::ReceiveFrom),
    Free(SyscallNumber::SetSocketOption),
    Handler(SyscallNumber::NetworkSettings),
    Handler(SyscallNumber::Connect),
    Handler(SyscallNumber::Listen),
    Free(SyscallNumber::Accept),
    Free(SyscallNumber::ShutdownSocket),
    Free(SyscallNumber::SocketName),
    Free(SyscallNumber::Poll),
    Gated(SyscallNumber::SetClock, User::RightTime),
    Free(SyscallNumber::FileStatusFlags),
    Free(SyscallNumber::GetSocketOption),
    Free(SyscallNumber::CreateSession),
    Free(SyscallNumber::SessionId),
    Handler(SyscallNumber::TerminalControl),
    Gated(SyscallNumber::Mount, User::RightMount),
    Gated(SyscallNumber::Unmount, User::RightMount),
    Handler(SyscallNumber::LinkStat),
    Handler(SyscallNumber::ReadLink),
    Handler(SyscallNumber::SymbolicLink),
    Handler(SyscallNumber::Link),
    Handler(SyscallNumber::ResolvePath),
    Free(SyscallNumber::Sync),
    Handler(SyscallNumber::ResourceLimit),
    Free(SyscallNumber::DeviceControl),
    Gated(SyscallNumber::Eject, User::RightMount),
    Free(SyscallNumber::ReadMonotonic),
    Free(SyscallNumber::MemoryMap),
    Free(SyscallNumber::MemoryUnmap),
    Free(SyscallNumber::MemoryObjectCreate),
    Free(SyscallNumber::Truncate),
    Free(SyscallNumber::SocketPair),
    Free(SyscallNumber::SendMessage),
    Free(SyscallNumber::ReceiveMessage),
    Free(SyscallNumber::Credentials),
    Free(SyscallNumber::Restrict),
    Handler(SyscallNumber::SetUserIds),
    Handler(SyscallNumber::SetGroupIds),
    Handler(SyscallNumber::SpawnWith),
    Handler(SyscallNumber::ChangeMode),
    Handler(SyscallNumber::ChangeOwner),
    Handler(SyscallNumber::SetFileMask),
    Handler(SyscallNumber::Access),
    Handler(SyscallNumber::ReadDirectoryEntries),
    Handler(SyscallNumber::FileChangeMode),
    Handler(SyscallNumber::FileChangeOwner),
    Handler(SyscallNumber::SetFileTimes),
    Handler(SyscallNumber::FileSetFileTimes),
    Free(SyscallNumber::GetRandom),
    Handler(SyscallNumber::Trace),
};

constexpr uint64_t TableSize = static_cast<uint64_t>(User::LastSyscallNumber) + 1;

struct Entry
{
    Decision decision;
    uint64_t right;
};

constexpr DeclarationCheck Check(const Declaration* items, uint64_t count, uint64_t size)
{
    DeclarationCheck check{true, true, true};
    std::array<bool, TableSize> seen{};
    for (uint64_t index = 0; index < count; ++index)
    {
        const auto number = static_cast<uint64_t>(items[index].number);
        if (number >= size)
        {
            check.in_range = false;
            continue;
        }
        if (number >= TableSize)
        {
            continue;
        }
        if (seen[number])
        {
            check.unique = false;
        }
        seen[number] = true;
    }
    for (uint64_t number = 0; number < size; ++number)
    {
        if (number >= TableSize || !seen[number])
        {
            check.complete = false;
        }
    }
    return check;
}

constexpr uint64_t DeclarationCount = sizeof(Table) / sizeof(Table[0]);

constexpr std::array<Entry, TableSize> Build()
{
    std::array<Entry, TableSize> entries{};
    for (const Declaration& declaration : Table)
    {
        entries[static_cast<uint64_t>(declaration.number)] = {declaration.decision,
                                                              declaration.right};
    }
    return entries;
}

constexpr DeclarationCheck Checked = Check(Table, DeclarationCount, TableSize);
static_assert(Checked.in_range, "a declaration names a number past LastSyscallNumber");
static_assert(Checked.unique, "a syscall number is declared twice");
static_assert(Checked.complete,
              "every syscall number needs a line in Table (move LastSyscallNumber too)");

constexpr std::array<Entry, TableSize> Entries = Build();

} // namespace

const Declaration* Declarations(uint64_t* count)
{
    *count = DeclarationCount;
    return Table;
}

DeclarationCheck CheckDeclarations(const Declaration* items, uint64_t count, uint64_t size)
{
    return Check(items, count, size);
}

Decision DecisionOf(uint64_t number)
{
    return number < TableSize ? Entries[number].decision : Decision::Undecided;
}

uint64_t RightOf(uint64_t number)
{
    return number < TableSize ? Entries[number].right : 0;
}

bool MayCall(const Credentials& credentials, uint64_t number)
{
    return MayCallWith(credentials.rights, number);
}

bool MayUseAddress(uint64_t rights, AddressUse use, uint16_t port)
{
    const bool client = (rights & User::RightNetClient) != 0;
    const bool server = (rights & User::RightNetServer) != 0;
    switch (use)
    {
    case AddressUse::Connect:
    case AddressUse::SendTo:
        return client;
    case AddressUse::Bind:
        return port == 0 ? (client || server) : server;
    case AddressUse::Listen:
        return server;
    }
    return false;
}

bool MayCallWith(uint64_t rights, uint64_t number)
{
    switch (DecisionOf(number))
    {
    case Decision::Free:
    case Decision::Handler:
        return true;
    case Decision::Gated:
        return (rights & RightOf(number)) == RightOf(number);
    case Decision::Undecided:
        break;
    }
    return false;
}

} // namespace FeatherOS::Security

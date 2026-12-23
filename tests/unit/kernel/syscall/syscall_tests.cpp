#include <catch2/catch_test_macros.hpp>

#include "kernel/security/rights.h"
#include "kernel/syscall.h"
#include "user/syscall_abi.h"

namespace
{

using FeatherOS::Syscall::Action;
using FeatherOS::Syscall::Number;

struct OutputTarget
{
    char character = '\0';
    uint32_t write_count = 0;
    uint64_t last_arguments[3] = {};
    // What the fake credentials give the caller; the default is every right.
    uint64_t rights = FeatherOS::User::RightsAll;
    uint32_t rights_calls = 0;
};

uint64_t CaptureCharacter(void* context, char character)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->character = character;
    ++output->write_count;
    return 0;
}

uint64_t RefuseCharacter(void*, char)
{
    return FeatherOS::User::SyscallErrorNotPermitted;
}

uint64_t ReadRights(void* context)
{
    auto* output = static_cast<OutputTarget*>(context);
    ++output->rights_calls;
    return output->rights;
}

uint64_t RecordReadLine(void* context, uint64_t buffer, uint64_t capacity, uint64_t prompt)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[0] = buffer;
    output->last_arguments[1] = capacity;
    output->last_arguments[2] = prompt;
    return 5;
}

uint64_t RecordSpawn(void* context, uint64_t command_line, uint64_t flags, uint64_t environment)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[0] = command_line;
    output->last_arguments[1] = flags;
    output->last_arguments[2] = environment;
    return 42;
}

uint64_t RecordWait(void* context, uint64_t process_id, uint64_t status_pointer, uint64_t flags)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[0] = process_id;
    output->last_arguments[1] = status_pointer;
    output->last_arguments[2] = flags;
    return FeatherOS::User::SyscallErrorInvalidArgument;
}

uint64_t ReadFixedClock(void*)
{
    return 1792364283250000000;
}

uint64_t RecordExtendHeap(void* context, uint64_t increment)
{
    static_cast<OutputTarget*>(context)->last_arguments[0] = increment;
    return 0x600000;
}

uint64_t RecordSleep(void* context, uint64_t milliseconds)
{
    static_cast<OutputTarget*>(context)->last_arguments[1] = milliseconds;
    return 0;
}

uint64_t ReadFixedUptime(void*)
{
    return 65000;
}

uint64_t ReadFixedMonotonic(void*)
{
    return 65000123456;
}

uint64_t ReadFixedCpu(void*)
{
    return 3;
}

uint64_t ReadFixedProcessId(void*)
{
    return 12;
}

uint64_t ReadFixedParentProcessId(void*)
{
    return 4;
}

uint64_t RecordOpen(void* context, uint64_t path, uint64_t flags, uint64_t mode)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[0] = path;
    output->last_arguments[1] = flags;
    output->last_arguments[2] = mode;
    return 7;
}

uint64_t RecordTransfer(void* context, uint64_t descriptor, uint64_t buffer, uint64_t length)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[0] = descriptor;
    output->last_arguments[1] = buffer;
    output->last_arguments[2] = length;
    return length / 2;
}

uint64_t RecordDescriptor(void* context, uint64_t descriptor)
{
    static_cast<OutputTarget*>(context)->last_arguments[0] = descriptor;
    return 0;
}

uint64_t RecordSeekFrom(void* context, uint64_t descriptor, uint64_t offset, uint64_t whence)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[0] = descriptor;
    output->last_arguments[1] = offset;
    output->last_arguments[2] = whence;
    return offset;
}

uint64_t RecordSeek(void* context, uint64_t descriptor, uint64_t offset)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[0] = descriptor;
    output->last_arguments[1] = offset;
    return 0;
}

uint64_t RecordRemove(void* context, uint64_t path)
{
    static_cast<OutputTarget*>(context)->last_arguments[2] = path;
    return 0;
}

uint64_t RecordMakeDirectory(void* context, uint64_t path, uint64_t mode)
{
    auto* output = static_cast<OutputTarget*>(context);
    output->last_arguments[1] = mode;
    output->last_arguments[2] = path;
    return 0;
}

constexpr FeatherOS::Syscall::Handlers WriteOnly = {.write_character = CaptureCharacter};
constexpr FeatherOS::Syscall::Handlers AllHandlers = {
    .write_character = CaptureCharacter,
    .rights = ReadRights,
    .read_line = RecordReadLine,
    .spawn = RecordSpawn,
    .wait = RecordWait,
    .read_clock = ReadFixedClock,
    .extend_heap = RecordExtendHeap,
    .sleep = RecordSleep,
    .read_uptime = ReadFixedUptime,
    .current_cpu = ReadFixedCpu,
    .open = RecordOpen,
    .read = RecordTransfer,
    .write = RecordTransfer,
    .close = RecordDescriptor,
    .seek = RecordSeekFrom,
    .remove = RecordRemove,
    .read_directory = RecordTransfer,
    .make_directory = RecordMakeDirectory,
    .remove_directory = RecordRemove,
    .change_directory = RecordRemove,
    .current_directory = RecordSeek,
    .shutdown = RecordDescriptor,
    .stat = RecordSeek,
    .stat_descriptor = RecordSeek,
    .process_id = ReadFixedProcessId,
    .parent_process_id = ReadFixedParentProcessId,
    .duplicate = RecordSeekFrom,
    .descriptor_flags = RecordSeekFrom,
    .pipe = RecordSeek,
    .process_group = RecordDescriptor,
    .foreground_group = RecordSeekFrom,
    .kill = RecordSeek,
    .signal_action = RecordSeekFrom,
    .signal_mask = RecordSeek,
    .pause = ReadFixedProcessId,
    .terminal_size = RecordDescriptor,
    .terminal_mode = RecordSeekFrom,
    .thread_create = RecordSeekFrom,
    .thread_join = RecordSeek,
    .thread_id = ReadFixedProcessId,
    .futex_wait = RecordSeekFrom,
    .futex_wake = RecordSeek,
    .thread_detach = RecordDescriptor,
    .rename = RecordSeekFrom,
    .set_clock = RecordDescriptor,
    .file_status_flags = RecordSeekFrom,
    .get_socket_option = RecordSeekFrom,
    .create_session = ReadFixedProcessId,
    .session_id = RecordDescriptor,
    .terminal_control = RecordSeekFrom,
    .mount = RecordSeekFrom,
    .unmount = RecordDescriptor,
    .link_stat = RecordSeek,
    .read_link = RecordSeekFrom,
    .symbolic_link = RecordSeek,
    .link = RecordSeek,
    .resolve_path = RecordSeekFrom,
    .sync = ReadFixedProcessId,
    .resource_limit = RecordSeekFrom,
    .device_control = RecordSeekFrom,
    .eject = RecordDescriptor,
    .read_monotonic = ReadFixedMonotonic,
    .memory_map = RecordDescriptor,
    .memory_unmap = RecordSeek,
    .memory_object_create = RecordDescriptor,
    .truncate = RecordSeek,
    .socket_pair = RecordSeekFrom,
    .send_message = RecordSeekFrom,
    .receive_message = RecordSeekFrom,
    .credentials = RecordDescriptor,
    .restrict_rights = RecordDescriptor,
    .set_user_ids = RecordSeekFrom,
    .set_group_ids = RecordSeekFrom,
    .spawn_with = RecordSeekFrom,
    .change_mode = RecordSeekFrom,
    .change_owner = RecordSeekFrom,
    .file_change_mode = RecordSeek,
    .file_change_owner = RecordSeek,
    .set_file_times = RecordSeekFrom,
    .file_set_file_times = RecordSeek,
    .set_file_mask = RecordDescriptor,
    .access = RecordSeek,
    .read_directory_entries = RecordSeek,
};

FeatherOS::Syscall::Request MakeRequest(Number number, uint64_t first = 0, uint64_t second = 0,
                                        uint64_t third = 0)
{
    return {static_cast<uint64_t>(number), {first, second, third}};
}

} // namespace

TEST_CASE("syscall exit returns the requested status")
{
    const FeatherOS::Syscall::Result result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::Exit, 7), WriteOnly, nullptr);

    REQUIRE(result.action == Action::Exit);
    REQUIRE(result.value == 7);
}

TEST_CASE("syscall write-character accepts printable ASCII and newlines")
{
    OutputTarget output;
    FeatherOS::Syscall::Result result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::WriteCharacter, 'A'), WriteOnly, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 0);
    REQUIRE(output.character == 'A');

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::WriteCharacter, '\n'), WriteOnly,
                                          &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(output.character == '\n');
    REQUIRE(output.write_count == 2);
}

TEST_CASE("syscall dispatcher rejects invalid requests")
{
    OutputTarget output;
    REQUIRE(FeatherOS::Syscall::Dispatch({99, {0, 0, 0}}, AllHandlers, &output).action ==
            Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::WriteCharacter, '\t'), WriteOnly,
                                         &output)
                .action == Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::WriteCharacter, 0x80), WriteOnly,
                                         &output)
                .action == Action::Invalid);
    const FeatherOS::Syscall::Handlers no_output = {};
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::WriteCharacter, 'A'), no_output,
                                         &output)
                .action == Action::Invalid);
    REQUIRE(output.write_count == 0);
}

TEST_CASE("syscall dispatcher rejects process syscalls without handlers")
{
    OutputTarget output;
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadLine), WriteOnly, &output).action ==
            Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Spawn), WriteOnly, &output).action ==
            Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Wait), WriteOnly, &output).action ==
            Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadClock), WriteOnly, &output)
                .action == Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadUptime), WriteOnly, &output)
                .action == Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadMonotonic), WriteOnly, &output)
                .action == Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::CurrentCpu), WriteOnly, &output)
                .action == Action::Invalid);
    for (const Number number : {Number::Open, Number::Read, Number::Write, Number::Close,
                                Number::Seek, Number::Remove, Number::ReadDirectory,
                                Number::MakeDirectory, Number::RemoveDirectory,
                                Number::ChangeDirectory, Number::CurrentDirectory})
    {
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number), WriteOnly, &output).action ==
                Action::Invalid);
    }
    REQUIRE(static_cast<uint64_t>(Number::SetFileTimes) == 95);
    REQUIRE(static_cast<uint64_t>(Number::FileSetFileTimes) == 96);
    for (const Number number : {Number::SetFileTimes, Number::FileSetFileTimes})
    {
        output.last_arguments[0] = output.last_arguments[1] = 0;
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number, 5, 7), AllHandlers, &output)
                    .action == Action::Return);
        REQUIRE(output.last_arguments[0] == 5);
        REQUIRE(output.last_arguments[1] == 7);
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number), WriteOnly, &output).action ==
                Action::Invalid);
    }
}

TEST_CASE("syscall dispatcher routes process syscalls and returns handler results")
{
    OutputTarget output;
    FeatherOS::Syscall::Result result = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::ReadLine, 0x1000, 64, 0x2000), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 5);
    REQUIRE(output.last_arguments[0] == 0x1000);
    REQUIRE(output.last_arguments[1] == 64);
    REQUIRE(output.last_arguments[2] == 0x2000);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::Spawn, 0x3000, 2, 0x3800),
                                          AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 42);
    REQUIRE(output.last_arguments[0] == 0x3000);
    REQUIRE(output.last_arguments[1] == 2);
    REQUIRE(output.last_arguments[2] == 0x3800);

    result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::Wait, 9, 0x4000, 1), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(FeatherOS::User::IsSyscallError(result.value));
    REQUIRE(output.last_arguments[0] == 9);
    REQUIRE(output.last_arguments[1] == 0x4000);
    REQUIRE(output.last_arguments[2] == 1);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadClock), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 1792364283250000000);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::SetClock, 1924992000000000000),
                                          AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 0);
    REQUIRE(output.last_arguments[0] == 1924992000000000000);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::ExtendHeap, 8192), AllHandlers,
                                          &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 0x600000);
    REQUIRE(output.last_arguments[0] == 8192);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ExtendHeap, 1), WriteOnly, nullptr)
                .action == Action::Invalid);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::Sleep, 250), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 0);
    REQUIRE(output.last_arguments[1] == 250);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadUptime), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 65000);

    result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadMonotonic), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 65000123456);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::CurrentCpu), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 3);

    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::ProcessId), AllHandlers, &output);
    REQUIRE(result.value == 12);
    result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::ParentProcessId), AllHandlers, &output);
    REQUIRE(result.value == 4);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ProcessId), WriteOnly, nullptr)
                .action == Action::Invalid);
}

TEST_CASE("syscall dispatcher routes file syscalls with their arguments")
{
    OutputTarget output;
    FeatherOS::Syscall::Result result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::Open, 0x5000, 6), AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == 7);
    REQUIRE(output.last_arguments[0] == 0x5000);
    REQUIRE(output.last_arguments[1] == 6);
    REQUIRE(output.last_arguments[2] == 0);

    for (const Number number : {Number::Read, Number::Write, Number::ReadDirectory})
    {
        result =
            FeatherOS::Syscall::Dispatch(MakeRequest(number, 4, 0x6000, 64), AllHandlers, &output);
        REQUIRE(result.value == 32);
        REQUIRE(output.last_arguments[0] == 4);
        REQUIRE(output.last_arguments[1] == 0x6000);
        REQUIRE(output.last_arguments[2] == 64);
    }

    result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::Seek, 5, 99, 2), AllHandlers, &output);
    REQUIRE(result.value == 99);
    REQUIRE(output.last_arguments[0] == 5);
    REQUIRE(output.last_arguments[1] == 99);
    REQUIRE(output.last_arguments[2] == 2);
    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::Close, 6), AllHandlers, &output);
    REQUIRE(output.last_arguments[0] == 6);
    for (const Number number : {Number::Remove, Number::MakeDirectory, Number::RemoveDirectory,
                                Number::ChangeDirectory})
    {
        output.last_arguments[2] = 0;
        result = FeatherOS::Syscall::Dispatch(MakeRequest(number, 0x7000), AllHandlers, &output);
        REQUIRE(result.value == 0);
        REQUIRE(output.last_arguments[2] == 0x7000);
    }
    result = FeatherOS::Syscall::Dispatch(MakeRequest(Number::CurrentDirectory, 0x8000, 64),
                                          AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x8000);
    REQUIRE(output.last_arguments[1] == 64);

    for (const Number number : {Number::Stat, Number::StatDescriptor})
    {
        output.last_arguments[0] = 0;
        output.last_arguments[1] = 0;
        result = FeatherOS::Syscall::Dispatch(MakeRequest(number, 0x9000, 0xA000), AllHandlers,
                                              &output);
        REQUIRE(result.value == 0);
        REQUIRE(output.last_arguments[0] == 0x9000);
        REQUIRE(output.last_arguments[1] == 0xA000);
    }
}

TEST_CASE("syscall duplicate, descriptor-flags and file-status-flags pass three arguments")
{
    OutputTarget output;
    FeatherOS::Syscall::Result result = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::Duplicate, 4, 1, FeatherOS::User::DuplicateExact), AllHandlers,
        &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 4);
    REQUIRE(output.last_arguments[1] == 1);
    REQUIRE(output.last_arguments[2] == FeatherOS::User::DuplicateExact);
    result = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::DescriptorFlags, 5, 1, FeatherOS::User::DescriptorCloseOnExec),
        AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 5);
    REQUIRE(output.last_arguments[2] == FeatherOS::User::DescriptorCloseOnExec);
    result = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::FileStatusFlags, 6, 1, FeatherOS::User::OpenNonBlocking), AllHandlers,
        &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 6);
    REQUIRE(output.last_arguments[2] == FeatherOS::User::OpenNonBlocking);
    result = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::GetSocketOption, 7, FeatherOS::User::SocketOptionError, 0x1000),
        AllHandlers, &output);
    REQUIRE(result.action == Action::Return);
    REQUIRE(output.last_arguments[1] == FeatherOS::User::SocketOptionError);
    REQUIRE(output.last_arguments[2] == 0x1000);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::GetSocketOption), WriteOnly, &output)
                .action == Action::Invalid);
}

TEST_CASE("syscall mount passes a remount's null source and its request through")
{
    OutputTarget output;
    REQUIRE(FeatherOS::User::MountRemount == 32);
    REQUIRE((FeatherOS::User::MountRemount & FeatherOS::User::MountReadOnly) == 0);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Mount, 0, 0x20, 0x30), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0);
    REQUIRE(output.last_arguments[1] == 0x20);
    REQUIRE(output.last_arguments[2] == 0x30);
}

TEST_CASE("syscall signal-return is left to the architecture code")
{
    OutputTarget output;
    const FeatherOS::Syscall::Result result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::SignalReturn), WriteOnly, &output);
    REQUIRE(result.action == Action::SignalReturn);
    const FeatherOS::Syscall::Result kill = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::Kill, 12, FeatherOS::User::SignalTerminate), AllHandlers, &output);
    REQUIRE(kill.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 12);
    REQUIRE(output.last_arguments[1] == FeatherOS::User::SignalTerminate);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Pause), WriteOnly, &output).action ==
            Action::Invalid);
    const auto mode = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::TerminalMode, 2, 0x7000, 0x7100), AllHandlers, &output);
    REQUIRE(mode.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 2);
    REQUIRE(output.last_arguments[1] == 0x7000);
    REQUIRE(output.last_arguments[2] == 0x7100);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::TerminalSize, 1), AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 1);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ForegroundGroup, 0, 1, 12),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[2] == 12);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::SessionId, 4), AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 4);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::CreateSession), AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::CreateSession), WriteOnly, &output)
                .action == Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::TerminalControl, 3, 1, 0),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 3);
    REQUIRE(output.last_arguments[1] == 1);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::TerminalMode), WriteOnly, &output)
                .action == Action::Invalid);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Mount, 0x10, 0x20, 0x30), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x10);
    REQUIRE(output.last_arguments[1] == 0x20);
    REQUIRE(output.last_arguments[2] == 0x30);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Unmount, 0x40), AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x40);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::LinkStat, 0x50, 0x58), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x50);
    REQUIRE(output.last_arguments[1] == 0x58);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadLink, 0x60, 0x68, 99),
                                         AllHandlers, &output)
                .value == 0x68);
    REQUIRE(output.last_arguments[0] == 0x60);
    REQUIRE(output.last_arguments[2] == 99);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::SymbolicLink, 0x70, 0x78),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x70);
    REQUIRE(output.last_arguments[1] == 0x78);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Link, 0x80, 0x88), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x80);
    REQUIRE(output.last_arguments[1] == 0x88);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ResolvePath, 0x90, 0x98, 64),
                                         AllHandlers, &output)
                .value == 0x98);
    REQUIRE(output.last_arguments[2] == 64);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Sync), AllHandlers, &output).action ==
            Action::Return);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ResourceLimit, 7, 0xA0, 0xA8),
                                         AllHandlers, &output)
                .value == 0xA0);
    REQUIRE(output.last_arguments[0] == 7);
    REQUIRE(output.last_arguments[1] == 0xA0);
    REQUIRE(output.last_arguments[2] == 0xA8);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::DeviceControl, 5, 0x4602, 0xB0),
                                         AllHandlers, &output)
                .value == 0x4602);
    REQUIRE(output.last_arguments[0] == 5);
    REQUIRE(output.last_arguments[1] == 0x4602);
    REQUIRE(output.last_arguments[2] == 0xB0);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Eject, 0xC0), AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0xC0);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::MemoryMap, 0xD0), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0xD0);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::MemoryUnmap, 0xE000, 0x3000),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0xE000);
    REQUIRE(output.last_arguments[1] == 0x3000);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::MemoryObjectCreate, 1), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 1);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Truncate, 5, 0x2000), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 5);
    REQUIRE(output.last_arguments[1] == 0x2000);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::SocketPair, 1, 0x80001, 0xF0),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 1);
    REQUIRE(output.last_arguments[1] == 0x80001);
    REQUIRE(output.last_arguments[2] == 0xF0);
    for (const Number number : {Number::SendMessage, Number::ReceiveMessage})
    {
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number, 4, 0x9000, 0x4040), AllHandlers,
                                             &output)
                    .action == Action::Return);
        REQUIRE(output.last_arguments[0] == 4);
        REQUIRE(output.last_arguments[1] == 0x9000);
        REQUIRE(output.last_arguments[2] == 0x4040);
    }
    REQUIRE(static_cast<uint64_t>(Number::SendMessage) == 81);
    REQUIRE(static_cast<uint64_t>(Number::ReceiveMessage) == 82);
    for (const Number number : {Number::LinkStat, Number::ReadLink, Number::SymbolicLink,
                                Number::Link, Number::ResolvePath, Number::Sync,
                                Number::ResourceLimit, Number::DeviceControl,
                                Number::MemoryMap, Number::MemoryUnmap,
                                Number::MemoryObjectCreate, Number::Truncate, Number::SocketPair,
                                Number::SendMessage, Number::ReceiveMessage})
    {
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number), WriteOnly, &output).action ==
                Action::Invalid);
    }
    const auto create = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::ThreadCreate, 0x1000, 0x2000, 0x3000), AllHandlers, &output);
    REQUIRE(create.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x1000);
    REQUIRE(output.last_arguments[1] == 0x2000);
    REQUIRE(output.last_arguments[2] == 0x3000);
    const auto join = FeatherOS::Syscall::Dispatch(MakeRequest(Number::ThreadJoin, 3, 0x4000),
                                                   AllHandlers, &output);
    REQUIRE(join.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 3);
    REQUIRE(output.last_arguments[1] == 0x4000);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ThreadId), AllHandlers, &output)
                .action == Action::Return);
    // Ending one thread needs a program that can have threads.
    const auto thread_exit =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::ThreadExit, 42), AllHandlers, &output);
    REQUIRE(thread_exit.action == Action::ExitThread);
    REQUIRE(thread_exit.value == 42);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ThreadExit, 1), WriteOnly, &output)
                .action == Action::Invalid);
    const auto futex_wait = FeatherOS::Syscall::Dispatch(
        MakeRequest(Number::FutexWait, 0x5000, 2, 30), AllHandlers, &output);
    REQUIRE(futex_wait.action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x5000);
    REQUIRE(output.last_arguments[1] == 2);
    REQUIRE(output.last_arguments[2] == 30);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::FutexWake, 0x5000, 1), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[1] == 1);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ThreadDetach, 4), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 4);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Rename, 0x7000, 0x7100, 1), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x7000);
    REQUIRE(output.last_arguments[1] == 0x7100);
    REQUIRE(output.last_arguments[2] == 1);
}


TEST_CASE("syscall T6: a refused write-character is a returned error, not the end of the program",
          "[security][syscall]")
{
    constexpr FeatherOS::Syscall::Handlers refusing = {.write_character = RefuseCharacter};
    const FeatherOS::Syscall::Result result =
        FeatherOS::Syscall::Dispatch(MakeRequest(Number::WriteCharacter, 'A'), refusing, nullptr);
    REQUIRE(result.action == Action::Return);
    REQUIRE(result.value == FeatherOS::User::SyscallErrorNotPermitted);
    // A character the ABI does not allow still ends the program, as before.
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::WriteCharacter, '\t'), refusing,
                                         nullptr)
                .action == Action::Invalid);
}

TEST_CASE("syscall T6: a gated call is refused before its handler runs, and runs with its right",
          "[security][syscall]")
{
    namespace Security = FeatherOS::Security;
    uint32_t gated = 0;
    for (uint64_t number = 0; number <= static_cast<uint64_t>(FeatherOS::User::LastSyscallNumber);
         ++number)
    {
        if (Security::DecisionOf(number) != Security::Decision::Gated)
        {
            continue;
        }
        ++gated;
        INFO("number " << number);
        const uint64_t right = Security::RightOf(number);
        const FeatherOS::Syscall::Request request = {number, {1, 2, 3}};

        // Not one of the handlers' arguments may be seen by a refused call.
        for (const uint64_t rights : {uint64_t{0}, FeatherOS::User::RightsAll & ~right})
        {
            OutputTarget refused;
            refused.rights = rights;
            const FeatherOS::Syscall::Result result =
                FeatherOS::Syscall::Dispatch(request, AllHandlers, &refused);
            CHECK(result.action == Action::Return);
            CHECK(result.value == FeatherOS::User::SyscallErrorNotPermitted);
            CHECK(refused.last_arguments[0] == 0);
            CHECK(refused.last_arguments[1] == 0);
            CHECK(refused.last_arguments[2] == 0);
            CHECK(refused.rights_calls == 1);
        }

        OutputTarget allowed;
        allowed.rights = right;
        const FeatherOS::Syscall::Result result =
            FeatherOS::Syscall::Dispatch(request, AllHandlers, &allowed);
        CHECK(result.action == Action::Return);
        CHECK(result.value != FeatherOS::User::SyscallErrorNotPermitted);
        CHECK(allowed.last_arguments[0] == 1);

        // No way to learn the caller's rights: refused, not allowed.
        constexpr FeatherOS::Syscall::Handlers blind = {.write_character = CaptureCharacter,
                                                        .shutdown = RecordDescriptor,
                                                        .set_clock = RecordDescriptor,
                                                        .mount = RecordSeekFrom,
                                                        .unmount = RecordDescriptor,
                                                        .eject = RecordDescriptor};
        OutputTarget none;
        const FeatherOS::Syscall::Result blind_result =
            FeatherOS::Syscall::Dispatch(request, blind, &none);
        CHECK(blind_result.value == FeatherOS::User::SyscallErrorNotPermitted);
        CHECK(none.last_arguments[0] == 0);
    }
    // Power, Time and Mount (Unmount and Eject too).
    CHECK(gated == 5);
}

TEST_CASE("syscall T6: a call that is not gated never asks for the rights", "[security][syscall]")
{
    namespace Security = FeatherOS::Security;
    OutputTarget output;
    output.rights = 0;
    for (uint64_t number = 0; number <= static_cast<uint64_t>(FeatherOS::User::LastSyscallNumber);
         ++number)
    {
        if (Security::DecisionOf(number) == Security::Decision::Gated ||
            number == static_cast<uint64_t>(Number::WriteCharacter))
        {
            continue;
        }
        INFO("number " << number);
        const FeatherOS::Syscall::Result result =
            FeatherOS::Syscall::Dispatch({number, {1, 2, 3}}, AllHandlers, &output);
        CHECK(result.value != FeatherOS::User::SyscallErrorNotPermitted);
    }
    CHECK(output.rights_calls == 0);
}

TEST_CASE("syscall T6: a gated call without a handler is refused first, then invalid",
          "[security][syscall]")
{
    namespace Security = FeatherOS::Security;
    constexpr FeatherOS::Syscall::Handlers rights_only = {.write_character = CaptureCharacter,
                                                          .rights = ReadRights};
    uint32_t gated = 0;
    for (uint64_t number = 0; number <= static_cast<uint64_t>(FeatherOS::User::LastSyscallNumber);
         ++number)
    {
        if (Security::DecisionOf(number) != Security::Decision::Gated)
        {
            continue;
        }
        ++gated;
        INFO("number " << number);
        OutputTarget output;
        output.rights = 0;
        const FeatherOS::Syscall::Result refused =
            FeatherOS::Syscall::Dispatch({number, {1, 2, 3}}, rights_only, &output);
        CHECK(refused.action == Action::Return);
        CHECK(refused.value == FeatherOS::User::SyscallErrorNotPermitted);
        // WriteOnly cannot tell the rights: refused too.
        CHECK(FeatherOS::Syscall::Dispatch({number, {1, 2, 3}}, WriteOnly, &output).value ==
              FeatherOS::User::SyscallErrorNotPermitted);
        output.rights = FeatherOS::User::RightsAll;
        CHECK(FeatherOS::Syscall::Dispatch({number, {1, 2, 3}}, rights_only, &output).action ==
              Action::Invalid);
    }
    CHECK(gated == 5);
}

TEST_CASE("syscall T6: every gated number of the table is refused with no rights and reaches its "
          "handler with all",
          "[security][syscall]")
{
    namespace Security = FeatherOS::Security;
    for (uint64_t number = 0; number <= static_cast<uint64_t>(FeatherOS::User::LastSyscallNumber);
         ++number)
    {
        if (Security::DecisionOf(number) != Security::Decision::Gated)
        {
            continue;
        }
        INFO("number " << number);
        OutputTarget none;
        none.rights = 0;
        const FeatherOS::Syscall::Result refused =
            FeatherOS::Syscall::Dispatch({number, {1, 2, 3}}, AllHandlers, &none);
        CHECK(refused.value == FeatherOS::User::SyscallErrorNotPermitted);
        CHECK(none.last_arguments[0] == 0);
        OutputTarget all;
        all.rights = FeatherOS::User::RightsAll;
        const FeatherOS::Syscall::Result reached =
            FeatherOS::Syscall::Dispatch({number, {1, 2, 3}}, AllHandlers, &all);
        CHECK(reached.action == Action::Return);
        CHECK(all.last_arguments[0] == 1);
    }
}

TEST_CASE("syscall: Credentials, Restrict, SetUserIds and SetGroupIds pass their arguments",
          "[security][syscall]")
{
    OutputTarget output;
    REQUIRE(static_cast<uint64_t>(Number::Credentials) == 83);
    REQUIRE(static_cast<uint64_t>(Number::Restrict) == 84);
    REQUIRE(static_cast<uint64_t>(Number::SetUserIds) == 85);
    REQUIRE(static_cast<uint64_t>(Number::SetGroupIds) == 86);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Credentials, 0x1230), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x1230);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Restrict, 0x55), AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x55);
    for (const Number number : {Number::SetUserIds, Number::SetGroupIds})
    {
        output.last_arguments[0] = output.last_arguments[1] = output.last_arguments[2] = 0;
        const FeatherOS::Syscall::Result result = FeatherOS::Syscall::Dispatch(
            MakeRequest(number, 7, FeatherOS::User::KeepId, 9), AllHandlers, &output);
        REQUIRE(result.action == Action::Return);
        REQUIRE(output.last_arguments[0] == 7);
        REQUIRE(output.last_arguments[1] == FeatherOS::User::KeepId);
        REQUIRE(output.last_arguments[2] == 9);
    }
    for (const Number number : {Number::Credentials, Number::Restrict, Number::SetUserIds,
                                Number::SetGroupIds, Number::SpawnWith})
    {
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number), WriteOnly, &output).action ==
                Action::Invalid);
    }
    REQUIRE(static_cast<uint64_t>(Number::SpawnWith) == 87);
    output.last_arguments[0] = output.last_arguments[1] = output.last_arguments[2] = 0;
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::SpawnWith, 0x1000, 0x2000, 0x3000),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x1000);
    REQUIRE(output.last_arguments[1] == 0x2000);
    REQUIRE(output.last_arguments[2] == 0x3000);
}

TEST_CASE("syscall: Open and MakeDirectory take a mode, ChangeMode, ChangeOwner and SetFileMask exist",
          "[security][syscall]")
{
    OutputTarget output;
    REQUIRE(static_cast<uint64_t>(Number::ChangeMode) == 88);
    REQUIRE(static_cast<uint64_t>(Number::ChangeOwner) == 89);
    REQUIRE(static_cast<uint64_t>(Number::SetFileMask) == 90);
    REQUIRE(static_cast<uint64_t>(Number::Access) == 91);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Open, 0x5000, 6, 0x101ED), AllHandlers,
                                         &output)
                .value == 7);
    REQUIRE(output.last_arguments[2] == 0x101ED);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::MakeDirectory, 0x7000, 0x101ED),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[1] == 0x101ED);
    REQUIRE(output.last_arguments[2] == 0x7000);
    for (const Number number : {Number::ChangeMode, Number::ChangeOwner})
    {
        output.last_arguments[0] = output.last_arguments[1] = output.last_arguments[2] = 0;
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number, 0x1000, 0x2000, 1), AllHandlers,
                                             &output)
                    .action == Action::Return);
        REQUIRE(output.last_arguments[0] == 0x1000);
        REQUIRE(output.last_arguments[1] == 0x2000);
        REQUIRE(output.last_arguments[2] == 1);
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number), WriteOnly, &output).action ==
                Action::Invalid);
    }
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::SetFileMask, 022), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 022);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::SetFileMask), WriteOnly, &output)
                .action == Action::Invalid);
    output.last_arguments[0] = output.last_arguments[1] = 0;
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Access, 0x1000, 6), AllHandlers,
                                         &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x1000);
    REQUIRE(output.last_arguments[1] == 6);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::Access), WriteOnly, &output)
                .action == Action::Invalid);
    REQUIRE(static_cast<uint64_t>(Number::ReadDirectoryEntries) == 92);
    output.last_arguments[0] = output.last_arguments[1] = 0;
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadDirectoryEntries, 0x1000, 0x2000),
                                         AllHandlers, &output)
                .action == Action::Return);
    REQUIRE(output.last_arguments[0] == 0x1000);
    REQUIRE(output.last_arguments[1] == 0x2000);
    REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(Number::ReadDirectoryEntries), WriteOnly,
                                         &output)
                .action == Action::Invalid);
    REQUIRE(static_cast<uint64_t>(Number::FileChangeMode) == 93);
    REQUIRE(static_cast<uint64_t>(Number::FileChangeOwner) == 94);
    for (const Number number : {Number::FileChangeMode, Number::FileChangeOwner})
    {
        output.last_arguments[0] = output.last_arguments[1] = 0;
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number, 5, 0640), AllHandlers, &output)
                    .action == Action::Return);
        REQUIRE(output.last_arguments[0] == 5);
        REQUIRE(output.last_arguments[1] == 0640);
        REQUIRE(FeatherOS::Syscall::Dispatch(MakeRequest(number), WriteOnly, &output).action ==
                Action::Invalid);
    }
}

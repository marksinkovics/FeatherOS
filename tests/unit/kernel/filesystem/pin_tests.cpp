#include <catch2/catch_test_macros.hpp>

#include "kernel/files.h"
#include "kernel/pipe.h"
#include "kernel/scheduler.h"
#include "support/scheduler_stubs.h"
#include "user/syscall_abi.h"

#include <atomic>
#include <thread>
#include <vector>

namespace
{

namespace Files = FeatherOS::Files;
namespace User = FeatherOS::User;

bool Interrupt()
{
    return true;
}

// The end of a pipe's stream is the witness that no reference to its write end is left.
bool PipeEnded(Files::Table* table, uint64_t reader)
{
    char byte;
    return Files::Read(table, reader, &byte, 1, Interrupt) == 0;
}

struct PinTables
{
    PinTables() : pins(Files::PinnedCount())
    {
        REQUIRE(Files::OpenConsole(&first, nullptr));
        REQUIRE(Files::OpenConsole(&second, nullptr));
        REQUIRE(Files::CreatePipe(&first, 0, &reader, &writer) == 0);
    }
    ~PinTables()
    {
        Files::CloseAll(&first);
        Files::CloseAll(&second);
        CHECK(Files::PinnedCount() == pins);
    }
    Files::Table first{};
    Files::Table second{};
    uint64_t reader = 0;
    uint64_t writer = 0;
    uint32_t pins;
};

} // namespace

TEST_CASE("pin T15: a pinned file survives its sender's close and is not revoked", "[pin]")
{
    PinTables tables;
    Files::OpenFile* file = nullptr;
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    REQUIRE(Files::PinnedCount() == tables.pins + 1);
    // The last descriptor goes: in flight the write end is neither closed nor revoked, so the
    // reader waits rather than seeing the end of the stream.
    REQUIRE(Files::Close(&tables.first, tables.writer) == 0);
    REQUIRE_FALSE(PipeEnded(&tables.first, tables.reader));
    const uint64_t installed = Files::Install(&tables.second, file, 0);
    REQUIRE_FALSE(User::IsSyscallError(installed));
    REQUIRE(Files::PinnedCount() == tables.pins);
    REQUIRE(Files::KindOf(&tables.second, installed) == Files::Kind::Pipe);
    // Used after the trip: not revoked, so a write goes through and is read.
    REQUIRE(Files::Write(&tables.second, installed, "ok", 2) == 2);
    char buffer[4];
    REQUIRE(Files::Read(&tables.first, tables.reader, buffer, 4, Interrupt) == 2);
    REQUIRE_FALSE(PipeEnded(&tables.first, tables.reader));
    REQUIRE(Files::Close(&tables.second, installed) == 0);
    REQUIRE(PipeEnded(&tables.first, tables.reader));
}

TEST_CASE("pin T15: a read end in flight is not revoked, so a read that waits is not cut short",
          "[pin][concurrency]")
{
    PinTables tables;
    uint64_t reader = 0;
    uint64_t writer = 0;
    REQUIRE(Files::CreatePipe(&tables.first, 0, &reader, &writer) == 0);
    Files::OpenFile* file = nullptr;
    REQUIRE(Files::Pin(&tables.first, reader, &file) == 0);
    // The last descriptor of the read end closes while it travels. A revoke would stay with the
    // file for good and make every read that has to wait fail, wherever it was installed.
    REQUIRE(Files::Close(&tables.first, reader) == 0);
    const uint64_t installed = Files::Install(&tables.second, file, 0);
    REQUIRE_FALSE(User::IsSyscallError(installed));
    std::atomic<uint64_t> result{0};
    std::atomic<bool> done{false};
    const int baseline = TestScheduler::wait_count;
    std::thread reading(
        [&]
        {
            char byte = 0;
            result = Files::Read(&tables.second, installed, &byte, 1);
            done = true;
        });
    while (!done && TestScheduler::wait_count == baseline)
    {
        std::this_thread::yield();
    }
    REQUIRE_FALSE(done);
    REQUIRE(Files::Write(&tables.first, writer, "z", 1) == 1);
    reading.join();
    REQUIRE(result == 1);
}

TEST_CASE("pin T15: a pinned file survives its sender's table closing", "[pin]")
{
    PinTables tables;
    Files::OpenFile* file = nullptr;
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    Files::CloseAll(&tables.first);
    const uint64_t installed = Files::Install(&tables.second, file, 0);
    REQUIRE_FALSE(User::IsSyscallError(installed));
    REQUIRE(Files::KindOf(&tables.second, installed) == Files::Kind::Pipe);
    // The reader went with the table, so the write fails for want of a reader; a revoked end
    // would fail with a bad descriptor instead.
    REQUIRE(Files::Write(&tables.second, installed, "x", 1) == User::SyscallErrorBrokenPipe);
}

TEST_CASE("pin T15: Unpin ends the last reference outside every lock", "[pin]")
{
    PinTables tables;
    Files::OpenFile* file = nullptr;
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    REQUIRE(Files::Close(&tables.first, tables.writer) == 0);
    REQUIRE_FALSE(PipeEnded(&tables.first, tables.reader));
    Files::Unpin(file);
    REQUIRE(PipeEnded(&tables.first, tables.reader));
    // While another descriptor remains, an unpin closes nothing.
    PinTables again;
    Files::OpenFile* second = nullptr;
    REQUIRE(Files::Pin(&again.first, again.writer, &second) == 0);
    Files::Unpin(second);
    REQUIRE_FALSE(PipeEnded(&again.first, again.reader));
}

TEST_CASE("pin T15: local sockets are refused, and bad descriptors", "[pin]")
{
    PinTables tables;
    Files::OpenFile* file = nullptr;
    const uint64_t socket = Files::CreateLocalSocket(&tables.first, 0);
    REQUIRE_FALSE(User::IsSyscallError(socket));
    uint64_t ends[2];
    REQUIRE(Files::CreateLocalSocketPair(&tables.first, 0, 1, &ends[0], &ends[1]) == 0);
    REQUIRE(Files::Pin(&tables.first, socket, &file) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Pin(&tables.first, ends[0], &file) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Pin(&tables.first, ends[1], &file) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Pin(&tables.first, 200, &file) == User::SyscallErrorBadDescriptor);
    REQUIRE(Files::Pin(&tables.first, 31, &file) == User::SyscallErrorBadDescriptor);
    REQUIRE(Files::Pin(&tables.first, UINT64_MAX, &file) == User::SyscallErrorBadDescriptor);
    REQUIRE(Files::PinnedCount() == tables.pins);
    // Other kinds pass: a console, a pipe's read end, a memory object.
    const uint64_t object = Files::CreateMemoryObject(&tables.first, 0);
    REQUIRE_FALSE(User::IsSyscallError(object));
    for (const uint64_t descriptor : {static_cast<uint64_t>(User::StandardOutput), tables.reader,
                                      object})
    {
        REQUIRE(Files::Pin(&tables.first, descriptor, &file) == 0);
        Files::Unpin(file);
    }
}

TEST_CASE("pin T15: Install takes the lowest free descriptor with the flags asked for", "[pin]")
{
    PinTables tables;
    const uint64_t extra = Files::Duplicate(&tables.second, User::StandardOutput, 10, 0);
    REQUIRE(extra == 10);
    Files::OpenFile* file = nullptr;
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    // Free slots in the second table start at 3.
    const uint64_t one = Files::Install(&tables.second, file, 0);
    REQUIRE(one == 3);
    REQUIRE(Files::DescriptorFlags(&tables.second, one, false, 0) == 0);
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    const uint64_t two = Files::Install(&tables.second, file, User::DescriptorCloseOnExec);
    REQUIRE(two == 4);
    REQUIRE(Files::DescriptorFlags(&tables.second, two, false, 0) == User::DescriptorCloseOnExec);
    // A closed number is the next to be used.
    REQUIRE(Files::Close(&tables.second, one) == 0);
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    REQUIRE(Files::Install(&tables.second, file, 0) == 3);
}

TEST_CASE("pin T15: a full table keeps the file pinned for the caller to unpin", "[pin]")
{
    PinTables tables;
    Files::OpenFile* file = nullptr;
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    tables.second.soft_limit = static_cast<uint32_t>(Files::CountOpen(&tables.second));
    REQUIRE(Files::Install(&tables.second, file, 0) == User::SyscallErrorTooManyOpenFiles);
    REQUIRE(Files::PinnedCount() == tables.pins + 1);
    REQUIRE(Files::Close(&tables.first, tables.writer) == 0);
    REQUIRE_FALSE(PipeEnded(&tables.first, tables.reader));
    Files::Unpin(file);
    REQUIRE(Files::PinnedCount() == tables.pins);
    REQUIRE(PipeEnded(&tables.first, tables.reader));
}

TEST_CASE("pin T15: at most 4096 files are in flight in the system", "[pin]")
{
    PinTables tables;
    std::vector<Files::OpenFile*> pinned;
    Files::OpenFile* file = nullptr;
    while (Files::PinnedCount() < User::MaximumInFlightDescriptors)
    {
        REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
        pinned.push_back(file);
    }
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == User::SyscallErrorTooManyReferences);
    REQUIRE(Files::PinnedCount() == User::MaximumInFlightDescriptors);
    Files::Unpin(pinned.back());
    pinned.pop_back();
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    pinned.push_back(file);
    REQUIRE(Files::Install(&tables.second, pinned.back(), 0) == 3);
    pinned.pop_back();
    REQUIRE(Files::Pin(&tables.first, tables.writer, &file) == 0);
    pinned.push_back(file);
    for (Files::OpenFile* each : pinned)
    {
        Files::Unpin(each);
    }
}

TEST_CASE("pin T15: pins, installs and closes of one file race without a leak or a revoke",
          "[pin][concurrency]")
{
    PinTables tables;
    constexpr int Threads = 4;
    constexpr int Rounds = 600;
    std::atomic<int> failures{0};
    std::vector<std::thread> workers;
    for (int worker = 0; worker < Threads; ++worker)
    {
        workers.emplace_back(
            [&, worker]
            {
                for (int round = 0; round < Rounds; ++round)
                {
                    const uint64_t copy = Files::Duplicate(&tables.first, tables.writer, 0, 0);
                    Files::OpenFile* file = nullptr;
                    if (User::IsSyscallError(copy) || Files::Pin(&tables.first, copy, &file) != 0)
                    {
                        ++failures;
                        continue;
                    }
                    // The copy is the descriptor in flight; closing it leaves the pin alone.
                    Files::Close(&tables.first, copy);
                    if ((round + worker) % 2 == 0)
                    {
                        const uint64_t installed = Files::Install(&tables.second, file, 0);
                        if (User::IsSyscallError(installed))
                        {
                            Files::Unpin(file);
                        }
                        else
                        {
                            failures += Files::Write(&tables.second, installed, "x", 1) == 1 ? 0 : 1;
                            Files::Close(&tables.second, installed);
                        }
                    }
                    else
                    {
                        Files::Unpin(file);
                    }
                    // The original write end is still open, so the stream never ends.
                    char byte;
                    failures += Files::Read(&tables.first, tables.reader, &byte, 1, Interrupt) == 0;
                }
            });
    }
    for (std::thread& worker : workers)
    {
        worker.join();
    }
    REQUIRE(failures == 0);
    REQUIRE(Files::PinnedCount() == tables.pins);
    REQUIRE(Files::Close(&tables.first, tables.writer) == 0);
    REQUIRE(PipeEnded(&tables.first, tables.reader));
}

TEST_CASE("inherit bound: descriptor 3, a pipe, sockets and a memory object cross exactly below it",
          "[pin][inherit]")
{
    PinTables tables;
    // The fixture's pipe holds 3 and 4, so 3 is surely open.
    REQUIRE(tables.reader == 3);
    REQUIRE(tables.writer == 4);
    uint64_t ends[2];
    REQUIRE(Files::CreateLocalSocketPair(&tables.first, 0, 1, &ends[0], &ends[1]) == 0);
    REQUIRE(ends[0] == 5);
    REQUIRE(ends[1] == 6);
    const uint64_t listener = Files::CreateLocalSocket(&tables.first, 0);
    REQUIRE(listener == 7);
    const uint64_t object = Files::CreateMemoryObject(&tables.first, 0);
    REQUIRE(object == 8);
    const uint64_t closing = Files::CreateMemoryObject(&tables.first, User::MemoryObjectCloseOnExec);
    REQUIRE(closing == 9);

    const Files::Kind expected[] = {Files::Kind::Terminal,    Files::Kind::Terminal,
                                    Files::Kind::Terminal,    Files::Kind::Pipe,
                                    Files::Kind::Pipe,        Files::Kind::LocalSocket,
                                    Files::Kind::LocalSocket, Files::Kind::LocalSocket,
                                    Files::Kind::Memory,      Files::Kind::None};
    for (uint32_t bound = 0; bound <= 12; ++bound)
    {
        INFO("bound " << bound);
        Files::Table child{};
        REQUIRE(Files::Inherit(&child, &tables.first, bound));
        for (uint32_t descriptor = 0; descriptor < 12; ++descriptor)
        {
            INFO("descriptor " << descriptor);
            const Files::Kind want = descriptor < bound && descriptor < 10
                                         ? expected[descriptor]
                                         : Files::Kind::None;
            REQUIRE(Files::KindOf(&child, descriptor) == want);
        }
        Files::CloseAll(&child);
    }
    // Closing the children's shares did not close the parent's.
    REQUIRE(Files::KindOf(&tables.first, 3) == Files::Kind::Pipe);
    REQUIRE(Files::KindOf(&tables.first, 8) == Files::Kind::Memory);
}

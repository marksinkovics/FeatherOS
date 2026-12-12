#include <catch2/catch_test_macros.hpp>

#include "kernel/accounts.h"
#include "kernel/files.h"
#include "kernel/ipc/local_socket.h"
#include "kernel/ipc/local_socket_calls.h"
#include "kernel/memory/user_copy.h"
#include "kernel/scheduler.h"
#include "kernel/security/credentials.h"
#include "support/heap_failure.h"
#include "support/scheduler_stubs.h"
#include "user/syscall_abi.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

namespace LS = FeatherOS::LocalSockets;
namespace Calls = FeatherOS::LocalSockets::Calls;
namespace Files = FeatherOS::Files;
namespace User = FeatherOS::User;
namespace Security = FeatherOS::Security;
using LS::Endpoint;

bool Interrupt()
{
    return true;
}

bool IsError(uint64_t value)
{
    return User::IsSyscallError(value);
}

std::string Abstract(const std::string& tail)
{
    return std::string(1, '\0') + tail;
}

// Every test starts and ends with no ring and no name taken that it did not release.
struct Accounting
{
    Accounting() : buffers(LS::BuffersInUse()), names(LS::NamesInUse()), pins(Files::PinnedCount())
    {
        TestScheduler::Reset();
    }
    ~Accounting()
    {
        TestScheduler::on_wait = nullptr;
        LS::SetFileRelease(nullptr);
        CHECK(LS::BuffersInUse() == buffers);
        CHECK(LS::NamesInUse() == names);
        CHECK(Files::PinnedCount() == pins);
    }
    uint32_t buffers;
    uint32_t names;
    uint32_t pins;
};

uint64_t SendText(Endpoint* endpoint, const std::string& text, bool nonblocking = true,
                  LS::InterruptCheck check = nullptr)
{
    return LS::Send(endpoint, text.data(), text.size(), nullptr, 0, check, nonblocking);
}

// What is queued, up to capacity, without waiting.
std::string ReceiveText(Endpoint* endpoint, size_t capacity = 100000)
{
    std::string text(capacity, '\0');
    const uint64_t count =
        LS::Receive(endpoint, text.data(), capacity, nullptr, nullptr, nullptr, true);
    REQUIRE_FALSE(IsError(count));
    text.resize(count);
    return text;
}

uint64_t ReceiveStatus(Endpoint* endpoint)
{
    char byte;
    return LS::Receive(endpoint, &byte, 1, nullptr, nullptr, nullptr, true);
}

struct Pair
{
    Pair()
    {
        REQUIRE(LS::CreatePair(7, &first, &second) == 0);
    }
    ~Pair()
    {
        if (first != nullptr)
        {
            LS::Close(first);
        }
        if (second != nullptr)
        {
            LS::Close(second);
        }
    }
    Endpoint* first = nullptr;
    Endpoint* second = nullptr;
};

User::PeerCredentials Peer(uint64_t process, uint64_t rights = User::RightsAll,
                           uint32_t user = 1000)
{
    User::PeerCredentials peer{};
    peer.process = process;
    peer.rights = rights;
    peer.user = user;
    peer.group = user;
    peer.real_user = user;
    return peer;
}

Endpoint* NewListener(const std::string& name, uint64_t backlog = 16, uint64_t owner = 5)
{
    Endpoint* endpoint = LS::Create();
    REQUIRE(endpoint != nullptr);
    REQUIRE(LS::Bind(endpoint, name.data(), name.size()) == 0);
    REQUIRE(LS::Listen(endpoint, backlog, Peer(owner)) == 0);
    return endpoint;
}

uint64_t ConnectTo(Endpoint* endpoint, const std::string& name, bool nonblocking = true,
                   LS::InterruptCheck check = nullptr)
{
    return LS::Connect(endpoint, name.data(), name.size(), Peer(9), check, nonblocking);
}

Endpoint* AcceptFrom(Endpoint* listener)
{
    Endpoint* connection = nullptr;
    REQUIRE(LS::Accept(listener, &connection, nullptr, true) == 0);
    REQUIRE(connection != nullptr);
    return connection;
}

void* Fake(uintptr_t id)
{
    return reinterpret_cast<void*>(id);
}

} // namespace

TEST_CASE("local sockets T10: the byte queue fills, wraps and reads in parts", "[local_socket]")
{
    LS::ByteQueue queue;
    REQUIRE_FALSE(queue.Allocated());
    REQUIRE(queue.Space() == 0);
    REQUIRE(queue.Write("x", 1, nullptr, 0) == 0);
    REQUIRE(queue.Allocate());
    REQUIRE(queue.Space() == LS::BufferSize);
    std::vector<uint8_t> data(3 * LS::BufferSize);
    for (size_t index = 0; index < data.size(); ++index)
    {
        data[index] = static_cast<uint8_t>(index * 7 + index / 251);
    }
    void* files[LS::MaximumFiles];
    uint32_t count = 99;
    std::vector<uint8_t> out(LS::BufferSize);

    // Full: the write takes what fits and the next takes nothing.
    REQUIRE(queue.Write(data.data(), data.size(), nullptr, 0) == LS::BufferSize);
    REQUIRE(queue.Size() == LS::BufferSize);
    REQUIRE(queue.Space() == 0);
    REQUIRE(queue.Write(data.data(), 1, nullptr, 0) == 0);
    REQUIRE(queue.Read(out.data(), 1000, files, &count) == 1000);
    REQUIRE(count == 0);
    REQUIRE(memcmp(out.data(), data.data(), 1000) == 0);
    REQUIRE(queue.Read(out.data(), LS::BufferSize, files, &count) == LS::BufferSize - 1000);
    REQUIRE(memcmp(out.data(), data.data() + 1000, LS::BufferSize - 1000) == 0);
    REQUIRE(queue.Read(out.data(), 10, files, &count) == 0);

    // A write that wraps the end of the ring, then a read that does.
    uint64_t stream = LS::BufferSize;
    REQUIRE(queue.Write(data.data() + stream, 60000, nullptr, 0) == 60000);
    REQUIRE(queue.Read(out.data(), 50000, files, &count) == 50000);
    REQUIRE(memcmp(out.data(), data.data() + stream, 50000) == 0);
    REQUIRE(queue.Write(data.data() + stream + 60000, 30000, nullptr, 0) == 30000);
    REQUIRE(queue.Size() == 40000);
    // In parts that end inside and across the wrap.
    uint64_t at = stream + 50000;
    for (const uint64_t part : {10000, 5000, 1000, 8000, 16000})
    {
        REQUIRE(queue.Read(out.data(), part, files, &count) == part);
        uint64_t bad = 0;
        while (bad < part && out[bad] == data[at + bad])
        {
            ++bad;
        }
        INFO("part " << part << " at " << at);
        REQUIRE(bad == part);
        at += part;
    }
    REQUIRE(queue.Size() == 0);
    REQUIRE(queue.Read(out.data(), 10, files, &count) == 0);
    queue.Free();
    REQUIRE_FALSE(queue.Allocated());
}

TEST_CASE("local sockets T10: 200000 random writes and reads against a model", "[local_socket]")
{
    LS::ByteQueue queue;
    REQUIRE(queue.Allocate());
    std::mt19937_64 random(0xFEA7);
    std::deque<uint8_t> model;
    // Absolute position of a carrying message's first byte -> its files.
    std::map<uint64_t, std::vector<void*>> records;
    uint64_t written = 0;
    uint64_t consumed = 0;
    uintptr_t next_file = 1;
    std::vector<uint8_t> buffer(1024);
    for (int step = 0; step < 200000; ++step)
    {
        // Long runs that mostly write fill the ring, and runs that mostly read empty it.
        const bool filling = step / 5000 % 2 == 0;
        if (random() % 4 < (filling ? 3U : 1U))
        {
            const uint64_t length = random() % 600;
            for (uint64_t index = 0; index < length; ++index)
            {
                buffer[index] = static_cast<uint8_t>(random());
            }
            std::vector<void*> files;
            if (length > 0 && random() % 6 == 0)
            {
                const uint32_t count = 1 + static_cast<uint32_t>(random() % LS::MaximumFiles);
                for (uint32_t index = 0; index < count; ++index)
                {
                    files.push_back(Fake(next_file++));
                }
            }
            const bool blocked = !files.empty() && (queue.FreeAttachments() == 0 ||
                                                    queue.Space() == 0);
            const uint64_t space = LS::BufferSize - model.size();
            const uint64_t expected = blocked ? 0 : (length < space ? length : space);
            const uint64_t stored = queue.Write(buffer.data(), length, files.data(),
                                                static_cast<uint32_t>(files.size()));
            REQUIRE(stored == expected);
            if (stored > 0 && !files.empty())
            {
                records[written] = files;
            }
            model.insert(model.end(), buffer.begin(),
                         buffer.begin() + static_cast<std::ptrdiff_t>(stored));
            written += stored;
        }
        else
        {
            const uint64_t capacity = random() % 800;
            uint64_t expected = capacity < model.size() ? capacity : model.size();
            auto record = records.lower_bound(consumed);
            const bool takes = record != records.end() && record->first == consumed;
            auto next = takes ? std::next(record) : record;
            if (next != records.end() && next->first - consumed < expected)
            {
                expected = next->first - consumed;
            }
            void* files[LS::MaximumFiles];
            uint32_t count = 77;
            const uint64_t got = queue.Read(buffer.data(), capacity, files, &count);
            REQUIRE(got == expected);
            bool same = true;
            for (uint64_t index = 0; index < got; ++index)
            {
                same = same && buffer[index] == model.front();
                model.pop_front();
            }
            REQUIRE(same);
            if (takes && got > 0)
            {
                REQUIRE(count == record->second.size());
                REQUIRE(std::equal(record->second.begin(), record->second.end(), files));
                records.erase(record);
            }
            else
            {
                REQUIRE(count == 0);
            }
            consumed += got;
        }
        REQUIRE(queue.Size() == model.size());
    }
    queue.Free();
}

TEST_CASE("local sockets T13: a read stops before the next carrying message", "[local_socket]")
{
    LS::ByteQueue queue;
    REQUIRE(queue.Allocate());
    void* first[2] = {Fake(1), Fake(2)};
    void* second[1] = {Fake(3)};
    REQUIRE(queue.Write("aaaa", 4, nullptr, 0) == 4);
    REQUIRE(queue.Write("bbbb", 4, first, 2) == 4);
    REQUIRE(queue.Write("cc", 2, nullptr, 0) == 2);
    REQUIRE(queue.Write("dddd", 4, second, 1) == 4);
    REQUIRE(queue.Write("e", 0, second, 1) == 0);
    char out[64];
    void* files[LS::MaximumFiles];
    uint32_t count = 0;
    // Plain bytes first, up to the first byte that carries files.
    REQUIRE(queue.Read(out, 64, files, &count) == 4);
    REQUIRE(count == 0);
    // The carrying message with the plain bytes after it, but not the next carrying message.
    REQUIRE(queue.Read(out, 64, files, &count) == 6);
    REQUIRE(std::string(out, 6) == "bbbbcc");
    REQUIRE(count == 2);
    REQUIRE(files[0] == first[0]);
    REQUIRE(files[1] == first[1]);
    REQUIRE(queue.Read(out, 2, files, &count) == 2);
    REQUIRE(count == 1);
    REQUIRE(queue.Read(out, 64, files, &count) == 2);
    REQUIRE(count == 0);
    REQUIRE(queue.Size() == 0);
    queue.Free();
}

TEST_CASE("local sockets T11: names bind, collide, free and have limits", "[local_socket]")
{
    LS::NameTable table;
    int a = 0;
    int b = 0;
    const std::string alpha = Abstract("alpha");
    REQUIRE(table.Bind(alpha.data(), alpha.size(), &a) == LS::NameTable::Result::Bound);
    REQUIRE(table.Bind(alpha.data(), alpha.size(), &b) == LS::NameTable::Result::InUse);
    REQUIRE(table.Find(alpha.data(), alpha.size()) == &a);
    // A prefix, an extension and a name with a zero inside are other names.
    REQUIRE(table.Find(alpha.data(), alpha.size() - 1) == nullptr);
    const std::string longer = alpha + std::string(1, '\0') + "x";
    REQUIRE(table.Find(longer.data(), longer.size()) == nullptr);
    REQUIRE(table.Bind(longer.data(), longer.size(), &b) == LS::NameTable::Result::Bound);
    REQUIRE(table.Count() == 2);
    table.Release(&a);
    REQUIRE(table.Find(alpha.data(), alpha.size()) == nullptr);
    REQUIRE(table.Bind(alpha.data(), alpha.size(), &b) == LS::NameTable::Result::Bound);
    table.Release(&b);
    REQUIRE(table.Count() == 0);
    const std::string longest = std::string(1, '\0') + std::string(LS::MaximumNameLength - 1, 'z');
    REQUIRE(longest.size() == LS::MaximumNameLength);
    REQUIRE(table.Bind(longest.data(), longest.size(), &a) == LS::NameTable::Result::Bound);
    const std::string too_long = longest + "z";
    REQUIRE(table.Bind(too_long.data(), too_long.size(), &b) == LS::NameTable::Result::Invalid);
    REQUIRE(table.Bind(alpha.data(), 0, &b) == LS::NameTable::Result::Invalid);
    REQUIRE(table.Bind(alpha.data(), alpha.size(), nullptr) == LS::NameTable::Result::Invalid);
    // One zero byte alone is a name.
    REQUIRE(table.Bind("", 1, &b) == LS::NameTable::Result::Bound);
    table.Release(&a);
    table.Release(&b);
    std::vector<int> owners(LS::MaximumNames + 1);
    for (uint32_t index = 0; index < LS::MaximumNames; ++index)
    {
        const std::string name = Abstract(std::to_string(index));
        REQUIRE(table.Bind(name.data(), name.size(), &owners[index]) ==
                LS::NameTable::Result::Bound);
    }
    const std::string extra = Abstract("extra");
    REQUIRE(table.Bind(extra.data(), extra.size(), &owners[LS::MaximumNames]) ==
            LS::NameTable::Result::Full);
    table.Release(&owners[5]);
    REQUIRE(table.Bind(extra.data(), extra.size(), &owners[LS::MaximumNames]) ==
            LS::NameTable::Result::Bound);
}

TEST_CASE("local sockets T11: bind refuses bad names and a second bind, and frees on close",
          "[local_socket]")
{
    Accounting accounting;
    Endpoint* first = LS::Create();
    Endpoint* second = LS::Create();
    const std::string name = Abstract("job");
    REQUIRE(LS::Bind(first, "/tmp/x", 6) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Bind(first, name.data(), 0) == User::SyscallErrorInvalidArgument);
    const std::string over = Abstract(std::string(LS::MaximumNameLength, 'q'));
    REQUIRE(LS::Bind(first, over.data(), over.size()) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Bind(first, name.data(), name.size()) == 0);
    REQUIRE(LS::NamesInUse() == accounting.names + 1);
    REQUIRE(LS::Bind(first, name.data(), name.size()) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Bind(second, name.data(), name.size()) == User::SyscallErrorAddressInUse);
    LS::Close(first);
    REQUIRE(LS::NamesInUse() == accounting.names);
    REQUIRE(LS::Bind(second, name.data(), name.size()) == 0);
    char buffer[LS::MaximumNameLength];
    uint32_t length = 0;
    REQUIRE(LS::Name(second, false, buffer, &length) == 0);
    REQUIRE(std::string(buffer, length) == name);
    REQUIRE(LS::Name(second, true, buffer, &length) == User::SyscallErrorNotConnected);
    LS::Close(second);
}

TEST_CASE("local sockets T12: a connection is made at once and the client may write first",
          "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("service");
    Endpoint* listener = NewListener(name);
    Endpoint* client = LS::Create();
    REQUIRE(ConnectTo(client, name) == 0);
    REQUIRE(SendText(client, "hello before accept") == 19);
    REQUIRE(ReceiveStatus(listener) == User::SyscallErrorNotConnected);
    Endpoint* server = AcceptFrom(listener);
    REQUIRE(ReceiveText(server) == "hello before accept");
    REQUIRE(SendText(server, "reply") == 5);
    REQUIRE(ReceiveText(client) == "reply");
    char buffer[LS::MaximumNameLength];
    uint32_t length = 99;
    REQUIRE(LS::Name(client, true, buffer, &length) == 0);
    REQUIRE(std::string(buffer, length) == name);
    REQUIRE(LS::Name(server, false, buffer, &length) == 0);
    REQUIRE(std::string(buffer, length) == name);
    // An unnamed client has no name for the server to see.
    REQUIRE(LS::Name(server, true, buffer, &length) == 0);
    REQUIRE(length == 0);
    uint64_t process = 0;
    REQUIRE(LS::PeerProcess(client, &process) == 0);
    REQUIRE(process == 5);
    REQUIRE(LS::PeerProcess(server, &process) == 0);
    REQUIRE(process == 9);
    LS::Close(server);
    LS::Close(client);
    LS::Close(listener);
}

TEST_CASE("local sockets T12: a named client's name is the server's peer name", "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("service");
    const std::string own = Abstract("caller");
    Endpoint* listener = NewListener(name);
    Endpoint* client = LS::Create();
    REQUIRE(LS::Bind(client, own.data(), own.size()) == 0);
    REQUIRE(ConnectTo(client, name) == 0);
    Endpoint* server = AcceptFrom(listener);
    char buffer[LS::MaximumNameLength];
    uint32_t length = 0;
    REQUIRE(LS::Name(server, true, buffer, &length) == 0);
    REQUIRE(std::string(buffer, length) == own);
    // The client's name stays bound until it closes, and binding it again is refused.
    Endpoint* other = LS::Create();
    REQUIRE(LS::Bind(other, own.data(), own.size()) == User::SyscallErrorAddressInUse);
    LS::Close(other);
    LS::Close(client);
    Endpoint* later = LS::Create();
    REQUIRE(LS::Bind(later, own.data(), own.size()) == 0);
    REQUIRE(LS::Name(server, true, buffer, &length) == 0);
    REQUIRE(std::string(buffer, length) == own);
    LS::Close(later);
    LS::Close(server);
    LS::Close(listener);
}

TEST_CASE("local sockets T12: the backlog holds 1 to 16 and a full one waits or fails",
          "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("full");
    struct Case
    {
        uint64_t asked;
        uint32_t limit;
    };
    for (const Case entry : {Case{0, 1}, Case{1, 1}, Case{2, 2}, Case{5, 5}, Case{16, 16},
                             Case{17, 16}, Case{1000, 16}})
    {
        Endpoint* listener = NewListener(name, entry.asked);
        std::vector<Endpoint*> clients;
        for (uint32_t index = 0; index < entry.limit; ++index)
        {
            clients.push_back(LS::Create());
            REQUIRE(ConnectTo(clients.back(), name) == 0);
        }
        Endpoint* refused = LS::Create();
        REQUIRE(ConnectTo(refused, name) == User::SyscallErrorWouldBlock);
        // Still unconnected: the failed connect left nothing behind.
        REQUIRE(SendText(refused, "x") == User::SyscallErrorNotConnected);
        REQUIRE(LS::PollEvents(listener) == User::PollReadable);
        Endpoint* accepted = AcceptFrom(listener);
        REQUIRE(ConnectTo(refused, name) == 0);
        REQUIRE(ConnectTo(clients[0], name) == User::SyscallErrorAlreadyConnected);
        LS::Close(accepted);
        while (true)
        {
            Endpoint* connection = nullptr;
            if (LS::Accept(listener, &connection, nullptr, true) != 0)
            {
                break;
            }
            LS::Close(connection);
        }
        LS::Close(refused);
        for (Endpoint* client : clients)
        {
            LS::Close(client);
        }
        LS::Close(listener);
    }
}

TEST_CASE("local sockets T12: connect, listen and accept refuse what does not fit",
          "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("rules");
    Endpoint* socket = LS::Create();
    REQUIRE(ConnectTo(socket, name) == User::SyscallErrorConnectionRefused);
    REQUIRE(LS::Listen(socket, 4, Peer(1)) == User::SyscallErrorInvalidArgument);
    Endpoint* connection = nullptr;
    REQUIRE(LS::Accept(socket, &connection, nullptr, true) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Bind(socket, name.data(), name.size()) == 0);
    // Bound, not listening yet: nobody to connect to.
    Endpoint* client = LS::Create();
    REQUIRE(ConnectTo(client, name) == User::SyscallErrorConnectionRefused);
    REQUIRE(LS::Accept(socket, &connection, nullptr, true) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Listen(socket, 4, Peer(1)) == 0);
    REQUIRE(LS::Listen(socket, 2, Peer(1)) == 0);
    REQUIRE(ConnectTo(socket, name) == User::SyscallErrorInvalidArgument);
    REQUIRE(ConnectTo(client, "x", true) == User::SyscallErrorInvalidArgument);
    REQUIRE(ConnectTo(client, name) == 0);
    REQUIRE(LS::Listen(client, 4, Peer(1)) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Bind(client, name.data(), name.size()) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Accept(client, &connection, nullptr, true) == User::SyscallErrorInvalidArgument);
    REQUIRE(LS::Accept(socket, &connection, nullptr, true) == 0);
    LS::Close(connection);
    REQUIRE(LS::Accept(socket, &connection, nullptr, true) == User::SyscallErrorWouldBlock);
    LS::Close(client);
    LS::Close(socket);
}

TEST_CASE("local sockets T12: a blocked connect wakes when a connection is accepted",
          "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("wait");
    Endpoint* listener = NewListener(name, 1);
    Endpoint* first = LS::Create();
    REQUIRE(ConnectTo(first, name) == 0);
    Endpoint* second = LS::Create();
    Endpoint* accepted = nullptr;
    TestScheduler::on_wait = [&]
    {
        TestScheduler::on_wait = nullptr;
        accepted = AcceptFrom(listener);
    };
    REQUIRE(ConnectTo(second, name, false) == 0);
    REQUIRE(TestScheduler::wait_count == 1);
    REQUIRE(accepted != nullptr);
    LS::Close(accepted);
    LS::Close(AcceptFrom(listener));
    LS::Close(first);
    LS::Close(second);
    LS::Close(listener);
}

TEST_CASE("local sockets T12: a blocked connect ends when the listener closes or on interrupt",
          "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("closing");
    Endpoint* listener = NewListener(name, 1);
    Endpoint* first = LS::Create();
    REQUIRE(ConnectTo(first, name) == 0);
    Endpoint* second = LS::Create();
    REQUIRE(ConnectTo(second, name, false, Interrupt) == User::SyscallErrorInterrupted);
    TestScheduler::on_wait = [&]
    {
        TestScheduler::on_wait = nullptr;
        LS::Close(listener);
    };
    REQUIRE(ConnectTo(second, name, false) == User::SyscallErrorConnectionRefused);
    REQUIRE(LS::NamesInUse() == accounting.names);
    // The client that was in the backlog sees a hang-up.
    REQUIRE(ReceiveStatus(first) == 0);
    REQUIRE(SendText(first, "x") == User::SyscallErrorBrokenPipe);
    LS::Close(first);
    LS::Close(second);
}

TEST_CASE("local sockets T12: a blocked accept wakes when a client connects", "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("accepting");
    Endpoint* listener = NewListener(name);
    Endpoint* client = LS::Create();
    TestScheduler::on_wait = [&]
    {
        TestScheduler::on_wait = nullptr;
        REQUIRE(ConnectTo(client, name) == 0);
    };
    Endpoint* connection = nullptr;
    REQUIRE(LS::Accept(listener, &connection, nullptr, false) == 0);
    REQUIRE(TestScheduler::wait_count == 1);
    REQUIRE(SendText(client, "x") == 1);
    REQUIRE(ReceiveText(connection) == "x");
    REQUIRE(LS::Accept(listener, &connection, Interrupt, false) ==
            User::SyscallErrorInterrupted);
    LS::Revoke(listener);
    REQUIRE(LS::Accept(listener, &connection, nullptr, false) == User::SyscallErrorBadDescriptor);
    LS::Close(connection);
    LS::Close(client);
    LS::Close(listener);
}

TEST_CASE("local sockets T12: after the peer closes the queued bytes are read, then 0",
          "[local_socket]")
{
    Accounting accounting;
    for (int closer = 0; closer < 2; ++closer)
    {
        Pair pair;
        Endpoint* closing = closer == 0 ? pair.first : pair.second;
        Endpoint* staying = closer == 0 ? pair.second : pair.first;
        REQUIRE(SendText(closing, "last words") == 10);
        REQUIRE(SendText(staying, "ignored") == 7);
        LS::Close(closing);
        (closer == 0 ? pair.first : pair.second) = nullptr;
        REQUIRE(ReceiveText(staying, 4) == "last");
        REQUIRE(ReceiveText(staying) == " words");
        REQUIRE(ReceiveStatus(staying) == 0);
        REQUIRE(ReceiveStatus(staying) == 0);
        REQUIRE(SendText(staying, "x") == User::SyscallErrorBrokenPipe);
        REQUIRE(LS::PollEvents(staying) ==
                (User::PollReadable | User::PollHangUp | User::PollError));
        char buffer[LS::MaximumNameLength];
        uint32_t length = 0;
        // Still connected, as far as names and peers go.
        uint64_t process = 0;
        REQUIRE(LS::PeerProcess(staying, &process) == 0);
        REQUIRE(process == 7);
        REQUIRE(LS::Name(staying, true, buffer, &length) == 0);
    }
}

TEST_CASE("local sockets T12: shutdown ends each direction", "[local_socket]")
{
    Accounting accounting;
    Pair pair;
    REQUIRE(LS::Shutdown(pair.first, 7) == User::SyscallErrorInvalidArgument);
    REQUIRE(SendText(pair.first, "data") == 4);
    REQUIRE(LS::Shutdown(pair.first, User::SocketShutdownWrite) == 0);
    // The peer reads what was sent, then the end of the stream; its own direction still works.
    REQUIRE(ReceiveText(pair.second) == "data");
    REQUIRE(ReceiveStatus(pair.second) == 0);
    REQUIRE(SendText(pair.first, "x") == User::SyscallErrorBrokenPipe);
    REQUIRE(SendText(pair.second, "back") == 4);
    REQUIRE(ReceiveText(pair.first) == "back");
    // Half-closed is neither an error nor a hang-up: the sender can still wait for the reply.
    REQUIRE(LS::PollEvents(pair.first) == User::PollWritable);
    REQUIRE(LS::PollEvents(pair.second) == (User::PollReadable | User::PollWritable));
    REQUIRE(LS::Shutdown(pair.second, User::SocketShutdownRead) == 0);
    REQUIRE(SendText(pair.first, "y") == User::SyscallErrorBrokenPipe);
    REQUIRE(ReceiveStatus(pair.second) == 0);
    REQUIRE(LS::Shutdown(pair.first, User::SocketShutdownBoth) == 0);
    REQUIRE((LS::PollEvents(pair.first) & User::PollHangUp) != 0);
    REQUIRE((LS::PollEvents(pair.second) & User::PollHangUp) == 0);
    Endpoint* loose = LS::Create();
    REQUIRE(LS::Shutdown(loose, User::SocketShutdownBoth) == User::SyscallErrorNotConnected);
    LS::Close(loose);
}

TEST_CASE("local sockets T12: send waits for room, partial and interrupted sends count",
          "[local_socket]")
{
    Accounting accounting;
    Pair pair;
    const std::string block(10000, 'k');
    uint64_t sent = 0;
    while (sent < LS::BufferSize)
    {
        const uint64_t piece = SendText(pair.first, block);
        REQUIRE_FALSE(IsError(piece));
        sent += piece;
    }
    REQUIRE(sent == LS::BufferSize);
    REQUIRE(SendText(pair.first, "x") == User::SyscallErrorWouldBlock);
    REQUIRE((LS::PollEvents(pair.first) & User::PollWritable) == 0);
    REQUIRE(LS::PollEvents(pair.second) == (User::PollReadable | User::PollWritable));
    REQUIRE(ReceiveText(pair.second, 100).size() == 100);
    // Room, but less than the poll threshold: not writable yet, though a send would fit.
    REQUIRE((LS::PollEvents(pair.first) & User::PollWritable) == 0);
    REQUIRE(SendText(pair.first, std::string(100, 'j')) == 100);
    REQUIRE(ReceiveText(pair.second, LS::WritableSpace).size() == LS::WritableSpace);
    REQUIRE((LS::PollEvents(pair.first) & User::PollWritable) != 0);
    REQUIRE(ReceiveText(pair.second).size() == LS::BufferSize - LS::WritableSpace);

    // A blocking send of three buffers is fed by the reader through the wait.
    const std::string big(3 * LS::BufferSize + 17, 'b');
    uint64_t received = 0;
    TestScheduler::on_wait = [&] { received += ReceiveText(pair.second).size(); };
    REQUIRE(SendText(pair.first, big, false) == big.size());
    REQUIRE(TestScheduler::wait_count == 3);
    TestScheduler::on_wait = nullptr;
    received += ReceiveText(pair.second).size();
    REQUIRE(received == big.size());

    // Interrupted after the first buffer went: the count sent so far, not an error.
    REQUIRE(SendText(pair.first, big, false, Interrupt) == LS::BufferSize);
    REQUIRE(SendText(pair.first, "x", false, Interrupt) == User::SyscallErrorInterrupted);
    REQUIRE(ReceiveText(pair.second).size() == LS::BufferSize);
    // Non-blocking, a send of more than fits takes what fits.
    REQUIRE(SendText(pair.first, big) == LS::BufferSize);
    LS::Revoke(pair.first);
    REQUIRE(SendText(pair.first, "x", false) == User::SyscallErrorBadDescriptor);
}

TEST_CASE("local sockets T12: receive waits for data and ends with the stream", "[local_socket]")
{
    Accounting accounting;
    Pair pair;
    char buffer[16];
    REQUIRE(LS::Receive(pair.first, buffer, 0, nullptr, nullptr, nullptr, true) == 0);
    REQUIRE(ReceiveStatus(pair.first) == User::SyscallErrorWouldBlock);
    REQUIRE(LS::Receive(pair.first, buffer, 16, nullptr, nullptr, Interrupt, false) ==
            User::SyscallErrorInterrupted);
    TestScheduler::on_wait = [&]
    {
        TestScheduler::on_wait = nullptr;
        REQUIRE(SendText(pair.second, "wake") == 4);
    };
    REQUIRE(LS::Receive(pair.first, buffer, 16, nullptr, nullptr, nullptr, false) == 4);
    REQUIRE(TestScheduler::wait_count == 1);
    TestScheduler::on_wait = [&]
    {
        TestScheduler::on_wait = nullptr;
        LS::Shutdown(pair.second, User::SocketShutdownWrite);
    };
    REQUIRE(LS::Receive(pair.first, buffer, 16, nullptr, nullptr, nullptr, false) == 0);
    LS::Revoke(pair.second);
    REQUIRE(LS::Receive(pair.second, buffer, 16, nullptr, nullptr, nullptr, false) ==
            User::SyscallErrorBadDescriptor);
    // A revoked endpoint still returns what is already there.
    REQUIRE(SendText(pair.first, "z") == 1);
    REQUIRE(LS::Receive(pair.second, buffer, 16, nullptr, nullptr, nullptr, false) == 1);
}

TEST_CASE("local sockets T12: poll events in every state", "[local_socket]")
{
    Accounting accounting;
    Endpoint* loose = LS::Create();
    REQUIRE(LS::PollEvents(loose) == User::PollHangUp);
    const std::string name = Abstract("poll");
    REQUIRE(LS::Bind(loose, name.data(), name.size()) == 0);
    REQUIRE(LS::PollEvents(loose) == User::PollHangUp);
    REQUIRE(LS::Listen(loose, 2, Peer(1)) == 0);
    REQUIRE(LS::PollEvents(loose) == 0);
    Endpoint* client = LS::Create();
    REQUIRE(ConnectTo(client, name) == 0);
    REQUIRE(LS::PollEvents(loose) == User::PollReadable);
    REQUIRE(LS::PollEvents(client) == User::PollWritable);
    Endpoint* server = AcceptFrom(loose);
    REQUIRE(LS::PollEvents(loose) == 0);
    REQUIRE(SendText(client, "x") == 1);
    REQUIRE(LS::PollEvents(server) == (User::PollReadable | User::PollWritable));
    REQUIRE(LS::PollEvents(client) == User::PollWritable);
    LS::Close(client);
    REQUIRE(LS::PollEvents(server) ==
            (User::PollReadable | User::PollHangUp | User::PollError));
    LS::Close(server);
    LS::Close(loose);
}

TEST_CASE("local sockets T12: a closed listener hangs up the clients in its backlog",
          "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("gone");
    Endpoint* listener = NewListener(name);
    std::vector<Endpoint*> clients;
    for (int index = 0; index < 4; ++index)
    {
        clients.push_back(LS::Create());
        REQUIRE(ConnectTo(clients.back(), name) == 0);
        REQUIRE(SendText(clients.back(), "queued") == 6);
    }
    REQUIRE(LS::BuffersInUse() == accounting.buffers + 8);
    LS::Close(listener);
    REQUIRE(LS::BuffersInUse() == accounting.buffers + 4);
    for (Endpoint* client : clients)
    {
        REQUIRE(ReceiveStatus(client) == 0);
        REQUIRE(SendText(client, "x") == User::SyscallErrorBrokenPipe);
        REQUIRE((LS::PollEvents(client) & User::PollHangUp) != 0);
        LS::Close(client);
    }
    Endpoint* late = LS::Create();
    REQUIRE(ConnectTo(late, name) == User::SyscallErrorConnectionRefused);
    LS::Close(late);
}

TEST_CASE("local sockets T12: a client that closed before accept still delivers its bytes",
          "[local_socket]")
{
    Accounting accounting;
    const std::string name = Abstract("early");
    Endpoint* listener = NewListener(name);
    Endpoint* client = LS::Create();
    REQUIRE(ConnectTo(client, name) == 0);
    REQUIRE(SendText(client, "short-lived") == 11);
    LS::Close(client);
    Endpoint* server = AcceptFrom(listener);
    REQUIRE(ReceiveText(server) == "short-lived");
    REQUIRE(ReceiveStatus(server) == 0);
    REQUIRE(SendText(server, "x") == User::SyscallErrorBrokenPipe);
    LS::Close(server);
    LS::Close(listener);
}

TEST_CASE("local sockets T12: rings are capped and an allocation failure leaves nothing",
          "[local_socket]")
{
    Accounting accounting;
    {
        FeatherOS::Memory::Testing::FailPlainAllocations fail(LS::BufferSize);
        Endpoint *first = nullptr, *second = nullptr;
        REQUIRE(LS::CreatePair(1, &first, &second) == User::SyscallErrorNoMemory);
        REQUIRE(LS::BuffersInUse() == accounting.buffers);
        const std::string name = Abstract("nomem");
        Endpoint* listener = NewListener(name);
        Endpoint* client = LS::Create();
        REQUIRE(ConnectTo(client, name) == User::SyscallErrorNoMemory);
        REQUIRE(LS::BuffersInUse() == accounting.buffers);
        REQUIRE(SendText(client, "x") == User::SyscallErrorNotConnected);
        LS::Close(client);
        LS::Close(listener);
    }
    std::vector<Endpoint*> endpoints;
    uint64_t result = 0;
    while (result == 0)
    {
        Endpoint *first = nullptr, *second = nullptr;
        result = LS::CreatePair(1, &first, &second);
        if (result == 0)
        {
            endpoints.push_back(first);
            endpoints.push_back(second);
        }
    }
    REQUIRE(result == User::SyscallErrorNoBuffers);
    REQUIRE(LS::BuffersInUse() == LS::MaximumBuffers);
    // A connection needs two rings, and the cap is full.
    const std::string name = Abstract("cap");
    Endpoint* listener = NewListener(name);
    Endpoint* client = LS::Create();
    REQUIRE(ConnectTo(client, name) == User::SyscallErrorNoBuffers);
    LS::Close(endpoints.back());
    endpoints.pop_back();
    REQUIRE(ConnectTo(client, name) == User::SyscallErrorNoBuffers);
    LS::Close(endpoints.back());
    endpoints.pop_back();
    REQUIRE(ConnectTo(client, name) == 0);
    LS::Close(client);
    LS::Close(AcceptFrom(listener));
    LS::Close(listener);
    for (Endpoint* endpoint : endpoints)
    {
        LS::Close(endpoint);
    }
}

TEST_CASE("local sockets T13: files travel with a message and are released when unwanted",
          "[local_socket]")
{
    Accounting accounting;
    static std::vector<void*> released;
    released.clear();
    LS::SetFileRelease([](void* file) { released.push_back(file); });
    Pair pair;
    void* files[2] = {Fake(10), Fake(11)};
    REQUIRE(LS::Send(pair.first, "msg", 3, files, 2, nullptr, true) == 3);
    REQUIRE(LS::Send(pair.first, "", 0, files, 2, nullptr, true) ==
            User::SyscallErrorInvalidArgument);
    void* taken[LS::MaximumFiles];
    uint32_t count = 0;
    char buffer[8];
    REQUIRE(LS::Receive(pair.second, buffer, 8, taken, &count, nullptr, true) == 3);
    REQUIRE(count == 2);
    REQUIRE(taken[0] == files[0]);
    REQUIRE(taken[1] == files[1]);
    // Read without wanting them: released once, bytes delivered.
    REQUIRE(LS::Send(pair.first, "two", 3, files, 2, nullptr, true) == 3);
    REQUIRE(LS::Receive(pair.second, buffer, 8, nullptr, nullptr, nullptr, true) == 3);
    REQUIRE(released == std::vector<void*>({files[0], files[1]}));
    // Queued when the endpoint closes: released with it, once.
    released.clear();
    REQUIRE(LS::Send(pair.first, "three", 5, files, 2, nullptr, true) == 5);
    LS::Close(pair.second);
    pair.second = nullptr;
    REQUIRE(released == std::vector<void*>({files[0], files[1]}));
    // A full queue of carrying messages makes a carrying send wait, a plain one not.
    Pair other;
    for (uint32_t index = 0; index < LS::MaximumAttachments; ++index)
    {
        REQUIRE(LS::Send(other.first, "x", 1, files, 1, nullptr, true) == 1);
    }
    REQUIRE(LS::Send(other.first, "x", 1, files, 1, nullptr, true) == User::SyscallErrorWouldBlock);
    REQUIRE(LS::Send(other.first, "x", 1, nullptr, 0, nullptr, true) == 1);
    released.clear();
}

namespace
{

constexpr uint64_t Base = 0x40000000;
constexpr uint64_t PageSize = 4096;
constexpr uint64_t PageCount = 64;

struct FakeSpace
{
    FakeSpace() : bytes(PageCount * PageSize), mapped(PageCount, true) {}

    FeatherOS::Memory::UserCopy::Target Target()
    {
        return {&lock, this, &Resolve};
    }

    static volatile uint8_t* Resolve(void* context, uint64_t page_address, bool write)
    {
        auto* space = static_cast<FakeSpace*>(context);
        // The nth write lookup from now on fails, as a page unmapped by another thread would.
        if (write && space->writes_before_failure >= 0 && space->writes_before_failure-- == 0)
        {
            return nullptr;
        }
        if (page_address < Base || page_address >= Base + PageCount * PageSize)
        {
            return nullptr;
        }
        const uint64_t page = (page_address - Base) / PageSize;
        return space->mapped[page] ? space->bytes.data() + page * PageSize : nullptr;
    }

    uint8_t* At(uint64_t address)
    {
        return bytes.data() + (address - Base);
    }

    template <typename T> void Put(uint64_t address, const T& value)
    {
        memcpy(At(address), &value, sizeof(T));
    }

    template <typename T> T Get(uint64_t address)
    {
        T value;
        memcpy(&value, At(address), sizeof(T));
        return value;
    }

    FeatherOS::Sync::SpinLock lock;
    std::vector<uint8_t> bytes;
    std::vector<bool> mapped;
    int writes_before_failure = -1;
};

std::atomic<int> pipe_signals{0};

void RaisePipe()
{
    ++pipe_signals;
}

Security::Snapshot UserCredentials(uint64_t rights, uint32_t user = 1000,
                                   uint32_t real_user = 1000, uint32_t flags = 0)
{
    Security::Fields fields{};
    fields.user = fields.saved_user = user;
    fields.real_user = real_user;
    fields.group = fields.real_group = fields.saved_group = 1000;
    fields.flags = flags;
    fields.permitted = rights;
    fields.base = rights;
    return Security::Snapshot(Security::Create(fields));
}

struct CallsEnvironment
{
    CallsEnvironment() : credentials(UserCredentials(User::RightsAll))
    {
        pipe_signals = 0;
        Files::OpenConsole(&table, nullptr);
    }
    ~CallsEnvironment()
    {
        Files::CloseAll(&table);
    }
    Calls::Caller Caller(LS::InterruptCheck check = nullptr)
    {
        return {&table, space.Target(), 77, check, RaisePipe, credentials.Get()};
    }
    Calls::Caller CallerWith(const Security::Snapshot& other, uint64_t process = 77)
    {
        return {&table, space.Target(), process, nullptr, RaisePipe, other.Get()};
    }
    uint64_t PutName(uint64_t address, const std::string& name)
    {
        User::LocalSocketAddress value = {};
        value.family = 1;
        value.length = static_cast<uint16_t>(name.size());
        memcpy(value.name, name.data(), name.size() < sizeof(value.name) ? name.size() : 108);
        space.Put(address, value);
        return address;
    }
    Security::Snapshot credentials;
    Files::Table table{};
    FakeSpace space;
};

constexpr uint64_t AddressSlot = Base + 0x100;
constexpr uint64_t PairSlot = Base + 0x300;
constexpr uint64_t DataSlot = Base + 0x2000;

} // namespace

TEST_CASE("local sockets T12: the socket calls decode an address family first", "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const auto caller = environment.Caller();
    const uint64_t socket = Calls::CreateSocket(caller, User::SocketStream, 0);
    REQUIRE_FALSE(IsError(socket));
    REQUIRE(Files::KindOf(&environment.table, socket) == Files::Kind::LocalSocket);
    REQUIRE(Calls::CreateSocket(caller, User::SocketDatagram, 0) ==
            User::SyscallErrorProtocolNotSupported);
    REQUIRE(Calls::CreateSocket(caller, User::SocketStream, 6) ==
            User::SyscallErrorProtocolNotSupported);
    const std::string name = Abstract("calls");
    environment.PutName(AddressSlot, name);
    // An unmapped address, a wrong family and an unreadable length each fail by the family-first
    // order.
    REQUIRE(Calls::Bind(caller, socket, Base + PageCount * PageSize) ==
            User::SyscallErrorBadAddress);
    environment.space.Put<uint16_t>(AddressSlot, 2);
    REQUIRE(Calls::Bind(caller, socket, AddressSlot) == User::SyscallErrorInvalidArgument);
    // Only the family and the length are mapped: a name of 5 bytes is cut off at the page end.
    environment.space.mapped[1] = false;
    const uint64_t edge = Base + PageSize - 4;
    environment.space.Put<uint16_t>(edge, 1);
    environment.space.Put<uint16_t>(edge + 2, 5);
    REQUIRE(Calls::Bind(caller, socket, edge) == User::SyscallErrorBadAddress);
    environment.space.Put<uint16_t>(edge + 2, 108);
    REQUIRE(Calls::Bind(caller, socket, edge) == User::SyscallErrorInvalidArgument);
    environment.space.Put<uint16_t>(edge + 2, 0);
    REQUIRE(Calls::Bind(caller, socket, edge) == User::SyscallErrorInvalidArgument);
    environment.space.mapped[1] = true;
    // A path that names a file is refused, and so is a name over 107 bytes.
    environment.PutName(AddressSlot, "/run/x");
    REQUIRE(Calls::Bind(caller, socket, AddressSlot) == User::SyscallErrorInvalidArgument);
    environment.PutName(AddressSlot, Abstract(std::string(107, 'x')));
    REQUIRE(Calls::Bind(caller, socket, AddressSlot) == User::SyscallErrorInvalidArgument);
    environment.PutName(AddressSlot, name);
    REQUIRE(Calls::Bind(caller, socket, AddressSlot) == 0);
    REQUIRE(Calls::Bind(caller, socket, AddressSlot) == User::SyscallErrorInvalidArgument);
    REQUIRE(Calls::Listen(caller, socket, 3) == 0);
    REQUIRE(Calls::Bind(caller, 99, AddressSlot) == User::SyscallErrorBadDescriptor);
    REQUIRE(Calls::Bind(caller, User::StandardOutput, AddressSlot) ==
            User::SyscallErrorNotSocket);

    const uint64_t client = Calls::CreateSocket(caller, User::SocketStream | User::SocketNonBlocking, 0);
    REQUIRE(Calls::Connect(caller, client, AddressSlot) == 0);
    REQUIRE(Calls::SocketName(caller, client, AddressSlot + 0x200, 1) == 0);
    const auto peer = environment.space.Get<User::LocalSocketAddress>(AddressSlot + 0x200);
    REQUIRE(peer.family == 1);
    REQUIRE(peer.length == name.size());
    REQUIRE(std::string(peer.name, peer.length) == name);
    REQUIRE(Calls::SocketName(caller, client, AddressSlot + 0x200, 0) == 0);
    REQUIRE(environment.space.Get<User::LocalSocketAddress>(AddressSlot + 0x200).length == 0);
    REQUIRE(Calls::SocketName(caller, client, AddressSlot + 0x200, 2) ==
            User::SyscallErrorInvalidArgument);
    // Accept stores the client's (empty) name, and checks the buffer before taking a connection.
    REQUIRE(Calls::Accept(caller, socket, Base + PageCount * PageSize, 0) ==
            User::SyscallErrorBadAddress);
    REQUIRE(Calls::Accept(caller, socket, AddressSlot + 0x200, 0x7) ==
            User::SyscallErrorInvalidArgument);
    const uint64_t server = Calls::Accept(caller, socket, AddressSlot + 0x200, User::SocketCloseOnExec);
    REQUIRE_FALSE(IsError(server));
    REQUIRE(environment.space.Get<User::LocalSocketAddress>(AddressSlot + 0x200).length == 0);
    REQUIRE(Files::DescriptorFlags(&environment.table, server, false, 0) ==
            User::DescriptorCloseOnExec);
    REQUIRE(Calls::Accept(environment.Caller(Interrupt), socket, 0, User::SocketNonBlocking) ==
            User::SyscallErrorInterrupted);
    REQUIRE(Calls::Shutdown(caller, client, User::SocketShutdownBoth) == 0);
    REQUIRE(Calls::Shutdown(caller, 99, 0) == User::SyscallErrorBadDescriptor);
}

TEST_CASE("local sockets T12: socketpair, write and read move bytes in bounded pieces",
          "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const auto caller = environment.Caller();
    REQUIRE(Calls::CreatePair(caller, User::SocketFamilyIpv4, User::SocketStream, PairSlot) ==
            User::SyscallErrorOperationNotSupported);
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketDatagram, PairSlot) ==
            User::SyscallErrorProtocolNotSupported);
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream, Base + PageCount * PageSize) ==
            User::SyscallErrorBadAddress);
    REQUIRE(Files::CountOpen(&environment.table) == 3);
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream | User::SocketCloseOnExec, PairSlot) ==
            0);
    const auto first = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot));
    const auto second = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot + 4));
    REQUIRE(first == 3);
    REQUIRE(second == 4);
    REQUIRE(Files::DescriptorFlags(&environment.table, first, false, 0) ==
            User::DescriptorCloseOnExec);
    std::vector<uint8_t> data(10000);
    for (size_t index = 0; index < data.size(); ++index)
    {
        data[index] = static_cast<uint8_t>(index * 13 + index / 256);
    }
    memcpy(environment.space.At(DataSlot), data.data(), data.size());
    REQUIRE(Calls::Write(caller, first, DataSlot, data.size()) == data.size());
    // Each read returns one piece of at most CopyChunkSize bytes.
    uint64_t total = 0;
    while (total < data.size())
    {
        const uint64_t count = Calls::Read(caller, second, DataSlot + 0x8000, 9000);
        REQUIRE_FALSE(IsError(count));
        REQUIRE(count <= Calls::CopyChunkSize);
        REQUIRE(count > 0);
        REQUIRE(memcmp(environment.space.At(DataSlot + 0x8000), data.data() + total, count) == 0);
        total += count;
    }
    REQUIRE(total == data.size());
    // A bad buffer fails without consuming the data.
    REQUIRE(Calls::Write(caller, first, DataSlot, 100) == 100);
    REQUIRE(Calls::Read(caller, second, Base + PageCount * PageSize, 100) ==
            User::SyscallErrorBadAddress);
    REQUIRE(Calls::Read(caller, second, DataSlot + 0x8000, 100) == 100);
    REQUIRE(Calls::Write(caller, first, Base + PageCount * PageSize, 10) ==
            User::SyscallErrorBadAddress);
    // The generic descriptor calls reach the same sockets.
    REQUIRE(Files::Write(&environment.table, first, "via files", 9) == 9);
    char buffer[16];
    REQUIRE(Files::Read(&environment.table, second, buffer, 16) == 9);
    REQUIRE(std::string(buffer, 9) == "via files");
}

TEST_CASE("local sockets T12: a broken connection raises SIGPIPE unless asked not to",
          "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const auto caller = environment.Caller();
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream, PairSlot) == 0);
    const auto first = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot));
    const auto second = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot + 4));
    REQUIRE(Files::Close(&environment.table, second) == 0);
    environment.space.Put(AddressSlot, User::SocketMessage{DataSlot, 4, 0});
    REQUIRE(Calls::SendTo(caller, first, AddressSlot, User::SocketMessageNoSignal) ==
            User::SyscallErrorBrokenPipe);
    REQUIRE(pipe_signals == 0);
    REQUIRE(Calls::SendTo(caller, first, AddressSlot, 0) == User::SyscallErrorBrokenPipe);
    REQUIRE(pipe_signals == 1);
    REQUIRE(Calls::Write(caller, first, DataSlot, 4) == User::SyscallErrorBrokenPipe);
    REQUIRE(pipe_signals == 2);
    REQUIRE(Calls::SendTo(caller, first, AddressSlot, 0x1) == User::SyscallErrorInvalidArgument);
    environment.space.Put(AddressSlot, User::SocketMessage{DataSlot, 4, AddressSlot});
    REQUIRE(Calls::SendTo(caller, first, AddressSlot, 0) == User::SyscallErrorAlreadyConnected);
    // The other end's last bytes are still there after it closed.
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream, PairSlot) == 0);
    const auto third = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot));
    const auto fourth = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot + 4));
    REQUIRE(Calls::Write(caller, third, DataSlot, 6) == 6);
    REQUIRE(Files::Close(&environment.table, third) == 0);
    environment.space.Put(AddressSlot, User::SocketMessage{DataSlot + 0x1000, 100, 0});
    REQUIRE(Calls::ReceiveFrom(caller, fourth, AddressSlot, 0) == 6);
    REQUIRE(Calls::ReceiveFrom(caller, fourth, AddressSlot, 0) == 0);
    REQUIRE(Calls::ReceiveFrom(caller, fourth, AddressSlot, 0x2) == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::Close(&environment.table, first) == 0);
}

TEST_CASE("local sockets T12: options give the peer process and refuse the rest",
          "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const auto caller = environment.Caller();
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream, PairSlot) == 0);
    const auto first = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot));
    REQUIRE(Calls::GetOption(caller, first, User::SocketOptionPeerProcess, AddressSlot) == 0);
    REQUIRE(environment.space.Get<uint64_t>(AddressSlot) == 77);
    environment.space.Put<uint64_t>(AddressSlot, 5);
    REQUIRE(Calls::GetOption(caller, first, User::SocketOptionError, AddressSlot) == 0);
    REQUIRE(environment.space.Get<uint64_t>(AddressSlot) == 0);
    REQUIRE(Calls::GetOption(caller, first, User::SocketOptionReceiveTimeout, AddressSlot) ==
            User::SyscallErrorOptionNotSupported);
    REQUIRE(Calls::GetOption(caller, first, User::SocketOptionPeerProcess,
                             Base + PageCount * PageSize) == User::SyscallErrorBadAddress);
    REQUIRE(Calls::SetOption(caller, first, User::SocketOptionReceiveTimeout, 5) ==
            User::SyscallErrorOptionNotSupported);
    const uint64_t loose = Calls::CreateSocket(caller, User::SocketStream, 0);
    REQUIRE(Calls::GetOption(caller, loose, User::SocketOptionPeerProcess, AddressSlot) ==
            User::SyscallErrorNotConnected);
}

TEST_CASE("local sockets T12: descriptors, flags, fork-style sharing and polling", "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const auto caller = environment.Caller();
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream | User::SocketNonBlocking,
                              PairSlot) == 0);
    const auto first = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot));
    const auto second = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot + 4));
    REQUIRE((Files::StatusFlags(&environment.table, first, false, 0) & User::OpenNonBlocking) !=
            0);
    // Non-blocking, so an empty read fails at once instead of waiting.
    REQUIRE(Calls::Read(caller, first, DataSlot, 10) == User::SyscallErrorWouldBlock);
    User::FileStatus status{};
    REQUIRE(Files::StatDescriptor(&environment.table, first, &status) == 0);
    REQUIRE(status.type == User::FileType::Socket);
    REQUIRE(Files::Seek(&environment.table, first, 0, 0) == User::SyscallErrorNotSeekable);
    REQUIRE(Files::PollEvents(&environment.table, first) == User::PollWritable);
    // A child's table shares the open files: closing the parent's descriptors keeps them open.
    Files::Table child{};
    REQUIRE(Files::Inherit(&child, &environment.table));
    REQUIRE(Files::Close(&environment.table, second) == 0);
    REQUIRE(Files::Write(&environment.table, first, "hi", 2) == 2);
    char buffer[4];
    REQUIRE(Files::Read(&child, second, buffer, 4) == 2);
    REQUIRE(Files::PollEvents(&child, second) == User::PollWritable);
    Files::CloseAll(&child);
    REQUIRE(Files::PollEvents(&environment.table, first) ==
            (User::PollReadable | User::PollHangUp | User::PollError));
}

TEST_CASE("local sockets T12: a full table or a failed accept closes what was made",
          "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const auto caller = environment.Caller();
    const uint32_t used = static_cast<uint32_t>(Files::CountOpen(&environment.table));
    environment.table.soft_limit = used + 1;
    REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream, PairSlot) ==
            User::SyscallErrorTooManyOpenFiles);
    REQUIRE(LS::BuffersInUse() == accounting.buffers);
    const uint64_t listener = Calls::CreateSocket(caller, User::SocketStream, 0);
    REQUIRE_FALSE(IsError(listener));
    environment.PutName(AddressSlot, Abstract("table"));
    REQUIRE(Calls::Bind(caller, listener, AddressSlot) == 0);
    REQUIRE(Calls::Listen(caller, listener, 4) == 0);
    Endpoint* client = LS::Create();
    const std::string name = Abstract("table");
    REQUIRE(ConnectTo(client, name) == 0);
    SendText(client, "x");
    // No descriptor is left for the connection: it is closed, and the client sees a hang-up.
    REQUIRE(Calls::Accept(caller, listener, 0, 0) == User::SyscallErrorTooManyOpenFiles);
    REQUIRE(ReceiveStatus(client) == 0);
    REQUIRE(SendText(client, "x") == User::SyscallErrorBrokenPipe);
    LS::Close(client);
}

TEST_CASE("local sockets T12: closing a descriptor fails a call that waits in another thread",
          "[local_socket][concurrency]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const auto caller = environment.Caller();
    // Runs call in another thread, closes `closing` once that thread is waiting, and returns what
    // the call returned.
    const auto closes_while_waiting = [&](uint64_t closing, const auto& call)
    {
        std::atomic<bool> started{false};
        std::atomic<uint64_t> result{0};
        const int baseline = TestScheduler::wait_count;
        std::thread waiter(
            [&]
            {
                started = true;
                result = call();
            });
        while (!started || TestScheduler::wait_count == baseline)
        {
            std::this_thread::yield();
        }
        REQUIRE(Files::Close(&environment.table, closing) == 0);
        waiter.join();
        return result.load();
    };
    const auto make_pair = [&]
    {
        REQUIRE(Calls::CreatePair(caller, 1, User::SocketStream, PairSlot) == 0);
        return std::make_pair(static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot)),
                              static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot + 4)));
    };
    const auto make_listener = [&](const char* name, uint64_t backlog)
    {
        environment.PutName(AddressSlot, Abstract(name));
        const uint64_t listener = Calls::CreateSocket(caller, User::SocketStream, 0);
        REQUIRE(Calls::Bind(caller, listener, AddressSlot) == 0);
        REQUIRE(Calls::Listen(caller, listener, backlog) == 0);
        return listener;
    };

    {
        const auto [reader, writer] = make_pair();
        REQUIRE(closes_while_waiting(reader, [&] { return Calls::Read(caller, reader, DataSlot, 10); }) ==
                User::SyscallErrorBadDescriptor);
        REQUIRE(Files::Close(&environment.table, writer) == 0);
    }
    {
        const auto [full, other] = make_pair();
        REQUIRE(Calls::Write(caller, full, DataSlot, 16 * 4096) == LS::BufferSize);
        REQUIRE(closes_while_waiting(full, [&] { return Calls::Write(caller, full, DataSlot, 100); }) ==
                User::SyscallErrorBadDescriptor);
        REQUIRE(Files::Close(&environment.table, other) == 0);
    }
    {
        const uint64_t listener = make_listener("revoke-accept", 4);
        REQUIRE(closes_while_waiting(listener, [&] { return Calls::Accept(caller, listener, 0, 0); }) ==
                User::SyscallErrorBadDescriptor);
    }
    {
        const uint64_t listener = make_listener("revoke-connect", 1);
        const uint64_t occupant = Calls::CreateSocket(caller, User::SocketStream, 0);
        REQUIRE(Calls::Connect(caller, occupant, AddressSlot) == 0);
        const uint64_t blocked = Calls::CreateSocket(caller, User::SocketStream, 0);
        REQUIRE(closes_while_waiting(blocked, [&] { return Calls::Connect(caller, blocked, AddressSlot); }) ==
                User::SyscallErrorBadDescriptor);
        REQUIRE(Files::Close(&environment.table, occupant) == 0);
        REQUIRE(Files::Close(&environment.table, listener) == 0);
    }
}

TEST_CASE("local sockets T12: two writers and two readers keep each stream's order",
          "[local_socket][concurrency]")
{
    Accounting accounting;
    Pair pair;
    constexpr uint32_t Words = 200000;
    std::atomic<int> failures{0};
    std::vector<uint32_t> forward;
    std::vector<uint32_t> backward;
    const auto producer = [&](Endpoint* from)
    {
        uint32_t next = 0;
        while (next < Words)
        {
            uint32_t batch[257];
            const uint32_t count = std::min<uint32_t>(257, Words - next);
            for (uint32_t index = 0; index < count; ++index)
            {
                batch[index] = next + index;
            }
            if (LS::Send(from, batch, count * 4, nullptr, 0, nullptr, false) != count * 4)
            {
                ++failures;
            }
            next += count;
        }
    };
    const auto consumer = [&](Endpoint* from, std::vector<uint32_t>* out)
    {
        std::vector<uint8_t> bytes;
        while (bytes.size() < Words * 4)
        {
            uint8_t chunk[1000];
            const uint64_t count =
                LS::Receive(from, chunk, sizeof(chunk), nullptr, nullptr, nullptr, false);
            if (IsError(count) || count == 0)
            {
                ++failures;
                return;
            }
            bytes.insert(bytes.end(), chunk, chunk + count);
        }
        out->resize(Words);
        memcpy(out->data(), bytes.data(), Words * 4);
    };
    std::vector<std::thread> threads;
    threads.emplace_back(producer, pair.first);
    threads.emplace_back(producer, pair.second);
    threads.emplace_back(consumer, pair.second, &forward);
    threads.emplace_back(consumer, pair.first, &backward);
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    REQUIRE(failures == 0);
    REQUIRE(forward.size() == Words);
    REQUIRE(backward.size() == Words);
    for (uint32_t index = 0; index < Words; ++index)
    {
        REQUIRE(forward[index] == index);
        REQUIRE(backward[index] == index);
    }
}

TEST_CASE("local sockets T12: connects racing accepts and a closing listener lose nothing",
          "[local_socket][concurrency]")
{
    Accounting accounting;
    for (int round = 0; round < 20; ++round)
    {
        const std::string name = Abstract("race" + std::to_string(round));
        Endpoint* listener = NewListener(name, 3);
        std::atomic<int> connected{0};
        std::atomic<int> refused{0};
        std::atomic<int> unexpected{0};
        std::vector<std::thread> clients;
        for (int index = 0; index < 6; ++index)
        {
            clients.emplace_back(
                [&]
                {
                    Endpoint* client = LS::Create();
                    const uint64_t result = ConnectTo(client, name, false);
                    if (result == 0)
                    {
                        ++connected;
                        LS::Send(client, "hi", 2, nullptr, 0, nullptr, true);
                    }
                    else if (result == User::SyscallErrorConnectionRefused)
                    {
                        ++refused;
                    }
                    else
                    {
                        ++unexpected;
                    }
                    LS::Close(client);
                });
        }
        std::thread accepter(
            [&]
            {
                for (int index = 0; index < 3; ++index)
                {
                    Endpoint* connection = nullptr;
                    if (LS::Accept(listener, &connection, nullptr, false) == 0)
                    {
                        char buffer[4];
                        LS::Receive(connection, buffer, 4, nullptr, nullptr, nullptr, true);
                        LS::Close(connection);
                    }
                }
            });
        accepter.join();
        // The listener goes with connections still in its backlog, and clients blocked behind
        // them are refused.
        LS::Close(listener);
        for (std::thread& client : clients)
        {
            client.join();
        }
        REQUIRE(unexpected == 0);
        REQUIRE(connected + refused == 6);
    }
}

namespace
{

constexpr uint64_t HeaderSlot = Base + 0x400;
constexpr uint64_t ArraySlot = Base + 0x500;
constexpr uint64_t SendBytes = Base + 0x4000;
constexpr uint64_t ReceiveBytes = Base + 0x8000;
constexpr uint64_t ResultArray = Base + 0xC000;
constexpr uint64_t ResultHeader = Base + 0x10000;

uint64_t SendWith(FakeSpace& space, const Calls::Caller& caller, uint64_t socket,
                  const std::string& text, const std::vector<int32_t>& descriptors,
                  uint64_t flags = User::SocketMessageDontWait)
{
    memcpy(space.At(SendBytes), text.data(), text.size());
    if (!descriptors.empty())
    {
        memcpy(space.At(ArraySlot), descriptors.data(), descriptors.size() * sizeof(int32_t));
    }
    const User::SocketMessageHeader header = {SendBytes, text.size(),
                                              descriptors.empty() ? 0 : ArraySlot,
                                              static_cast<uint32_t>(descriptors.size()), 0};
    space.Put(HeaderSlot, header);
    return Calls::SendMessage(caller, socket, HeaderSlot, flags);
}

struct Delivery
{
    uint64_t result = 0;
    std::string text;
    std::vector<int32_t> descriptors;
    uint32_t count = 0;
    uint32_t flags = 0;
};

Delivery ReceiveWith(FakeSpace& space, const Calls::Caller& caller, uint64_t socket,
                     uint64_t capacity, uint32_t file_capacity, bool give_array = true,
                     uint64_t flags = User::SocketMessageDontWait)
{
    const User::SocketMessageHeader header = {ReceiveBytes, capacity,
                                              give_array ? ResultArray : 0, file_capacity,
                                              0xFFFF};
    space.Put(ResultHeader, header);
    Delivery delivery;
    delivery.result = Calls::ReceiveMessage(caller, socket, ResultHeader, flags);
    if (!IsError(delivery.result))
    {
        const auto out = space.Get<User::SocketMessageHeader>(ResultHeader);
        delivery.count = out.descriptor_count;
        delivery.flags = out.result_flags;
        delivery.text.assign(reinterpret_cast<const char*>(space.At(ReceiveBytes)),
                             delivery.result);
        for (uint32_t index = 0; index < out.descriptor_count; ++index)
        {
            delivery.descriptors.push_back(
                space.Get<int32_t>(ResultArray + index * sizeof(int32_t)));
        }
    }
    return delivery;
}

// True once nothing refers to the pipe's write end any more: the reader sees the end of the
// stream, where a pipe with a writer left would make it wait.
bool PipeEnded(Files::Table* table, uint64_t reader)
{
    char byte;
    return Files::Read(table, reader, &byte, 1, Interrupt) == 0;
}

struct PassingEnvironment : CallsEnvironment
{
    PassingEnvironment()
    {
        REQUIRE(Calls::CreatePair(Caller(), 1, User::SocketStream, PairSlot) == 0);
        sender = static_cast<uint64_t>(space.Get<int32_t>(PairSlot));
        receiver = static_cast<uint64_t>(space.Get<int32_t>(PairSlot + 4));
        REQUIRE(Files::CreatePipe(&table, 0, &reader, &writer) == 0);
    }
    uint64_t Send(const std::string& text, const std::vector<int32_t>& descriptors,
                  uint64_t flags = User::SocketMessageDontWait)
    {
        return SendWith(space, Caller(), sender, text, descriptors, flags);
    }
    Delivery Receive(uint64_t capacity, uint32_t file_capacity, bool give_array = true,
                     uint64_t flags = User::SocketMessageDontWait)
    {
        return ReceiveWith(space, Caller(), receiver, capacity, file_capacity, give_array, flags);
    }
    uint64_t sender = 0;
    uint64_t receiver = 0;
    uint64_t reader = 0;
    uint64_t writer = 0;
};

} // namespace

TEST_CASE("local sockets T13: descriptors travel with their bytes and outlive the sender's close",
          "[local_socket]")
{
    Accounting accounting;
    PassingEnvironment environment;
    const uint64_t object = Files::CreateMemoryObject(&environment.table, 0);
    REQUIRE_FALSE(IsError(object));
    const uint64_t pipe_end = environment.writer;
    REQUIRE(environment.Send("hello", {static_cast<int32_t>(object),
                                       static_cast<int32_t>(pipe_end)}) == 5);
    REQUIRE(Files::PinnedCount() == accounting.pins + 2);
    // The sender closes both: in flight they are neither closed nor revoked.
    REQUIRE(Files::Close(&environment.table, object) == 0);
    REQUIRE(Files::Close(&environment.table, pipe_end) == 0);
    REQUIRE(Files::KindOf(&environment.table, object) == Files::Kind::None);
    REQUIRE_FALSE(PipeEnded(&environment.table, environment.reader));

    const Delivery delivery = environment.Receive(100, 4, true, User::SocketMessageCloseOnExec |
                                                                    User::SocketMessageDontWait);
    REQUIRE(delivery.result == 5);
    REQUIRE(delivery.text == "hello");
    REQUIRE(delivery.count == 2);
    REQUIRE(delivery.flags == 0);
    // The lowest free descriptors in the order sent, close-on-exec as asked: the numbers the
    // sender freed, in ascending order.
    const uint64_t first = std::min(object, pipe_end);
    const uint64_t second = std::max(object, pipe_end);
    REQUIRE(delivery.descriptors ==
            std::vector<int32_t>{static_cast<int32_t>(first), static_cast<int32_t>(second)});
    REQUIRE(Files::KindOf(&environment.table, first) == Files::Kind::Memory);
    REQUIRE(Files::KindOf(&environment.table, second) == Files::Kind::Pipe);
    REQUIRE(Files::DescriptorFlags(&environment.table, first, false, 0) ==
            User::DescriptorCloseOnExec);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    // The received write end works, and is the last: closing it ends the stream.
    REQUIRE(Files::Write(&environment.table, second, "x", 1) == 1);
    char byte = 0;
    REQUIRE(Files::Read(&environment.table, environment.reader, &byte, 1, Interrupt) == 1);
    REQUIRE(byte == 'x');
    REQUIRE(Files::Close(&environment.table, second) == 0);
    REQUIRE(PipeEnded(&environment.table, environment.reader));
    // Without the flag the descriptor stays inheritable.
    REQUIRE(environment.Send("again", {static_cast<int32_t>(first)}) == 5);
    const Delivery again = environment.Receive(100, 1);
    REQUIRE(again.count == 1);
    REQUIRE(Files::DescriptorFlags(&environment.table, static_cast<uint64_t>(again.descriptors[0]),
                                   false, 0) == 0);
}

TEST_CASE("local sockets T13: a read stops before the next carrying message and files go once",
          "[local_socket]")
{
    Accounting accounting;
    PassingEnvironment environment;
    const auto self = static_cast<int32_t>(environment.writer);
    REQUIRE(environment.Send("p", {}) == 1);
    REQUIRE(environment.Send("q", {self}) == 1);
    REQUIRE(environment.Send("r", {}) == 1);
    REQUIRE(environment.Send("aa", {self}) == 2);
    REQUIRE(environment.Send("bb", {self, self}) == 2);
    // Plain bytes end before the next carrying message; those after a carrying one come with it.
    Delivery delivery = environment.Receive(100, 8);
    REQUIRE((delivery.text == "p" && delivery.count == 0 && delivery.flags == 0));
    delivery = environment.Receive(100, 8);
    REQUIRE((delivery.text == "qr" && delivery.count == 1));
    std::vector<int32_t> installed = delivery.descriptors;
    // Two carrying messages are never merged, though both are queued.
    delivery = environment.Receive(100, 8);
    REQUIRE((delivery.text == "aa" && delivery.count == 1));
    installed.insert(installed.end(), delivery.descriptors.begin(), delivery.descriptors.end());
    delivery = environment.Receive(100, 8);
    REQUIRE((delivery.text == "bb" && delivery.count == 2));
    installed.insert(installed.end(), delivery.descriptors.begin(), delivery.descriptors.end());
    for (const int32_t descriptor : installed)
    {
        REQUIRE(Files::Close(&environment.table, static_cast<uint64_t>(descriptor)) == 0);
    }
    // A message cut by the end of the ring carries its files with the first piece only.
    std::string big(LS::BufferSize + 4000, 'z');
    memcpy(environment.space.At(SendBytes), big.data(), big.size());
    const User::SocketMessageHeader header = {SendBytes, big.size(), ArraySlot, 1, 0};
    environment.space.Put<int32_t>(ArraySlot, self);
    environment.space.Put(HeaderSlot, header);
    const uint64_t sent = Calls::SendMessage(environment.Caller(), environment.sender, HeaderSlot,
                                             User::SocketMessageDontWait);
    REQUIRE(sent == LS::BufferSize);
    uint32_t arrived = 0;
    uint64_t total = 0;
    while (total < sent)
    {
        delivery = environment.Receive(5000, 2);
        REQUIRE_FALSE(IsError(delivery.result));
        REQUIRE(delivery.result > 0);
        REQUIRE((delivery.count == 0 || total == 0));
        arrived += delivery.count;
        for (const int32_t descriptor : delivery.descriptors)
        {
            REQUIRE(Files::Close(&environment.table, static_cast<uint64_t>(descriptor)) == 0);
        }
        total += delivery.result;
    }
    REQUIRE(arrived == 1);
}

TEST_CASE("local sockets T14: truncation, a full table and no room all unpin what does not fit",
          "[local_socket]")
{
    Accounting accounting;
    PassingEnvironment environment;
    const auto self = static_cast<int32_t>(environment.writer);
    const std::vector<int32_t> eight(8, self);
    const auto close_all = [&](const Delivery& delivery)
    {
        for (const int32_t descriptor : delivery.descriptors)
        {
            REQUIRE(Files::Close(&environment.table, static_cast<uint64_t>(descriptor)) == 0);
        }
    };

    // An array of 2 for 8: two installed, six unpinned, MSG_CTRUNC.
    REQUIRE(environment.Send("eight!!!", eight) == 8);
    REQUIRE(Files::PinnedCount() == accounting.pins + 8);
    Delivery delivery = environment.Receive(100, 2);
    REQUIRE(delivery.result == 8);
    REQUIRE(delivery.count == 2);
    REQUIRE(delivery.flags == User::SocketMessageControlTruncated);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    close_all(delivery);

    // A capacity above the maximum is cut to it.
    REQUIRE(environment.Send("eight!!!", eight) == 8);
    delivery = environment.Receive(100, 1000);
    REQUIRE((delivery.count == 8 && delivery.flags == 0));
    close_all(delivery);

    // A table with room for 3 more.
    REQUIRE(environment.Send("eight!!!", eight) == 8);
    environment.table.soft_limit = static_cast<uint32_t>(Files::CountOpen(&environment.table)) + 3 +
                                   0;
    uint32_t free_below = 0;
    for (uint32_t index = 0; index < environment.table.soft_limit; ++index)
    {
        free_below += environment.table.slots[index].file == nullptr ? 1 : 0;
    }
    delivery = environment.Receive(100, 8);
    REQUIRE(delivery.result == 8);
    REQUIRE(delivery.count == free_below);
    REQUIRE(delivery.flags == User::SocketMessageControlTruncated);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    close_all(delivery);
    environment.table.soft_limit = User::DefaultDescriptorLimit;

    // No array at all, a zero capacity, and a plain read: the files are closed, the bytes arrive.
    REQUIRE(environment.Send("none", {self}) == 4);
    delivery = environment.Receive(100, 4, false);
    REQUIRE((delivery.text == "none" && delivery.count == 0));
    REQUIRE(delivery.flags == User::SocketMessageControlTruncated);
    REQUIRE(environment.Send("zero", {self}) == 4);
    delivery = environment.Receive(100, 0);
    REQUIRE((delivery.count == 0 && delivery.flags == User::SocketMessageControlTruncated));
    REQUIRE(environment.Send("read", {self}) == 4);
    REQUIRE(Files::PinnedCount() == accounting.pins + 1);
    REQUIRE(Calls::Read(environment.Caller(), environment.receiver, DataSlot, 100) == 4);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    REQUIRE(environment.Send("fall", {self}) == 4);
    char buffer[8];
    REQUIRE(Files::Read(&environment.table, environment.receiver, buffer, 8) == 4);
    REQUIRE(Files::PinnedCount() == accounting.pins);

    // Every pin ended: the write end the table still holds is the only one left.
    REQUIRE_FALSE(PipeEnded(&environment.table, environment.reader));
    REQUIRE(Files::Close(&environment.table, environment.writer) == 0);
    REQUIRE(PipeEnded(&environment.table, environment.reader));
}

TEST_CASE("local sockets T14: a closed endpoint, a destroyed table and a backlog unpin their files",
          "[local_socket]")
{
    Accounting accounting;
    PassingEnvironment environment;
    const auto self = static_cast<int32_t>(environment.writer);
    // The receiving end closes with files queued.
    REQUIRE(environment.Send("queued", {self, self, self}) == 6);
    REQUIRE(Files::PinnedCount() == accounting.pins + 3);
    REQUIRE(Files::Close(&environment.table, environment.receiver) == 0);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    REQUIRE(environment.Send("late", {self}) == User::SyscallErrorBrokenPipe);
    REQUIRE(Files::PinnedCount() == accounting.pins);

    // A client's files sit in the server-side endpoint in a listener's backlog.
    const auto caller = environment.Caller();
    const uint64_t listener = Calls::CreateSocket(caller, User::SocketStream, 0);
    environment.PutName(AddressSlot, Abstract("backlog"));
    REQUIRE(Calls::Bind(caller, listener, AddressSlot) == 0);
    REQUIRE(Calls::Listen(caller, listener, 4) == 0);
    const uint64_t client = Calls::CreateSocket(caller, User::SocketStream, 0);
    REQUIRE(Calls::Connect(caller, client, AddressSlot) == 0);
    REQUIRE(SendWith(environment.space, caller, client, "hi", {self, self}) == 2);
    REQUIRE(Files::PinnedCount() == accounting.pins + 2);
    REQUIRE(Files::Close(&environment.table, listener) == 0);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    REQUIRE(Files::Close(&environment.table, client) == 0);

    // An accepted connection with files queued, and the whole table closing.
    const uint64_t second = Calls::CreateSocket(caller, User::SocketStream, 0);
    REQUIRE(Calls::Bind(caller, second, AddressSlot) == 0);
    REQUIRE(Calls::Listen(caller, second, 4) == 0);
    const uint64_t other = Calls::CreateSocket(caller, User::SocketStream, 0);
    REQUIRE(Calls::Connect(caller, other, AddressSlot) == 0);
    const uint64_t accepted = Calls::Accept(caller, second, 0, 0);
    REQUIRE_FALSE(IsError(accepted));
    REQUIRE(SendWith(environment.space, caller, other, "hi", {self}) == 2);
    REQUIRE(Files::PinnedCount() == accounting.pins + 1);
    Files::CloseAll(&environment.table);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    Files::OpenConsole(&environment.table, nullptr);
}

TEST_CASE("local sockets T14: a send that fails pins nothing and sends nothing", "[local_socket]")
{
    Accounting accounting;
    PassingEnvironment environment;
    const auto self = static_cast<int32_t>(environment.writer);
    // Pins that are legitimately queued by now.
    uint32_t queued = 0;
    const auto fails = [&](uint64_t result, uint64_t error)
    {
        CHECK(result == error);
        CHECK(Files::PinnedCount() == accounting.pins + queued);
    };
    // A bad descriptor after a good one, a local socket, a negative one, too many, none with no
    // bytes, a missing array and an unreadable one.
    fails(environment.Send("x", {self, 99}), User::SyscallErrorBadDescriptor);
    fails(environment.Send("x", {self, static_cast<int32_t>(environment.sender)}),
          User::SyscallErrorInvalidArgument);
    fails(environment.Send("x", {self, -1}), User::SyscallErrorBadDescriptor);
    fails(environment.Send("x", std::vector<int32_t>(9, self)), User::SyscallErrorInvalidArgument);
    fails(environment.Send("", {self}), User::SyscallErrorInvalidArgument);
    const User::SocketMessageHeader no_array = {SendBytes, 1, 0, 1, 0};
    environment.space.Put(HeaderSlot, no_array);
    fails(Calls::SendMessage(environment.Caller(), environment.sender, HeaderSlot, 0),
          User::SyscallErrorBadAddress);
    const User::SocketMessageHeader bad_array = {SendBytes, 1, Base + PageCount * PageSize, 1, 0};
    environment.space.Put(HeaderSlot, bad_array);
    fails(Calls::SendMessage(environment.Caller(), environment.sender, HeaderSlot, 0),
          User::SyscallErrorBadAddress);
    const User::SocketMessageHeader bad_bytes = {Base + PageCount * PageSize, 1, ArraySlot, 1, 0};
    environment.space.Put<int32_t>(ArraySlot, self);
    environment.space.Put(HeaderSlot, bad_bytes);
    fails(Calls::SendMessage(environment.Caller(), environment.sender, HeaderSlot, 0),
          User::SyscallErrorBadAddress);
    fails(environment.Send("x", {self}, 0x1), User::SyscallErrorInvalidArgument);
    fails(Calls::SendMessage(environment.Caller(), 99, HeaderSlot, 0),
          User::SyscallErrorBadDescriptor);
    fails(Calls::SendMessage(environment.Caller(), environment.writer, HeaderSlot, 0),
          User::SyscallErrorNotSocket);
    // Nothing reached the queue.
    REQUIRE(environment.Receive(10, 1).result == User::SyscallErrorWouldBlock);

    // The peer closed: a broken pipe, before any byte went.
    // A ring with no room: would block, or interrupted when it waits.
    const std::string fill(LS::BufferSize, 'f');
    memcpy(environment.space.At(SendBytes), fill.data(), 2048);
    REQUIRE(Calls::Write(environment.Caller(), environment.sender, SendBytes, 2048) == 2048);
    for (uint32_t index = 1; index < LS::BufferSize / 2048; ++index)
    {
        REQUIRE(Calls::Write(environment.Caller(), environment.sender, SendBytes, 2048) == 2048);
    }
    fails(environment.Send("x", {self}), User::SyscallErrorWouldBlock);
    fails(SendWith(environment.space, environment.Caller(Interrupt), environment.sender, "x",
                   {self}, 0),
          User::SyscallErrorInterrupted);
    // Drain it, fill all 32 carrying records, and the 33rd carrying send waits.
    while (Calls::Read(environment.Caller(Interrupt), environment.receiver, ReceiveBytes, 2048) ==
           2048)
    {
    }
    for (uint32_t index = 0; index < LS::MaximumAttachments; ++index)
    {
        REQUIRE(environment.Send("x", {self}) == 1);
        ++queued;
    }
    fails(environment.Send("x", {self}), User::SyscallErrorWouldBlock);
    fails(SendWith(environment.space, environment.Caller(Interrupt), environment.sender, "x",
                   {self}, 0),
          User::SyscallErrorInterrupted);
    REQUIRE(environment.Send("x", {}) == 1);
    REQUIRE(Files::Close(&environment.table, environment.receiver) == 0);
    queued = 0;
    REQUIRE(Files::PinnedCount() == accounting.pins);
    fails(environment.Send("x", {self}), User::SyscallErrorBrokenPipe);
    REQUIRE(Files::Close(&environment.table, environment.sender) == 0);
    REQUIRE_FALSE(PipeEnded(&environment.table, environment.reader));
    REQUIRE(Files::Close(&environment.table, environment.writer) == 0);
    REQUIRE(PipeEnded(&environment.table, environment.reader));
}

TEST_CASE("local sockets T14: a receive that cannot copy out closes what it installed",
          "[local_socket]")
{
    Accounting accounting;
    PassingEnvironment environment;
    const auto self = static_cast<int32_t>(environment.writer);
    const uint64_t open_before = Files::CountOpen(&environment.table);
    // A bad buffer, array or header is found before anything is taken from the queue.
    REQUIRE(environment.Send("data", {self, self}) == 4);
    const auto header_for = [&](uint64_t buffer, uint64_t array, uint64_t header_at)
    {
        const User::SocketMessageHeader header = {buffer, 4, array, 2, 0};
        environment.space.Put(header_at, header);
        return Calls::ReceiveMessage(environment.Caller(), environment.receiver, header_at,
                                     User::SocketMessageDontWait);
    };
    const uint64_t unmapped = Base + PageCount * PageSize;
    REQUIRE(header_for(unmapped, ResultArray, ResultHeader) == User::SyscallErrorBadAddress);
    REQUIRE(header_for(ReceiveBytes, unmapped, ResultHeader) == User::SyscallErrorBadAddress);
    REQUIRE(Calls::ReceiveMessage(environment.Caller(), environment.receiver, unmapped,
                                  User::SocketMessageDontWait) == User::SyscallErrorBadAddress);
    REQUIRE(Calls::ReceiveMessage(environment.Caller(), environment.receiver,
                                  Base + PageCount * PageSize - 4, 0) ==
            User::SyscallErrorBadAddress);
    REQUIRE(environment.Receive(0x1000, 1, true, 0x2).result == User::SyscallErrorInvalidArgument);
    REQUIRE(Files::PinnedCount() == accounting.pins + 2);
    // Still queued: a good receive gets the bytes and both files.
    Delivery delivery = environment.Receive(100, 2);
    REQUIRE((delivery.text == "data" && delivery.count == 2));
    for (const int32_t descriptor : delivery.descriptors)
    {
        REQUIRE(Files::Close(&environment.table, static_cast<uint64_t>(descriptor)) == 0);
    }

    // A copy that fails after the queue gave up its files: the buffer, the array, the header.
    for (const int failing_write : {3, 4, 5})
    {
        REQUIRE(environment.Send("data", {self, self}) == 4);
        environment.space.writes_before_failure = failing_write;
        delivery = environment.Receive(100, 2);
        environment.space.writes_before_failure = -1;
        CHECK(delivery.result == User::SyscallErrorBadAddress);
        CHECK(Files::PinnedCount() == accounting.pins);
        CHECK(Files::CountOpen(&environment.table) == open_before);
    }
    REQUIRE(Files::Close(&environment.table, environment.writer) == 0);
    REQUIRE(PipeEnded(&environment.table, environment.reader));
}

TEST_CASE("local sockets T14: pins, installs and closes race without losing or doubling a file",
          "[local_socket][concurrency]")
{
    Accounting accounting;
    PassingEnvironment environment;
    constexpr int Rounds = 1500;
    std::atomic<int> sent{0};
    std::atomic<int> received{0};
    std::atomic<bool> stop{false};
    std::atomic<int> failures{0};
    FakeSpace sender_space;
    FakeSpace receiver_space;
    const Calls::Caller sender{&environment.table, sender_space.Target(), 78, nullptr, RaisePipe};
    const Calls::Caller receiver{&environment.table, receiver_space.Target(), 79, nullptr, RaisePipe};
    // The sender's descriptor for each message is a duplicate that it closes at once, so the only
    // reference left to the file is the pin.
    std::thread sending(
        [&]
        {
            for (int round = 0; round < Rounds; ++round)
            {
                const uint64_t copy = Files::Duplicate(&environment.table, environment.writer, 0, 0);
                if (IsError(copy))
                {
                    ++failures;
                    continue;
                }
                uint64_t result = 0;
                do
                {
                    result = SendWith(sender_space, sender, environment.sender, "x",
                                      {static_cast<int32_t>(copy)});
                    if (result == User::SyscallErrorWouldBlock)
                    {
                        std::this_thread::yield();
                    }
                } while (result == User::SyscallErrorWouldBlock);
                failures += result == 1 ? 0 : 1;
                Files::Close(&environment.table, copy);
                ++sent;
            }
        });
    std::thread receiving(
        [&]
        {
            while (received < Rounds)
            {
                const Delivery delivery = ReceiveWith(receiver_space, receiver, environment.receiver,
                                                      8, 2, true, User::SocketMessageDontWait);
                if (delivery.result == User::SyscallErrorWouldBlock)
                {
                    std::this_thread::yield();
                    continue;
                }
                failures += delivery.result == 1 && delivery.count == 1 ? 0 : 1;
                for (const int32_t descriptor : delivery.descriptors)
                {
                    Files::Close(&environment.table, static_cast<uint64_t>(descriptor));
                }
                ++received;
            }
        });
    // The write end the sender duplicates is never the last one, so the reader never sees the end.
    std::thread watching(
        [&]
        {
            while (!stop)
            {
                char byte;
                if (Files::Read(&environment.table, environment.reader, &byte, 1, Interrupt) == 0)
                {
                    ++failures;
                }
                std::this_thread::yield();
            }
        });
    sending.join();
    receiving.join();
    stop = true;
    watching.join();
    REQUIRE(failures == 0);
    REQUIRE(Files::PinnedCount() == accounting.pins);
    REQUIRE(Files::Close(&environment.table, environment.writer) == 0);
    REQUIRE(PipeEnded(&environment.table, environment.reader));
}

namespace
{

User::PeerCredentials ReadPeer(CallsEnvironment& environment, uint64_t descriptor)
{
    REQUIRE(Calls::GetOption(environment.Caller(), descriptor, User::SocketOptionPeerCredentials,
                             AddressSlot + 0x400) == 0);
    return environment.space.Get<User::PeerCredentials>(AddressSlot + 0x400);
}

// A listener bound to name by `listener_credentials`, and a client connected to it by `client`.
struct Connection
{
    Connection(CallsEnvironment& environment, const std::string& name,
               const Security::Snapshot& listener_credentials,
               const Security::Snapshot& client_credentials)
    {
        const auto listener_caller = environment.CallerWith(listener_credentials, 21);
        listener = Calls::CreateSocket(listener_caller, User::SocketStream, 0);
        environment.PutName(AddressSlot, name);
        REQUIRE(Calls::Bind(listener_caller, listener, AddressSlot) == 0);
        REQUIRE(Calls::Listen(listener_caller, listener, 4) == 0);
        const auto client_caller = environment.CallerWith(client_credentials, 22);
        client = Calls::CreateSocket(client_caller, User::SocketStream, 0);
        REQUIRE(Calls::Connect(client_caller, client, AddressSlot) == 0);
        accepted = Calls::Accept(listener_caller, listener, 0, 0);
        REQUIRE_FALSE(IsError(accepted));
    }
    uint64_t listener;
    uint64_t client;
    uint64_t accepted;
};

} // namespace

TEST_CASE("local sockets T9: each end carries a copy of its maker's credentials", "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const uint64_t service_rights = User::RightIpc | User::RightService;
    Security::Snapshot server = UserCredentials(service_rights, 3000, 3000);
    const Security::Snapshot client = UserCredentials(User::RightIpc | User::RightNetClient, 1000,
                                                      1000, User::CredentialSetId);
    Connection connection(environment, Abstract("copy"), server, client);

    const User::PeerCredentials of_client = ReadPeer(environment, connection.accepted);
    CHECK(of_client.process == 22);
    CHECK(of_client.rights == (User::RightIpc | User::RightNetClient));
    CHECK(of_client.user == 1000);
    CHECK(of_client.real_user == 1000);
    CHECK(of_client.group == 1000);
    CHECK(of_client.flags == User::CredentialSetId);
    const User::PeerCredentials of_listener = ReadPeer(environment, connection.client);
    CHECK(of_listener.process == 21);
    CHECK(of_listener.rights == service_rights);
    CHECK(of_listener.user == 3000);
    CHECK(of_listener.flags == 0);

    // The makers cut their rights afterwards: the ends still say what they were at the call.
    server = UserCredentials(0, 3000, 3000);
    const User::PeerCredentials again = ReadPeer(environment, connection.client);
    CHECK(again.rights == service_rights);
    CHECK(ReadPeer(environment, connection.accepted).rights == of_client.rights);
}

TEST_CASE("local sockets T9: a later Listen changes only the connections made after it",
          "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const Security::Snapshot first = UserCredentials(User::RightIpc | User::RightTime, 1000, 1000);
    const Security::Snapshot second = UserCredentials(User::RightIpc, 1001, 1001);
    const auto listener_caller = environment.CallerWith(first, 21);
    const uint64_t listener = Calls::CreateSocket(listener_caller, User::SocketStream, 0);
    environment.PutName(AddressSlot, Abstract("relisten"));
    REQUIRE(Calls::Bind(listener_caller, listener, AddressSlot) == 0);
    REQUIRE(Calls::Listen(listener_caller, listener, 4) == 0);
    const auto client_caller = environment.CallerWith(second, 22);
    const uint64_t early = Calls::CreateSocket(client_caller, User::SocketStream, 0);
    REQUIRE(Calls::Connect(client_caller, early, AddressSlot) == 0);
    const auto relisten = environment.CallerWith(second, 23);
    REQUIRE(Calls::Listen(relisten, listener, 4) == 0);
    const uint64_t late = Calls::CreateSocket(client_caller, User::SocketStream, 0);
    REQUIRE(Calls::Connect(client_caller, late, AddressSlot) == 0);
    CHECK(ReadPeer(environment, early).process == 21);
    CHECK(ReadPeer(environment, early).user == 1000);
    CHECK(ReadPeer(environment, late).process == 23);
    CHECK(ReadPeer(environment, late).user == 1001);
}

TEST_CASE("local sockets T9: a socketpair end claims nothing", "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    REQUIRE(Calls::CreatePair(environment.Caller(), 1, User::SocketStream, PairSlot) == 0);
    for (uint64_t offset : {0, 4})
    {
        const auto end = static_cast<uint64_t>(environment.space.Get<int32_t>(PairSlot + offset));
        const User::PeerCredentials peer = ReadPeer(environment, end);
        CHECK(peer.process == 77);
        CHECK(peer.rights == 0);
        CHECK(peer.user == User::PeerUnknownId);
        CHECK(peer.group == User::PeerUnknownId);
        CHECK(peer.real_user == User::PeerUnknownId);
        CHECK(peer.flags == User::CredentialPair);
    }
    const uint64_t loose = Calls::CreateSocket(environment.Caller(), User::SocketStream, 0);
    CHECK(Calls::GetOption(environment.Caller(), loose, User::SocketOptionPeerCredentials,
                           AddressSlot) == User::SyscallErrorNotConnected);
    CHECK(Calls::GetOption(environment.Caller(), loose, User::SocketOptionPeerCredentials,
                           Base + PageCount * PageSize) == User::SyscallErrorBadAddress);
}

TEST_CASE("local sockets T9: Bind, Connect and Listen without credentials are refused",
          "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const Security::Snapshot owner = UserCredentials(User::RightsAll);
    const auto caller = environment.CallerWith(owner);
    const uint64_t listener = Calls::CreateSocket(caller, User::SocketStream, 0);
    environment.PutName(AddressSlot, Abstract("nobody"));
    REQUIRE(Calls::Bind(caller, listener, AddressSlot) == 0);
    REQUIRE(Calls::Listen(caller, listener, 1) == 0);
    const uint64_t other = Calls::CreateSocket(caller, User::SocketStream, 0);
    Calls::Caller anonymous = caller;
    anonymous.credentials = nullptr;
    CHECK(Calls::Bind(anonymous, other, AddressSlot) == User::SyscallErrorNotPermitted);
    CHECK(Calls::Connect(anonymous, other, AddressSlot) == User::SyscallErrorNotPermitted);
    CHECK(Calls::Listen(anonymous, other, 1) == User::SyscallErrorNotPermitted);
}

TEST_CASE("local sockets T9: the feather- names are bound by Service and uid 0", "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    struct Row
    {
        const char* what;
        Security::Snapshot credentials;
        const char* name;
        uint64_t result;
    };
    constexpr uint64_t Denied = User::SyscallErrorNotPermitted;
    const Row rows[] = {
        {"uid 0 with Service", UserCredentials(User::RightsAll, 0, 0), "feather-a", 0},
        {"uid 0 without Service", UserCredentials(User::RightIpc, 0, 0), "feather-b", Denied},
        {"a user with Service", UserCredentials(User::RightsAll, 1000, 1000), "feather-c", Denied},
        {"uid 0 effective, another real uid",
         UserCredentials(User::RightsAll, 0, 1000, User::CredentialSetId), "feather-d", Denied},
        {"real uid 0, another effective uid", UserCredentials(User::RightsAll, 1000, 0),
         "feather-e", Denied},
        {"a user with Service for feather-user-", UserCredentials(User::RightService, 1000, 1000),
         "feather-user-f", 0},
        {"a user without Service for feather-user-", UserCredentials(User::RightsAll & ~User::RightService, 1000, 1000),
         "feather-user-g", Denied},
        {"uid 0 with Service for feather-user-", UserCredentials(User::RightService, 0, 0),
         "feather-user-h", 0},
        {"the bare prefix", UserCredentials(User::RightsAll, 1000, 1000), "feather-", Denied},
        {"a name that only resembles it", UserCredentials(User::RightIpc, 1000, 1000),
         "feather", 0},
        {"another prefix without Ipc", UserCredentials(User::RightService, 1000, 1000), "other",
         Denied},
        {"another name with Ipc", UserCredentials(User::RightIpc, 1000, 1000), "other", 0},
    };
    for (const Row& row : rows)
    {
        INFO(row.what);
        const auto caller = environment.CallerWith(row.credentials);
        const uint64_t socket = Calls::CreateSocket(caller, User::SocketStream, 0);
        environment.PutName(AddressSlot, Abstract(row.name));
        CHECK(Calls::Bind(caller, socket, AddressSlot) == row.result);
        Files::Close(&environment.table, socket);
    }
}

TEST_CASE("local sockets T9: Connect is free to feather- names and needs Ipc for the rest",
          "[local_socket]")
{
    Accounting accounting;
    CallsEnvironment environment;
    const Security::Snapshot service = UserCredentials(User::RightsAll, 0, 0);
    const Security::Snapshot nothing = UserCredentials(0, 1000, 1000);
    const auto service_caller = environment.CallerWith(service, 21);
    const uint64_t reserved = Calls::CreateSocket(service_caller, User::SocketStream, 0);
    environment.PutName(AddressSlot, Abstract("feather-open"));
    REQUIRE(Calls::Bind(service_caller, reserved, AddressSlot) == 0);
    REQUIRE(Calls::Listen(service_caller, reserved, 4) == 0);
    const uint64_t plain = Calls::CreateSocket(service_caller, User::SocketStream, 0);
    environment.PutName(AddressSlot + 0x200, Abstract("plain"));
    REQUIRE(Calls::Bind(service_caller, plain, AddressSlot + 0x200) == 0);
    REQUIRE(Calls::Listen(service_caller, plain, 4) == 0);

    const auto caller = environment.CallerWith(nothing, 22);
    const uint64_t client = Calls::CreateSocket(caller, User::SocketStream, 0);
    CHECK(Calls::Connect(caller, client, AddressSlot + 0x200) == User::SyscallErrorNotPermitted);
    CHECK(Calls::Connect(caller, client, AddressSlot) == 0);
    const User::PeerCredentials peer = ReadPeer(environment, client);
    CHECK(peer.process == 21);
    CHECK(peer.user == 0);
    // A reserved name nobody listens on is refused as any missing one, not as a denial.
    environment.PutName(AddressSlot + 0x300, Abstract("feather-missing"));
    const uint64_t second = Calls::CreateSocket(caller, User::SocketStream, 0);
    CHECK(Calls::Connect(caller, second, AddressSlot + 0x300) ==
          User::SyscallErrorConnectionRefused);
    const Security::Snapshot with_ipc = UserCredentials(User::RightIpc, 1000, 1000);
    const auto ipc_caller = environment.CallerWith(with_ipc, 23);
    const uint64_t third = Calls::CreateSocket(ipc_caller, User::SocketStream, 0);
    CHECK(Calls::Connect(ipc_caller, third, AddressSlot + 0x200) == 0);
}

namespace
{

namespace Accounts = FeatherOS::Accounts;
using Accounts::Resource;

constexpr Accounts::Payer Tenant{1000, false, false};

// Pools small enough to reach the per-user quarter: 2 rings (one connection), 2 names, 2 files.
struct SmallPools
{
    SmallPools()
    {
        Accounts::Reset();
        uint64_t pools[Accounts::ResourceCount] = {};
        pools[static_cast<size_t>(Resource::LocalConnections)] = 8;
        pools[static_cast<size_t>(Resource::LocalNames)] = 8;
        pools[static_cast<size_t>(Resource::InFlight)] = 8;
        Accounts::Configure(1000, 1ULL << 40, pools);
    }
    ~SmallPools()
    {
        Accounts::Reset();
    }
    static uint64_t Charged(Resource resource)
    {
        return Accounts::Charged(Tenant.user, resource);
    }
};

} // namespace

TEST_CASE("local sockets S5: a pair charges two rings and gives them back at close",
          "[local_socket]")
{
    Accounting accounting;
    SmallPools pools;
    Endpoint* first = nullptr;
    Endpoint* second = nullptr;
    REQUIRE(LS::CreatePair(7, &first, &second, Tenant) == 0);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 2);
    CHECK(SmallPools::Charged(Resource::KernelBytes) > 2 * LS::BufferSize);
    // A user's quarter of the pool is one connection: the next refuses with the pool's error.
    Endpoint* more = nullptr;
    Endpoint* more_second = nullptr;
    const uint64_t before = SmallPools::Charged(Resource::KernelBytes);
    CHECK(LS::CreatePair(7, &more, &more_second, Tenant) == User::SyscallErrorNoBuffers);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 2);
    CHECK(SmallPools::Charged(Resource::KernelBytes) == before);
    LS::Close(first);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 1);
    LS::Close(second);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 0);
    CHECK(SmallPools::Charged(Resource::KernelBytes) == 0);
    // Another user is not held back by the first's account.
    Endpoint* other_first = nullptr;
    Endpoint* other_second = nullptr;
    const Accounts::Payer other{1001, false, false};
    REQUIRE(LS::CreatePair(7, &other_first, &other_second, other) == 0);
    LS::Close(other_first);
    LS::Close(other_second);
    CHECK(Accounts::Charged(other.user, Resource::KernelBytes) == 0);
}

TEST_CASE("local sockets S5: a connection is charged to the connector and given back by both ends",
          "[local_socket]")
{
    Accounting accounting;
    SmallPools pools;
    const std::string name = Abstract("charged");
    Endpoint* listener = NewListener(name);
    Endpoint* client = LS::Create(Tenant);
    REQUIRE(client != nullptr);
    CHECK(SmallPools::Charged(Resource::KernelBytes) > 0);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 0);
    REQUIRE(LS::Connect(client, name.data(), name.size(), Peer(9), nullptr, true, Tenant) == 0);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 2);
    Endpoint* server = AcceptFrom(listener);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 2);
    LS::Close(server);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 1);
    LS::Close(client);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 0);
    CHECK(SmallPools::Charged(Resource::KernelBytes) == 0);
    LS::Close(listener);

    // A connection that waits in a backlog until its listener closes is given back too.
    listener = NewListener(name);
    client = LS::Create(Tenant);
    REQUIRE(LS::Connect(client, name.data(), name.size(), Peer(9), nullptr, true, Tenant) == 0);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 2);
    LS::Close(listener);
    LS::Close(client);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 0);
    CHECK(SmallPools::Charged(Resource::KernelBytes) == 0);

    // A refused connect leaves nothing charged.
    listener = NewListener(name);
    Endpoint* held = LS::Create(Tenant);
    REQUIRE(LS::Connect(held, name.data(), name.size(), Peer(9), nullptr, true, Tenant) == 0);
    Endpoint* refused = LS::Create(Tenant);
    CHECK(LS::Connect(refused, name.data(), name.size(), Peer(9), nullptr, true, Tenant) ==
          User::SyscallErrorNoBuffers);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 2);
    LS::Close(refused);
    LS::Close(held);
    LS::Close(listener);
    CHECK(SmallPools::Charged(Resource::LocalConnections) == 0);
    CHECK(SmallPools::Charged(Resource::KernelBytes) == 0);
}

TEST_CASE("local sockets S5: a bound name is charged and given back at close", "[local_socket]")
{
    Accounting accounting;
    SmallPools pools;
    Endpoint* endpoints[3];
    for (Endpoint*& endpoint : endpoints)
    {
        endpoint = LS::Create(Tenant);
        REQUIRE(endpoint != nullptr);
    }
    const std::string one = Abstract("one");
    const std::string two = Abstract("two");
    const std::string three = Abstract("three");
    REQUIRE(LS::Bind(endpoints[0], one.data(), one.size(), Tenant) == 0);
    REQUIRE(LS::Bind(endpoints[1], two.data(), two.size(), Tenant) == 0);
    CHECK(SmallPools::Charged(Resource::LocalNames) == 2);
    CHECK(LS::Bind(endpoints[2], three.data(), three.size(), Tenant) == User::SyscallErrorNoBuffers);
    CHECK(SmallPools::Charged(Resource::LocalNames) == 2);
    // The refused name was not kept: another user can take it.
    Endpoint* other = LS::Create();
    CHECK(LS::Bind(other, three.data(), three.size()) == 0);
    LS::Close(other);
    LS::Close(endpoints[0]);
    CHECK(SmallPools::Charged(Resource::LocalNames) == 1);
    LS::Close(endpoints[1]);
    LS::Close(endpoints[2]);
    CHECK(SmallPools::Charged(Resource::LocalNames) == 0);
    CHECK(SmallPools::Charged(Resource::KernelBytes) == 0);
}

TEST_CASE("local sockets S5: queued descriptors are charged to the sender until taken or dropped",
          "[local_socket]")
{
    Accounting accounting;
    SmallPools pools;
    LS::SetFileRelease([](void*) {});
    Endpoint* first = nullptr;
    Endpoint* second = nullptr;
    REQUIRE(LS::CreatePair(7, &first, &second) == 0);
    void* files[2] = {Fake(10), Fake(11)};
    REQUIRE(LS::Send(first, "a", 1, files, 2, nullptr, true, Tenant) == 1);
    CHECK(SmallPools::Charged(Resource::InFlight) == 2);
    // The sender's quarter of 8 is 2 descriptors in flight.
    CHECK(LS::Send(first, "b", 1, files, 1, nullptr, true, Tenant) ==
          User::SyscallErrorTooManyReferences);
    CHECK(SmallPools::Charged(Resource::InFlight) == 2);

    void* taken[LS::MaximumFiles];
    uint32_t count = 0;
    char buffer[8];
    REQUIRE(LS::Receive(second, buffer, 8, taken, &count, nullptr, true) == 1);
    CHECK(count == 2);
    CHECK(SmallPools::Charged(Resource::InFlight) == 0);

    // Read without wanting the files: given back as they are released.
    REQUIRE(LS::Send(first, "c", 1, files, 2, nullptr, true, Tenant) == 1);
    CHECK(SmallPools::Charged(Resource::InFlight) == 2);
    REQUIRE(LS::Receive(second, buffer, 8, nullptr, nullptr, nullptr, true) == 1);
    CHECK(SmallPools::Charged(Resource::InFlight) == 0);

    // Still queued when the receiver closes.
    REQUIRE(LS::Send(first, "d", 1, files, 2, nullptr, true, Tenant) == 1);
    CHECK(SmallPools::Charged(Resource::InFlight) == 2);
    LS::Close(second);
    CHECK(SmallPools::Charged(Resource::InFlight) == 0);
    LS::Close(first);
}

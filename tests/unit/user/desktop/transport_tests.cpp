#include <catch2/catch_test_macros.hpp>

#include "user/desktop/client/test_pattern.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/transport.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/surface.h"

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/un.h>
#include <unistd.h>

using namespace FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;

namespace
{

using Bytes = std::vector<uint8_t>;

constexpr int64_t Now = 1000;

int OpenDescriptors()
{
    int count = 0;
    for (int descriptor = 0; descriptor < 1024; ++descriptor)
    {
        if (fcntl(descriptor, F_GETFD) >= 0)
        {
            ++count;
        }
    }
    return count;
}

bool SetNonBlocking(int descriptor)
{
    return fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK) == 0;
}

template <typename Body> Bytes Message(uint32_t object, const Body& body)
{
    Bytes bytes(W::MaxMessageSize);
    bytes.resize(W::Encode(object, body, bytes.data(), bytes.size()));
    return bytes;
}

Bytes HelloMessage()
{
    W::Hello hello = {};
    hello.magic = W::Magic;
    hello.version = W::Version;
    W::CopyString(hello.app_id, W::AppIdLength, "transport-test");
    return Message(0, hello);
}

// A listener on a path in a fresh directory: abstract names are Linux's, and the transport takes
// any bound, listening socket.
class Rig
{
public:
    Rig()
    {
        char name[] = "/tmp/fdtXXXXXX";
        REQUIRE(mkdtemp(name) != nullptr);
        m_directory = name;
        m_path = m_directory + "/s";
        const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
        REQUIRE(listener >= 0);
        sockaddr_un address = {};
        address.sun_family = AF_UNIX;
        REQUIRE(m_path.size() < sizeof(address.sun_path));
        std::memcpy(address.sun_path, m_path.c_str(), m_path.size() + 1);
        REQUIRE(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
        REQUIRE(listen(listener, 16) == 0);
        REQUIRE(SetNonBlocking(listener));
        transport.Adopt(listener);
        transport.BindServer(&server);
        server.SetOutput(640, 480);
        // Every client of this rig is this process: only the cap of 32 is under test.
        server.SetClientLimits(0, W::MaxClients);
        std::signal(SIGPIPE, SIG_IGN);
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;
    ~Rig()
    {
        unlink(m_path.c_str());
        rmdir(m_directory.c_str());
    }

    // A client socket connected to the listener, not yet accepted.
    int ConnectOnly()
    {
        const int client = socket(AF_UNIX, SOCK_STREAM, 0);
        REQUIRE(client >= 0);
        sockaddr_un address = {};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, m_path.c_str(), m_path.size() + 1);
        REQUIRE(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
        REQUIRE(SetNonBlocking(client));
        return client;
    }

    int Connect()
    {
        const int client = ConnectOnly();
        transport.AcceptPending(Now);
        return client;
    }

    ClientId LastClient()
    {
        std::vector<SocketTransport::Entry> clients;
        transport.Clients(&clients);
        REQUIRE(!clients.empty());
        return clients.back().id;
    }

    Scene scene;
    SocketTransport transport;
    Server server{&transport, &scene};

private:
    std::string m_directory;
    std::string m_path;
};

bool SendWithDescriptors(int client, const Bytes& bytes, const std::vector<int>& descriptors)
{
    alignas(cmsghdr) char control[CMSG_SPACE(8 * sizeof(int))] = {};
    iovec vector = {const_cast<uint8_t*>(bytes.data()), bytes.size()};
    msghdr header = {};
    header.msg_iov = &vector;
    header.msg_iovlen = 1;
    if (!descriptors.empty())
    {
        header.msg_control = control;
        header.msg_controllen = CMSG_SPACE(descriptors.size() * sizeof(int));
        cmsghdr* rights = CMSG_FIRSTHDR(&header);
        rights->cmsg_level = SOL_SOCKET;
        rights->cmsg_type = SCM_RIGHTS;
        rights->cmsg_len = CMSG_LEN(descriptors.size() * sizeof(int));
        std::memcpy(CMSG_DATA(rights), descriptors.data(), descriptors.size() * sizeof(int));
    }
    return sendmsg(client, &header, 0) == static_cast<ssize_t>(bytes.size());
}

bool SendPlain(int client, const Bytes& bytes)
{
    return SendWithDescriptors(client, bytes, {});
}

// The events the client has been sent so far.
std::vector<W::Message> Received(int client)
{
    std::vector<W::Message> messages;
    W::Decoder decoder(W::Direction::Events);
    uint8_t buffer[4096];
    for (;;)
    {
        const ssize_t count = recv(client, buffer, sizeof(buffer), 0);
        if (count <= 0)
        {
            break;
        }
        size_t offset = 0;
        while (offset < static_cast<size_t>(count))
        {
            offset += decoder.Feed(buffer + offset, static_cast<size_t>(count) - offset);
            W::Message message;
            while (decoder.Next(&message) == W::DecodeStatus::Ready)
            {
                messages.push_back(message);
            }
        }
    }
    return messages;
}

struct Pipe
{
    Pipe()
    {
        int ends[2];
        REQUIRE(pipe(ends) == 0);
        read_end = ends[0];
        write_end = ends[1];
        REQUIRE(SetNonBlocking(read_end));
    }
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    ~Pipe()
    {
        close(read_end);
        if (write_end >= 0)
        {
            close(write_end);
        }
    }
    // The write end is the only one left once the sender lets go of it, so a read gives 0 exactly
    // when the transport (or the server) closed the one it was sent.
    void SenderLetsGo()
    {
        close(write_end);
        write_end = -1;
    }
    bool ReceiverClosed()
    {
        char byte;
        return read(read_end, &byte, 1) == 0;
    }

    int read_end = -1;
    int write_end = -1;
};

} // namespace

TEST_CASE("transport accepts a client, greets it and forgets it when it closes", "[transport]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        const int client = rig.Connect();
        REQUIRE(rig.server.ClientCount() == 1);
        REQUIRE(SendPlain(client, HelloMessage()));
        rig.transport.ReadClient(rig.LastClient(), Now);
        rig.server.Flush();
        const auto events = Received(client);
        REQUIRE(events.size() >= 2);
        CHECK(events[0].opcode == W::Opcode::Time);
        CHECK(events[1].opcode == W::Opcode::Welcome);
        close(client);
        rig.transport.ReadClient(rig.LastClient(), Now);
        CHECK(rig.server.ClientCount() == 0);
        std::vector<SocketTransport::Entry> left;
        rig.transport.Clients(&left);
        CHECK(left.empty());
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport closes every descriptor that comes with a message that takes none",
          "[transport]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        const int client = rig.Connect();
        REQUIRE(SendPlain(client, HelloMessage()));
        rig.transport.ReadClient(rig.LastClient(), Now);
        Pipe first;
        Pipe second;
        REQUIRE(SendWithDescriptors(client, Message(1, W::CreateSurface{W::RoleWindow}),
                                    {first.write_end, second.write_end}));
        first.SenderLetsGo();
        second.SenderLetsGo();
        rig.transport.ReadClient(rig.LastClient(), Now);
        CHECK(rig.server.ClientCount() == 0);
        CHECK(first.ReceiverClosed());
        CHECK(second.ReceiverClosed());
        close(client);
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport closes a descriptor that arrives behind half a message", "[transport]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        const int client = rig.Connect();
        REQUIRE(SendPlain(client, HelloMessage()));
        rig.transport.ReadClient(rig.LastClient(), Now);
        const Bytes half = {0x06, 0x00, 0x14};
        REQUIRE(SendPlain(client, half));
        rig.transport.ReadClient(rig.LastClient(), Now);
        REQUIRE(rig.server.ClientCount() == 1);
        Pipe pipe;
        W::CreateBuffer body = {};
        body.width = 8;
        body.height = 8;
        body.format = W::FormatXrgb;
        REQUIRE(SendWithDescriptors(client, Message(1, body), {pipe.write_end}));
        pipe.SenderLetsGo();
        rig.transport.ReadClient(rig.LastClient(), Now);
        CHECK(rig.server.ClientCount() == 0);
        CHECK(pipe.ReceiverClosed());
        close(client);
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport closes a descriptor that is not a memory object and drops the client",
          "[transport]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        const int client = rig.Connect();
        REQUIRE(SendPlain(client, HelloMessage()));
        rig.transport.ReadClient(rig.LastClient(), Now);
        Pipe pipe;
        W::CreateBuffer body = {};
        body.width = 8;
        body.height = 8;
        body.format = W::FormatXrgb;
        REQUIRE(SendWithDescriptors(client, Message(1, body), {pipe.write_end}));
        pipe.SenderLetsGo();
        rig.transport.ReadClient(rig.LastClient(), Now);
        CHECK(rig.server.ClientCount() == 0);
        CHECK(pipe.ReceiverClosed());
        close(client);
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport maps a buffer and gives it back, with its descriptor, when the client ends",
          "[transport]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        const int client = rig.Connect();
        REQUIRE(SendPlain(client, HelloMessage()));
        rig.transport.ReadClient(rig.LastClient(), Now);
        char name[] = "/tmp/fdbXXXXXX";
        const int object = mkstemp(name);
        REQUIRE(object >= 0);
        unlink(name);
        REQUIRE(ftruncate(object, 4096) == 0);
        W::CreateBuffer body = {};
        body.width = 16;
        body.height = 16;
        body.format = W::FormatXrgb;
        REQUIRE(SendWithDescriptors(client, Message(1, body), {object}));
        close(object);
        rig.transport.ReadClient(rig.LastClient(), Now);
        REQUIRE(rig.server.ClientCount() == 1);
        CHECK(rig.server.TotalBuffers() == 1);
        close(client);
        rig.transport.ReadClient(rig.LastClient(), Now);
        CHECK(rig.server.ClientCount() == 0);
        CHECK(rig.server.TotalBuffers() == 0);
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport ends a client whose connection closes in the middle of a message",
          "[transport]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        const int client = rig.Connect();
        const Bytes hello = HelloMessage();
        REQUIRE(SendPlain(client, Bytes(hello.begin(), hello.begin() + 5)));
        rig.transport.ReadClient(rig.LastClient(), Now);
        REQUIRE(rig.server.ClientCount() == 1);
        close(client);
        rig.transport.ReadClient(rig.LastClient(), Now);
        CHECK(rig.server.ClientCount() == 0);
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport reads at most MaxReadPerWake bytes of a client per call", "[transport]")
{
    Rig rig;
    const int client = rig.Connect();
    const ClientId id = rig.LastClient();
    int size = 1 << 20;
    setsockopt(client, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
    REQUIRE(SendPlain(client, HelloMessage()));
    REQUIRE(SendPlain(client, Message(1, W::CreateSurface{W::RoleWindow})));
    rig.transport.ReadClient(id, Now);
    REQUIRE(rig.server.SurfaceCount(id) == 1);

    W::SetTitle title = {};
    W::CopyString(title.title, W::TitleLength, "flood");
    const Bytes message = Message(1, title);
    size_t queued = 0;
    while (send(client, message.data(), message.size(), MSG_DONTWAIT) ==
           static_cast<ssize_t>(message.size()))
    {
        queued += message.size();
    }
    if (queued < 3 * size_t{W::MaxReadPerWake})
    {
        WARN("the host's socket buffer is too small to show the bound: " << queued << " bytes");
        return;
    }
    rig.transport.ReadClient(id, Now);
    size_t refilled = 0;
    while (send(client, message.data(), message.size(), MSG_DONTWAIT) ==
           static_cast<ssize_t>(message.size()))
    {
        refilled += message.size();
    }
    CHECK(refilled > 0);
    CHECK(refilled <= 2 * size_t{W::MaxReadPerWake});
    close(client);
}

namespace
{

int MemoryObject(uint64_t bytes)
{
    char name[] = "/tmp/fdbXXXXXX";
    const int object = mkstemp(name);
    REQUIRE(object >= 0);
    unlink(name);
    REQUIRE(ftruncate(object, static_cast<off_t>(bytes)) == 0);
    return object;
}

// n CreateBuffer messages, one object each, numbered from 1.
void SendBuffers(int client, uint32_t count, uint32_t width, uint32_t height)
{
    for (uint32_t number = 1; number <= count; ++number)
    {
        const int object = MemoryObject(uint64_t{width} * height * 4);
        W::CreateBuffer body = {};
        body.width = width;
        body.height = height;
        body.format = W::FormatXrgb;
        REQUIRE(SendWithDescriptors(client, Message(number, body), {object}));
        close(object);
    }
}

} // namespace

TEST_CASE("transport charges a read that brought a descriptor as a whole chunk", "[transport]")
{
    Rig rig;
    const int client = rig.Connect();
    const ClientId id = rig.LastClient();
    REQUIRE(SendPlain(client, HelloMessage()));
    rig.transport.ReadClient(id, Now);
    // 16 messages of a few bytes each: by bytes one wake takes all, by charge 16 KiB / 2 KiB = 8.
    SendBuffers(client, W::MaxBuffersPerClient, 1, 1);
    rig.transport.ReadClient(id, Now);
    CHECK(rig.server.TotalBuffers() == W::MaxReadPerWake / W::MinReadChargeWithDescriptor);
    rig.transport.ReadClient(id, Now);
    CHECK(rig.server.TotalBuffers() == W::MaxBuffersPerClient);
    close(client);
}

TEST_CASE("transport stops reading a client for a wake once its buffers were mapped for 32 MiB",
          "[transport]")
{
    Rig rig;
    const int client = rig.Connect();
    const ClientId id = rig.LastClient();
    REQUIRE(SendPlain(client, HelloMessage()));
    rig.transport.ReadClient(id, Now);
    // Eight buffers of 8 MiB, the whole of a client's 64 MiB, in one go.
    SendBuffers(client, 8, 2048, 1024);
    rig.transport.ReadClient(id, Now);
    CHECK(rig.server.TotalBuffers() == W::MaxMappedPerWake / (8U * 1024 * 1024));
    // Level-triggered poll would report the rest at once: the next call goes on.
    rig.transport.ReadClient(id, Now);
    CHECK(rig.server.TotalBuffers() == 8);
    CHECK(rig.server.ClientCount() == 1);
    close(client);
}

TEST_CASE("transport pauses the listener after a failed accept and takes it up again",
          "[transport]")
{
    Rig rig;
    rlimit saved = {};
    REQUIRE(getrlimit(RLIMIT_NOFILE, &saved) == 0);
    int highest = 0;
    for (int descriptor = 0; descriptor < 1024; ++descriptor)
    {
        if (fcntl(descriptor, F_GETFD) >= 0)
        {
            highest = descriptor;
        }
    }
    const int client = rig.ConnectOnly();
    rlimit tight = saved;
    tight.rlim_cur = static_cast<rlim_t>(highest + 12);
    REQUIRE(setrlimit(RLIMIT_NOFILE, &tight) == 0);
    std::vector<int> fillers;
    for (;;)
    {
        const int filler = open("/dev/null", O_RDONLY);
        if (filler < 0)
        {
            break;
        }
        fillers.push_back(filler);
    }
    rig.transport.AcceptPending(Now);
    const bool paused = rig.transport.ListenerDescriptor(Now) < 0;
    const bool resumes = rig.transport.ListenerDescriptor(Now + 1000) >= 0;
    const int64_t resume_at = rig.transport.ResumeAt(Now);
    for (const int filler : fillers)
    {
        close(filler);
    }
    REQUIRE(setrlimit(RLIMIT_NOFILE, &saved) == 0);
    CHECK(paused);
    CHECK(resumes);
    CHECK(resume_at > Now);
    rig.transport.AcceptPending(Now + 1000);
    CHECK(rig.server.ClientCount() <= 1);
    close(client);
}

TEST_CASE("transport reports a send to a closed peer as a failure without a signal",
          "[transport]")
{
    static volatile std::sig_atomic_t raised = 0;
    struct sigaction action = {};
    action.sa_handler = [](int) { raised = 1; };
    struct sigaction previous = {};
    sigaction(SIGPIPE, &action, &previous);
    {
        Rig rig;
        const int client = rig.Connect();
        const ClientId id = rig.LastClient();
        const Bytes hello = {1, 2, 3, 4};
        CHECK(rig.transport.Send(id, hello.data(), hello.size()) == 4);
        close(client);
        int64_t result = 0;
        for (int attempt = 0; attempt < 3 && result >= 0; ++attempt)
        {
            result = rig.transport.Send(id, hello.data(), hello.size());
        }
        CHECK(result < 0);
        CHECK(rig.transport.Send(id + 1000, hello.data(), hello.size()) < 0);
#ifdef MSG_NOSIGNAL
        CHECK(raised == 0);
#endif
    }
    sigaction(SIGPIPE, &previous, nullptr);
}

TEST_CASE("the test pattern is a function of its title and size alone", "[pattern]")
{
    using FeatherOS::Graphics::PixelFormat;
    using FeatherOS::Graphics::Surface;
    Surface first(40, 30);
    Surface second(40, 30);
    DrawTestPattern(&first, TestPatternSeed("one"));
    DrawTestPattern(&second, TestPatternSeed("one"));
    CHECK(first.Checksum() == second.Checksum());
    DrawTestPattern(&second, TestPatternSeed("two"));
    CHECK(first.Checksum() != second.Checksum());
    CHECK((first.PixelAt(0, 0) & 0xFF000000U) == 0);

    Surface argb(40, 30, PixelFormat::PremultipliedArgb);
    DrawTestPattern(&argb, TestPatternSeed("one"));
    CHECK((argb.PixelAt(0, 0) >> 24) == 0xFF);
    CHECK((argb.PixelAt(20, 15) >> 24) == 0xB0);
    for (int32_t y = 0; y < 30; ++y)
    {
        for (int32_t x = 0; x < 40; ++x)
        {
            const uint32_t pixel = argb.PixelAt(x, y);
            const uint32_t alpha = pixel >> 24;
            CHECK(((pixel >> 16) & 0xFF) <= alpha);
            CHECK(((pixel >> 8) & 0xFF) <= alpha);
            CHECK((pixel & 0xFF) <= alpha);
        }
    }
}

TEST_CASE("transport turns the 33rd connection away with an Error and closes its socket",
          "[transport][robust]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        std::vector<int> clients;
        for (uint32_t index = 0; index < W::MaxClients; ++index)
        {
            clients.push_back(rig.Connect());
        }
        REQUIRE(rig.server.ClientCount() == W::MaxClients);
        const int during = OpenDescriptors();
        const int extra = rig.ConnectOnly();
        rig.transport.AcceptPending(Now);
        CHECK(rig.server.ClientCount() == W::MaxClients);
        std::vector<SocketTransport::Entry> held;
        rig.transport.Clients(&held);
        CHECK(held.size() == W::MaxClients);
        // The server's end of the refused connection is closed: only the client's end is new.
        CHECK(OpenDescriptors() == during + 1);
        const auto events = Received(extra);
        REQUIRE(events.size() == 1);
        CHECK(events[0].opcode == W::Opcode::Error);
        CHECK(events[0].body.error.code == static_cast<uint32_t>(W::ErrorCode::TooManyClients));
        char byte;
        CHECK(recv(extra, &byte, 1, 0) == 0);
        close(extra);
        // Again and again: nothing is kept.
        for (int attempt = 0; attempt < 40; ++attempt)
        {
            const int again = rig.ConnectOnly();
            rig.transport.AcceptPending(Now);
            CHECK(OpenDescriptors() == during + 1);
            close(again);
        }
        CHECK(rig.server.ClientCount() == W::MaxClients);
        for (const int client : clients)
        {
            close(client);
        }
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport lets the hook change what the Server answers before it is asked",
          "[transport][robust]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        std::vector<int> clients;
        for (uint32_t index = 0; index < W::MaxClients; ++index)
        {
            clients.push_back(rig.Connect());
        }
        REQUIRE(rig.server.ClientCount() == W::MaxClients);
        // The first client has hung up; a loop that reads it after it accepts would refuse the
        // next connection for a place that is already free.
        struct Hook final : SocketTransport::AcceptHook
        {
            void BeforeAccept(int64_t) override
            {
                ++calls;
                if (!done)
                {
                    done = true;
                    transport->ReadClient(first, Now);
                }
            }
            SocketTransport* transport = nullptr;
            ClientId first = 0;
            int calls = 0;
            bool done = false;
        } hook;
        hook.transport = &rig.transport;
        std::vector<SocketTransport::Entry> held;
        rig.transport.Clients(&held);
        hook.first = held.front().id;
        close(clients.front());
        rig.transport.SetAcceptHook(&hook);
        const int extra = rig.ConnectOnly();
        rig.transport.AcceptPending(Now);
        CHECK(hook.calls == 1);
        CHECK(rig.server.ClientCount() == W::MaxClients);
        // Taken, not turned away: a greeting needs no Error first.
        CHECK(Received(extra).empty());
        // And a hook runs for every connection taken, once each, before the Server is asked.
        const int another = rig.ConnectOnly();
        const int third = rig.ConnectOnly();
        rig.transport.AcceptPending(Now);
        CHECK(hook.calls == 3);
        rig.transport.SetAcceptHook(nullptr);
        close(extra);
        close(another);
        close(third);
        for (size_t index = 1; index < clients.size(); ++index)
        {
            close(clients[index]);
        }
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport clients that end in the same pass are all dropped and the rest read on",
          "[transport][robust]")
{
    const int before = OpenDescriptors();
    {
        Rig rig;
        std::vector<int> clients;
        for (int index = 0; index < 4; ++index)
        {
            clients.push_back(rig.Connect());
            REQUIRE(SendPlain(clients.back(), HelloMessage()));
        }
        std::vector<SocketTransport::Entry> held;
        rig.transport.Clients(&held);
        REQUIRE(held.size() == 4);
        for (const SocketTransport::Entry& entry : held)
        {
            rig.transport.ReadClient(entry.id, Now);
        }
        // Two close at once, one sends garbage, one is fine, and all are read in one pass.
        close(clients[0]);
        close(clients[1]);
        REQUIRE(SendPlain(clients[2], Bytes{0xE7, 0x03, 0x08, 0x00, 0, 0, 0, 0}));
        for (const SocketTransport::Entry& entry : held)
        {
            rig.transport.ReadClient(entry.id, Now);
        }
        rig.server.Flush();
        CHECK(rig.server.ClientCount() == 1);
        CHECK(rig.server.HasClient(held[3].id));
        // The pass read a client that was already gone: nothing happens.
        rig.transport.ReadClient(held[0].id, Now);
        CHECK(rig.server.ClientCount() == 1);
        close(clients[2]);
        close(clients[3]);
    }
    CHECK(OpenDescriptors() == before);
}

TEST_CASE("transport Kill ends the process that connected, from the kernel's word at accept",
          "[transport]")
{
#ifdef SO_PEERCRED
    Rig rig;
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0)
    {
        // The client: connect, then wait to be killed.
        try
        {
            rig.ConnectOnly();
        }
        catch (...)
        {
            _exit(2);
        }
        for (int second = 0; second < 30; ++second)
        {
            sleep(1);
        }
        _exit(3);
    }
    for (int attempt = 0; attempt < 400 && rig.server.ClientCount() == 0; ++attempt)
    {
        rig.transport.AcceptPending(Now);
        usleep(5000);
    }
    REQUIRE(rig.server.ClientCount() == 1);
    // Our own process is never a target; the connection of another is.
    const ClientId client = rig.LastClient();
    rig.transport.Kill(client + 1000);
    int status = 0;
    CHECK(waitpid(child, &status, WNOHANG) == 0);
    rig.transport.Kill(client);
    REQUIRE(waitpid(child, &status, 0) == child);
    CHECK(WIFSIGNALED(status));
    CHECK(WTERMSIG(status) == SIGKILL);
    // The client is still the server's until it disconnects it.
    CHECK(rig.server.ClientCount() == 1);
    rig.transport.Disconnect(client);
    // A second Kill finds no process: nothing is signalled.
    rig.transport.Kill(client);
#endif
}

TEST_CASE("transport Kill never signals the compositor itself", "[transport]")
{
    Rig rig;
    const int client = rig.Connect();
    REQUIRE(rig.server.ClientCount() == 1);
    // The client is this very process: the kernel says so, and it is refused.
    rig.transport.Kill(rig.LastClient());
    CHECK(rig.server.ClientCount() == 1);
    close(client);
}

TEST_CASE("transport signals only a positive process that is not its own", "[transport]")
{
    const int64_t self = getpid();
    CHECK_FALSE(MayKill(0, self));
    CHECK_FALSE(MayKill(-1, self));
    CHECK_FALSE(MayKill(-2, self));
    CHECK_FALSE(MayKill(INT64_MIN, self));
    CHECK_FALSE(MayKill(self, self));
    CHECK_FALSE(MayKill(int64_t{INT32_MAX} + 1, self));
    CHECK_FALSE(MayKill(INT64_MAX, self));
    CHECK(MayKill(self + 1, self));
    CHECK(MayKill(1, self + 5));
    CHECK(MayKill(INT32_MAX, self));
}

TEST_CASE("transport Kill of a client it has no process for signals nothing and prints nothing "
          "without --log",
          "[transport]")
{
    Rig rig;
    const int client = rig.Connect();
    const ClientId id = rig.LastClient();
    // A client of this very process, one that does not exist, and one that was disconnected.
    rig.transport.Kill(id);
    rig.transport.Kill(id + 1000);
    rig.transport.Disconnect(id);
    rig.transport.Kill(id);
    close(client);
}

TEST_CASE("transport S1b-2: a peer holds Service only by the rights field of a whole answer",
          "[transport][roles]")
{
    namespace U = FeatherOS::User;
    U::PeerCredentials credentials = {};
    constexpr socklen_t Whole = sizeof(credentials);

    credentials.rights = U::RightService;
    CHECK(PeerHoldsService(0, credentials, Whole));
    credentials.rights = U::RightsAll;
    CHECK(PeerHoldsService(0, credentials, Whole));
    credentials.rights = U::RightsAll & ~U::RightService;
    CHECK_FALSE(PeerHoldsService(0, credentials, Whole));
    credentials.rights = 0;
    CHECK_FALSE(PeerHoldsService(0, credentials, Whole));

    // Fields that are not the rights: uid 0, the flags and the process do not stand in for it.
    credentials = {};
    credentials.process = U::RightService;
    credentials.user = static_cast<uint32_t>(U::RightService);
    credentials.flags = static_cast<uint32_t>(U::RightService);
    credentials.real_user = static_cast<uint32_t>(U::RightService);
    CHECK_FALSE(PeerHoldsService(0, credentials, Whole));

    // A set-id peer is trusted with nothing, and so is a socketpair end.
    credentials = {};
    credentials.rights = U::RightService;
    credentials.flags = U::CredentialSetId;
    CHECK_FALSE(PeerHoldsService(0, credentials, Whole));
    credentials.flags = U::CredentialPair;
    CHECK_FALSE(PeerHoldsService(0, credentials, Whole));
    credentials.flags = U::CredentialSetId | U::CredentialPair;
    CHECK_FALSE(PeerHoldsService(0, credentials, Whole));
    credentials.flags = U::CredentialConfined;
    CHECK(PeerHoldsService(0, credentials, Whole));

    credentials = {};
    credentials.rights = U::RightService;
    CHECK_FALSE(PeerHoldsService(-1, credentials, Whole));
    CHECK_FALSE(PeerHoldsService(0, credentials, Whole - 1));
    CHECK_FALSE(PeerHoldsService(0, credentials, 0));
}

TEST_CASE("transport StatusRefusesForceQuit reads the uids and rights of the process now",
          "[transport]")
{
    const auto status = [](const char* uids, const char* rights, const char* set_id = "0")
    {
        return std::string("Name:\tapp\nUid:\t") + uids + "\nGid:\t1000\t1000\t1000\nRights:\t" +
               rights + "\nConfined:\t0\nSetId:\t" + set_id + "\n";
    };
    CHECK_FALSE(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x4").c_str()));
    // exec of a setuid-root program after the connection: the effective uid is 0 now.
    CHECK(StatusRefusesForceQuit(status("1000\t0\t0", "0x4").c_str()));
    CHECK(StatusRefusesForceQuit(status("0\t0\t0", "0x4").c_str()));
    // A saved uid of 0 lets the process come back to root.
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t0", "0x4").c_str()));
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t21", "0x4").c_str()));
    // Service is bit 10.
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x404").c_str()));
    CHECK_FALSE(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x3ff").c_str()));
    // Anything that cannot be read is refused.
    CHECK(StatusRefusesForceQuit(""));
    CHECK(StatusRefusesForceQuit("Name:\tapp\nUid:\t1000\t1000\t1000\n"));
    CHECK(StatusRefusesForceQuit("Rights:\t0x4\n"));
    CHECK(StatusRefusesForceQuit(status("1000\t1000", "0x4").c_str()));
    // A process that began as a set-id program, with ids and rights of a plain app.
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x4", "1").c_str()));
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x4", "").c_str()));
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x4", "10").c_str()));
    CHECK(StatusRefusesForceQuit("Name:\tapp\nUid:\t1000\t1000\t1000\nRights:\t0x4\n"));
    // A rights field that is not a whole hex number is not "no Service".
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x").c_str()));
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0xzz").c_str()));
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x4g").c_str()));
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x-4").c_str()));
    CHECK(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x 4").c_str()));
    CHECK_FALSE(StatusRefusesForceQuit(status("1000\t1000\t1000", "0x0").c_str()));
}

TEST_CASE("transport ParentFromStatus reads the PPid line", "[transport]")
{
    CHECK(ParentFromStatus("Name:\tx\nPid:\t7\nPPid:\t42\nPgid:\t7\n") == 42);
    CHECK(ParentFromStatus("PPid:\t5\n") == 5);
    CHECK(ParentFromStatus("Name:\tx\n") == 0);
    CHECK(ParentFromStatus("Name:\tPPid:\t9\n") == 0);
    CHECK(ParentFromStatus("PPid:\n") == 0);
}

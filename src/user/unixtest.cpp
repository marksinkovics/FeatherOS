#include "command_line.h"
#include "proc_values.h"
#include "syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/security.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

namespace
{

namespace User = FeatherOS::User;

constexpr size_t Megabyte = 1024 * 1024;
constexpr size_t Piece = 8192;
constexpr int Clients = 4;
constexpr size_t RingBytes = 65536;

const char* command = "";

[[noreturn]] void Fail(const char* what)
{
    printf("unixtest: %s: %s (errno %d)\n", command, what, errno);
    exit(1);
}

void Require(bool condition, const char* what)
{
    if (!condition)
    {
        Fail(what);
    }
}

// A call that must fail with this errno.
void RequireError(long result, int error, const char* what)
{
    if (result != -1 || errno != error)
    {
        printf("unixtest: %s: %s (result %ld, errno %d, wanted %d)\n", command, what, result, errno,
               error);
        exit(1);
    }
}

uint64_t NowMilliseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

uint64_t SpawnChild(const char* text)
{
    const uint64_t child = User::Spawn(text);
    Require(!User::IsSyscallError(child), "could not start the child");
    return child;
}

// The child's exit status, or a value no exit gives when waiting failed.
uint64_t WaitForChild(uint64_t child)
{
    uint64_t status = 0;
    return User::IsSyscallError(User::Wait(child, &status)) ? UINT64_MAX - 7 : status;
}

// An abstract name: sun_path starts with a zero byte, and the length covers exactly the name.
socklen_t MakeAddress(sockaddr_un* address, const char* tail)
{
    memset(address, 0, sizeof(*address));
    address->sun_family = AF_UNIX;
    const size_t length = strlen(tail);
    memcpy(address->sun_path + 1, tail, length);
    return static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length);
}

int NewSocket(int extra = 0)
{
    const int descriptor = socket(AF_UNIX, SOCK_STREAM | extra, 0);
    Require(descriptor >= 0, "socket failed");
    return descriptor;
}

void SendAll(int descriptor, const void* data, size_t length)
{
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < length)
    {
        const ssize_t count = send(descriptor, bytes + sent, length - sent, MSG_NOSIGNAL);
        Require(count > 0, "send failed");
        sent += static_cast<size_t>(count);
    }
}

void ReceiveAll(int descriptor, void* data, size_t length)
{
    auto* bytes = static_cast<uint8_t*>(data);
    size_t received = 0;
    while (received < length)
    {
        const ssize_t count = recv(descriptor, bytes + received, length - received, 0);
        Require(count > 0, "recv ended early");
        received += static_cast<size_t>(count);
    }
}

// Byte `offset` of the stream a seed names.
uint8_t PatternByte(uint32_t seed, size_t offset)
{
    return static_cast<uint8_t>(offset * 31 + (offset >> 8) * 7 + seed);
}

uint64_t Checksum(uint64_t sum, const uint8_t* bytes, size_t length)
{
    for (size_t index = 0; index < length; ++index)
    {
        sum = (sum ^ bytes[index]) * 1099511628211ULL;
    }
    return sum;
}

constexpr uint64_t ChecksumStart = 14695981039346656037ULL;

// Sends a megabyte of the seed's pattern and returns its checksum.
uint64_t SendPattern(int descriptor, uint32_t seed)
{
    uint8_t piece[Piece];
    uint64_t sum = ChecksumStart;
    for (size_t offset = 0; offset < Megabyte; offset += Piece)
    {
        for (size_t index = 0; index < Piece; ++index)
        {
            piece[index] = PatternByte(seed, offset + index);
        }
        sum = Checksum(sum, piece, Piece);
        SendAll(descriptor, piece, Piece);
    }
    return sum;
}

// Receives a megabyte, checks it against the seed's pattern and returns its checksum.
uint64_t ReceivePattern(int descriptor, uint32_t seed)
{
    uint8_t piece[Piece];
    uint64_t sum = ChecksumStart;
    for (size_t offset = 0; offset < Megabyte; offset += Piece)
    {
        ReceiveAll(descriptor, piece, Piece);
        for (size_t index = 0; index < Piece; ++index)
        {
            Require(piece[index] == PatternByte(seed, offset + index), "the data is wrong");
        }
        sum = Checksum(sum, piece, Piece);
    }
    return sum;
}

void MakeName(char* name, size_t capacity, uint64_t owner)
{
    snprintf(name, capacity, "unixtest-%llu", static_cast<unsigned long long>(owner));
}

// What is queued on a descriptor without waiting, or -1 if nothing is.
long Drain(int descriptor)
{
    uint8_t piece[Piece];
    long total = 0;
    for (;;)
    {
        const ssize_t count = recv(descriptor, piece, sizeof(piece), MSG_DONTWAIT);
        if (count < 0)
        {
            return total > 0 ? total : -1;
        }
        if (count == 0)
        {
            return total;
        }
        total += count;
    }
}

[[noreturn]] void NamesCommand()
{
    char text[48];
    sockaddr_un address;
    sockaddr_un other;
    MakeName(text, sizeof(text), static_cast<uint64_t>(getpid()));
    const socklen_t length = MakeAddress(&address, text);

    // Families and types: only local streams.
    errno = 0;
    RequireError(socket(AF_UNIX, SOCK_DGRAM, 0), EPROTONOSUPPORT, "a local datagram socket");
    int ends[2];
    RequireError(socketpair(AF_INET, SOCK_STREAM, 0, ends), EOPNOTSUPP, "an IP socketpair");
    RequireError(socketpair(AF_UNIX, SOCK_DGRAM, 0, ends), EPROTONOSUPPORT, "a datagram pair");

    // Bad names: a path that names a file, none at all, and all 108 bytes of sun_path.
    const int server = NewSocket();
    sockaddr_un path = {};
    path.sun_family = AF_UNIX;
    strcpy(path.sun_path, "/tmp/unixtest.sock");
    RequireError(bind(server, reinterpret_cast<sockaddr*>(&path), sizeof(path)), EINVAL,
                 "bind of a file path");
    RequireError(bind(server, reinterpret_cast<sockaddr*>(&path), 2), EINVAL, "bind of no name");
    sockaddr_un whole = {};
    whole.sun_family = AF_UNIX;
    RequireError(bind(server, reinterpret_cast<sockaddr*>(&whole), sizeof(whole)), EINVAL,
                 "bind of 108 bytes");
    RequireError(connect(server, reinterpret_cast<sockaddr*>(&path), sizeof(path)), EINVAL,
                 "connect to a file path");
    RequireError(listen(server, 4), EINVAL, "listen on an unbound socket");

    // Binding, the name read back, a second bind and a second socket's bind.
    Require(bind(server, reinterpret_cast<sockaddr*>(&address), length) == 0, "bind failed");
    RequireError(bind(server, reinterpret_cast<sockaddr*>(&address), length), EINVAL,
                 "a second bind of one socket");
    const int rival = NewSocket();
    RequireError(bind(rival, reinterpret_cast<sockaddr*>(&address), length), EADDRINUSE,
                 "a second socket binding the name");
    socklen_t size = sizeof(other);
    memset(&other, 'Z', sizeof(other));
    Require(getsockname(server, reinterpret_cast<sockaddr*>(&other), &size) == 0,
            "getsockname failed");
    Require(size == length && other.sun_family == AF_UNIX &&
                memcmp(other.sun_path, address.sun_path, length - sizeof(sa_family_t)) == 0,
            "getsockname gives another name");
    Require(other.sun_path[size - sizeof(sa_family_t)] == 'Z', "getsockname wrote past the name");
    // A small buffer gets a prefix, and the length says what it would have needed.
    size = 4;
    memset(&other, 'Z', sizeof(other));
    Require(getsockname(server, reinterpret_cast<sockaddr*>(&other), &size) == 0,
            "getsockname into a small buffer failed");
    Require(size == length && other.sun_path[0] == '\0' && other.sun_path[1] == 'u' &&
                other.sun_path[2] == 'Z',
            "getsockname does not truncate");
    RequireError(connect(rival, reinterpret_cast<sockaddr*>(&address), length), ECONNREFUSED,
                 "connect to a name nobody listens on");
    Require(close(rival) == 0, "close failed");

    // Listening with a backlog of one: the second connection waits or fails.
    Require(listen(server, 1) == 0, "listen failed");
    const int first = NewSocket(SOCK_NONBLOCK);
    const int second = NewSocket(SOCK_NONBLOCK);
    Require(connect(first, reinterpret_cast<sockaddr*>(&address), length) == 0, "connect failed");
    RequireError(connect(first, reinterpret_cast<sockaddr*>(&address), length), EISCONN,
                 "a second connect");
    RequireError(connect(second, reinterpret_cast<sockaddr*>(&address), length), EAGAIN,
                 "connect with a full backlog");
    RequireError(connect(server, reinterpret_cast<sockaddr*>(&address), length), EINVAL,
                 "connect on a listener");
    RequireError(listen(first, 1), EINVAL, "listen on a connected socket");
    RequireError(accept(first, nullptr, nullptr), EINVAL, "accept on a connected socket");
    // The client writes before the server accepts, and sees the listener's name as its peer.
    Require(send(first, "early", 5, 0) == 5, "send before accept failed");
    size = sizeof(other);
    Require(getpeername(first, reinterpret_cast<sockaddr*>(&other), &size) == 0 && size == length,
            "getpeername of the client");
    Require(memcmp(other.sun_path, address.sun_path, length - sizeof(sa_family_t)) == 0,
            "the client's peer is not the listener");
    size = sizeof(other);
    const int accepted = accept(server, reinterpret_cast<sockaddr*>(&other), &size);
    Require(accepted >= 0, "accept failed");
    // An unnamed client is the family alone.
    Require(size == sizeof(sa_family_t) && other.sun_family == AF_UNIX,
            "accept gives a name for an unnamed client");
    char buffer[16];
    Require(read(accepted, buffer, sizeof(buffer)) == 5 && memcmp(buffer, "early", 5) == 0,
            "the early bytes are lost");
    Require(connect(second, reinterpret_cast<sockaddr*>(&address), length) == 0,
            "connect after an accept failed");
    // Sockets are sockets: fstat, fcntl and the peer's process.
    struct stat status;
    Require(fstat(accepted, &status) == 0 && S_ISSOCK(status.st_mode), "fstat is not a socket");
    Require((fcntl(first, F_GETFL) & O_NONBLOCK) != 0, "SOCK_NONBLOCK did not stick");
    Require(write(accepted, "back", 4) == 4 && read(first, buffer, sizeof(buffer)) == 4,
            "write and read on the descriptors failed");
    struct ucred credentials = {};
    socklen_t credentials_size = sizeof(credentials);
    Require(getsockopt(first, SOL_SOCKET, SO_PEERCRED, &credentials, &credentials_size) == 0 &&
                credentials.pid == getpid() && credentials_size == sizeof(credentials),
            "SO_PEERCRED of the client is wrong");
    Require(getsockopt(accepted, SOL_SOCKET, SO_PEERCRED, &credentials, &credentials_size) == 0 &&
                credentials.pid == getpid(),
            "SO_PEERCRED of the server side is wrong");
    // Both ends were made by this process, so they carry its credentials as of the calls.
    struct feather_credentials own = {};
    Require(feather_credentials(&own) == 0, "feather_credentials failed");
    Require(credentials.uid == own.user && credentials.gid == own.group,
            "SO_PEERCRED has the wrong user");
    const int ends_made_here[] = {first, accepted};
    for (const int end : ends_made_here)
    {
        struct feather_peer_credentials peer = {};
        Require(feather_peer(end, &peer) == 0, "feather_peer failed");
        Require(peer.process == static_cast<uint64_t>(getpid()) && peer.user == own.user &&
                    peer.group == own.group && peer.real_user == own.real_user &&
                    peer.rights == own.rights && peer.flags == 0,
                "the peer credentials are not the caller's");
    }
    struct feather_peer_credentials loose = {};
    RequireError(feather_peer(server, &loose), ENOTCONN, "feather_peer of a listener");
    RequireError(feather_peer(0, &loose), ENOTSOCK, "feather_peer of a terminal");
    int error = 1;
    socklen_t error_size = sizeof(error);
    Require(getsockopt(first, SOL_SOCKET, SO_ERROR, &error, &error_size) == 0 && error == 0,
            "SO_ERROR is not 0");
    // Half-close: the peer reads to the end, and the other direction still works.
    Require(shutdown(first, SHUT_WR) == 0, "shutdown failed");
    Require(read(accepted, buffer, sizeof(buffer)) == 0, "no end of file after shutdown");
    Require(write(accepted, "more", 4) == 4 && read(first, buffer, sizeof(buffer)) == 4,
            "the reverse direction stopped");
    RequireError(send(first, "x", 1, MSG_NOSIGNAL), EPIPE, "send after shutdown");
    Require(close(server) == 0, "close of the listener failed");
    // The name is free once its socket is closed.
    const int again = NewSocket();
    Require(bind(again, reinterpret_cast<sockaddr*>(&address), length) == 0,
            "the name was not freed");
    close(again);
    close(first);
    close(second);
    close(accepted);
    printf("unixtest: names ok, binding, listening, connecting and the address rules hold\n");
    exit(0);
}

[[noreturn]] void ClientChild(int index, uint64_t owner)
{
    command = "client";
    char text[48];
    sockaddr_un address;
    MakeName(text, sizeof(text), owner);
    const socklen_t length = MakeAddress(&address, text);
    const int descriptor = NewSocket();
    Require(connect(descriptor, reinterpret_cast<sockaddr*>(&address), length) == 0,
            "the client could not connect");
    const auto seed = static_cast<uint32_t>(index);
    SendAll(descriptor, &seed, sizeof(seed));
    const uint64_t sent = SendPattern(descriptor, seed);
    const uint64_t received = ReceivePattern(descriptor, 100 + seed);
    uint64_t server_sum = 0;
    uint64_t server_received = 0;
    ReceiveAll(descriptor, &server_received, sizeof(server_received));
    ReceiveAll(descriptor, &server_sum, sizeof(server_sum));
    Require(server_received == sent, "the server read another checksum than was sent");
    Require(server_sum == received, "the reply's checksum differs from the server's");
    char byte;
    Require(read(descriptor, &byte, 1) == 0, "no end of file after the server closed");
    exit(0);
}

[[noreturn]] void Serve()
{
    char text[48];
    sockaddr_un address;
    MakeName(text, sizeof(text), static_cast<uint64_t>(getpid()));
    const socklen_t length = MakeAddress(&address, text);
    const int listener = NewSocket();
    Require(bind(listener, reinterpret_cast<sockaddr*>(&address), length) == 0, "bind failed");
    const int rival = NewSocket();
    RequireError(bind(rival, reinterpret_cast<sockaddr*>(&address), length), EADDRINUSE,
                 "a second bind to the name");
    close(rival);
    RequireError(connect(NewSocket(), reinterpret_cast<sockaddr*>(&address), length), ECONNREFUSED,
                 "connect before listen");
    Require(listen(listener, 8) == 0, "listen failed");
    uint64_t children[Clients];
    for (int index = 0; index < Clients; ++index)
    {
        char line[64];
        snprintf(line, sizeof(line), "unixtest client %d %llu", index,
                 static_cast<unsigned long long>(getpid()));
        children[index] = SpawnChild(line);
    }
    int connections[Clients];
    for (int index = 0; index < Clients; ++index)
    {
        connections[index] = accept(listener, nullptr, nullptr);
        Require(connections[index] >= 0, "accept failed");
    }
    bool served[Clients] = {};
    for (int round = 0; round < Clients; ++round)
    {
        // Whichever client's index arrives first: the four exchange in the order they were
        // accepted, though their data queued up behind each other.
        const int connection = connections[round];
        uint32_t seed = 0;
        ReceiveAll(connection, &seed, sizeof(seed));
        Require(seed < Clients && !served[seed], "an unknown or repeated client");
        served[seed] = true;
        const uint64_t received = ReceivePattern(connection, seed);
        const uint64_t sent = SendPattern(connection, 100 + seed);
        SendAll(connection, &received, sizeof(received));
        SendAll(connection, &sent, sizeof(sent));
        Require(close(connection) == 0, "close failed");
    }
    for (const uint64_t child : children)
    {
        Require(WaitForChild(child) == 0, "a client failed");
    }
    Require(close(listener) == 0, "close of the listener failed");
    printf("unixtest: serve ok, %d clients exchanged 1 MiB each way with checksums\n", Clients);
    exit(0);
}

// Child of Poll: it holds one end of the pair and one of a control pair.
[[noreturn]] void PollChild(int data, int control)
{
    command = "poll-child";
    usleep(200000);
    Require(send(data, "x", 1, 0) == 1, "the child could not send");
    char byte;
    Require(read(control, &byte, 1) == 1, "the control byte never came");
    usleep(200000);
    Require(Drain(data) > 0, "the child found nothing to drain");
    usleep(200000);
    exit(0);
}

int PollOnce(int descriptor, short events, int milliseconds, short* returned)
{
    pollfd entry = {descriptor, events, 0};
    const int ready = poll(&entry, 1, milliseconds);
    *returned = entry.revents;
    return ready;
}

[[noreturn]] void Poll()
{
    int data[2];
    int control[2];
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, data) == 0, "socketpair failed");
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, control) == 0, "socketpair failed");
    short events = 0;
    // Writable at first, and not readable.
    Require(PollOnce(data[1], POLLIN | POLLOUT, 0, &events) == 1 && events == POLLOUT,
            "a fresh socket is not just writable");
    Require(PollOnce(data[1], POLLIN, 50, &events) == 0, "a quiet socket polled readable");
    char line[64];
    snprintf(line, sizeof(line), "unixtest poll-child %d %d", data[0], control[0]);
    const uint64_t child = SpawnChild(line);
    Require(close(data[0]) == 0 && close(control[0]) == 0, "close failed");

    // Data wakes a poll that was waiting.
    uint64_t start = NowMilliseconds();
    Require(PollOnce(data[1], POLLIN, 10000, &events) == 1 && (events & POLLIN) != 0,
            "poll did not wake for data");
    Require(NowMilliseconds() - start >= 100, "poll woke before the data was sent");
    char byte;
    Require(read(data[1], &byte, 1) == 1 && byte == 'x', "the byte is wrong");

    // Fill the peer's ring: not writable, and room wakes a poll once the child has drained.
    uint8_t block[Piece] = {};
    size_t queued = 0;
    for (;;)
    {
        const ssize_t count = send(data[1], block, sizeof(block), MSG_DONTWAIT | MSG_NOSIGNAL);
        if (count < 0)
        {
            Require(errno == EAGAIN, "a full ring gave another error");
            break;
        }
        queued += static_cast<size_t>(count);
    }
    Require(queued == RingBytes, "the ring does not hold 64 KiB");
    Require(PollOnce(data[1], POLLOUT, 50, &events) == 0, "a full ring polled writable");
    Require(write(control[1], "f", 1) == 1, "the control write failed");
    start = NowMilliseconds();
    Require(PollOnce(data[1], POLLOUT, 10000, &events) == 1 && (events & POLLOUT) != 0,
            "poll did not wake for room");
    Require(NowMilliseconds() - start >= 100, "poll woke before the ring was drained");

    // The child's exit hangs up its end.
    Require(PollOnce(data[1], POLLIN, 10000, &events) == 1 && (events & POLLHUP) != 0,
            "poll did not wake for the hang-up");
    Require(read(data[1], &byte, 1) == 0, "no end of file after the hang-up");
    RequireError(send(data[1], "x", 1, MSG_NOSIGNAL), EPIPE, "send to a hung-up peer");
    Require(WaitForChild(child) == 0, "the child failed");
    close(data[1]);
    close(control[1]);
    printf("unixtest: poll ok, wakes on data, on room and on hang-up\n");
    exit(0);
}

volatile sig_atomic_t pipe_signals = 0;

void CountPipeSignal(int)
{
    pipe_signals = pipe_signals + 1;
}

[[noreturn]] void SignalCommand()
{
    signal(SIGPIPE, CountPipeSignal);
    int ends[2];
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0, "socketpair failed");
    Require(close(ends[0]) == 0, "close failed");
    RequireError(send(ends[1], "x", 1, MSG_NOSIGNAL), EPIPE, "send with MSG_NOSIGNAL");
    Require(pipe_signals == 0, "MSG_NOSIGNAL raised SIGPIPE");
    RequireError(send(ends[1], "x", 1, 0), EPIPE, "send without MSG_NOSIGNAL");
    Require(pipe_signals == 1, "no SIGPIPE for send");
    RequireError(write(ends[1], "x", 1), EPIPE, "write to a closed peer");
    Require(pipe_signals == 2, "no SIGPIPE for write");
    close(ends[1]);
    printf("unixtest: signal ok, EPIPE raises SIGPIPE unless MSG_NOSIGNAL\n");
    exit(0);
}

// An end of a socketpair says who made it and nothing else (docs/design/security.md 5.7).
void RequireClaimsNothing(int descriptor, pid_t maker)
{
    struct feather_peer_credentials peer = {};
    Require(feather_peer(descriptor, &peer) == 0, "feather_peer of a pair end failed");
    Require(peer.process == static_cast<uint64_t>(maker) && peer.user == 0xFFFFFFFF &&
                peer.group == 0xFFFFFFFF && peer.real_user == 0xFFFFFFFF && peer.rights == 0 &&
                peer.flags == FEATHER_CREDENTIAL_PAIR,
            "a pair end claims credentials");
    struct ucred credentials = {};
    socklen_t size = sizeof(credentials);
    Require(getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
                credentials.pid == maker && credentials.uid == 0xFFFFFFFF &&
                credentials.gid == 0xFFFFFFFF,
            "SO_PEERCRED of a pair end claims a user");
}

[[noreturn]] void PairChild(int descriptor)
{
    command = "pair-child";
    struct ucred credentials = {};
    socklen_t size = sizeof(credentials);
    Require(getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
                credentials.pid == getppid(),
            "the peer of the child's end is not its parent");
    RequireClaimsNothing(descriptor, getppid());
    char text[16];
    for (int round = 0; round < 3; ++round)
    {
        const ssize_t count = read(descriptor, text, sizeof(text));
        Require(count > 0, "the child's read failed");
        for (ssize_t index = 0; index < count; ++index)
        {
            text[index] = static_cast<char>(text[index] ^ 0x20);
        }
        SendAll(descriptor, text, static_cast<size_t>(count));
    }
    exit(0);
}

[[noreturn]] void Pair()
{
    int ends[2];
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0, "socketpair failed");
    struct ucred credentials = {};
    socklen_t size = sizeof(credentials);
    Require(getsockopt(ends[0], SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
                credentials.pid == getpid(),
            "the peer of the parent's end is not the parent");
    RequireClaimsNothing(ends[0], getpid());
    char line[48];
    snprintf(line, sizeof(line), "unixtest pair-child %d", ends[1]);
    const uint64_t child = SpawnChild(line);
    Require(close(ends[1]) == 0, "close failed");
    char text[16];
    const char* const words[] = {"ping", "pong", "done"};
    for (const char* word : words)
    {
        const size_t length = strlen(word);
        SendAll(ends[0], word, length);
        ReceiveAll(ends[0], text, length);
        for (size_t index = 0; index < length; ++index)
        {
            Require(text[index] == (word[index] ^ 0x20), "the echo is wrong");
        }
    }
    Require(WaitForChild(child) == 0, "the child failed");
    // The child is gone: its end closed with it.
    Require(read(ends[0], text, sizeof(text)) == 0, "no end of file after the child exited");
    RequireError(send(ends[0], "x", 1, MSG_NOSIGNAL), EPIPE, "send after the child exited");
    close(ends[0]);
    printf("unixtest: pair ok, a socketpair shared with a child, peer process checked\n");
    exit(0);
}

// The names of the rights command: a reserved one and an ordinary one, both bound by the parent.
void RightsNames(pid_t parent, char* reserved, char* plain, size_t capacity)
{
    snprintf(reserved, capacity, "feather-unixtest-%d", static_cast<int>(parent));
    snprintf(plain, capacity, "unixtest-plain-%d", static_cast<int>(parent));
}

int BindTo(int descriptor, const char* tail)
{
    sockaddr_un address;
    const socklen_t length = MakeAddress(&address, tail);
    return bind(descriptor, reinterpret_cast<sockaddr*>(&address), length);
}

int ConnectTo(int descriptor, const char* tail)
{
    sockaddr_un address;
    const socklen_t length = MakeAddress(&address, tail);
    return connect(descriptor, reinterpret_cast<sockaddr*>(&address), length);
}

// What the three kinds of child do with names (D11), as the user 1000 that the parent made them.
// plain has Ipc, service has Ipc and Service, bare has no right.
[[noreturn]] void RightsChild(const char* kind, pid_t parent)
{
    command = "rights-child";
    char reserved[64];
    char plain[64];
    RightsNames(parent, reserved, plain, sizeof(reserved));
    const bool has_ipc = strcmp(kind, "bare") != 0;
    const bool has_service = strcmp(kind, "service") == 0;
    struct feather_credentials own = {};
    Require(feather_credentials(&own) == 0 && own.user == 1000 && own.real_user == 1000,
            "the child is not user 1000");

    // A reserved name is bound with Service and uid 0 only, and feather-user- with Service alone.
    int socket_a = NewSocket();
    RequireError(BindTo(socket_a, "feather-unixtest-child"), EPERM, "a user bound feather-");
    if (has_service)
    {
        Require(BindTo(socket_a, "feather-user-unixtest") == 0 && listen(socket_a, 1) == 0,
                "Service could not bind feather-user-");
    }
    else
    {
        RequireError(BindTo(socket_a, "feather-user-unixtest"), EPERM, "bound feather-user-");
    }
    close(socket_a);

    // An ordinary name needs Ipc, to bind and to connect; a reserved one is open to connect.
    socket_a = NewSocket();
    char own_name[64];
    snprintf(own_name, sizeof(own_name), "unixtest-%s-%d", kind, static_cast<int>(getpid()));
    if (has_ipc)
    {
        Require(BindTo(socket_a, own_name) == 0, "Ipc could not bind an ordinary name");
        Require(ConnectTo(NewSocket(), plain) == 0, "Ipc could not connect to an ordinary name");
    }
    else
    {
        RequireError(BindTo(socket_a, own_name), EPERM, "bound an ordinary name without Ipc");
        RequireError(ConnectTo(NewSocket(), plain), EPERM,
                     "connected to an ordinary name without Ipc");
    }
    const int client = NewSocket();
    Require(ConnectTo(client, reserved) == 0, "connecting to a reserved name was refused");
    SendAll(client, kind, 1);
    char answer;
    ReceiveAll(client, &answer, 1);
    Require(answer == 'k', "the parent's answer is wrong");
    exit(0);
}

void RequirePeer(int descriptor, uint64_t process, uint32_t user, uint64_t rights, const char* what)
{
    struct feather_peer_credentials peer = {};
    Require(feather_peer(descriptor, &peer) == 0, what);
    Require(peer.process == process && peer.user == user && peer.real_user == user &&
                peer.group == 1000 && peer.rights == rights && peer.flags == 0,
            what);
    struct ucred credentials = {};
    socklen_t size = sizeof(credentials);
    Require(getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
                credentials.pid == static_cast<pid_t>(process) && credentials.uid == user,
            what);
}

pid_t StartRightsChild(const char* kind, uint64_t rights)
{
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    Require(posix_spawnattr_setcredentials_np(&attributes, 1000, 1000, nullptr, 0, 022) == 0,
            "could not set the child's identity");
    posix_spawnattr_setrights_np(&attributes, rights);
    posix_spawnattr_setdescriptors_np(&attributes, 3);
    char program[] = "unixtest";
    char verb[] = "rights-child";
    char kind_text[16];
    char parent_text[16];
    snprintf(kind_text, sizeof(kind_text), "%s", kind);
    snprintf(parent_text, sizeof(parent_text), "%d", static_cast<int>(getpid()));
    char* arguments[] = {program, verb, kind_text, parent_text, nullptr};
    pid_t child = 0;
    const int error = posix_spawn(&child, "unixtest", nullptr, &attributes, arguments, environ);
    errno = error;
    Require(error == 0, "could not start a child of user 1000");
    return child;
}

// Each child binds and connects as D11 says, and the parent sees what the kernel copied at the
// children's connect calls, and its own copy keeps what it had after it gives rights up.
[[noreturn]] void RightsCommand()
{
    char reserved[64];
    char plain[64];
    RightsNames(getpid(), reserved, plain, sizeof(reserved));
    const int reserved_server = NewSocket();
    Require(BindTo(reserved_server, reserved) == 0 && listen(reserved_server, 8) == 0,
            "uid 0 with Service could not bind a feather- name");
    const int plain_server = NewSocket();
    Require(BindTo(plain_server, plain) == 0 && listen(plain_server, 8) == 0,
            "could not bind an ordinary name");

    struct Kind
    {
        const char* name;
        uint64_t rights;
    };
    const Kind kinds[] = {
        {"plain", User::RightIpc}, {"service", User::RightIpc | User::RightService}, {"bare", 0}};
    for (const Kind& kind : kinds)
    {
        const pid_t child = StartRightsChild(kind.name, kind.rights);
        const int connection = accept(reserved_server, nullptr, nullptr);
        Require(connection >= 0, "accept of a child failed");
        char which;
        ReceiveAll(connection, &which, 1);
        Require(which == kind.name[0], "the wrong child connected");
        RequirePeer(connection, static_cast<uint64_t>(child), 1000, kind.rights,
                    "the child's credentials were not copied at connect");
        SendAll(connection, "k", 1);
        int status = 0;
        Require(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                    WEXITSTATUS(status) == 0,
                "a child failed");
        close(connection);
        if (kind.rights != 0)
        {
            // The same child's other connection, to the ordinary name, carries them too.
            const int second = accept(plain_server, nullptr, nullptr);
            Require(second >= 0, "accept of an ordinary connection failed");
            RequirePeer(second, static_cast<uint64_t>(child), 1000, kind.rights,
                        "the credentials of an ordinary connection");
            close(second);
        }
    }

    // The copy stays after the maker gives its rights up, and what it may do then is checked anew.
    struct feather_credentials own = {};
    Require(feather_credentials(&own) == 0 && own.user == 0, "the parent is not uid 0");
    const int client = NewSocket();
    Require(ConnectTo(client, plain) == 0, "the parent could not connect");
    const int accepted = accept(plain_server, nullptr, nullptr);
    Require(accepted >= 0, "accept failed");
    struct feather_peer_credentials before = {};
    Require(feather_peer(accepted, &before) == 0 && before.rights == own.rights &&
                before.rights != 0 && before.user == 0,
            "the parent's own credentials were not copied");
    Require(feather_restrict(0) == 0, "restrict failed");
    struct feather_peer_credentials after = {};
    Require(feather_peer(accepted, &after) == 0 && after.rights == before.rights &&
                after.process == before.process,
            "the copy changed with the maker's rights");
    RequireError(BindTo(NewSocket(), "unixtest-late"), EPERM, "bound a name without rights");
    RequireError(ConnectTo(NewSocket(), plain), EPERM, "connected without Ipc");
    RequireError(BindTo(NewSocket(), "feather-unixtest-late"), EPERM,
                 "bound a reserved name without rights");
    Require(ConnectTo(NewSocket(), reserved) == 0, "a reserved name is open to connect");
    printf("unixtest: rights ok, names by right and uid, peer credentials copied at the call\n");
    exit(0);
}

[[noreturn]] void ConnectChild(uint64_t owner)
{
    command = "connect-child";
    char text[48];
    sockaddr_un address;
    MakeName(text, sizeof(text), owner);
    const socklen_t length = MakeAddress(&address, text);
    const int descriptor = NewSocket();
    // Waits for room in a full backlog, until the parent kills it.
    exit(connect(descriptor, reinterpret_cast<sockaddr*>(&address), length) == 0 ? 1 : 2);
}

[[noreturn]] void ReadChild(int descriptor)
{
    command = "read-child";
    char byte;
    read(descriptor, &byte, 1);
    exit(1);
}

[[noreturn]] void Kill()
{
    const uint64_t pid = static_cast<uint64_t>(getpid());
    char text[48];
    sockaddr_un address;
    MakeName(text, sizeof(text), pid);
    const socklen_t length = MakeAddress(&address, text);
    const int listener = NewSocket();
    Require(bind(listener, reinterpret_cast<sockaddr*>(&address), length) == 0, "bind failed");
    Require(listen(listener, 1) == 0, "listen failed");
    const int occupant = NewSocket();
    Require(connect(occupant, reinterpret_cast<sockaddr*>(&address), length) == 0,
            "connect failed");
    int rounds = 0;
    constexpr int ConnectDelays[] = {0, 20, 60};
    for (const int delay : ConnectDelays)
    {
        // A client that waits for room in the full backlog and is killed there.
        char line[64];
        snprintf(line, sizeof(line), "unixtest connect-child %llu",
                 static_cast<unsigned long long>(pid));
        const uint64_t child = SpawnChild(line);
        usleep(static_cast<unsigned>(delay) * 1000);
        Require(kill(static_cast<pid_t>(child), SIGKILL) == 0, "kill failed");
        Require(WaitForChild(child) == User::ExitStatusSignalBase + SIGKILL,
                "the connecting child was not killed");
        ++rounds;
    }
    // The listener works as before: the occupant is accepted, and a new client fits.
    const int accepted = accept(listener, nullptr, nullptr);
    Require(accepted >= 0, "accept after the kills failed");
    const int another = NewSocket(SOCK_NONBLOCK);
    Require(connect(another, reinterpret_cast<sockaddr*>(&address), length) == 0,
            "connect after the kills failed");
    close(another);
    close(accepted);
    close(occupant);
    close(listener);

    // A reader killed while it waits: the peer sees the end of the stream.
    constexpr int ReadDelays[] = {0, 30};
    for (const int delay : ReadDelays)
    {
        int ends[2];
        Require(socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0, "socketpair failed");
        char line[48];
        snprintf(line, sizeof(line), "unixtest read-child %d", ends[1]);
        const uint64_t child = SpawnChild(line);
        Require(close(ends[1]) == 0, "close failed");
        usleep(static_cast<unsigned>(delay) * 1000);
        Require(kill(static_cast<pid_t>(child), SIGKILL) == 0, "kill failed");
        Require(WaitForChild(child) == User::ExitStatusSignalBase + SIGKILL,
                "the reading child was not killed");
        char byte;
        Require(read(ends[0], &byte, 1) == 0, "no end of file after the reader was killed");
        close(ends[0]);
        ++rounds;
    }
    // The name is free again.
    const int again = NewSocket();
    Require(bind(again, reinterpret_cast<sockaddr*>(&address), length) == 0,
            "the name was not freed");
    close(again);
    printf("unixtest: kill ok, %d children killed while connecting or reading\n", rounds);
    exit(0);
}

// Descriptor passing (SCM_RIGHTS).

constexpr const char* PassName = "unixtest-pass";
constexpr const char* PassFile = "/tmp/unixtest-pass.txt";
constexpr const char* PassFileText = "text of a disk file";
constexpr const char* PassPipeText = "queued in a pipe";
constexpr size_t PassObjectBytes = Megabyte;
constexpr uint32_t PassObjectSeed = 7;
constexpr size_t SmallObjectBytes = 16 * 4096;
constexpr int MaximumRights = 8;

// Sends the bytes with the descriptors as one SCM_RIGHTS message.
ssize_t SendDescriptors(int socket, const void* bytes, size_t length, const int* descriptors,
                        int count, int flags = MSG_NOSIGNAL)
{
    alignas(8) char control[CMSG_SPACE(MaximumRights * sizeof(int))] = {};
    iovec vector = {const_cast<void*>(bytes), length};
    msghdr message = {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    if (count > 0)
    {
        message.msg_control = control;
        message.msg_controllen = CMSG_SPACE(static_cast<size_t>(count) * sizeof(int));
        cmsghdr* header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(static_cast<size_t>(count) * sizeof(int));
        memcpy(CMSG_DATA(header), descriptors, static_cast<size_t>(count) * sizeof(int));
    }
    return sendmsg(socket, &message, flags);
}

struct Received
{
    ssize_t bytes;
    int count;
    int descriptors[MaximumRights];
    int flags;
    size_t control_length;
    // The control message's own length and kind, for layout checks.
    size_t message_length;
    int level;
    int type;
};

// control_bytes is the size of the control buffer given to recvmsg; 0 gives none.
Received ReceiveDescriptors(int socket, void* buffer, size_t capacity, size_t control_bytes,
                            int flags = 0)
{
    alignas(8) char control[CMSG_SPACE(MaximumRights * sizeof(int)) + 16];
    memset(control, 0x5A, sizeof(control));
    iovec vector = {buffer, capacity};
    msghdr message = {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    if (control_bytes > 0)
    {
        message.msg_control = control;
        message.msg_controllen = control_bytes;
    }
    Received result = {};
    result.bytes = recvmsg(socket, &message, flags);
    result.flags = message.msg_flags;
    result.control_length = message.msg_controllen;
    if (result.bytes < 0)
    {
        return result;
    }
    for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr;
         header = CMSG_NXTHDR(&message, header))
    {
        result.message_length = header->cmsg_len;
        result.level = header->cmsg_level;
        result.type = header->cmsg_type;
        result.count = static_cast<int>((header->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        memcpy(result.descriptors, CMSG_DATA(header),
               static_cast<size_t>(result.count) * sizeof(int));
    }
    return result;
}

bool IsRights(const Received& received, int count)
{
    return received.count == count && received.level == SOL_SOCKET && received.type == SCM_RIGHTS &&
           received.message_length == CMSG_LEN(static_cast<size_t>(count) * sizeof(int)) &&
           received.control_length == CMSG_SPACE(static_cast<size_t>(count) * sizeof(int));
}

int OpenDescriptors()
{
    int count = 0;
    for (int descriptor = 0; descriptor < 512; ++descriptor)
    {
        count += fcntl(descriptor, F_GETFD) >= 0 ? 1 : 0;
    }
    return count;
}

// A sized memory object whose bytes are the seed's pattern.
int NewObject(size_t bytes, uint32_t seed)
{
    const int object = memfd_create("unixtest", 0);
    Require(object >= 0, "memfd_create failed");
    Require(ftruncate(object, static_cast<off_t>(bytes)) == 0, "ftruncate failed");
    auto* memory =
        static_cast<uint8_t*>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, object, 0));
    Require(memory != MAP_FAILED, "mmap of the new object failed");
    for (size_t offset = 0; offset < bytes; ++offset)
    {
        memory[offset] = PatternByte(seed, offset);
    }
    Require(munmap(memory, bytes) == 0, "munmap failed");
    return object;
}

bool ObjectHolds(int object, size_t bytes, uint32_t seed)
{
    struct stat status;
    if (fstat(object, &status) != 0 || static_cast<size_t>(status.st_size) != bytes)
    {
        return false;
    }
    const auto* memory =
        static_cast<const uint8_t*>(mmap(nullptr, bytes, PROT_READ, MAP_SHARED, object, 0));
    if (memory == MAP_FAILED)
    {
        return false;
    }
    bool holds = true;
    for (size_t offset = 0; offset < bytes && holds; ++offset)
    {
        holds = memory[offset] == PatternByte(seed, offset);
    }
    munmap(const_cast<uint8_t*>(memory), bytes);
    return holds;
}

[[noreturn]] void PassReceive()
{
    command = "pass-receive";
    sockaddr_un address;
    char text[16];
    const socklen_t length = MakeAddress(&address, PassName);
    const int listener = NewSocket();
    Require(bind(listener, reinterpret_cast<sockaddr*>(&address), length) == 0, "bind failed");
    Require(listen(listener, 1) == 0, "listen failed");
    pollfd entry = {listener, POLLIN, 0};
    Require(poll(&entry, 1, 30000) == 1, "no sender came");
    const int connection = accept(listener, nullptr, nullptr);
    Require(connection >= 0, "accept failed");
    Require(close(listener) == 0, "close of the listener failed");

    // Each message is read alone: 4 bytes, so the next one's bytes stay queued.
    Received received =
        ReceiveDescriptors(connection, text, 4, CMSG_SPACE(sizeof(int)), MSG_CMSG_CLOEXEC);
    Require(received.bytes == 4 && memcmp(text, "mem!", 4) == 0 && IsRights(received, 1) &&
                received.flags == 0,
            "the object's message is wrong");
    const int object = received.descriptors[0];
    Require((fcntl(object, F_GETFD) & FD_CLOEXEC) != 0, "MSG_CMSG_CLOEXEC did not stick");
    received = ReceiveDescriptors(connection, text, 4, CMSG_SPACE(2 * sizeof(int)));
    Require(received.bytes == 4 && memcmp(text, "pipe", 4) == 0 && IsRights(received, 2) &&
                received.flags == 0,
            "the pipe's message is wrong");
    const int pipe_read = received.descriptors[0];
    const int pipe_write = received.descriptors[1];
    Require(pipe_read != pipe_write && (fcntl(pipe_read, F_GETFD) & FD_CLOEXEC) == 0,
            "the pipe ends are wrong");
    received = ReceiveDescriptors(connection, text, 4, CMSG_SPACE(sizeof(int)));
    Require(received.bytes == 4 && memcmp(text, "file", 4) == 0 && IsRights(received, 1),
            "the file's message is wrong");
    const int file = received.descriptors[0];
    received = ReceiveDescriptors(connection, text, 4, CMSG_SPACE(sizeof(int)));
    Require(received.bytes == 4 && memcmp(text, "done", 4) == 0 && received.count == 0 &&
                received.control_length == 0 && received.flags == 0,
            "the last message is wrong");
    // The sender has exited and closed every descriptor of its own.
    Require(read(connection, text, 1) == 0, "no end of stream after the sender exited");

    Require(ObjectHolds(object, PassObjectBytes, PassObjectSeed), "the object's contents differ");
    char buffer[32];
    const size_t pipe_length = strlen(PassPipeText);
    Require(read(pipe_read, buffer, sizeof(buffer)) == static_cast<ssize_t>(pipe_length) &&
                memcmp(buffer, PassPipeText, pipe_length) == 0,
            "the pipe lost its bytes");
    Require(write(pipe_write, "back", 4) == 4 && read(pipe_read, buffer, 4) == 4 &&
                memcmp(buffer, "back", 4) == 0,
            "the pipe's ends do not work");
    const size_t file_length = strlen(PassFileText);
    Require(read(file, buffer, sizeof(buffer)) == static_cast<ssize_t>(file_length) &&
                memcmp(buffer, PassFileText, file_length) == 0,
            "the file's bytes are wrong");
    Require(unlink(PassFile) == -1 && errno == EBUSY, "an open file could be removed");
    Require(close(object) == 0 && close(pipe_read) == 0 && close(pipe_write) == 0 &&
                close(file) == 0 && close(connection) == 0,
            "close failed");
    Require(unlink(PassFile) == 0, "the file stayed busy after the descriptor closed");
    printf("unixtest: pass ok, an object, a pipe and a disk file reached an unrelated process "
           "and outlived their sender\n");
    exit(0);
}

[[noreturn]] void PassSend()
{
    command = "pass-send";
    sockaddr_un address;
    const socklen_t length = MakeAddress(&address, PassName);
    int socket_descriptor = -1;
    // The receiver was started a moment ago and may not have bound yet.
    for (int attempt = 0; attempt < 200 && socket_descriptor < 0; ++attempt)
    {
        const int candidate = NewSocket();
        if (connect(candidate, reinterpret_cast<sockaddr*>(&address), length) == 0)
        {
            socket_descriptor = candidate;
            break;
        }
        Require(errno == ECONNREFUSED, "connect failed for another reason");
        close(candidate);
        usleep(100000);
    }
    Require(socket_descriptor >= 0, "the receiver never listened");

    int object = NewObject(PassObjectBytes, PassObjectSeed);
    Require(SendDescriptors(socket_descriptor, "mem!", 4, &object, 1) == 4, "sending the object");
    // The object lives on in the queue alone.
    Require(close(object) == 0, "close failed");

    int ends[2];
    Require(pipe(ends) == 0, "pipe failed");
    Require(write(ends[1], PassPipeText, strlen(PassPipeText)) ==
                static_cast<ssize_t>(strlen(PassPipeText)),
            "write to the pipe failed");
    Require(SendDescriptors(socket_descriptor, "pipe", 4, ends, 2) == 4, "sending the pipe ends");
    Require(close(ends[0]) == 0 && close(ends[1]) == 0, "close failed");

    int file = open(PassFile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    Require(file >= 0 &&
                write(file, PassFileText, strlen(PassFileText)) ==
                    static_cast<ssize_t>(strlen(PassFileText)) &&
                close(file) == 0,
            "the file could not be written");
    file = open(PassFile, O_RDONLY);
    Require(file >= 0, "the file could not be reopened");
    Require(SendDescriptors(socket_descriptor, "file", 4, &file, 1) == 4, "sending the file");
    Require(close(file) == 0, "close failed");
    SendAll(socket_descriptor, "done", 4);
    exit(0);
}

// Waits for the first byte and ends without reading it.
[[noreturn]] void LeakChild(int descriptor)
{
    command = "leak-child";
    pollfd entry = {descriptor, POLLIN, 0};
    Require(poll(&entry, 1, 20000) == 1 && (entry.revents & POLLIN) != 0,
            "nothing was sent to the child");
    exit(0);
}

[[noreturn]] void ReceiveChild(int descriptor)
{
    command = "recv-child";
    char bytes[4];
    ReceiveDescriptors(descriptor, bytes, sizeof(bytes), CMSG_SPACE(sizeof(int)));
    exit(1);
}

struct Baseline
{
    uint64_t shared;
    uint64_t free;
    int open;
};

Baseline Measure()
{
    return {User::SharedKilobytes(), User::FreeKilobytes(), OpenDescriptors()};
}

void RequireBaseline(const Baseline& before, const char* what)
{
    if (User::SharedKilobytes() != before.shared || OpenDescriptors() != before.open ||
        User::FreeKilobytes() + 256 < before.free)
    {
        printf("unixtest: %s: %s (Shared %llu, wanted %llu; open %d, wanted %d)\n", command, what,
               static_cast<unsigned long long>(User::SharedKilobytes()),
               static_cast<unsigned long long>(before.shared), OpenDescriptors(), before.open);
        exit(1);
    }
}

void RequireShared(const Baseline& before, const char* what)
{
    Require(User::SharedKilobytes() == before.shared, what);
}

void NewPair(int ends[2])
{
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0, "socketpair failed");
}

void NewObjects(int* objects, int count, uint32_t first_seed = 0)
{
    for (int index = 0; index < count; ++index)
    {
        objects[index] = NewObject(SmallObjectBytes, first_seed + static_cast<uint32_t>(index));
    }
}

void CloseAll(const int* descriptors, int count)
{
    for (int index = 0; index < count; ++index)
    {
        Require(close(descriptors[index]) == 0, "close failed");
    }
}

constexpr uint64_t SmallKilobytes = SmallObjectBytes / 1024;

// The raw call, to reach the kernel's own checks that libc makes first.
uint64_t RawSend(int descriptor, const void* bytes, uint64_t length, const int* descriptors,
                 uint32_t count)
{
    const User::SocketMessageHeader header = {
        .buffer = reinterpret_cast<uint64_t>(bytes),
        .length = length,
        .descriptors = reinterpret_cast<uint64_t>(descriptors),
        .descriptor_count = count,
        .result_flags = 0,
    };
    return User::SendMessage(static_cast<uint64_t>(descriptor), &header,
                             User::SocketMessageNoSignal);
}

// sendmsg with several buffers is one message: one datagram on a connected UDP socket, and on a
// stream the bytes in order with the descriptors on the first.
[[noreturn]] void GatherCommand()
{
    const int receiver = socket(AF_INET, SOCK_DGRAM, 0);
    const int sender = socket(AF_INET, SOCK_DGRAM, 0);
    Require(receiver >= 0 && sender >= 0, "UDP sockets could not be made");
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(40123);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Require(bind(receiver, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0,
            "UDP bind failed");
    Require(connect(sender, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0,
            "UDP connect failed");
    char head[] = "head";
    char empty[] = "";
    char payload[] = "payload";
    iovec vectors[3] = {{head, 4}, {empty, 0}, {payload, 7}};
    msghdr message = {};
    message.msg_iov = vectors;
    message.msg_iovlen = 3;
    char buffer[64];
    Require(sendmsg(sender, &message, 0) == 11, "UDP sendmsg failed");
    Require(recv(receiver, buffer, sizeof(buffer), 0) == 11 &&
                memcmp(buffer, "headpayload", 11) == 0,
            "the datagram is not the whole message");
    RequireError(recv(receiver, buffer, sizeof(buffer), MSG_DONTWAIT), EAGAIN,
                 "a second datagram arrived");
    // The same, received with recvmsg, which reports no descriptors and no sender.
    Require(sendmsg(sender, &message, 0) == 11, "UDP sendmsg failed");
    iovec target = {buffer, sizeof(buffer)};
    msghdr received = {};
    received.msg_iov = &target;
    received.msg_iovlen = 1;
    received.msg_namelen = 5;
    Require(recvmsg(receiver, &received, 0) == 11 && received.msg_flags == 0 &&
                received.msg_namelen == 0,
            "UDP recvmsg is wrong");
    // A descriptor with several buffers on a stream.
    int pair[2];
    NewPair(pair);
    const int object = NewObject(SmallObjectBytes, 9);
    char one[] = "ab";
    char two[] = "cd";
    char three[] = "ef";
    iovec parts[3] = {{one, 2}, {two, 2}, {three, 2}};
    alignas(8) char control[CMSG_SPACE(sizeof(int))] = {};
    msghdr stream = {};
    stream.msg_iov = parts;
    stream.msg_iovlen = 3;
    stream.msg_control = control;
    stream.msg_controllen = sizeof(control);
    cmsghdr* header = CMSG_FIRSTHDR(&stream);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &object, sizeof(int));
    Require(sendmsg(pair[0], &stream, MSG_NOSIGNAL) == 6, "stream sendmsg failed");
    Require(close(object) == 0, "close failed");
    const Received got =
        ReceiveDescriptors(pair[1], buffer, sizeof(buffer), CMSG_SPACE(sizeof(int)));
    Require(got.bytes == 6 && memcmp(buffer, "abcdef", 6) == 0 && IsRights(got, 1) &&
                ObjectHolds(got.descriptors[0], SmallObjectBytes, 9),
            "the stream message is wrong");
    // A control buffer of exactly CMSG_LEN holds the descriptor without its padding.
    Require(SendDescriptors(pair[0], "g", 1, got.descriptors, 1) == 1, "sending the object again");
    Received exact = ReceiveDescriptors(pair[1], buffer, sizeof(buffer), CMSG_LEN(sizeof(int)));
    Require(exact.bytes == 1 && exact.count == 1 && exact.flags == 0 &&
                exact.control_length == CMSG_LEN(sizeof(int)) &&
                ObjectHolds(exact.descriptors[0], SmallObjectBytes, 9),
            "a CMSG_LEN buffer did not receive the descriptor");
    close(exact.descriptors[0]);
    close(got.descriptors[0]);
    CloseAll(pair, 2);
    close(receiver);
    close(sender);
    printf("unixtest: gather ok, one sendmsg of several buffers is one datagram or one stream "
           "message\n");
    exit(0);
}

[[noreturn]] void Leak()
{
    char text[16];
    int objects[MaximumRights];

    // At most 4096 descriptors are in flight in the system: 16 queues of 32 messages of 8. This
    // runs first because its 34 rings grow the kernel heap for good, which MemFree would show
    // as a leak in the checks after it; the rest are measured once the heap has grown.
    {
        const Baseline start = {User::SharedKilobytes(), 0, OpenDescriptors()};
        constexpr int Queues = 16;
        constexpr int MessagesPerQueue = 32;
        int ends[2];
        Require(pipe2(ends, O_NONBLOCK) == 0, "pipe2 failed");
        int pairs[Queues][2];
        const int eight[MaximumRights] = {ends[1], ends[1], ends[1], ends[1],
                                          ends[1], ends[1], ends[1], ends[1]};
        for (int queue = 0; queue < Queues; ++queue)
        {
            NewPair(pairs[queue]);
            for (int message = 0; message < MessagesPerQueue; ++message)
            {
                Require(SendDescriptors(pairs[queue][0], "x", 1, eight, MaximumRights) == 1,
                        "a send within the limit failed");
            }
        }
        int extra[2];
        NewPair(extra);
        RequireError(SendDescriptors(extra[0], "x", 1, eight, 1), ETOOMANYREFS,
                     "the in-flight limit was not enforced");
        // The failed send pinned nothing; closing a queue frees room again.
        Require(close(pairs[0][1]) == 0, "close failed");
        Require(SendDescriptors(extra[0], "x", 1, eight, MaximumRights) == 1,
                "no room after a queue was closed");
        Require(close(ends[1]) == 0, "close failed");
        // The first queue's receiving end is already closed.
        CloseAll(pairs[0], 1);
        for (int queue = 1; queue < Queues; ++queue)
        {
            CloseAll(pairs[queue], 2);
        }
        CloseAll(extra, 2);
        Require(read(ends[0], text, 1) == 0, "the pipe stayed open after every queue closed");
        Require(close(ends[0]) == 0, "close failed");
        RequireBaseline(start, "the in-flight limit test left something behind");
    }

    const Baseline before = Measure();

    // A receiver that ends without receiving: the queue dies with its endpoint.
    {
        int pair[2];
        NewPair(pair);
        char line[48];
        snprintf(line, sizeof(line), "unixtest leak-child %d", pair[1]);
        const uint64_t child = SpawnChild(line);
        Require(close(pair[1]) == 0, "close failed");
        NewObjects(objects, MaximumRights);
        Require(SendDescriptors(pair[0], "eight!!!", 8, objects, 8) == 8, "sending 8 objects");
        CloseAll(objects, MaximumRights);
        Require(WaitForChild(child) == 0, "the child failed");
        RequireShared(before, "a receiver that exited left objects pinned");
        Require(close(pair[0]) == 0, "close failed");
        RequireBaseline(before, "a receiver that exited left something behind");
    }

    // An array too small: the first two are installed, the other six closed.
    {
        int pair[2];
        NewPair(pair);
        NewObjects(objects, MaximumRights);
        Require(SendDescriptors(pair[0], "eight!!!", 8, objects, 8) == 8, "sending 8 objects");
        CloseAll(objects, MaximumRights);
        Require(User::SharedKilobytes() == before.shared + 8 * SmallKilobytes,
                "the objects are not alive in flight");
        const Received received = ReceiveDescriptors(pair[1], text, 8, CMSG_SPACE(2 * sizeof(int)));
        Require(received.bytes == 8 && IsRights(received, 2) && (received.flags & MSG_CTRUNC) != 0,
                "a short array did not truncate");
        Require(ObjectHolds(received.descriptors[0], SmallObjectBytes, 0) &&
                    ObjectHolds(received.descriptors[1], SmallObjectBytes, 1),
                "the first two objects are not the first two sent");
        Require(User::SharedKilobytes() == before.shared + 2 * SmallKilobytes,
                "the six that did not fit stayed alive");
        CloseAll(received.descriptors, 2);
        CloseAll(pair, 2);
        RequireBaseline(before, "truncation left objects behind");
    }

    // A full descriptor table: as many as fit are installed.
    {
        int pair[2];
        NewPair(pair);
        NewObjects(objects, MaximumRights);
        Require(SendDescriptors(pair[0], "eight!!!", 8, objects, 8) == 8, "sending 8 objects");
        CloseAll(objects, MaximumRights);
        rlimit limits = {};
        Require(getrlimit(RLIMIT_NOFILE, &limits) == 0, "getrlimit failed");
        int highest = 0;
        for (int descriptor = 0; descriptor < 512; ++descriptor)
        {
            highest = fcntl(descriptor, F_GETFD) >= 0 ? descriptor : highest;
        }
        const rlimit tight = {static_cast<rlim_t>(highest + 3), limits.rlim_max};
        const int room = static_cast<int>(tight.rlim_cur) - OpenDescriptors();
        Require(room > 0 && room < MaximumRights && setrlimit(RLIMIT_NOFILE, &tight) == 0,
                "could not lower the descriptor limit");
        const Received received =
            ReceiveDescriptors(pair[1], text, 8, CMSG_SPACE(MaximumRights * sizeof(int)));
        Require(setrlimit(RLIMIT_NOFILE, &limits) == 0, "could not restore the descriptor limit");
        Require(received.bytes == 8 && IsRights(received, room) &&
                    (received.flags & MSG_CTRUNC) != 0,
                "a full table did not truncate");
        Require(User::SharedKilobytes() ==
                    before.shared + static_cast<uint64_t>(room) * SmallKilobytes,
                "the objects that did not fit stayed alive");
        CloseAll(received.descriptors, room);
        CloseAll(pair, 2);
        RequireBaseline(before, "a full table left objects behind");
    }

    // A read() or a recvmsg() with no control buffer takes the bytes and closes the files.
    {
        int pair[2];
        NewPair(pair);
        NewObjects(objects, 2);
        Require(SendDescriptors(pair[0], "read", 4, objects, 1) == 4, "sending an object");
        Require(read(pair[1], text, sizeof(text)) == 4 && memcmp(text, "read", 4) == 0,
                "read lost the bytes");
        Require(SendDescriptors(pair[0], "recv", 4, objects + 1, 1) == 4, "sending an object");
        const Received received = ReceiveDescriptors(pair[1], text, sizeof(text), 0);
        Require(received.bytes == 4 && received.count == 0 && (received.flags & MSG_CTRUNC) != 0,
                "recvmsg without room did not report truncation");
        CloseAll(objects, 2);
        CloseAll(pair, 2);
        RequireBaseline(before, "unwanted files stayed alive");
    }

    // A closed endpoint with files queued, and a send to a closed peer: nothing stays pinned.
    {
        int pair[2];
        NewPair(pair);
        NewObjects(objects, 3);
        Require(SendDescriptors(pair[0], "abc", 3, objects, 3) == 3, "sending 3 objects");
        CloseAll(objects, 3);
        Require(User::SharedKilobytes() == before.shared + 3 * SmallKilobytes,
                "the objects are not alive in flight");
        Require(close(pair[1]) == 0, "close failed");
        RequireShared(before, "a closed endpoint kept its queue's files");
        NewObjects(objects, 2);
        RequireError(SendDescriptors(pair[0], "abc", 3, objects, 2), EPIPE,
                     "send to a closed peer");
        CloseAll(objects, 2);
        RequireShared(before, "a failed send left objects pinned");
        Require(close(pair[0]) == 0, "close failed");
        RequireBaseline(before, "a closed endpoint left something behind");
    }

    // Receivers that are killed: while they wait, and so before anything is sent.
    {
        int pair[2];
        NewPair(pair);
        char line[48];
        snprintf(line, sizeof(line), "unixtest recv-child %d", pair[1]);
        const uint64_t child = SpawnChild(line);
        Require(close(pair[1]) == 0, "close failed");
        usleep(100000);
        Require(kill(static_cast<pid_t>(child), SIGKILL) == 0, "kill failed");
        Require(WaitForChild(child) == User::ExitStatusSignalBase + SIGKILL,
                "the receiving child was not killed");
        NewObjects(objects, 2);
        RequireError(SendDescriptors(pair[0], "abc", 3, objects, 2), EPIPE,
                     "send to a killed receiver");
        CloseAll(objects, 2);
        RequireShared(before, "a killed receiver's endpoint left objects pinned");
        Require(close(pair[0]) == 0, "close failed");
        RequireBaseline(before, "a killed receiver left something behind");
    }

    // Arguments that fail send nothing and leave nothing pinned; a pipe's write end is the
    // witness, since its reader sees the end of the stream only when no reference to it remains.
    {
        int pair[2];
        int ends[2];
        NewPair(pair);
        Require(pipe2(ends, O_NONBLOCK) == 0, "pipe2 failed");
        const int bad[2] = {ends[1], 999};
        RequireError(SendDescriptors(pair[0], "x", 1, bad, 2), EBADF,
                     "a descriptor that is not open");
        const int sockets[2] = {ends[1], pair[0]};
        RequireError(SendDescriptors(pair[0], "x", 1, sockets, 2), EINVAL,
                     "a local socket sent over a socket");
        RequireError(SendDescriptors(pair[0], "", 0, &ends[1], 1), EINVAL,
                     "descriptors with no bytes");
        const int many[MaximumRights + 1] = {ends[1], ends[1], ends[1], ends[1], ends[1],
                                             ends[1], ends[1], ends[1], ends[1]};
        Require(RawSend(pair[0], "x", 1, many, MaximumRights + 1) ==
                    User::SyscallErrorInvalidArgument,
                "9 descriptors were accepted");
        Require(RawSend(pair[0], "x", 1, nullptr, 1) == User::SyscallErrorBadAddress,
                "descriptors without an array");
        const int negative[1] = {-1};
        Require(RawSend(pair[0], "x", 1, negative, 1) == User::SyscallErrorBadDescriptor,
                "a negative descriptor");
        Require(Drain(pair[1]) == -1, "something was queued by a send that failed");
        Require(close(ends[1]) == 0, "close failed");
        Require(read(ends[0], text, 1) == 0, "a failed send left the write end pinned");
        Require(close(ends[0]) == 0, "close failed");
        CloseAll(pair, 2);
        RequireBaseline(before, "a failed send left something behind");
    }

    // A pipe's write end in flight keeps the pipe open, and reaches EOF once it is dropped.
    {
        int pair[2];
        int ends[2];
        NewPair(pair);
        Require(pipe2(ends, O_NONBLOCK) == 0, "pipe2 failed");
        Require(SendDescriptors(pair[0], "w", 1, &ends[1], 1) == 1, "sending the write end");
        Require(close(ends[1]) == 0, "close failed");
        Require(read(ends[0], text, 1) == -1 && errno == EAGAIN,
                "the pipe ended while its write end was in flight");
        const Received received = ReceiveDescriptors(pair[1], text, 1, CMSG_SPACE(sizeof(int)));
        Require(received.bytes == 1 && IsRights(received, 1), "the write end did not arrive");
        Require(write(received.descriptors[0], "z", 1) == 1 && read(ends[0], text, 1) == 1 &&
                    text[0] == 'z',
                "the received write end does not work");
        Require(close(received.descriptors[0]) == 0, "close failed");
        Require(read(ends[0], text, 1) == 0,
                "the pipe stayed open after the last write end closed");
        // Dropped unreceived: the same.
        int again[2];
        Require(pipe2(again, O_NONBLOCK) == 0, "pipe2 failed");
        Require(SendDescriptors(pair[0], "w", 1, &again[1], 1) == 1, "sending the write end");
        Require(close(again[1]) == 0, "close failed");
        Require(read(again[0], text, 1) == -1 && errno == EAGAIN, "the pipe ended in flight");
        Require(close(pair[1]) == 0, "close failed");
        Require(read(again[0], text, 1) == 0, "an unreceived write end stayed open");
        CloseAll(ends, 1);
        CloseAll(again, 1);
        Require(close(pair[0]) == 0, "close failed");
        RequireBaseline(before, "pipes left descriptors behind");
    }

    // A disk file in flight keeps its writer slot; dropping it frees the file.
    {
        int pair[2];
        NewPair(pair);
        int file = open(PassFile, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        Require(file >= 0 && close(file) == 0, "the file could not be created");
        file = open(PassFile, O_RDONLY);
        Require(file >= 0, "the file could not be opened");
        Require(SendDescriptors(pair[0], "f", 1, &file, 1) == 1, "sending the file");
        Require(close(file) == 0, "close failed");
        Require(unlink(PassFile) == -1 && errno == EBUSY, "a file in flight could be removed");
        Require(close(pair[1]) == 0, "close failed");
        Require(unlink(PassFile) == 0, "the file stayed busy after its queue died");
        Require(close(pair[0]) == 0, "close failed");
        RequireBaseline(before, "a file in flight left a descriptor behind");
    }

    // A read stops before the next message that carries files, so two of them are never merged;
    // plain bytes after a carrying message come with it, and a plain message ends before one.
    {
        int pair[2];
        NewPair(pair);
        NewObjects(objects, 4);
        Require(SendDescriptors(pair[0], "p", 1, nullptr, 0) == 1 &&
                    SendDescriptors(pair[0], "q", 1, &objects[0], 1) == 1 &&
                    SendDescriptors(pair[0], "r", 1, nullptr, 0) == 1 &&
                    SendDescriptors(pair[0], "aa", 2, &objects[1], 1) == 2 &&
                    SendDescriptors(pair[0], "bb", 2, &objects[2], 2) == 2,
                "sending the messages");
        CloseAll(objects, 4);
        Received received =
            ReceiveDescriptors(pair[1], text, sizeof(text), CMSG_SPACE(2 * sizeof(int)));
        Require(received.bytes == 1 && text[0] == 'p' && received.count == 0 && received.flags == 0,
                "plain bytes were merged with a carrying message");
        received = ReceiveDescriptors(pair[1], text, sizeof(text), CMSG_SPACE(2 * sizeof(int)));
        Require(received.bytes == 2 && memcmp(text, "qr", 2) == 0 && IsRights(received, 1) &&
                    ObjectHolds(received.descriptors[0], SmallObjectBytes, 0),
                "the plain byte after a carrying message did not come with it");
        close(received.descriptors[0]);
        received = ReceiveDescriptors(pair[1], text, sizeof(text), CMSG_SPACE(2 * sizeof(int)));
        Require(received.bytes == 2 && memcmp(text, "aa", 2) == 0 && IsRights(received, 1) &&
                    ObjectHolds(received.descriptors[0], SmallObjectBytes, 1),
                "the first carrying message ran into the second");
        close(received.descriptors[0]);
        received = ReceiveDescriptors(pair[1], text, sizeof(text), CMSG_SPACE(2 * sizeof(int)));
        Require(received.bytes == 2 && memcmp(text, "bb", 2) == 0 && IsRights(received, 2) &&
                    ObjectHolds(received.descriptors[0], SmallObjectBytes, 2) &&
                    ObjectHolds(received.descriptors[1], SmallObjectBytes, 3),
                "the second carrying message is wrong");
        CloseAll(received.descriptors, 2);
        CloseAll(pair, 2);
        RequireBaseline(before, "the ordering test left something behind");
    }

    // A message split by a full ring carries its files once, with the first piece.
    {
        int pair[2];
        NewPair(pair);
        const int object = NewObject(SmallObjectBytes, 5);
        static uint8_t big[RingBytes + 4096];
        const ssize_t sent =
            SendDescriptors(pair[0], big, sizeof(big), &object, 1, MSG_NOSIGNAL | MSG_DONTWAIT);
        Require(sent > 0 && static_cast<size_t>(sent) <= RingBytes, "the split send went wrong");
        Require(close(object) == 0, "close failed");
        int arrived = 0;
        size_t total = 0;
        while (total < static_cast<size_t>(sent))
        {
            uint8_t piece[Piece];
            const Received received =
                ReceiveDescriptors(pair[1], piece, sizeof(piece), CMSG_SPACE(2 * sizeof(int)));
            Require(received.bytes > 0, "the split message ended early");
            arrived += received.count;
            if (received.count > 0)
            {
                Require(total == 0 && ObjectHolds(received.descriptors[0], SmallObjectBytes, 5),
                        "the files came with a later piece");
                close(received.descriptors[0]);
            }
            total += static_cast<size_t>(received.bytes);
        }
        Require(arrived == 1, "the split message did not carry its file exactly once");
        CloseAll(pair, 2);
        RequireBaseline(before, "the split message left something behind");
    }

    printf("unixtest: leak ok, descriptors never leak: unreceived, truncated, closed, killed, "
           "refused and over the limit\n");
    exit(0);
}

} // namespace

constexpr char Help[] =
    "usage: unixtest names|serve|poll|signal|pair|rights|kill|leak|gather|pass-receive|pass-send\n"
    "Checks local (AF_UNIX) stream sockets: names, the address and listen rules; serve, a server\n"
    "and four client processes exchanging 1 MiB each way with checksums; poll, wake-ups on data,\n"
    "room and hang-up; signal, EPIPE with and without MSG_NOSIGNAL; pair, a socketpair shared "
    "with\n"
    "a child and the peer's process ID; kill, children killed while connecting or reading;\n"
    "leak, descriptors passed over sockets that are never received, truncated or refused leave\n"
    "no objects, pipe ends or files alive; pass-receive and pass-send, two unrelated processes "
    "(run\n"
    "the first in the background) passing an object, a pipe and a disk file.";

int main(int argc, char** argv)
{
    if (User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc < 2)
    {
        puts("usage: unixtest "
             "names|serve|poll|signal|pair|rights|kill|leak|gather|pass-receive|pass-send");
        return 1;
    }
    command = argv[1];
    const auto number = [&](int index)
    { return static_cast<int>(strtol(argv[index], nullptr, 10)); };
    if (argc == 2 && strcmp(command, "names") == 0)
    {
        NamesCommand();
    }
    if (argc == 2 && strcmp(command, "serve") == 0)
    {
        Serve();
    }
    if (argc == 2 && strcmp(command, "poll") == 0)
    {
        Poll();
    }
    if (argc == 2 && strcmp(command, "signal") == 0)
    {
        SignalCommand();
    }
    if (argc == 2 && strcmp(command, "pair") == 0)
    {
        Pair();
    }
    if (argc == 2 && strcmp(command, "rights") == 0)
    {
        RightsCommand();
    }
    if (argc == 4 && strcmp(command, "rights-child") == 0)
    {
        RightsChild(argv[2], static_cast<pid_t>(number(3)));
    }
    if (argc == 2 && strcmp(command, "kill") == 0)
    {
        Kill();
    }
    if (argc == 2 && strcmp(command, "pass-receive") == 0)
    {
        PassReceive();
    }
    if (argc == 2 && strcmp(command, "pass-send") == 0)
    {
        PassSend();
    }
    if (argc == 2 && strcmp(command, "gather") == 0)
    {
        GatherCommand();
    }
    if (argc == 2 && strcmp(command, "leak") == 0)
    {
        Leak();
    }
    if (argc == 3 && strcmp(command, "leak-child") == 0)
    {
        LeakChild(number(2));
    }
    if (argc == 3 && strcmp(command, "recv-child") == 0)
    {
        ReceiveChild(number(2));
    }
    if (argc == 4 && strcmp(command, "client") == 0)
    {
        ClientChild(number(2), strtoull(argv[3], nullptr, 10));
    }
    if (argc == 4 && strcmp(command, "poll-child") == 0)
    {
        PollChild(number(2), number(3));
    }
    if (argc == 3 && strcmp(command, "pair-child") == 0)
    {
        PairChild(number(2));
    }
    if (argc == 3 && strcmp(command, "connect-child") == 0)
    {
        ConnectChild(strtoull(argv[2], nullptr, 10));
    }
    if (argc == 3 && strcmp(command, "read-child") == 0)
    {
        ReadChild(number(2));
    }
    puts("usage: unixtest "
         "names|serve|poll|signal|pair|rights|kill|leak|gather|pass-receive|pass-send");
    return 1;
}

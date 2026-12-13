#include "user/desktop/client/socket_peer.h"

#include "user/desktop/session/gate.h"
#include "user/desktop/wire/messages.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifdef SO_PEERCRED_FEATHER
#include <featheros/security.h>

#include "user/syscall_abi.h"
#endif

#include <algorithm>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::Desktop
{

namespace
{

constexpr uint64_t PageBytes = 4096;
constexpr size_t MaxRights = 8;
constexpr int ConnectRetryMs = 100;

uint64_t RoundUp(uint64_t bytes)
{
    return (bytes + PageBytes - 1) / PageBytes * PageBytes;
}

Peer::Io Classify(ssize_t count, size_t* done)
{
    if (count > 0)
    {
        *done = static_cast<size_t>(count);
        return Peer::Io::Done;
    }
    if (count == 0)
    {
        return Peer::Io::WouldBlock;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK)
    {
        return Peer::Io::WouldBlock;
    }
    return errno == EPIPE || errno == ECONNRESET ? Peer::Io::Closed : Peer::Io::Failed;
}

// The user of the process that listens; false when the system cannot tell.
bool ServerUser(int descriptor, uint32_t* user)
{
#if defined(SO_PEERCRED_FEATHER)
    User::PeerCredentials credentials = {};
    socklen_t size = sizeof(credentials);
    if (getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED_FEATHER, &credentials, &size) != 0 ||
        size < sizeof(credentials))
    {
        return false;
    }
    *user = credentials.user;
    return true;
#elif defined(SO_PEERCRED)
    struct ucred credentials = {};
    socklen_t size = sizeof(credentials);
    if (getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0 ||
        size < sizeof(credentials))
    {
        return false;
    }
    *user = credentials.uid;
    return true;
#else
    (void)descriptor;
    (void)user;
    return false;
#endif
}

// A connected, non-blocking, close-on-exec socket, or -1 with errno.
int Dial(const char* name)
{
    sockaddr_un address = {};
    const size_t length = strlen(name);
    if (length + 1 >= sizeof(address.sun_path))
    {
        errno = EINVAL;
        return -1;
    }
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, length);
    const auto size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length);
#ifdef SOCK_CLOEXEC
    const int descriptor = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
    const int descriptor = socket(AF_UNIX, SOCK_STREAM, 0);
#endif
    if (descriptor < 0)
    {
        return -1;
    }
    // Non-blocking from the start: a listener whose backlog is full makes a blocking connect
    // wait for ever, whatever timeout_ms says, and a role must not be able to hang there.
    const int flags = fcntl(descriptor, F_GETFL);
    if (flags >= 0 && fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) == 0 &&
        fcntl(descriptor, F_SETFD, FD_CLOEXEC) == 0 &&
        connect(descriptor, reinterpret_cast<sockaddr*>(&address), size) == 0)
    {
        return descriptor;
    }
    const int reason = errno;
    close(descriptor);
    errno = reason;
    return -1;
}

} // namespace

SocketPeer::~SocketPeer()
{
    Close();
}

bool SocketPeer::Connect(const char* name, int timeout_ms)
{
    // A program `desktop` granted a role waits here until the grant is on its way, so that its
    // Hello is never handled before it; a program that was not started that way passes at once.
    // The time it waits there is not the connection's: timeout_ms starts after it.
    Session::PassGate();
    name = Wire::DisplayName(name, getenv("FEATHER_DISPLAY"), issetugid() != 0);
    for (int waited = 0;; waited += ConnectRetryMs)
    {
        const int descriptor = Dial(name);
        if (descriptor >= 0)
        {
            Close();
            m_socket = descriptor;
            m_name = name;
            m_parent = static_cast<long>(getppid());
            m_server_known = ServerUser(descriptor, &m_server_user);
            return true;
        }
        if (errno == EINVAL || waited >= timeout_ms)
        {
            return false;
        }
        usleep(ConnectRetryMs * 1000);
    }
}

Peer::Rejoin SocketPeer::Reconnect()
{
    if (!m_server_known || static_cast<long>(getppid()) != m_parent)
    {
        return Rejoin::Never;
    }
    const int descriptor = Dial(m_name.c_str());
    if (descriptor < 0)
    {
        return Rejoin::Later;
    }
    uint32_t user = 0;
    if (!ServerUser(descriptor, &user) || user != m_server_user)
    {
        // Someone else holds the name while the compositor is away.
        close(descriptor);
        return Rejoin::Later;
    }
    Close();
    m_socket = descriptor;
    return Rejoin::Joined;
}

Peer::Io SocketPeer::Read(uint8_t* buffer, size_t capacity, size_t* count)
{
    if (m_socket < 0)
    {
        return Io::Closed;
    }
    for (;;)
    {
        alignas(cmsghdr) char control[CMSG_SPACE(MaxRights * sizeof(int))];
        iovec vector = {buffer, capacity};
        msghdr message = {};
        message.msg_iov = &vector;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        const ssize_t got = recvmsg(m_socket, &message, MSG_DONTWAIT);
        if (got < 0)
        {
            // A failed call leaves the control buffer untouched, so it is not parsed.
            if (errno == EINTR)
            {
                continue;
            }
            return Classify(got, count);
        }
        // The protocol sends no descriptor to a client: close what a misbehaving server did.
        for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr;
             header = CMSG_NXTHDR(&message, header))
        {
            if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
                header->cmsg_len < CMSG_LEN(0))
            {
                continue;
            }
            const size_t arrived = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t index = 0; index < arrived; ++index)
            {
                int descriptor = -1;
                memcpy(&descriptor, CMSG_DATA(header) + index * sizeof(int), sizeof(int));
                if (descriptor >= 0)
                {
                    close(descriptor);
                }
            }
        }
        if (got == 0)
        {
            return Io::Closed;
        }
        if (got > 0 && (message.msg_flags & MSG_CTRUNC) != 0)
        {
            return Io::Failed;
        }
        return Classify(got, count);
    }
}

Peer::Io SocketPeer::Write(const uint8_t* bytes, size_t length, size_t* count)
{
    if (m_socket < 0)
    {
        return Io::Closed;
    }
    for (;;)
    {
        const ssize_t sent = send(m_socket, bytes, length, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR)
        {
            continue;
        }
        return Classify(sent, count);
    }
}

Peer::Io SocketPeer::WriteWithDescriptor(const uint8_t* bytes, size_t length, int descriptor,
                                         size_t* count)
{
    if (m_socket < 0)
    {
        return Io::Closed;
    }
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    iovec vector = {const_cast<uint8_t*>(bytes), length};
    msghdr message = {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    cmsghdr* rights = CMSG_FIRSTHDR(&message);
    rights->cmsg_level = SOL_SOCKET;
    rights->cmsg_type = SCM_RIGHTS;
    rights->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(rights), &descriptor, sizeof(int));
    for (;;)
    {
        const ssize_t sent = sendmsg(m_socket, &message, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR)
        {
            continue;
        }
        return Classify(sent, count);
    }
}

uint32_t SocketPeer::Wait(uint32_t interest, int timeout_ms)
{
    if (m_socket < 0 && interest != 0)
    {
        return Broken;
    }
    std::vector<pollfd> entries(2 + m_readers.size(), pollfd{-1, 0, 0});
    entries[0] = {m_socket, 0, 0};
    entries[1] = {m_watched, 0, 0};
    for (size_t index = 0; index < m_readers.size(); ++index)
    {
        entries[2 + index] = {m_readers[index], POLLIN, 0};
    }
    pollfd& wait = entries[0];
    wait.events = static_cast<short>(((interest & Readable) != 0 ? POLLIN : 0) |
                                     ((interest & Writable) != 0 ? POLLOUT : 0));
    entries[1].events = static_cast<short>(((m_watch_interest & Readable) != 0 ? POLLIN : 0) |
                                           ((m_watch_interest & Writable) != 0 ? POLLOUT : 0));
    if (poll(entries.data(), entries.size(), timeout_ms) <= 0)
    {
        return 0;
    }
    uint32_t ready = 0;
    for (size_t index = 0; index < m_readers.size(); ++index)
    {
        if ((entries[2 + index].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
        {
            ready |= WatchReadable;
        }
    }
    if (m_watched >= 0)
    {
        if ((entries[1].revents & (POLLIN | POLLHUP)) != 0)
        {
            ready |= WatchReadable;
        }
        if ((entries[1].revents & POLLOUT) != 0)
        {
            ready |= WatchWritable;
        }
        if ((entries[1].revents & (POLLERR | POLLNVAL)) != 0)
        {
            ready |= WatchBroken;
        }
    }
    if ((wait.revents & POLLIN) != 0)
    {
        ready |= Readable;
    }
    if ((wait.revents & POLLOUT) != 0)
    {
        ready |= Writable;
    }
    if ((wait.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
    {
        ready |= Broken;
    }
    return ready;
}

void SocketPeer::WatchReaders(const int* descriptors, size_t count)
{
    m_readers.assign(descriptors, descriptors + count);
}

void SocketPeer::Watch(int descriptor, uint32_t interest)
{
    m_watched = descriptor;
    m_watch_interest = interest;
}

int64_t SocketPeer::NowMilliseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

int SocketPeer::Descriptor() const
{
    return m_socket;
}

void SocketPeer::Close()
{
    if (m_socket >= 0)
    {
        close(m_socket);
        m_socket = -1;
    }
}

bool SocketPeer::CreateMemory(uint64_t bytes, int* descriptor, uint32_t** pixels)
{
    const uint64_t rounded = RoundUp(bytes);
    const int object = memfd_create("window", MFD_CLOEXEC);
    if (object < 0)
    {
        return false;
    }
    if (ftruncate(object, static_cast<off_t>(rounded)) != 0)
    {
        close(object);
        return false;
    }
    void* memory =
        mmap(nullptr, static_cast<size_t>(rounded), PROT_READ | PROT_WRITE, MAP_SHARED, object, 0);
    if (memory == MAP_FAILED)
    {
        close(object);
        return false;
    }
    *descriptor = object;
    *pixels = static_cast<uint32_t*>(memory);
    return true;
}

void SocketPeer::Unmap(uint32_t* pixels, uint64_t bytes)
{
    munmap(pixels, static_cast<size_t>(RoundUp(bytes)));
}

void SocketPeer::CloseDescriptor(int descriptor)
{
    close(descriptor);
}

} // namespace FeatherOS::Desktop

#include "user/desktop/compositor/transport.h"
#include "user/desktop/compositor/round.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

#ifdef SO_PEERCRED_FEATHER
#include <featheros/security.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::Desktop
{

namespace
{

bool MakeNonBlocking(int descriptor)
{
    const int flags = fcntl(descriptor, F_GETFL);
    if (flags < 0 || fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) != 0)
    {
        return false;
    }
    // posix_spawn hands on every descriptor that is not close-on-exec, and the compositor starts
    // clients.
    return fcntl(descriptor, F_SETFD, FD_CLOEXEC) == 0;
}

} // namespace

SocketTransport::~SocketTransport()
{
    for (const auto& entry : m_clients)
    {
        close(entry.second);
    }
    if (m_listener >= 0)
    {
        close(m_listener);
    }
}

void SocketTransport::BindServer(Server* server)
{
    m_server = server;
}

SocketTransport::ListenResult SocketTransport::Listen(const char* name)
{
    const size_t length = strlen(name);
    sockaddr_un address = {};
    if (length == 0 || length + 1 >= sizeof(address.sun_path))
    {
        m_error = EINVAL;
        return ListenResult::Failed;
    }
#ifdef SOCK_CLOEXEC
    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
    const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
#endif
    if (listener < 0)
    {
        m_error = errno;
        return ListenResult::Failed;
    }
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, length);
    const auto size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length);
    if (!MakeNonBlocking(listener) ||
        bind(listener, reinterpret_cast<sockaddr*>(&address), size) != 0 ||
        listen(listener, SOMAXCONN) != 0)
    {
        m_error = errno;
        close(listener);
        return m_error == EADDRINUSE ? ListenResult::InUse : ListenResult::Failed;
    }
    Adopt(listener);
    return ListenResult::Ok;
}

void SocketTransport::Adopt(int listener)
{
    if (m_listener >= 0)
    {
        close(m_listener);
    }
    m_listener = listener;
}

void SocketTransport::CloseListener()
{
    if (m_listener >= 0)
    {
        close(m_listener);
        m_listener = -1;
    }
}

int SocketTransport::Error() const
{
    return m_error;
}

int SocketTransport::ListenerDescriptor(int64_t now) const
{
    return m_paused_until >= 0 && now < m_paused_until ? -1 : m_listener;
}

int64_t SocketTransport::ResumeAt(int64_t now) const
{
    return m_paused_until >= 0 && now < m_paused_until ? m_paused_until : -1;
}

ClientId SocketTransport::NextId()
{
    do
    {
        ++m_last_id;
    } while (m_last_id == 0 || m_clients.count(m_last_id) != 0);
    return m_last_id;
}

void SocketTransport::SetAcceptHook(AcceptHook* hook)
{
    m_accept_hook = hook;
}

void SocketTransport::AcceptPending(int64_t now)
{
    if (m_listener < 0 || m_server == nullptr || ListenerDescriptor(now) < 0)
    {
        return;
    }
    for (int accepted = 0; accepted < MaxAcceptsPerPass;)
    {
#ifdef SOCK_CLOEXEC
        const int descriptor = accept4(m_listener, nullptr, nullptr, SOCK_CLOEXEC);
#else
        const int descriptor = accept(m_listener, nullptr, nullptr);
#endif
        if (descriptor < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK)
            {
                // EMFILE and the like: a kernel that keeps the connection queued would make poll
                // report the listener at once, forever.
                m_paused_until = now + AcceptPauseMs;
            }
            return;
        }
        ++accepted;
        if (!MakeNonBlocking(descriptor))
        {
            close(descriptor);
            continue;
        }
        const ClientId id = NextId();
        m_clients[id] = descriptor;
        int64_t process = 0;
        bool service = false;
        uint64_t rights = 0;
        uint32_t user = 0;
        uint32_t real_user = 0;
        bool set_id = false;
        bool attested = false;
        bool confined = false;
#if defined(SO_PEERCRED_FEATHER)
        User::PeerCredentials credentials = {};
        socklen_t size = sizeof(credentials);
        const int result =
            getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED_FEATHER, &credentials, &size);
        if (result == 0 && size >= sizeof(credentials))
        {
            process = static_cast<int64_t>(credentials.process);
            m_processes[id] = process;
            rights = credentials.rights;
            user = credentials.user;
            real_user = credentials.real_user;
            set_id = (credentials.flags & User::CredentialSetId) != 0;
            confined = (credentials.flags & User::CredentialConfined) != 0;
            attested = true;
        }
        service = PeerHoldsService(result, credentials, size);
#elif defined(SO_PEERCRED)
        struct ucred credentials = {};
        socklen_t size = sizeof(credentials);
        if (getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
            size >= sizeof(credentials))
        {
            process = credentials.pid;
            m_processes[id] = process;
        }
#endif
        if (m_log)
        {
            printf("compositor: accepted process %lld service %d rights 0x%llx\n",
                   static_cast<long long>(process), service ? 1 : 0,
                   static_cast<unsigned long long>(rights));
            fflush(stdout);
        }
        if (m_accept_hook != nullptr)
        {
            m_accept_hook->BeforeAccept(now);
        }
        if (!m_server->Accept(id, process, now, service, user, real_user, set_id, attested,
                              confined))
        {
            // Refused: the Server has queued its Error and disconnected, which closed the socket.
            // The bytes sent stay readable by the peer after the close.
            Disconnect(id);
        }
    }
}

void SocketTransport::Clients(std::vector<Entry>* out) const
{
    out->clear();
    out->reserve(m_clients.size());
    for (const auto& entry : m_clients)
    {
        out->push_back(Entry{entry.first, entry.second});
    }
}

void SocketTransport::Drop(ClientId client)
{
    // Out of the table first: the Server may call Disconnect for it, and nothing may use the
    // number again.
    const auto found = m_clients.find(client);
    if (found == m_clients.end())
    {
        return;
    }
    const int descriptor = found->second;
    m_clients.erase(found);
    m_processes.erase(client);
    m_server->ClientGone(client);
    close(descriptor);
}

void SocketTransport::ReadClient(ClientId client, int64_t now)
{
    ReadBudget budget;
    m_mapped_in_read = 0;
    while (budget.Left(m_mapped_in_read))
    {
        // The Server may have ended the client during the last Receive.
        const auto found = m_clients.find(client);
        if (found == m_clients.end() || m_server == nullptr)
        {
            return;
        }
        uint8_t bytes[ReadChunk];
        alignas(cmsghdr) char control[CMSG_SPACE(MaxRights * sizeof(int))];
        iovec vector = {bytes, budget.Capacity(sizeof(bytes))};
        msghdr message = {};
        message.msg_iov = &vector;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        const ssize_t count = recvmsg(found->second, &message, MSG_DONTWAIT);
        if (count < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK)
            {
                Drop(client);
            }
            return;
        }

        int descriptors[MaxRights];
        size_t descriptor_count = 0;
        bool truncated = (message.msg_flags & MSG_CTRUNC) != 0;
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
                if (descriptor_count < MaxRights)
                {
                    descriptors[descriptor_count++] = descriptor;
                }
                else
                {
                    close(descriptor);
                    truncated = true;
                }
            }
        }

        if (count == 0)
        {
            for (size_t index = 0; index < descriptor_count; ++index)
            {
                close(descriptors[index]);
            }
            Drop(client);
            return;
        }
        budget.Charge(static_cast<size_t>(count), descriptor_count);
        m_server->Receive(client, bytes, static_cast<size_t>(count), descriptors, descriptor_count,
                          truncated, now);
    }
}

int64_t SocketTransport::Send(ClientId client, const uint8_t* bytes, size_t length)
{
    const auto found = m_clients.find(client);
    if (found == m_clients.end())
    {
        return -1;
    }
    if (length == 0)
    {
        return 0;
    }
    for (;;)
    {
        const ssize_t sent = send(found->second, bytes, length, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent >= 0)
        {
            return sent;
        }
        if (errno == EINTR)
        {
            continue;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    }
}

Transport::MapError SocketTransport::Map(int descriptor, uint64_t bytes, bool writable,
                                         uint32_t** pixels)
{
    if (bytes == 0)
    {
        return MapError::Invalid;
    }
    // The kernel checks the object's size against the length before mapping, and an object never
    // changes size once sized (M36), so what is mapped stays accessible.
    const int protection = writable ? PROT_READ | PROT_WRITE : PROT_READ;
    void* memory = mmap(nullptr, static_cast<size_t>(bytes), protection, MAP_SHARED, descriptor, 0);
    if (memory == MAP_FAILED)
    {
        return errno == ENOMEM ? MapError::NoMemory : MapError::Invalid;
    }
    *pixels = static_cast<uint32_t*>(memory);
    m_mapped_in_read += bytes;
    return MapError::None;
}

void SocketTransport::Unmap(uint32_t* pixels, uint64_t bytes)
{
    munmap(pixels, static_cast<size_t>(bytes));
}

void SocketTransport::CloseDescriptor(int descriptor)
{
    close(descriptor);
}

void SocketTransport::Disconnect(ClientId client)
{
    const auto found = m_clients.find(client);
    if (found == m_clients.end())
    {
        return;
    }
    close(found->second);
    m_clients.erase(found);
    m_processes.erase(client);
}

bool PeerHoldsService(int result, const User::PeerCredentials& credentials, socklen_t size)
{
    // A set-id peer is trusted with nothing, and a socketpair end names no rights.
    constexpr uint32_t Untrusted = User::CredentialSetId | User::CredentialPair;
    return result == 0 && size >= sizeof(credentials) && (credentials.flags & Untrusted) == 0 &&
           (credentials.rights & User::RightService) != 0;
}

bool MayKill(int64_t process, int64_t self)
{
    return process > 0 && process <= INT32_MAX && process != self;
}

bool StatusRefusesForceQuit(const char* status)
{
    const char* uids = strstr(status, "Uid:\t");
    const char* rights = strstr(status, "Rights:\t0x");
    const char* set_id = strstr(status, "SetId:\t");
    if (uids == nullptr || rights == nullptr || set_id == nullptr)
    {
        return true;
    }
    char* end = nullptr;
    unsigned long long ids[3] = {};
    const char* cursor = uids + 5;
    for (unsigned long long& id : ids)
    {
        id = strtoull(cursor, &end, 10);
        if (end == cursor)
        {
            return true;
        }
        cursor = end;
    }
    // A set-id process is trusted with nothing, whatever ids it shows now.
    if (set_id[7] != '0' || (set_id[8] != '\n' && set_id[8] != '\0'))
    {
        return true;
    }
    const unsigned long long held = strtoull(rights + 8, &end, 16);
    if (isxdigit(static_cast<unsigned char>(rights[8])) == 0 || (*end != '\n' && *end != '\0'))
    {
        return true;
    }
    // The effective, real and saved ids; a saved id of 0 lets the process come back to uid 0.
    for (const unsigned long long id : ids)
    {
        const uint32_t user = static_cast<uint32_t>(id);
        if (id > UINT32_MAX || Session::RefusesForceQuit(false, user, user, false))
        {
            return true;
        }
    }
    return Session::RefusesForceQuit((held & User::RightService) != 0, 1000, 1000, false);
}

uint64_t ParentFromStatus(const char* status)
{
    const char* line = strstr(status, "PPid:");
    if (line == nullptr || (line != status && line[-1] != '\n'))
    {
        return 0;
    }
    char* end = nullptr;
    const unsigned long long parent = strtoull(line + 5, &end, 10);
    return end == line + 5 ? 0 : parent;
}

uint64_t ParentOfProcess(uint64_t process)
{
    char path[32];
    snprintf(path, sizeof(path), "/proc/%llu/status", static_cast<unsigned long long>(process));
    char text[4096];
    const int descriptor = open(path, O_RDONLY);
    const ssize_t size = descriptor < 0 ? -1 : read(descriptor, text, sizeof(text) - 1);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    if (size <= 0)
    {
        return 0;
    }
    text[size] = '\0';
    return ParentFromStatus(text);
}

namespace
{

// The kernel's /proc answer for the process now, not the copy the connection took at accept.
bool ProcessStillMayBeEnded(int64_t process)
{
#if defined(SO_PEERCRED_FEATHER)
    char path[32];
    snprintf(path, sizeof(path), "/proc/%lld/status", static_cast<long long>(process));
    char text[4096];
    const int descriptor = open(path, O_RDONLY);
    const ssize_t size = descriptor < 0 ? -1 : read(descriptor, text, sizeof(text) - 1);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    if (size <= 0)
    {
        return false;
    }
    text[size] = '\0';
    return !StatusRefusesForceQuit(text);
#else
    (void)process;
    return true;
#endif
}

} // namespace

void SocketTransport::ForceQuitRefused(ClientId client)
{
    if (m_log)
    {
        printf("compositor: force quit: refused client %u\n", client);
        fflush(stdout);
    }
}

void SocketTransport::SetLog(bool log)
{
    m_log = log;
}

bool SocketTransport::Kill(ClientId client)
{
    const auto found = m_processes.find(client);
    if (found == m_processes.end() || !MayKill(found->second, getpid()))
    {
        if (m_log)
        {
            printf("compositor: force quit: client %u has no process to end\n", client);
            fflush(stdout);
        }
        return true;
    }
    if (!ProcessStillMayBeEnded(found->second))
    {
        if (m_log)
        {
            printf("compositor: force quit: refused client %u (its credentials now)\n", client);
            fflush(stdout);
        }
        return false;
    }
    const int result = kill(static_cast<pid_t>(found->second), SIGKILL);
    if (m_log)
    {
        if (result != 0)
        {
            printf("compositor: force quit: kill %lld: %s\n", static_cast<long long>(found->second),
                   strerror(errno));
        }
        else
        {
            printf("compositor: force quit: process %lld\n", static_cast<long long>(found->second));
        }
        fflush(stdout);
    }
    return true;
}

} // namespace FeatherOS::Desktop

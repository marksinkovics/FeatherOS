#include "user/desktop/session/session_sockets.h"

#include "user/syscall_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::Desktop::Session
{

int MoveToOwnRange(int descriptor)
{
    const int moved = fcntl(descriptor, F_DUPFD_CLOEXEC, OwnDescriptorBase);
    const int reason = errno;
    close(descriptor);
    errno = reason;
    return moved;
}

SessionSockets::SessionSockets(SessionServer& server) : m_server(server), m_prepared{}
{
    for (int& descriptor : m_descriptors)
    {
        descriptor = -1;
    }
}

SessionSockets::~SessionSockets()
{
    for (int slot = 0; slot < static_cast<int>(MaxSessionConnections); ++slot)
    {
        if (m_descriptors[slot] >= 0)
        {
            Drop(slot);
        }
    }
}

size_t SessionSockets::Count() const
{
    return m_server.Count();
}

void SessionSockets::Drop(int slot)
{
    if (m_descriptors[slot] >= 0)
    {
        close(m_descriptors[slot]);
        m_descriptors[slot] = -1;
    }
    m_server.Close(slot);
}

void SessionSockets::Prepare(int listener, int64_t now, std::vector<pollfd>* entries)
{
    m_base = entries->size();
    if (m_paused_until >= 0 && now >= m_paused_until)
    {
        m_paused_until = -1;
    }
    m_listener_entry = listener >= 0 && m_paused_until < 0;
    if (m_listener_entry)
    {
        entries->push_back({listener, POLLIN, 0});
    }
    m_prepared_count = 0;
    for (int slot = 0; slot < static_cast<int>(MaxSessionConnections); ++slot)
    {
        if (m_descriptors[slot] < 0)
        {
            continue;
        }
        short events = 0;
        events |= m_server.WantsRead(slot) ? POLLIN : 0;
        events |= m_server.WantsWrite(slot) ? POLLOUT : 0;
        if (events == 0)
        {
            continue;
        }
        entries->push_back({m_descriptors[slot], events, 0});
        m_prepared[m_prepared_count++] = slot;
    }
}

void SessionSockets::AcceptSome(int listener, int64_t now)
{
    for (size_t round = 0; round < MaxAcceptsPerRound; ++round)
    {
        const int accepted = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (accepted < 0)
        {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            {
                m_paused_until = now + AcceptPauseMs;
            }
            return;
        }
        const int descriptor = MoveToOwnRange(accepted);
        if (descriptor < 0)
        {
            m_paused_until = now + AcceptPauseMs;
            return;
        }
        ucred credentials = {};
        socklen_t size = sizeof(credentials);
        const int flags = fcntl(descriptor, F_GETFL);
        const bool ready =
            flags >= 0 && fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) == 0 &&
            getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
            credentials.pid > 0;
        User::PeerCredentials attested = {};
        socklen_t attested_size = sizeof(attested);
        RemovablePeer removable;
        removable.valid = ready &&
                          getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED_FEATHER, &attested,
                                     &attested_size) == 0 &&
                          attested_size == sizeof(attested) &&
                          attested.process == static_cast<uint64_t>(credentials.pid);
        removable.real_user = attested.real_user;
        removable.rights = attested.rights;
        removable.set_id = (attested.flags & User::CredentialSetId) != 0;
        removable.view = (attested.flags & User::CredentialConfined) != 0;
        const int slot = ready ? m_server.Open(static_cast<uint64_t>(credentials.pid), now,
                                               static_cast<uint32_t>(credentials.uid), removable)
                               : -1;
        if (slot < 0)
        {
            close(descriptor);
            continue;
        }
        m_descriptors[slot] = descriptor;
    }
}

void SessionSockets::Read(int slot, int64_t now)
{
    uint8_t buffer[MaxFrameSize];
    alignas(cmsghdr) char control[CMSG_SPACE(MaxRightsPerRead * sizeof(int))];
    iovec vector = {buffer, sizeof(buffer)};
    msghdr message = {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    const ssize_t count = recvmsg(m_descriptors[slot], &message, MSG_DONTWAIT);
    const int reason = errno;
    int received[MaxRightsPerRead];
    size_t received_count = 0;
    bool overflow = (message.msg_flags & MSG_CTRUNC) != 0;
    if (count >= 0)
    {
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
                const int own = descriptor >= 0 ? MoveToOwnRange(descriptor) : -1;
                if (own < 0)
                {
                    overflow = true;
                }
                else if (received_count < MaxRightsPerRead)
                {
                    received[received_count++] = own;
                }
                else
                {
                    close(own);
                    overflow = true;
                }
            }
        }
    }
    if (count > 0)
    {
        if (overflow)
        {
            for (size_t index = 0; index < received_count; ++index)
            {
                close(received[index]);
            }
            m_server.Fail(slot);
            return;
        }
        m_server.Received(slot, buffer, static_cast<size_t>(count), now, received, received_count);
        return;
    }
    for (size_t index = 0; index < received_count; ++index)
    {
        close(received[index]);
    }
    if (count == 0 || (reason != EAGAIN && reason != EWOULDBLOCK && reason != EINTR))
    {
        m_server.Fail(slot);
    }
}

void SessionSockets::Write(int slot)
{
    size_t pending = 0;
    const uint8_t* bytes = m_server.Pending(slot, &pending);
    if (pending == 0)
    {
        return;
    }
    const ssize_t count = send(m_descriptors[slot], bytes, pending, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (count > 0)
    {
        m_server.Written(slot, static_cast<size_t>(count));
    }
    else if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
    {
        m_server.Fail(slot);
    }
}

void SessionSockets::Dispatch(int listener, const std::vector<pollfd>& entries, int64_t now)
{
    size_t index = m_base;
    if (m_listener_entry)
    {
        if (index < entries.size())
        {
            const short events = entries[index].revents;
            if ((events & POLLIN) != 0)
            {
                AcceptSome(listener, now);
            }
            else if ((events & (POLLERR | POLLNVAL | POLLHUP)) != 0)
            {
                // Reported at once for as long as it lasts, and nothing here would clear it.
                m_paused_until = now + AcceptPauseMs;
            }
        }
        ++index;
    }
    for (size_t at = 0; at < m_prepared_count && index + at < entries.size(); ++at)
    {
        const int slot = m_prepared[at];
        const pollfd& entry = entries[index + at];
        if (m_descriptors[slot] != entry.fd || entry.revents == 0)
        {
            continue;
        }
        if ((entry.revents & (POLLERR | POLLNVAL)) != 0)
        {
            m_server.Fail(slot);
            continue;
        }
        if (m_server.WantsRead(slot) && (entry.revents & (POLLIN | POLLHUP)) != 0)
        {
            Read(slot, now);
        }
        if (m_server.WantsWrite(slot))
        {
            Write(slot);
        }
    }
    m_prepared_count = 0;
    Sweep(now);
}

void SessionSockets::Sweep(int64_t now)
{
    m_server.Expire(now);
    for (int slot = 0; slot < static_cast<int>(MaxSessionConnections); ++slot)
    {
        if (m_descriptors[slot] >= 0 && m_server.Finished(slot))
        {
            Drop(slot);
        }
    }
}

int64_t SessionSockets::NextDeadline() const
{
    int64_t best = m_server.NextDeadline();
    if (m_paused_until >= 0 && (best < 0 || m_paused_until < best))
    {
        best = m_paused_until;
    }
    return best;
}

} // namespace FeatherOS::Desktop::Session

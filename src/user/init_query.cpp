#include "init_query.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::User::Init
{

namespace
{

#ifdef SOCK_NONBLOCK
constexpr int SocketFlags = SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK;
#else
constexpr int SocketFlags = SOCK_STREAM;
#endif

constexpr uint64_t ReadChunk = 512;

uint16_t HeaderOpcode(const uint8_t* reply)
{
    uint16_t value = 0;
    memcpy(&value, reply, sizeof(value));
    return value;
}

int OpenNonBlocking()
{
    const int descriptor = socket(AF_UNIX, SocketFlags, 0);
#ifndef SOCK_NONBLOCK
    if (descriptor >= 0)
    {
        const int flags = fcntl(descriptor, F_GETFL);
        if (flags < 0 || fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) != 0 ||
            fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0)
        {
            close(descriptor);
            return -1;
        }
    }
#endif
    return descriptor;
}

} // namespace

int OnOffExit(Status first, Status second)
{
    const auto fine = [](Status status)
    { return status == Status::Done || status == Status::Already; };
    return fine(first) && fine(second) ? 0 : 1;
}

void ReplyReader::Reset()
{
    m_used = 0;
    m_total = 0;
    m_state = Reading::More;
}

Reading ReplyReader::Feed(const uint8_t* bytes, uint64_t count)
{
    if (m_state != Reading::More)
    {
        if (count != 0)
        {
            m_state = Reading::Malformed;
        }
        return m_state;
    }
    if (count > ReplyCapacity - m_used)
    {
        m_state = Reading::Malformed;
        return m_state;
    }
    memcpy(m_buffer + m_used, bytes, count);
    m_used += count;
    if (m_total == 0 && m_used >= HeaderSize)
    {
        m_total = ReplyTotal(m_buffer, m_used);
        if (m_total == 0 || HeaderOpcode(m_buffer) != OpList)
        {
            m_state = Reading::Malformed;
            return m_state;
        }
    }
    if (m_total != 0 && m_used > m_total)
    {
        m_state = Reading::Malformed;
    }
    else if (m_total != 0 && m_used == m_total)
    {
        m_state = Reading::Whole;
    }
    return m_state;
}

bool ReplyReader::Entries(std::vector<Entry>* entries) const
{
    if (m_state != Reading::Whole)
    {
        return false;
    }
    const uint32_t count = ReplyObject(m_buffer);
    entries->clear();
    entries->reserve(count);
    for (uint32_t index = 0; index < count; ++index)
    {
        Entry entry;
        if (!DecodeEntry(m_buffer, m_used, index, &entry))
        {
            entries->clear();
            return false;
        }
        entries->push_back(entry);
    }
    return true;
}

SocketTransport::~SocketTransport()
{
    Close();
}

Attempt SocketTransport::Connect()
{
    if (m_descriptor >= 0)
    {
        return Attempt::Done;
    }
    const int descriptor = OpenNonBlocking();
    if (descriptor < 0)
    {
        return Attempt::Failed;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, ControlName, sizeof(ControlName) - 1);
    const auto size =
        static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + sizeof(ControlName) - 1);
    if (connect(descriptor, reinterpret_cast<sockaddr*>(&address), size) == 0)
    {
        m_descriptor = descriptor;
        return Attempt::Done;
    }
    const int reason = errno;
    close(descriptor);
    // A full backlog answers EAGAIN; a new socket is tried at the next poll.
    return reason == EAGAIN || reason == EINTR ? Attempt::Again : Attempt::Failed;
}

int64_t SocketTransport::Send(const uint8_t* bytes, uint64_t count)
{
    if (m_descriptor < 0)
    {
        return -2;
    }
    const ssize_t sent = send(m_descriptor, bytes, count, MSG_NOSIGNAL);
    if (sent > 0)
    {
        return sent;
    }
    return sent < 0 && (errno == EAGAIN || errno == EINTR) ? -1 : -2;
}

int64_t SocketTransport::Receive(uint8_t* bytes, uint64_t capacity)
{
    if (m_descriptor < 0)
    {
        return -2;
    }
    const ssize_t count = recv(m_descriptor, bytes, capacity, 0);
    if (count >= 0)
    {
        return count;
    }
    return errno == EAGAIN || errno == EINTR ? -1 : -2;
}

void SocketTransport::Close()
{
    if (m_descriptor >= 0)
    {
        close(m_descriptor);
        m_descriptor = -1;
    }
}

SocketLister::SocketLister() : m_transport(&m_socket) {}

SocketLister::SocketLister(ListTransport* transport) : m_transport(transport) {}

SocketLister::~SocketLister()
{
    Cancel();
}

void SocketLister::Begin(uint64_t now_ms)
{
    Cancel();
    m_request_size = BuildRequest(OpList, "", m_request);
    m_sent = 0;
    m_reader.Reset();
    m_began = now_ms;
    m_step = Step::Connecting;
}

void SocketLister::Cancel()
{
    m_transport->Close();
    m_step = Step::Idle;
}

ListStatus SocketLister::Finish(ListStatus status)
{
    Cancel();
    return status;
}

ListStatus SocketLister::Poll(uint64_t now_ms, std::vector<Entry>* entries)
{
    if (m_step == Step::Idle)
    {
        return ListStatus::Failed;
    }
    if (now_ms >= m_began && now_ms - m_began >= ListDeadlineMs)
    {
        return Finish(ListStatus::Failed);
    }
    return Advance(entries);
}

ListStatus SocketLister::Advance(std::vector<Entry>* entries)
{
    for (;;)
    {
        switch (m_step)
        {
        case Step::Idle:
            return ListStatus::Failed;
        case Step::Connecting:
        {
            const Attempt attempt = m_transport->Connect();
            if (attempt == Attempt::Again)
            {
                return ListStatus::Pending;
            }
            if (attempt == Attempt::Failed)
            {
                return Finish(ListStatus::Failed);
            }
            m_step = Step::Sending;
            break;
        }
        case Step::Sending:
        {
            const int64_t sent = m_transport->Send(m_request + m_sent, m_request_size - m_sent);
            if (sent == -1)
            {
                return ListStatus::Pending;
            }
            if (sent <= 0)
            {
                return Finish(ListStatus::Failed);
            }
            m_sent += static_cast<uint64_t>(sent);
            if (m_sent >= m_request_size)
            {
                m_step = Step::Receiving;
            }
            break;
        }
        case Step::Receiving:
        {
            uint8_t chunk[ReadChunk];
            const int64_t count = m_transport->Receive(chunk, sizeof(chunk));
            if (count == -1)
            {
                return ListStatus::Pending;
            }
            if (count <= 0)
            {
                return Finish(ListStatus::Failed);
            }
            const Reading fed = m_reader.Feed(chunk, static_cast<uint64_t>(count));
            if (fed == Reading::Malformed)
            {
                return Finish(ListStatus::Failed);
            }
            if (fed == Reading::Whole)
            {
                return Finish(m_reader.Entries(entries) ? ListStatus::Done : ListStatus::Failed);
            }
            break;
        }
        }
    }
}

} // namespace FeatherOS::User::Init

#ifndef FEATHEROS_USER_INIT_QUERY_H
#define FEATHEROS_USER_INIT_QUERY_H

#include "init_control.h"

#include <stdint.h>
#include <vector>

// A list of init's services asked for without ever waiting (docs/design/admin-ui.md, A2). The
// caller polls from a timer while the list is outstanding.
namespace FeatherOS::User::Init
{

constexpr uint64_t ListDeadlineMs = 2000;

// The exit status of `service on|off`: 0 only when both requests were Done or Already.
int OnOffExit(Status first, Status second);

enum class Reading : uint8_t
{
    More,
    Whole,
    // Not a list reply, a size no reply has, or bytes past the end of the reply.
    Malformed,
};

class ReplyReader
{
public:
    void Reset();
    Reading Feed(const uint8_t* bytes, uint64_t count);
    // False unless the reply is whole.
    bool Entries(std::vector<Entry>* entries) const;

private:
    uint8_t m_buffer[ReplyCapacity] = {};
    uint64_t m_used = 0;
    uint64_t m_total = 0;
    Reading m_state = Reading::More;
};

enum class ListStatus : uint8_t
{
    Pending,
    Done,
    Failed,
};

class Lister
{
public:
    virtual ~Lister() = default;
    virtual void Begin(uint64_t now_ms) = 0;
    // Done fills `entries`; Done and Failed end the list. Without Begin it fails.
    virtual ListStatus Poll(uint64_t now_ms, std::vector<Entry>* entries) = 0;
    virtual void Cancel() = 0;
};

enum class Attempt : uint8_t
{
    Done,
    // Try again at the next poll.
    Again,
    Failed,
};

// What SocketLister needs from the descriptor; no call waits. Send and Receive give bytes, -1 for
// not yet and -2 for an error; Receive gives 0 for a closed peer.
class ListTransport
{
public:
    virtual ~ListTransport() = default;
    virtual Attempt Connect() = 0;
    virtual int64_t Send(const uint8_t* bytes, uint64_t count) = 0;
    virtual int64_t Receive(uint8_t* bytes, uint64_t capacity) = 0;
    virtual void Close() = 0;
};

class SocketTransport final : public ListTransport
{
public:
    SocketTransport() = default;
    ~SocketTransport() override;
    SocketTransport(const SocketTransport&) = delete;
    SocketTransport& operator=(const SocketTransport&) = delete;

    Attempt Connect() override;
    int64_t Send(const uint8_t* bytes, uint64_t count) override;
    int64_t Receive(uint8_t* bytes, uint64_t capacity) override;
    void Close() override;

private:
    int m_descriptor = -1;
};

class SocketLister final : public Lister
{
public:
    SocketLister();
    explicit SocketLister(ListTransport* transport);
    ~SocketLister() override;
    SocketLister(const SocketLister&) = delete;
    SocketLister& operator=(const SocketLister&) = delete;

    void Begin(uint64_t now_ms) override;
    ListStatus Poll(uint64_t now_ms, std::vector<Entry>* entries) override;
    void Cancel() override;

private:
    enum class Step : uint8_t
    {
        Idle,
        Connecting,
        Sending,
        Receiving,
    };

    ListStatus Advance(std::vector<Entry>* entries);
    ListStatus Finish(ListStatus status);

    SocketTransport m_socket;
    ListTransport* m_transport;
    ReplyReader m_reader;
    Step m_step = Step::Idle;
    uint64_t m_began = 0;
    uint64_t m_sent = 0;
    uint64_t m_request_size = 0;
    uint8_t m_request[RequestSize] = {};
};

} // namespace FeatherOS::User::Init

#endif

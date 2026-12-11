#ifndef FEATHEROS_USER_DESKTOP_CLIENT_ACCESS_READER_H
#define FEATHEROS_USER_DESKTOP_CLIENT_ACCESS_READER_H

#include "user/desktop/client/access_provider.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/peer.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// The client side of the reader and the Tester roles (ui-text-accessibility.md 2.3,
// compositor-time.md 3): the raw wire after the handshake, queries with one reply outstanding, and
// Advance. The library's Connection does not decode the Relay events, so a reader owns its decoder.
// Nothing here trusts a reply: every one is checked against what was asked.

namespace FeatherOS::Desktop
{

enum class AccessResult : uint32_t
{
    Ok = 0,
    NoSuchNode = 1,
    Refused = 2,
    Timeout = 3,
    Gone = 4,
    Busy = 5,
    // The first six are the wire's AccessStatus; these are the reader's own.
    NoReply = 6,
    Invalid = 7,
    Closed = 8,
};

const char* AccessResultName(AccessResult result);

// The wire after the handshake. `wait` lets the other side run between two looks at the socket: a
// poll of the peer on a real socket, a round of the compositor and the programs on the host's
// bridge. A reply that does not come in `polls` looks is NoReply, so nothing hangs.
class WireLink
{
public:
    static constexpr size_t MaxInbox = 128;
    static constexpr size_t DefaultPolls = 1000;
    static constexpr size_t MaxWriteSpins = 1000;

    enum class Reply : uint8_t
    {
        Got,
        TimedOut,
        Closed,
    };

    explicit WireLink(Peer* peer);
    ~WireLink();
    WireLink(const WireLink&) = delete;
    WireLink& operator=(const WireLink&) = delete;

    void SetWait(std::function<void()> wait, size_t polls = DefaultPolls);
    // The library's handshake; the connection is not used after it.
    bool Open(const char* app_id, int timeout_ms = Connection::DefaultOpenTimeoutMs);

    template <typename Body> bool Send(const Body& body)
    {
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::Encode(0, body, message, sizeof(message));
        return size != 0 && Write(message, size);
    }

    // Reads what the peer has and decodes it; answers Ping. True when something was read.
    bool Service();
    // The reply of this opcode whose first field is `serial`, taken out of the inbox.
    bool Take(Wire::Opcode opcode, uint32_t serial, Wire::Message* out);
    Reply Await(Wire::Opcode opcode, uint32_t serial, Wire::Message* out);

    bool Alive() const;
    // For what only the library does (capture buffers), after Open; it must not read the peer.
    Connection* Library();
    // The output's size; zero until the compositor has told it.
    void OutputSize(uint32_t* width, uint32_t* height) const;
    // Looks at the socket, as Await does, until the output's size is known.
    bool AwaitOutput();
    // The code of an Error event, 0 when none came.
    uint32_t ErrorCode() const;
    // The event queue holds nothing a reply waits for beyond MaxInbox messages.
    size_t Inbox() const;

private:
    bool Write(const uint8_t* bytes, size_t size);
    // Decodes what the decoder holds; false once it is Bad.
    bool Drain(size_t* handled);

    Peer* m_peer;
    std::unique_ptr<Connection> m_connection;
    Wire::Decoder m_events;
    std::deque<Wire::Message> m_inbox;
    uint32_t m_output_width = 0;
    uint32_t m_output_height = 0;
    std::function<void()> m_wait;
    size_t m_polls = DefaultPolls;
    bool m_closed = false;
    uint32_t m_error = 0;
};

struct AccessNodeInfo
{
    AccessRef id;
    AccessRef parent;
    uint32_t role = 0;
    uint32_t states = 0;
    uint32_t actions = 0;
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t child_count = 0;
    uint32_t set_size = 0;
    uint32_t set_index = 0;
    int32_t value = 0;
    int32_t minimum = 0;
    int32_t maximum = 0;
    int32_t step = 0;
    uint32_t text_length = 0;
    uint32_t caret = Wire::AccessNone;
    uint32_t anchor = Wire::AccessNone;
    uint32_t relation = 0;
    AccessRef related;
    std::string identifier;
};

struct AccessChildPage
{
    uint32_t first = 0;
    uint32_t total = 0;
    std::vector<AccessRef> children;
};

struct AccessRectangleInfo
{
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
};

struct AccessRangeInfo
{
    uint32_t begin = 0;
    uint32_t end = 0;
    std::vector<AccessRectangleInfo> rectangles;
};

// A reader's queries. `window` is a surface of a program, or 0 for the compositor's own tree.
class AccessReader
{
public:
    // A child list, whatever the reply says, is cut here.
    static constexpr uint32_t MaxChildTotal = 1U << 16;

    explicit AccessReader(WireLink& link);

    // `flags` are Wire::AccessAttach*. The compositor answers a missing role with an Error and
    // ends the connection, so the answer is the first reply that follows (WireLink::ErrorCode).
    bool Attach(uint32_t flags = Wire::AccessAttachTree);

    AccessResult Node(uint32_t window, AccessRef ref, AccessNodeInfo* out);
    AccessResult Children(uint32_t window, AccessRef ref, uint32_t first, AccessChildPage* out);
    AccessResult String(uint32_t window, AccessRef ref, uint32_t kind, uint32_t offset,
                        std::string* piece, uint32_t* total);
    // The whole string in pieces, at most `limit` bytes of it (cut between two pieces' bytes, never
    // checked for characters); `total` is the string's own length.
    AccessResult WholeString(uint32_t window, AccessRef ref, uint32_t kind, size_t limit,
                             std::string* out, uint32_t* total = nullptr);
    AccessResult Rectangles(uint32_t window, AccessRef ref, uint32_t begin, uint32_t end,
                            AccessRangeInfo* out);
    AccessResult UnitRange(uint32_t window, AccessRef ref, uint32_t unit, uint32_t offset,
                           AccessRangeInfo* out);
    AccessResult NodeAtPoint(uint32_t window, uint32_t x, uint32_t y, AccessNodeInfo* out);
    // `action` is one bit of the toolkit's Action; `text` is cut to the wire's field.
    AccessResult Action(uint32_t window, AccessRef ref, uint32_t action, int32_t value,
                        const std::string& text);

private:
    // Sends the query and waits for the reply of `reply`; Ok leaves it in `out`.
    AccessResult Ask(uint32_t window, AccessRef ref, uint32_t kind, uint32_t a, uint32_t b,
                     Wire::Opcode reply, uint32_t* serial, Wire::Message* out);
    AccessResult NodeReply(const Wire::AccessNode& body, bool at_point, AccessRef asked,
                           AccessNodeInfo* out);

    WireLink& m_link;
    uint32_t m_serial = 0;
};

// The Tester's side: Advance and its answer. Now is the compositor's time as of the last answer.
class TesterClock
{
public:
    explicit TesterClock(WireLink& link);

    // True with `answer` filled when the compositor answered with AdvanceDone; false otherwise,
    // `answer` filled when one came (status Stalled, Busy or Steps).
    bool Advance(uint32_t milliseconds, Wire::Advanced* answer);
    int64_t Now() const;
    // Why the last Advance was false: Closed, NoReply, Invalid or Refused (a status that is not
    // Done).
    AccessResult Failure() const;

private:
    WireLink& m_link;
    uint32_t m_serial = 0;
    int64_t m_now = 0;
    AccessResult m_failure = AccessResult::Ok;
};

// The Tester's side of the injections (docs/design/screenshot.md 7): one message, one answer.
class TesterInput
{
public:
    explicit TesterInput(WireLink& link);

    // The serial is replaced. Ok with `status` filled when the compositor answered; Refused when it
    // ended the connection as not permitted.
    AccessResult Send(Wire::InjectKey key, uint32_t* status);
    AccessResult Send(Wire::InjectPointer pointer, uint32_t* status);

private:
    AccessResult Exchange(bool sent, uint32_t* status);

    WireLink& m_link;
    uint32_t m_serial = 0;
};

// The Tester's side of Capture: the library's buffer, the answer off the raw wire. It ends before
// its link.
class TesterCamera
{
public:
    explicit TesterCamera(WireLink& link);
    ~TesterCamera();
    TesterCamera(const TesterCamera&) = delete;
    TesterCamera& operator=(const TesterCamera&) = delete;

    // `what` into a buffer of the output's size. Ok with `answer` filled when the compositor
    // answered, whatever its status; Refused when it ended the connection as not permitted.
    AccessResult Take(const Wire::Capture& what, Wire::Captured* answer);
    // The picture of a Done answer, until the next Take.
    uint32_t* Pixels() const;

private:
    WireLink& m_link;
    Connection::CaptureBuffer m_buffer = {};
    uint32_t m_serial = 0;
};

} // namespace FeatherOS::Desktop

#endif

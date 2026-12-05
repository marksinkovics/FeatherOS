#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_WIRE_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_WIRE_H

#include "user/desktop/session/frame.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// `feather-session` (design 1.2): one request per connection, a `Launch` followed by its
// documents or an `EndSession`, answered by one `Result`. No path, argument, right or environment
// travels; the app is named by its ID.
constexpr uint32_t SessionAppIdLength = 64;
constexpr uint32_t DocumentNameLength = 256;
constexpr uint32_t MaxDocuments = 8;

constexpr uint32_t LaunchNewInstance = 1;

constexpr uint32_t EndLogOut = 1;
constexpr uint32_t EndRestart = 2;
constexpr uint32_t EndShutDown = 3;

enum class LaunchStatus : uint32_t
{
    Started = 0,
    UnknownApp = 1,
    AlreadyRunning = 2,
    TooManyPrograms = 3,
    CannotStart = 4,
    Refused = 5,
    NoScreen = 6,
};

enum class SessionOp : uint16_t
{
    Launch = 1,
    LaunchDocument = 2,
    EndSession = 3,

    Result = 101,
};

struct Launch
{
    static constexpr SessionOp Op = SessionOp::Launch;
    uint32_t flags;     // LaunchNewInstance
    uint32_t documents; // 0 to MaxDocuments, each a LaunchDocument with a descriptor to follow
    char app_id[SessionAppIdLength];
};
static_assert(sizeof(Launch) == 72 && offsetof(Launch, flags) == 0 &&
              offsetof(Launch, documents) == 4 && offsetof(Launch, app_id) == 8);

// Comes with exactly one descriptor.
struct LaunchDocument
{
    static constexpr SessionOp Op = SessionOp::LaunchDocument;
    uint32_t index;
    char name[DocumentNameLength];
};
static_assert(sizeof(LaunchDocument) == 260 && offsetof(LaunchDocument, index) == 0 &&
              offsetof(LaunchDocument, name) == 4);

struct EndSession
{
    static constexpr SessionOp Op = SessionOp::EndSession;
    uint32_t kind; // EndLogOut, EndRestart, EndShutDown
};
static_assert(sizeof(EndSession) == 4);

struct Result
{
    static constexpr SessionOp Op = SessionOp::Result;
    uint32_t status; // a LaunchStatus
    uint32_t process_low;
    uint32_t process_high;
};
static_assert(sizeof(Result) == 12);

union SessionBody
{
    Launch launch;
    LaunchDocument document;
    EndSession end;
    Result result;
};

struct SessionMessage
{
    SessionOp op;
    SessionBody body;
};

enum class SessionDirection : uint8_t
{
    Requests, // Launch, LaunchDocument, EndSession
    Replies,  // Result
};

class SessionDecoder
{
public:
    explicit SessionDecoder(SessionDirection direction);

    size_t Feed(const uint8_t* bytes, size_t length);
    // A frame that passes the layout but not ValidLaunch and the others makes the stream Bad.
    Wire::DecodeStatus Next(SessionMessage* message);
    bool Empty() const;
    bool Failed() const;

private:
    FrameDecoder m_frames;
    bool m_bad;
};

bool ValidLaunch(const Launch& launch);
bool ValidLaunchDocument(const LaunchDocument& document);
bool ValidEndSession(const EndSession& end);
bool ValidResult(const Result& result);

// Who may send a request: Launch any peer (every process is uid 0 until S6; S7 narrows it),
// EndSession only the Shell process. `roles` are the peer's, from the RoleTable.
bool MayRequest(SessionOp op, uint32_t roles);

// The shape of one request: a Launch and then exactly its documents, numbered 0 up, or an
// EndSession alone. Feed it the decoded messages of one connection in order.
class SessionRequest
{
public:
    enum class Step : uint8_t
    {
        More,     // the request goes on
        Complete, // the request is whole
        Bad,      // the connection ends
    };

    Step Offer(const SessionMessage& message);

    // The next frame is a LaunchDocument, which comes with one descriptor and no other does.
    bool ExpectsDescriptor() const;
    bool Complete() const;
    const Launch& LaunchRequest() const;
    const EndSession& EndRequest() const;

private:
    enum class State : uint8_t
    {
        Start,
        Documents,
        Done,
        Failed,
    };

    State m_state = State::Start;
    SessionOp m_kind = SessionOp::Launch;
    uint32_t m_received = 0;
    Launch m_launch = {};
    EndSession m_end = {};
};

// The size of the frame, or 0 when the message is not one of the direction, fails its check or
// does not fit.
size_t EncodeSession(SessionOp op, const void* body, size_t body_size, uint8_t* out,
                     size_t capacity);

template <typename Body> size_t EncodeSession(const Body& body, uint8_t* out, size_t capacity)
{
    return EncodeSession(Body::Op, &body, sizeof(Body), out, capacity);
}

} // namespace FeatherOS::Desktop::Session

#endif

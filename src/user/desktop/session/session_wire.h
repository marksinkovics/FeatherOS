#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_WIRE_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_WIRE_H

#include "user/desktop/session/frame.h"
#include "user/desktop/session/grant_store.h"
#include "user/desktop/session/registry.h"

#include <stddef.h>
#include <stdint.h>
#include <string_view>

namespace FeatherOS::Desktop::Session
{

// `feather-session` (design 1.2): one request per connection, a `Launch`, its `LaunchNote` when
// the flag says so and then its documents, or an `EndSession`, answered by one `Result`. No
// argument, right or environment travels; the app is named by its ID, and a document's path is
// only the name its descriptor claims (M44 D3).
constexpr uint32_t SessionAppIdLength = 64;
constexpr uint32_t DocumentNameLength = 256;
constexpr uint32_t GrantAppIdLength = 32;
constexpr uint32_t GrantPathLength = 224;
constexpr uint32_t NoteLength = 256;
constexpr uint32_t MaxDocuments = 8;
constexpr size_t MaxDocumentNameBytes = DocumentNameLength - 1;
constexpr size_t MaxNoteBytes = NoteLength - 1;

// A note and the documents' names reach a program through the gate's pipe (not the environment),
// each behind a two-byte length after one byte for the number of documents, so `desktop` never
// blocks on writing them into the empty pipe.
constexpr size_t MaxGatePayloadBytes = 1 + (MaxDocuments + 1) * (2 + MaxDocumentNameBytes);

constexpr uint32_t LaunchNewInstance = 1;
constexpr uint32_t LaunchHasNote = 2;

constexpr uint32_t EndLogOut = 1;
constexpr uint32_t EndRestart = 2;
constexpr uint32_t EndShutDown = 3;
// Added to a kind: applications that refuse to quit are ended all the same.
constexpr uint32_t EndAnyway = 0x100;

enum class LaunchStatus : uint32_t
{
    Started = 0,
    UnknownApp = 1,
    AlreadyRunning = 2,
    TooManyPrograms = 3,
    CannotStart = 4,
    Refused = 5,
    NoScreen = 6,
    // A removable disk's syscall failed; Result::process_low holds the errno.
    Failed = 7,
};

enum class SessionOp : uint16_t
{
    Launch = 1,
    LaunchDocument = 2,
    EndSession = 3,
    LaunchNote = 4,
    Removable = 5,
    GrantChange = 6,

    Result = 101,
};

struct Launch
{
    static constexpr SessionOp Op = SessionOp::Launch;
    uint32_t flags;     // LaunchNewInstance, LaunchHasNote
    uint32_t documents; // 0 to MaxDocuments, each a LaunchDocument with a descriptor to follow
    char app_id[SessionAppIdLength];
};
static_assert(sizeof(Launch) == 72 && offsetof(Launch, flags) == 0 &&
              offsetof(Launch, documents) == 4 && offsetof(Launch, app_id) == 8);

// Follows the Launch whose flags say LaunchHasNote, before its documents.
struct LaunchNote
{
    static constexpr SessionOp Op = SessionOp::LaunchNote;
    char text[NoteLength];
};
static_assert(sizeof(LaunchNote) == 256 && offsetof(LaunchNote, text) == 0);

// Comes with exactly one descriptor. `name` is an absolute, normal path.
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

// docs/design/folder-grants.md 6. From Settings (RoleSettings) or the portal (RolePortal).
struct GrantChange
{
    static constexpr SessionOp Op = SessionOp::GrantChange;
    uint32_t kind;        // a GrantChangeKind
    uint32_t changes;     // 0 or 1
    uint32_t process_low; // FullAccessAsked and the portal's SetFullAccess: the asking app
    uint32_t process_high;
    char app_id[GrantAppIdLength];
    char path[GrantPathLength]; // AddFolder, RemoveFolder, SetChanges; else empty
};
// The largest body a session frame holds.
static_assert(sizeof(GrantChange) == 272 && offsetof(GrantChange, app_id) == 16 &&
              offsetof(GrantChange, path) == 48);
static_assert(GrantPathLength == MaxGrantPathBytes + 1 && GrantAppIdLength == MaxIdLength + 1);
constexpr uint32_t RemovableMount = 1;
constexpr uint32_t RemovableUnmount = 2;
constexpr uint32_t RemovableEject = 3;
constexpr uint32_t RemovableDiskLength = 16;

// Alone on its connection (docs/design/removable-mount.md). `disk` is the kernel's name: a
// partition for mount and unmount, a whole disk for eject.
struct Removable
{
    static constexpr SessionOp Op = SessionOp::Removable;
    uint32_t action;
    char disk[RemovableDiskLength];
};
static_assert(sizeof(Removable) == 20 && offsetof(Removable, disk) == 4);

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
    LaunchNote note;
    EndSession end;
    GrantChange grant;
    Removable removable;
    Result result;
};

struct SessionMessage
{
    SessionOp op;
    SessionBody body;
};

enum class SessionDirection : uint8_t
{
    Requests, // Launch, LaunchDocument, EndSession, LaunchNote, Removable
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
bool ValidLaunchNote(const LaunchNote& note);
// Absolute, normal (no empty, `.` or `..` component, no trailing slash), at most
// MaxDocumentNameBytes, no control character.
bool ValidDocumentName(std::string_view name);
bool ValidEndSession(const EndSession& end);
bool ValidGrantChange(const GrantChange& change);
bool ValidRemovable(const Removable& removable);
bool ValidResult(const Result& result);

// Who may send a request: Launch and its documents any peer (every process is uid 0 until S6; S7
// narrows it), its note and EndSession only the Shell process (M44 I1). `roles` are the peer's,
// from the RoleTable.
bool MayRequest(SessionOp op, uint32_t roles);

// The shape of one request: a Launch, its note if the flags say so, and then exactly its
// documents, numbered 0 up, or an EndSession or a Removable alone. Feed it the decoded messages of
// one connection in order.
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
    const LaunchNote& NoteRequest() const;
    const EndSession& EndRequest() const;
    const GrantChange& GrantRequest() const;
    const Removable& RemovableRequest() const;

private:
    enum class State : uint8_t
    {
        Start,
        Note,
        Documents,
        Done,
        Failed,
    };

    State m_state = State::Start;
    SessionOp m_kind = SessionOp::Launch;
    uint32_t m_received = 0;
    Launch m_launch = {};
    LaunchNote m_note = {};
    EndSession m_end = {};
    GrantChange m_grant = {};
    Removable m_removable = {};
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

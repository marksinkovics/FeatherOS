#ifndef FEATHEROS_USER_DESKTOP_SESSION_CONTROL_H
#define FEATHEROS_USER_DESKTOP_SESSION_CONTROL_H

#include "user/desktop/session/frame.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// The control channel between `desktop` and the compositor (design 1.2): a socket pair the
// compositor inherits as descriptor 3. Roles are bits.
constexpr uint32_t RoleShell = 1;
constexpr uint32_t RoleAssistive = 2;
constexpr uint32_t RoleSettings = 4;
constexpr uint32_t RoleLock = 8;   // the greeter's, alone: it joins no other role
constexpr uint32_t RoleTasks = 16; // Task Manager's list of apps (M44 D35)
// May Advance compositor time (docs/design/compositor-time.md 7); grantable in test builds only.
constexpr uint32_t RoleTester = 32;
// May Capture the screen, and only by a launch the user asked for (docs/design/screenshot.md 3.2).
constexpr uint32_t RoleCapture = 64;
// The portal (security S8), given by `desktop` alone: it may turn on Full Disk Access read-only
// after its own dialog, and the compositor keeps injected input off its windows (folder-grants.md
// D7, D8).
constexpr uint32_t RolePortal = 128;
// The roles whose holder must also have the peer right Service (security S1b-2). Settings, Lock and
// Tasks belong to apps and the greeter, which have none.
#if FEATHEROS_TEST_BUILD
constexpr uint32_t RolesNeedingService = RoleShell | RoleAssistive | RoleTester | RolePortal;
#else
constexpr uint32_t RolesNeedingService = RoleShell | RoleAssistive | RolePortal;
#endif
// The uid of `_greeter` (`auth/first_accounts.cpp`), the one that draws the lock; Force Quit never
// reaches it.
constexpr uint32_t GreeterUser = 21;
#if FEATHEROS_TEST_BUILD
constexpr uint32_t GrantableRoles = RoleShell | RoleAssistive | RoleSettings | RoleLock |
                                    RoleTasks | RoleTester | RoleCapture | RolePortal;
#else
constexpr uint32_t GrantableRoles =
    RoleShell | RoleAssistive | RoleSettings | RoleLock | RoleTasks | RoleCapture | RolePortal;
#endif
// Grant::flags: the launch came from the shell or a click, not from a program asking. Bits 8 to
// 15 are the session's number, 0 for the compositor's own time, the greeter and `--user` runs;
// every other bit is refused.
constexpr uint32_t GrantByUser = 1;
constexpr uint32_t GrantSessionShift = 8;
constexpr uint32_t MaxSessionNumber = 255;
constexpr uint32_t GrantSessionMask = MaxSessionNumber << GrantSessionShift;

// SetSession (M43 1.1, 1.2). The phase is the screen the compositor is to show.
enum class SessionPhase : uint32_t
{
    Greeting = 1,
    Active = 2,
    Locked = 3,
    Ending = 4,
};

enum class SessionLook : uint32_t
{
    Wallpaper = 1,
    Dark = 2,
};

constexpr uint32_t SetSessionNoFade = 1;

constexpr uint32_t ControlAppIdLength = 64;
// The names of the session's services, granted like apps but with no dock item while windowless.
constexpr char ReaderAppId[] = "reader";
constexpr char PortalAppId[] = "portal";
constexpr uint32_t MaxOutputSide = 16384;

enum class ControlOp : uint16_t
{
    Grant = 1,
    Revoke = 2,
    EndClients = 3,
    Quit = 4,
    AppEnded = 5,
    SetSession = 6,
    Ping = 7,
    EndCancelled = 8,
    Deliver = 9,

    Ready = 101,
    Stuck = 102,
    ExitAsked = 103,
    QuitRefused = 104,
    Pong = 105,
    LockAsked = 106,
    DropGrant = 107,
};

struct Grant
{
    static constexpr ControlOp Op = ControlOp::Grant;
    uint32_t process_low;
    uint32_t process_high;
    uint32_t roles; // may be 0: every app `desktop` launches is granted, to name it (D10)
    uint32_t flags; // GrantByUser and the session's number; no other bit
    char app_id[ControlAppIdLength];
    // The process whose request started this one, 0 for none: its window may take the focus from
    // the asker's (M42 1.4). Never sent again after a compositor restart.
    uint32_t asker_low;
    uint32_t asker_high;
};
static_assert(sizeof(Grant) == 88 && offsetof(Grant, process_low) == 0 &&
              offsetof(Grant, process_high) == 4 && offsetof(Grant, roles) == 8 &&
              offsetof(Grant, flags) == 12 && offsetof(Grant, app_id) == 16 &&
              offsetof(Grant, asker_low) == 80 && offsetof(Grant, asker_high) == 84);

struct Revoke
{
    static constexpr ControlOp Op = ControlOp::Revoke;
    uint32_t process_low;
    uint32_t process_high;
};
static_assert(sizeof(Revoke) == 8);

// An app has ended with a status that is not 0, sent before its Revoke.
struct AppEnded
{
    static constexpr ControlOp Op = ControlOp::AppEnded;
    uint32_t process_low;
    uint32_t process_high;
    uint32_t status; // the exit status, or 128 + the signal; 1 to 255
};
static_assert(sizeof(AppEnded) == 12 && offsetof(AppEnded, status) == 8);

// An application would not quit: QuitRefused asks, EndCancelled answers that the end is off.
struct QuitRefusal
{
    uint32_t process_low;
    uint32_t process_high;
};
static_assert(sizeof(QuitRefusal) == 8);

struct SetSession
{
    static constexpr ControlOp Op = ControlOp::SetSession;
    uint32_t phase;   // a SessionPhase
    uint32_t session; // 1 to 255, 0 none
    uint32_t look;    // a SessionLook
    uint32_t flags;   // SetSessionNoFade; no other bit
};
static_assert(sizeof(SetSession) == 16 && offsetof(SetSession, phase) == 0 &&
              offsetof(SetSession, session) == 4 && offsetof(SetSession, look) == 8 &&
              offsetof(SetSession, flags) == 12);

struct Ready
{
    static constexpr ControlOp Op = ControlOp::Ready;
    uint32_t width;
    uint32_t height;
};
static_assert(sizeof(Ready) == 8);

// A granted process has not answered for 10 s.
struct Stuck
{
    static constexpr ControlOp Op = ControlOp::Stuck;
    uint32_t process_low;
    uint32_t process_high;
};
static_assert(sizeof(Stuck) == 8);

// The heartbeat: `desktop` sends a Ping while the compositor runs and the compositor answers from
// its loop with a Pong of the same serial, so a compositor that does not run its loop is found
// however little of the channel it was sent.
struct Ping
{
    static constexpr ControlOp Op = ControlOp::Ping;
    uint32_t serial;
};
static_assert(sizeof(Ping) == 4);

struct Pong
{
    static constexpr ControlOp Op = ControlOp::Pong;
    uint32_t serial;
};
static_assert(sizeof(Pong) == 4);

// A file dropped on a confined app's surface (docs/design/drag-and-drop.md 9): made only by the
// user's release over a surface that accepted. `desktop` passes it to the portal.
constexpr size_t DropGrantPathBytes = 240;
struct DropGrant
{
    static constexpr ControlOp Op = ControlOp::DropGrant;
    uint32_t process_low;
    uint32_t process_high;
    uint32_t drag;
    uint32_t reserved; // 0
    uint32_t volume_low;
    uint32_t volume_high;
    uint32_t node_low;
    uint32_t node_high;
    char path[DropGrantPathBytes]; // normal and absolute, NUL-terminated
};
static_assert(sizeof(DropGrant) == 272 && offsetof(DropGrant, drag) == 8 &&
              offsetof(DropGrant, volume_low) == 16 && offsetof(DropGrant, path) == 32 &&
              sizeof(DropGrant) + Wire::HeaderSize <= MaxFrameSize);

// A document or note for a running app (docs/design/open-running.md). Exactly one of `grant`
// (the number of a portal drop grant, for a confined app) and `text` is set.
constexpr size_t DeliverTextBytes = 248;
struct Deliver
{
    static constexpr ControlOp Op = ControlOp::Deliver;
    uint32_t process_low;
    uint32_t process_high;
    uint32_t grant;
    uint32_t flags; // GrantByUser or 0
    uint32_t asker_low;
    uint32_t asker_high;
    char text[DeliverTextBytes];
};
static_assert(sizeof(Deliver) == 272 && offsetof(Deliver, grant) == 8 &&
              offsetof(Deliver, text) == 24 && sizeof(Deliver) + Wire::HeaderSize <= MaxFrameSize);

union ControlBody
{
    Deliver deliver;
    Grant grant;
    Revoke revoke;
    AppEnded ended;
    SetSession session;
    Ready ready;
    Stuck stuck;
    Ping ping;
    Pong pong;
    DropGrant drop;
    QuitRefusal refusal;
};

struct ControlMessage
{
    ControlOp op;
    ControlBody body;
};

enum class ControlDirection : uint8_t
{
    ToCompositor, // Grant, Revoke, EndClients, Quit, AppEnded, SetSession, Ping,
                  // EndCancelled, Deliver
    ToDesktop,    // Ready, Stuck, ExitAsked, Pong, LockAsked, QuitRefused, DropGrant
};

class ControlDecoder
{
public:
    explicit ControlDecoder(ControlDirection direction);

    size_t Feed(const uint8_t* bytes, size_t length);
    // Ready: message holds the frame, after the checks of ValidGrant and the others, which a
    // frame that passes the layout but not them makes Bad.
    Wire::DecodeStatus Next(ControlMessage* message);
    bool Empty() const;
    bool Failed() const;

private:
    FrameDecoder m_frames;
    bool m_bad;
};

uint64_t ProcessOf(uint32_t low, uint32_t high);

bool ValidGrant(const Grant& grant);
bool ValidRevoke(const Revoke& revoke);
bool ValidAppEnded(const AppEnded& ended);
bool ValidSetSession(const SetSession& session);
bool ValidReady(const Ready& ready);
bool ValidStuck(const Stuck& stuck);
// A process and a drag, the reserved word 0, and a normal absolute path ended by its NUL.
bool ValidDropGrant(const DropGrant& drop);
bool ValidDeliver(const Deliver& deliver);

size_t EncodeControl(ControlOp op, const void* body, size_t body_size, uint8_t* out,
                     size_t capacity);

template <typename Body> size_t EncodeControl(const Body& body, uint8_t* out, size_t capacity)
{
    return EncodeControl(Body::Op, &body, sizeof(Body), out, capacity);
}

size_t EncodeControlBare(ControlOp op, uint8_t* out, size_t capacity);

} // namespace FeatherOS::Desktop::Session

#endif

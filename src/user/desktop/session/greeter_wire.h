#ifndef FEATHEROS_USER_DESKTOP_SESSION_GREETER_WIRE_H
#define FEATHEROS_USER_DESKTOP_SESSION_GREETER_WIRE_H

#include "user/desktop/session/frame.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// The greeter channel (M43 1.5): a socket pair between `desktop` and the greeter, frames as the
// control channel's. The checks here are those of one frame alone; which uid may be tried and
// whether a check is already running are `desktop`'s.
constexpr uint32_t GreeterNameLength = 32;
constexpr uint32_t GreeterFullNameLength = 64;
constexpr uint32_t GreeterPasswordSize = 256;
constexpr uint32_t MaxGreeterPasswordLength = GreeterPasswordSize - 1;

// GreeterPerson::flags
constexpr uint32_t PersonAdministrator = 1;
constexpr uint32_t PersonHasPassword = 2;
constexpr uint32_t PersonOfSession = 4;

// GreeterShow::mode
constexpr uint32_t GreeterModeLogin = 1;
constexpr uint32_t GreeterModeLock = 2;
constexpr uint32_t GreeterModeEnding = 3;
// GreeterShow::flags
constexpr uint32_t ShowSessionExists = 1;
constexpr uint32_t ShowAccountsUnreadable = 2;
constexpr uint32_t ShowNoAnimations = 4;

// GreeterVerdict::result
constexpr uint32_t VerdictRight = 0;
constexpr uint32_t VerdictWrong = 1;
constexpr uint32_t VerdictWait = 2;
constexpr uint32_t VerdictUnavailable = 3;
constexpr uint32_t VerdictBusy = 4;

enum class GreeterOp : uint16_t
{
    Person = 1,
    Show = 2,
    Verdict = 3,

    Ready = 101,
    Attempt = 102,
    Power = 103,
};

struct GreeterPerson
{
    static constexpr GreeterOp Op = GreeterOp::Person;
    uint32_t uid;
    uint32_t flags;
    char name[GreeterNameLength];
    char full_name[GreeterFullNameLength];
};
static_assert(sizeof(GreeterPerson) == 104 && offsetof(GreeterPerson, uid) == 0 &&
              offsetof(GreeterPerson, flags) == 4 && offsetof(GreeterPerson, name) == 8 &&
              offsetof(GreeterPerson, full_name) == 40);

struct GreeterShow
{
    static constexpr GreeterOp Op = GreeterOp::Show;
    uint32_t mode;
    uint32_t kind; // ending: an EndLogOut, EndRestart or EndShutDown; else 0
    uint32_t flags;
    uint32_t wait_ms;
};
static_assert(sizeof(GreeterShow) == 16 && offsetof(GreeterShow, mode) == 0 &&
              offsetof(GreeterShow, kind) == 4 && offsetof(GreeterShow, flags) == 8 &&
              offsetof(GreeterShow, wait_ms) == 12);

struct GreeterVerdict
{
    static constexpr GreeterOp Op = GreeterOp::Verdict;
    uint32_t serial;
    uint32_t result;
    uint32_t wait_ms;
};
static_assert(sizeof(GreeterVerdict) == 12 && offsetof(GreeterVerdict, serial) == 0 &&
              offsetof(GreeterVerdict, result) == 4 && offsetof(GreeterVerdict, wait_ms) == 8);

struct GreeterAttempt
{
    static constexpr GreeterOp Op = GreeterOp::Attempt;
    uint32_t serial;
    uint32_t uid;
    uint32_t length;
    uint8_t password[GreeterPasswordSize];
};
static_assert(sizeof(GreeterAttempt) == 268 && offsetof(GreeterAttempt, serial) == 0 &&
              offsetof(GreeterAttempt, uid) == 4 && offsetof(GreeterAttempt, length) == 8 &&
              offsetof(GreeterAttempt, password) == 12);

struct GreeterPower
{
    static constexpr GreeterOp Op = GreeterOp::Power;
    uint32_t kind; // EndRestart or EndShutDown
};
static_assert(sizeof(GreeterPower) == 4);

union GreeterBody
{
    GreeterPerson person;
    GreeterShow show;
    GreeterVerdict verdict;
    GreeterAttempt attempt;
    GreeterPower power;
};

struct GreeterMessage
{
    GreeterOp op;
    GreeterBody body;
};

enum class GreeterDirection : uint8_t
{
    ToGreeter, // Person, Show, Verdict
    ToDesktop, // Ready, Attempt, Power
};

// An Attempt's password stays neither in the decoder nor on its stack once Next has returned, and
// the destructor clears what was never taken out. The message's copy and the bytes handed to Feed
// are the caller's to wipe.
class GreeterDecoder
{
public:
    explicit GreeterDecoder(GreeterDirection direction);
    ~GreeterDecoder();
    GreeterDecoder(const GreeterDecoder&) = delete;
    GreeterDecoder& operator=(const GreeterDecoder&) = delete;

    size_t Feed(const uint8_t* bytes, size_t length);
    Wire::DecodeStatus Next(GreeterMessage* message);
    bool Empty() const;
    bool Failed() const;

private:
    FrameDecoder m_frames;
    bool m_bad;
};

bool ValidGreeterPerson(const GreeterPerson& person);
bool ValidGreeterShow(const GreeterShow& show);
bool ValidGreeterVerdict(const GreeterVerdict& verdict);
bool ValidGreeterAttempt(const GreeterAttempt& attempt);
bool ValidGreeterPower(const GreeterPower& power);

// The frame's size, or 0 for an unknown op, a body that fails its check or no room.
size_t EncodeGreeter(GreeterOp op, const void* body, size_t body_size, uint8_t* out,
                     size_t capacity);

template <typename Body> size_t EncodeGreeter(const Body& body, uint8_t* out, size_t capacity)
{
    return EncodeGreeter(Body::Op, &body, sizeof(Body), out, capacity);
}

size_t EncodeGreeterReady(uint8_t* out, size_t capacity);

} // namespace FeatherOS::Desktop::Session

#endif

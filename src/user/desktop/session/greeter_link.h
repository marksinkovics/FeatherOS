#ifndef FEATHEROS_USER_DESKTOP_SESSION_GREETER_LINK_H
#define FEATHEROS_USER_DESKTOP_SESSION_GREETER_LINK_H

#include "user/auth/backoff.h"
#include "user/auth/verifier.h"
#include "user/desktop/session/accounts.h"
#include "user/desktop/session/greeter_wire.h"

#include <stddef.h>
#include <stdint.h>
#include <functional>
#include <memory>
#include <vector>

namespace FeatherOS::Desktop::Session
{

// `desktop`'s end of the greeter's channel (M43 1.5), over the bytes and the account files so that
// all of it runs on fakes. The one place that checks a password.
constexpr size_t MaxGreeterUnsent = 4096;
constexpr int64_t CheckSliceMs = 5;
constexpr uint32_t FirstSliceIterations = 256;
constexpr uint32_t MaxSliceIterations = 200000;

class GreeterChannel
{
public:
    GreeterChannel() = default;
    GreeterChannel(const GreeterChannel&) = delete;
    GreeterChannel& operator=(const GreeterChannel&) = delete;
    virtual ~GreeterChannel() = default;

    // Bytes, 0 for none now, negative for end or failure.
    virtual int64_t ReadGreeter(uint8_t* buffer, size_t capacity) = 0;
    // Bytes taken, 0 when full, negative for failure.
    virtual int64_t WriteGreeter(const uint8_t* bytes, size_t length) = 0;
};

class AccountSource
{
public:
    AccountSource() = default;
    AccountSource(const AccountSource&) = delete;
    AccountSource& operator=(const AccountSource&) = delete;
    virtual ~AccountSource() = default;

    // Reads passwd, group and shadow afresh (at most 48 KiB together); false when they cannot be
    // read whole or parsed.
    virtual bool LoadPerson(Person* person, uint32_t uid) = 0;
};

enum class LinkEvent : uint8_t
{
    None,
    Ready,
    Attempt,
    Power,
    // A frame the channel may not carry, a length or uid it may not have, a dead or full channel:
    // the greeter is to be ended.
    Violation,
};

struct LinkInput
{
    LinkEvent event = LinkEvent::None;
    uint32_t serial = 0;
    uint32_t uid = 0;
    uint32_t kind = 0;
};

// The result of a check as GreeterVerdict names it.
struct CheckResult
{
    uint32_t result = VerdictUnavailable;
    uint32_t wait_ms = 0;
};

class GreeterLink
{
public:
    GreeterLink(GreeterChannel& channel, AccountSource& accounts);
    ~GreeterLink();
    GreeterLink(const GreeterLink&) = delete;
    GreeterLink& operator=(const GreeterLink&) = delete;

    // A new greeter. What the last one left is wiped; the back-off is kept, since it is
    // `desktop`'s.
    void Attach();
    // The greeter is gone: no buffer keeps its password, no check goes on.
    void Detach();
    bool Attached() const
    {
        return m_attached;
    }

    // The next thing the greeter sent, one at a time: an Attempt's password is in the link until
    // BeginCheck or Detach takes it.
    bool Next(LinkInput* input);

    // The Attempt last returned is refused or ignored: nothing of its password stays.
    void DropAttempt();

    // Loads the person and sends Person and Show. `session_user` is the uid of the session's
    // person; `persons` gets the uids the greeter was told of.
    bool Show(uint32_t mode, uint32_t kind, bool session, uint32_t session_user, int64_t now,
              std::vector<uint32_t>* persons);
    void SendVerdict(uint32_t serial, const CheckResult& result);
    // Sends what the channel has room for; false when the channel failed.
    bool Flush();
    bool WantsWrite() const
    {
        return !m_out.empty();
    }

    // Starts the check of the Attempt last returned by Next. True when the result is known at
    // once (no account, a wait to serve); false when it goes on in Step.
    bool BeginCheck(uint32_t uid, int64_t now, CheckResult* result);
    bool Checking() const
    {
        return m_checking;
    }
    // One slice, as many iterations as fit in CheckSliceMs by `now_ms`, which reads the clock.
    bool Step(const std::function<int64_t()>& now_ms, CheckResult* result);
    void AbortCheck();

private:
    bool Queue(const uint8_t* frame, size_t size);
    void WipeAttempt();

    GreeterChannel& m_channel;
    AccountSource& m_accounts;
    std::unique_ptr<GreeterDecoder> m_decoder;
    uint8_t m_raw[512] = {};
    size_t m_raw_at = 0;
    size_t m_raw_size = 0;
    bool m_attached = false;
    bool m_violated = false;
    bool m_stopped = false;
    std::vector<uint8_t> m_out;
    GreeterAttempt m_attempt = {};
    bool m_attempt_held = false;
    User::Auth::Backoff m_backoff;
    User::Auth::Verifier m_verifier;
    bool m_checking = false;
    uint32_t m_slice = FirstSliceIterations;
    // The session's user while one is shown: only that account unlocks, whatever else was added
    // to passwd since.
    uint32_t m_shown_user = User::KeepId;
    uint64_t m_check_at = 0;
};

} // namespace FeatherOS::Desktop::Session

#endif

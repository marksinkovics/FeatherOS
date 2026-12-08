#include "user/desktop/session/greeter_link.h"

#include "user/auth/sha256.h"

#include <algorithm>
#include <memory>
#include <string.h>

namespace FeatherOS::Desktop::Session
{

namespace
{

void CopyName(char* to, size_t capacity, const char* from)
{
    strncpy(to, from, capacity - 1);
    to[capacity - 1] = '\0';
}

} // namespace

GreeterLink::GreeterLink(GreeterChannel& channel, AccountSource& accounts)
    : m_channel(channel), m_accounts(accounts),
      m_decoder(std::make_unique<GreeterDecoder>(GreeterDirection::ToDesktop))
{
}

GreeterLink::~GreeterLink()
{
    Detach();
}

void GreeterLink::DropAttempt()
{
    WipeAttempt();
}

void GreeterLink::Attach()
{
    Detach();
    m_attached = true;
}

void GreeterLink::Detach()
{
    AbortCheck();
    WipeAttempt();
    m_decoder = std::make_unique<GreeterDecoder>(GreeterDirection::ToDesktop);
    User::Auth::SecureZero(m_raw, sizeof(m_raw));
    m_raw_at = 0;
    m_raw_size = 0;
    m_out.clear();
    m_shown_user = User::KeepId;
    m_attached = false;
    m_violated = false;
    m_stopped = false;
}

void GreeterLink::WipeAttempt()
{
    User::Auth::SecureZero(&m_attempt, sizeof(m_attempt));
    m_attempt_held = false;
}

bool GreeterLink::Queue(const uint8_t* frame, size_t size)
{
    if (!m_attached || size == 0 || m_out.size() + size > MaxGreeterUnsent)
    {
        m_violated = m_violated || m_attached;
        return false;
    }
    m_out.insert(m_out.end(), frame, frame + size);
    return true;
}

bool GreeterLink::Flush()
{
    while (m_attached && !m_out.empty())
    {
        const int64_t taken = m_channel.WriteGreeter(m_out.data(), m_out.size());
        if (taken < 0)
        {
            m_violated = true;
            return false;
        }
        if (taken == 0)
        {
            break;
        }
        m_out.erase(m_out.begin(), m_out.begin() + static_cast<std::ptrdiff_t>(taken));
    }
    return true;
}

bool GreeterLink::Next(LinkInput* input)
{
    *input = LinkInput{};
    if (!m_attached || m_stopped)
    {
        return false;
    }
    if (m_violated)
    {
        m_violated = false;
        m_stopped = true;
        input->event = LinkEvent::Violation;
        return true;
    }
    for (;;)
    {
        GreeterMessage message;
        const Wire::DecodeStatus decoded = m_decoder->Next(&message);
        if (decoded == Wire::DecodeStatus::Bad)
        {
            m_stopped = true;
            input->event = LinkEvent::Violation;
            return true;
        }
        if (decoded == Wire::DecodeStatus::Ready)
        {
            bool known = true;
            switch (message.op)
            {
            case GreeterOp::Ready:
                input->event = LinkEvent::Ready;
                break;
            case GreeterOp::Attempt:
                WipeAttempt();
                m_attempt = message.body.attempt;
                m_attempt_held = true;
                input->event = LinkEvent::Attempt;
                input->serial = m_attempt.serial;
                input->uid = m_attempt.uid;
                break;
            case GreeterOp::Power:
                input->event = LinkEvent::Power;
                input->kind = message.body.power.kind;
                break;
            default:
                known = false;
                break;
            }
            User::Auth::SecureZero(&message, sizeof(message));
            if (!known)
            {
                m_stopped = true;
                input->event = LinkEvent::Violation;
            }
            return true;
        }
        if (m_raw_at < m_raw_size)
        {
            const size_t used = m_decoder->Feed(m_raw + m_raw_at, m_raw_size - m_raw_at);
            if (used == 0)
            {
                m_stopped = true;
                input->event = LinkEvent::Violation;
                return true;
            }
            User::Auth::SecureZero(m_raw + m_raw_at, used);
            m_raw_at += used;
            continue;
        }
        User::Auth::SecureZero(m_raw, sizeof(m_raw));
        m_raw_at = 0;
        m_raw_size = 0;
        const int64_t count = m_channel.ReadGreeter(m_raw, sizeof(m_raw));
        if (count <= 0)
        {
            // A closed channel is the process table's news to report: the greeter's frames sent
            // before it closed have all been read by now.
            return false;
        }
        m_raw_size = static_cast<size_t>(count);
    }
}

bool GreeterLink::Show(uint32_t mode, uint32_t kind, bool session, uint32_t session_user,
                       int64_t now, std::vector<uint32_t>* persons)
{
    persons->clear();
    Person person;
    m_shown_user = session ? session_user : User::KeepId;
    const bool loaded = m_accounts.LoadPerson(&person, m_shown_user);
    uint8_t frame[MaxFrameSize];
    if (loaded)
    {
        GreeterPerson body = {};
        body.uid = person.account.uid;
        body.flags = (person.administrator ? PersonAdministrator : 0) |
                     (person.password == PersonPassword::Set ? PersonHasPassword : 0) |
                     (session && session_user == person.account.uid ? PersonOfSession : 0);
        CopyName(body.name, sizeof(body.name), person.account.name);
        CopyName(body.full_name, sizeof(body.full_name),
                 person.account.full_name[0] != '\0' ? person.account.full_name
                                                     : person.account.name);
        persons->push_back(person.account.uid);
        Queue(frame, EncodeGreeter(body, frame, sizeof(frame)));
    }
    GreeterShow show = {};
    show.mode = mode;
    show.kind = kind;
    show.flags = (session ? ShowSessionExists : 0) | (loaded ? 0 : ShowAccountsUnreadable);
    const uint64_t at = static_cast<uint64_t>(now);
    show.wait_ms = static_cast<uint32_t>(std::min<uint64_t>(
        m_backoff.WaitUntil(at) > at ? m_backoff.WaitUntil(at) - at : 0, 0xFFFFFFFF));
    return Queue(frame, EncodeGreeter(show, frame, sizeof(frame)));
}

void GreeterLink::SendVerdict(uint32_t serial, const CheckResult& result)
{
    GreeterVerdict body = {};
    body.serial = serial;
    body.result = result.result;
    body.wait_ms = result.wait_ms;
    uint8_t frame[MaxFrameSize];
    Queue(frame, EncodeGreeter(body, frame, sizeof(frame)));
}

bool GreeterLink::BeginCheck(uint32_t uid, int64_t now, CheckResult* result)
{
    *result = CheckResult{};
    Person person;
    const uint64_t at = static_cast<uint64_t>(now);
    bool done = true;
    if (!m_attempt_held || !m_accounts.LoadPerson(&person, m_shown_user) ||
        person.account.uid != uid || person.password == PersonPassword::Unavailable)
    {
        result->result = VerdictUnavailable;
    }
    else if (m_backoff.WaitUntil(at) > at)
    {
        result->result = VerdictWait;
        result->wait_ms = static_cast<uint32_t>(m_backoff.WaitUntil(at) - at);
    }
    else if (!m_verifier.Start(person.hash, m_attempt.password, m_attempt.length))
    {
        result->result = VerdictUnavailable;
    }
    else
    {
        m_checking = true;
        m_check_at = at;
        m_slice = FirstSliceIterations;
        done = false;
    }
    User::Auth::SecureZero(&person, sizeof(person));
    WipeAttempt();
    return done;
}

bool GreeterLink::Step(const std::function<int64_t()>& now_ms, CheckResult* result)
{
    if (!m_checking)
    {
        return false;
    }
    const int64_t begun = now_ms();
    m_check_at = static_cast<uint64_t>(begun);
    const User::Auth::Verification verdict = m_verifier.Step(m_slice);
    const int64_t took = std::max<int64_t>(now_ms() - begun, 1);
    // Scaled toward CheckSliceMs, by at most four times each way, so one odd reading does not
    // lengthen the loop's turn.
    const uint64_t scaled =
        static_cast<uint64_t>(m_slice) * CheckSliceMs / static_cast<uint64_t>(took);
    m_slice = static_cast<uint32_t>(std::clamp<uint64_t>(
        scaled, std::max<uint64_t>(m_slice / 4, 16),
        std::min<uint64_t>(static_cast<uint64_t>(m_slice) * 4, MaxSliceIterations)));
    if (verdict == User::Auth::Verification::Pending)
    {
        return false;
    }
    m_checking = false;
    *result = CheckResult{};
    if (verdict == User::Auth::Verification::Right)
    {
        m_backoff.Right();
        result->result = VerdictRight;
        return true;
    }
    if (verdict == User::Auth::Verification::Wrong)
    {
        const uint64_t at = static_cast<uint64_t>(now_ms());
        m_backoff.Wrong(at);
        result->result = VerdictWrong;
        result->wait_ms = static_cast<uint32_t>(m_backoff.WaitUntil(at) - at);
        return true;
    }
    result->result = VerdictUnavailable;
    return true;
}

void GreeterLink::AbortCheck()
{
    if (m_checking)
    {
        m_verifier.Abort();
        m_checking = false;
        // A guess whose verdict was not waited for costs what a wrong one does, or ending the
        // greeter mid-check would buy guesses without a delay.
        m_backoff.Wrong(m_check_at);
    }
}

} // namespace FeatherOS::Desktop::Session

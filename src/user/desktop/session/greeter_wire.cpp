#include "user/desktop/session/greeter_wire.h"

#include "user/desktop/session/session_wire.h"
#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr FrameLayout ToGreeterLayouts[] = {
    {static_cast<uint16_t>(GreeterOp::Person), sizeof(GreeterPerson), 0, 0},
    {static_cast<uint16_t>(GreeterOp::Show), sizeof(GreeterShow), 0, 0},
    {static_cast<uint16_t>(GreeterOp::Verdict), sizeof(GreeterVerdict), 0, 0},
};

constexpr FrameLayout ToDesktopLayouts[] = {
    {static_cast<uint16_t>(GreeterOp::Ready), 0, 0, 0},
    {static_cast<uint16_t>(GreeterOp::Attempt), sizeof(GreeterAttempt), 0, 0},
    {static_cast<uint16_t>(GreeterOp::Power), sizeof(GreeterPower), 0, 0},
};

static_assert(Wire::HeaderSize + sizeof(GreeterAttempt) <= MaxFrameSize);

constexpr size_t LayoutCount = 3;
static_assert(sizeof(ToGreeterLayouts) == LayoutCount * sizeof(FrameLayout) &&
              sizeof(ToDesktopLayouts) == LayoutCount * sizeof(FrameLayout));

const FrameLayout* Layouts(GreeterDirection direction)
{
    return direction == GreeterDirection::ToGreeter ? ToGreeterLayouts : ToDesktopLayouts;
}

bool InDirection(GreeterOp op, GreeterDirection direction)
{
    for (size_t index = 0; index < LayoutCount; ++index)
    {
        if (Layouts(direction)[index].opcode == static_cast<uint16_t>(op))
        {
            return true;
        }
    }
    return false;
}

bool ValidBody(GreeterOp op, const void* body)
{
    switch (op)
    {
    case GreeterOp::Person:
        return ValidGreeterPerson(*static_cast<const GreeterPerson*>(body));
    case GreeterOp::Show:
        return ValidGreeterShow(*static_cast<const GreeterShow*>(body));
    case GreeterOp::Verdict:
        return ValidGreeterVerdict(*static_cast<const GreeterVerdict*>(body));
    case GreeterOp::Attempt:
        return ValidGreeterAttempt(*static_cast<const GreeterAttempt*>(body));
    case GreeterOp::Power:
        return ValidGreeterPower(*static_cast<const GreeterPower*>(body));
    case GreeterOp::Ready:
        return true;
    }
    return false;
}

size_t BodySize(GreeterOp op, GreeterDirection direction)
{
    for (size_t index = 0; index < LayoutCount; ++index)
    {
        if (Layouts(direction)[index].opcode == static_cast<uint16_t>(op))
        {
            return Layouts(direction)[index].body_size;
        }
    }
    return 0;
}

} // namespace

bool ValidGreeterPerson(const GreeterPerson& person)
{
    return (person.flags & ~(PersonAdministrator | PersonHasPassword | PersonOfSession)) == 0 &&
           person.name[0] != 0 && Wire::ValidString(person.name, GreeterNameLength) &&
           Wire::ValidString(person.full_name, GreeterFullNameLength);
}

bool ValidGreeterShow(const GreeterShow& show)
{
    if (show.mode < GreeterModeLogin || show.mode > GreeterModeEnding ||
        (show.flags & ~(ShowSessionExists | ShowAccountsUnreadable | ShowNoAnimations)) != 0)
    {
        return false;
    }
    if (show.mode != GreeterModeEnding)
    {
        return show.kind == 0;
    }
    return show.kind >= EndLogOut && show.kind <= EndShutDown;
}

bool ValidGreeterVerdict(const GreeterVerdict& verdict)
{
    return verdict.result <= VerdictBusy;
}

bool ValidGreeterAttempt(const GreeterAttempt& attempt)
{
    return attempt.length <= MaxGreeterPasswordLength;
}

bool ValidGreeterPower(const GreeterPower& power)
{
    return power.kind == EndRestart || power.kind == EndShutDown;
}

GreeterDecoder::GreeterDecoder(GreeterDirection direction)
    : m_frames(Layouts(direction), LayoutCount), m_bad(false)
{
}

GreeterDecoder::~GreeterDecoder()
{
    m_frames.Wipe();
}

size_t GreeterDecoder::Feed(const uint8_t* bytes, size_t length)
{
    return m_bad ? 0 : m_frames.Feed(bytes, length);
}

Wire::DecodeStatus GreeterDecoder::Next(GreeterMessage* message)
{
    if (m_bad)
    {
        return Wire::DecodeStatus::Bad;
    }
    Frame frame;
    const Wire::DecodeStatus status = m_frames.Next(&frame);
    if (status != Wire::DecodeStatus::Ready)
    {
        if (status == Wire::DecodeStatus::Bad)
        {
            m_bad = true;
            m_frames.Wipe();
        }
        return status;
    }
    message->op = static_cast<GreeterOp>(frame.opcode);
    auto* out = reinterpret_cast<uint8_t*>(&message->body);
    for (size_t index = 0; index < sizeof(GreeterBody); ++index)
    {
        out[index] = index < frame.body_size ? frame.body[index] : 0;
    }
    WipeBytes(frame.body, sizeof(frame.body));
    if (!ValidBody(message->op, &message->body))
    {
        m_bad = true;
        WipeBytes(&message->body, sizeof(message->body));
        m_frames.Wipe();
        return Wire::DecodeStatus::Bad;
    }
    return Wire::DecodeStatus::Ready;
}

bool GreeterDecoder::Empty() const
{
    return m_frames.Empty();
}

bool GreeterDecoder::Failed() const
{
    return m_bad || m_frames.Failed();
}

size_t EncodeGreeter(GreeterOp op, const void* body, size_t body_size, uint8_t* out,
                     size_t capacity)
{
    const bool to_greeter = InDirection(op, GreeterDirection::ToGreeter);
    if (!to_greeter && !InDirection(op, GreeterDirection::ToDesktop))
    {
        return 0;
    }
    const GreeterDirection direction =
        to_greeter ? GreeterDirection::ToGreeter : GreeterDirection::ToDesktop;
    if (body_size != BodySize(op, direction) || (body == nullptr && body_size != 0))
    {
        return 0;
    }
    if (!ValidBody(op, body))
    {
        return 0;
    }
    return EncodeFrame(Layouts(direction), LayoutCount, static_cast<uint16_t>(op), body, body_size,
                       out, capacity);
}

size_t EncodeGreeterReady(uint8_t* out, size_t capacity)
{
    return EncodeGreeter(GreeterOp::Ready, nullptr, 0, out, capacity);
}

} // namespace FeatherOS::Desktop::Session

#include "user/desktop/session/session_wire.h"

#include "user/desktop/session/control.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/removable.h"

#include <string.h>

#include <algorithm>
#include <string_view>

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr FrameLayout RequestLayouts[] = {
    {static_cast<uint16_t>(SessionOp::Launch), sizeof(Launch), offsetof(Launch, app_id),
     SessionAppIdLength},
    {static_cast<uint16_t>(SessionOp::LaunchDocument), sizeof(LaunchDocument),
     offsetof(LaunchDocument, name), DocumentNameLength},
    {static_cast<uint16_t>(SessionOp::EndSession), sizeof(EndSession), 0, 0},
    {static_cast<uint16_t>(SessionOp::LaunchNote), sizeof(LaunchNote), offsetof(LaunchNote, text),
     NoteLength},
    {static_cast<uint16_t>(SessionOp::GrantChange), sizeof(GrantChange),
     offsetof(GrantChange, path), GrantPathLength},
    {static_cast<uint16_t>(SessionOp::Removable), sizeof(Removable), offsetof(Removable, disk),
     RemovableDiskLength},
};

constexpr FrameLayout ReplyLayouts[] = {
    {static_cast<uint16_t>(SessionOp::Result), sizeof(Result), 0, 0},
};

const FrameLayout* Layouts(SessionDirection direction)
{
    return direction == SessionDirection::Requests ? RequestLayouts : ReplyLayouts;
}

constexpr size_t LayoutCount(SessionDirection direction)
{
    return direction == SessionDirection::Requests
               ? sizeof(RequestLayouts) / sizeof(RequestLayouts[0])
               : sizeof(ReplyLayouts) / sizeof(ReplyLayouts[0]);
}

bool IsRequest(SessionOp op)
{
    return op == SessionOp::Launch || op == SessionOp::LaunchDocument ||
           op == SessionOp::EndSession || op == SessionOp::LaunchNote ||
           op == SessionOp::GrantChange || op == SessionOp::Removable;
}

bool Valid(SessionOp op, const SessionBody& body)
{
    switch (op)
    {
    case SessionOp::Launch:
        return ValidLaunch(body.launch);
    case SessionOp::LaunchDocument:
        return ValidLaunchDocument(body.document);
    case SessionOp::LaunchNote:
        return ValidLaunchNote(body.note);
    case SessionOp::EndSession:
        return ValidEndSession(body.end);
    case SessionOp::GrantChange:
        return ValidGrantChange(body.grant);
    case SessionOp::Removable:
        return ValidRemovable(body.removable);
    case SessionOp::Result:
        return ValidResult(body.result);
    }
    return false;
}

} // namespace

bool ValidGrantChange(const GrantChange& change)
{
    const size_t id = strnlen(change.app_id, GrantAppIdLength);
    const size_t path = strnlen(change.path, GrantPathLength);
    return change.kind >= 1 && change.kind <= 7 && change.changes <= 1 && id != 0 &&
           id < GrantAppIdLength && path < GrantPathLength &&
           std::all_of(
               change.app_id + id, change.app_id + GrantAppIdLength,
               [](char byte) { return byte == '\0'; }) &&
           std::all_of(
               change.path + path, change.path + GrantPathLength,
               [](char byte) { return byte == '\0'; });
}

bool ValidLaunch(const Launch& launch)
{
    size_t length = 0;
    while (length < SessionAppIdLength && launch.app_id[length] != 0)
    {
        ++length;
    }
    return (launch.flags & ~(LaunchNewInstance | LaunchHasNote)) == 0 &&
           launch.documents <= MaxDocuments && length < SessionAppIdLength &&
           ValidAppId(std::string_view(launch.app_id, length));
}

bool ValidLaunchDocument(const LaunchDocument& document)
{
    return document.index < MaxDocuments &&
           ValidDocumentName(
               std::string_view(document.name, strnlen(document.name, DocumentNameLength)));
}

bool ValidLaunchNote(const LaunchNote&)
{
    return true;
}

bool ValidDocumentName(std::string_view name)
{
    if (name.size() > MaxDocumentNameBytes || !NormalAbsolutePath(name))
    {
        return false;
    }
    for (const char c : name)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F)
        {
            return false;
        }
    }
    return true;
}

bool ValidEndSession(const EndSession& end)
{
    const uint32_t kind = end.kind & ~EndAnyway;
    return kind >= EndLogOut && kind <= EndShutDown;
}

bool ValidRemovable(const Removable& removable)
{
    return removable.action >= RemovableMount && removable.action <= RemovableEject &&
           ValidDiskName(
               std::string_view(removable.disk, strnlen(removable.disk, RemovableDiskLength)));
}

bool ValidResult(const Result& result)
{
    return result.status <= static_cast<uint32_t>(LaunchStatus::Failed);
}

bool MayRequest(SessionOp op, uint32_t roles)
{
    switch (op)
    {
    case SessionOp::Launch:
    case SessionOp::LaunchDocument:
        return true;
    case SessionOp::LaunchNote:
    case SessionOp::EndSession:
        return (roles & RoleShell) != 0;
    case SessionOp::GrantChange:
        return (roles & (RoleSettings | RolePortal)) != 0;
    // Judged by the peer's attested credentials instead (JudgeMountRequest).
    case SessionOp::Removable:
        return true;
    case SessionOp::Result:
        return false;
    }
    return false;
}

SessionDecoder::SessionDecoder(SessionDirection direction)
    : m_frames(Layouts(direction), LayoutCount(direction)), m_bad(false)
{
}

size_t SessionDecoder::Feed(const uint8_t* bytes, size_t length)
{
    return m_bad ? 0 : m_frames.Feed(bytes, length);
}

Wire::DecodeStatus SessionDecoder::Next(SessionMessage* message)
{
    if (m_bad)
    {
        return Wire::DecodeStatus::Bad;
    }
    Frame frame;
    const Wire::DecodeStatus status = m_frames.Next(&frame);
    if (status != Wire::DecodeStatus::Ready)
    {
        m_bad = status == Wire::DecodeStatus::Bad;
        return status;
    }
    message->op = static_cast<SessionOp>(frame.opcode);
    auto* out = reinterpret_cast<uint8_t*>(&message->body);
    for (size_t index = 0; index < sizeof(SessionBody); ++index)
    {
        out[index] = index < frame.body_size ? frame.body[index] : 0;
    }
    if (!Valid(message->op, message->body))
    {
        m_bad = true;
        return Wire::DecodeStatus::Bad;
    }
    return Wire::DecodeStatus::Ready;
}

bool SessionDecoder::Empty() const
{
    return m_frames.Empty();
}

bool SessionDecoder::Failed() const
{
    return m_bad || m_frames.Failed();
}

SessionRequest::Step SessionRequest::Offer(const SessionMessage& message)
{
    const auto fail = [this]
    {
        m_state = State::Failed;
        return Step::Bad;
    };
    switch (m_state)
    {
    case State::Start:
        if (message.op == SessionOp::GrantChange)
        {
            m_kind = SessionOp::GrantChange;
            m_grant = message.body.grant;
            m_state = State::Done;
            return Step::Complete;
        }
        if (message.op == SessionOp::EndSession)
        {
            m_kind = SessionOp::EndSession;
            m_end = message.body.end;
            m_state = State::Done;
            return Step::Complete;
        }
        if (message.op == SessionOp::Removable)
        {
            m_kind = SessionOp::Removable;
            m_removable = message.body.removable;
            m_state = State::Done;
            return Step::Complete;
        }
        if (message.op != SessionOp::Launch)
        {
            return fail();
        }
        m_kind = SessionOp::Launch;
        m_launch = message.body.launch;
        m_received = 0;
        m_note = {};
        m_state = (m_launch.flags & LaunchHasNote) != 0 ? State::Note
                  : m_launch.documents == 0             ? State::Done
                                                        : State::Documents;
        return m_state == State::Done ? Step::Complete : Step::More;
    case State::Note:
        if (message.op != SessionOp::LaunchNote)
        {
            return fail();
        }
        m_note = message.body.note;
        m_state = m_launch.documents == 0 ? State::Done : State::Documents;
        return m_state == State::Done ? Step::Complete : Step::More;
    case State::Documents:
        if (message.op != SessionOp::LaunchDocument || message.body.document.index != m_received)
        {
            return fail();
        }
        ++m_received;
        if (m_received == m_launch.documents)
        {
            m_state = State::Done;
            return Step::Complete;
        }
        return Step::More;
    case State::Done:
    case State::Failed:
        break;
    }
    return fail();
}

bool SessionRequest::ExpectsDescriptor() const
{
    return m_state == State::Documents;
}

bool SessionRequest::Complete() const
{
    return m_state == State::Done;
}

const Launch& SessionRequest::LaunchRequest() const
{
    return m_launch;
}

const LaunchNote& SessionRequest::NoteRequest() const
{
    return m_note;
}

const EndSession& SessionRequest::EndRequest() const
{
    return m_end;
}

const GrantChange& SessionRequest::GrantRequest() const
{
    return m_grant;
}

const Removable& SessionRequest::RemovableRequest() const
{
    return m_removable;
}

size_t EncodeSession(SessionOp op, const void* body, size_t body_size, uint8_t* out,
                     size_t capacity)
{
    const SessionDirection direction =
        IsRequest(op) ? SessionDirection::Requests : SessionDirection::Replies;
    if (body == nullptr || body_size > sizeof(SessionBody))
    {
        return 0;
    }
    // A body of the wrong size is refused by the layout; the checks need the whole union.
    SessionBody copy = {};
    auto* bytes = reinterpret_cast<uint8_t*>(&copy);
    for (size_t index = 0; index < body_size; ++index)
    {
        bytes[index] = static_cast<const uint8_t*>(body)[index];
    }
    if (!Valid(op, copy))
    {
        return 0;
    }
    return EncodeFrame(Layouts(direction), LayoutCount(direction), static_cast<uint16_t>(op), body,
                       body_size, out, capacity);
}

} // namespace FeatherOS::Desktop::Session

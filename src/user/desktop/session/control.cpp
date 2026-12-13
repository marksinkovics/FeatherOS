#include "user/desktop/session/control.h"

#include "user/desktop/session/registry.h"

#include <string.h>

#include <string_view>

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr FrameLayout ToCompositorLayouts[] = {
    {static_cast<uint16_t>(ControlOp::Grant), sizeof(Grant), offsetof(Grant, app_id),
     ControlAppIdLength},
    {static_cast<uint16_t>(ControlOp::Revoke), sizeof(Revoke), 0, 0},
    {static_cast<uint16_t>(ControlOp::EndClients), 0, 0, 0},
    {static_cast<uint16_t>(ControlOp::Quit), 0, 0, 0},
    {static_cast<uint16_t>(ControlOp::AppEnded), sizeof(AppEnded), 0, 0},
    {static_cast<uint16_t>(ControlOp::SetSession), sizeof(SetSession), 0, 0},
    {static_cast<uint16_t>(ControlOp::Ping), sizeof(Ping), 0, 0},
    {static_cast<uint16_t>(ControlOp::EndCancelled), sizeof(QuitRefusal), 0, 0},
    {static_cast<uint16_t>(ControlOp::Deliver), sizeof(Deliver), offsetof(Deliver, text),
     DeliverTextBytes},
};

constexpr FrameLayout ToDesktopLayouts[] = {
    {static_cast<uint16_t>(ControlOp::Ready), sizeof(Ready), 0, 0},
    {static_cast<uint16_t>(ControlOp::Stuck), sizeof(Stuck), 0, 0},
    {static_cast<uint16_t>(ControlOp::ExitAsked), 0, 0, 0},
    {static_cast<uint16_t>(ControlOp::Pong), sizeof(Pong), 0, 0},
    {static_cast<uint16_t>(ControlOp::LockAsked), 0, 0, 0},
    {static_cast<uint16_t>(ControlOp::QuitRefused), sizeof(QuitRefusal), 0, 0},
    {static_cast<uint16_t>(ControlOp::DropGrant), sizeof(DropGrant), offsetof(DropGrant, path),
     DropGrantPathBytes},
};

constexpr size_t LayoutCount(ControlDirection direction)
{
    return direction == ControlDirection::ToCompositor
               ? sizeof(ToCompositorLayouts) / sizeof(ToCompositorLayouts[0])
               : sizeof(ToDesktopLayouts) / sizeof(ToDesktopLayouts[0]);
}

const FrameLayout* Layouts(ControlDirection direction)
{
    return direction == ControlDirection::ToCompositor ? ToCompositorLayouts : ToDesktopLayouts;
}

bool InDirection(ControlOp op, ControlDirection direction)
{
    const FrameLayout* layouts = Layouts(direction);
    for (size_t index = 0; index < LayoutCount(direction); ++index)
    {
        if (layouts[index].opcode == static_cast<uint16_t>(op))
        {
            return true;
        }
    }
    return false;
}

bool ValidProcess(uint32_t low, uint32_t high)
{
    return ProcessOf(low, high) != 0;
}

} // namespace

uint64_t ProcessOf(uint32_t low, uint32_t high)
{
    return static_cast<uint64_t>(low) | static_cast<uint64_t>(high) << 32;
}

bool ValidGrant(const Grant& grant)
{
    size_t length = 0;
    while (length < ControlAppIdLength && grant.app_id[length] != 0)
    {
        ++length;
    }
    return ValidProcess(grant.process_low, grant.process_high) &&
           (grant.roles & ~GrantableRoles) == 0 &&
           ((grant.roles & RoleLock) == 0 || grant.roles == RoleLock) &&
           (grant.flags & ~(GrantByUser | GrantSessionMask)) == 0 && length < ControlAppIdLength &&
           ValidAppId(std::string_view(grant.app_id, length));
}

bool ValidRevoke(const Revoke& revoke)
{
    return ValidProcess(revoke.process_low, revoke.process_high);
}

bool ValidAppEnded(const AppEnded& ended)
{
    return ValidProcess(ended.process_low, ended.process_high) && ended.status >= 1 &&
           ended.status <= 255;
}

bool ValidSetSession(const SetSession& session)
{
    return session.phase >= static_cast<uint32_t>(SessionPhase::Greeting) &&
           session.phase <= static_cast<uint32_t>(SessionPhase::Ending) &&
           session.session <= MaxSessionNumber &&
           session.look >= static_cast<uint32_t>(SessionLook::Wallpaper) &&
           session.look <= static_cast<uint32_t>(SessionLook::Dark) &&
           (session.flags & ~SetSessionNoFade) == 0;
}

bool ValidReady(const Ready& ready)
{
    return ready.width >= 1 && ready.width <= MaxOutputSide && ready.height >= 1 &&
           ready.height <= MaxOutputSide;
}

bool ValidStuck(const Stuck& stuck)
{
    return ValidProcess(stuck.process_low, stuck.process_high);
}

bool ValidDropGrant(const DropGrant& drop)
{
    const std::string_view path(drop.path, strnlen(drop.path, sizeof(drop.path)));
    if (!ValidProcess(drop.process_low, drop.process_high) || drop.drag == 0 ||
        drop.reserved != 0 || path.size() == sizeof(drop.path) || !NormalAbsolutePath(path))
    {
        return false;
    }
    for (const char c : path)
    {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
        {
            return false;
        }
    }
    return true;
}

bool ValidDeliver(const Deliver& deliver)
{
    const std::string_view text(deliver.text, strnlen(deliver.text, sizeof(deliver.text)));
    if (!ValidProcess(deliver.process_low, deliver.process_high) ||
        (deliver.flags & ~GrantByUser) != 0 || text.size() == sizeof(deliver.text) ||
        (deliver.grant != 0) != text.empty())
    {
        return false;
    }
    for (const char c : text)
    {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
        {
            return false;
        }
    }
    return true;
}

bool ValidRefusal(const QuitRefusal& refusal)
{
    return ValidProcess(refusal.process_low, refusal.process_high);
}

ControlDecoder::ControlDecoder(ControlDirection direction)
    : m_frames(Layouts(direction), LayoutCount(direction)), m_bad(false)
{
}

size_t ControlDecoder::Feed(const uint8_t* bytes, size_t length)
{
    return m_bad ? 0 : m_frames.Feed(bytes, length);
}

Wire::DecodeStatus ControlDecoder::Next(ControlMessage* message)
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
    message->op = static_cast<ControlOp>(frame.opcode);
    auto* out = reinterpret_cast<uint8_t*>(&message->body);
    for (size_t index = 0; index < sizeof(ControlBody); ++index)
    {
        out[index] = index < frame.body_size ? frame.body[index] : 0;
    }
    bool valid = true;
    switch (message->op)
    {
    case ControlOp::Grant:
        valid = ValidGrant(message->body.grant);
        break;
    case ControlOp::Revoke:
        valid = ValidRevoke(message->body.revoke);
        break;
    case ControlOp::AppEnded:
        valid = ValidAppEnded(message->body.ended);
        break;
    case ControlOp::SetSession:
        valid = ValidSetSession(message->body.session);
        break;
    case ControlOp::Ready:
        valid = ValidReady(message->body.ready);
        break;
    case ControlOp::Stuck:
        valid = ValidStuck(message->body.stuck);
        break;
    case ControlOp::DropGrant:
        valid = ValidDropGrant(message->body.drop);
        break;
    case ControlOp::Deliver:
        valid = ValidDeliver(message->body.deliver);
        break;
    case ControlOp::EndCancelled:
    case ControlOp::QuitRefused:
        valid = ValidRefusal(message->body.refusal);
        break;
    default:
        break;
    }
    if (!valid)
    {
        m_bad = true;
        return Wire::DecodeStatus::Bad;
    }
    return Wire::DecodeStatus::Ready;
}

bool ControlDecoder::Empty() const
{
    return m_frames.Empty();
}

bool ControlDecoder::Failed() const
{
    return m_bad || m_frames.Failed();
}

size_t EncodeControl(ControlOp op, const void* body, size_t body_size, uint8_t* out,
                     size_t capacity)
{
    const bool to_compositor = InDirection(op, ControlDirection::ToCompositor);
    if (!to_compositor && !InDirection(op, ControlDirection::ToDesktop))
    {
        return 0;
    }
    bool valid = true;
    switch (op)
    {
    case ControlOp::Grant:
        valid = body_size == sizeof(Grant) && body != nullptr &&
                ValidGrant(*static_cast<const Grant*>(body));
        break;
    case ControlOp::Revoke:
        valid = body_size == sizeof(Revoke) && body != nullptr &&
                ValidRevoke(*static_cast<const Revoke*>(body));
        break;
    case ControlOp::AppEnded:
        valid = body_size == sizeof(AppEnded) && body != nullptr &&
                ValidAppEnded(*static_cast<const AppEnded*>(body));
        break;
    case ControlOp::SetSession:
        valid = body_size == sizeof(SetSession) && body != nullptr &&
                ValidSetSession(*static_cast<const SetSession*>(body));
        break;
    case ControlOp::Deliver:
        valid = body_size == sizeof(Deliver) && body != nullptr &&
                ValidDeliver(*static_cast<const Deliver*>(body));
        break;
    case ControlOp::EndCancelled:
    case ControlOp::QuitRefused:
        valid = body_size == sizeof(QuitRefusal) && body != nullptr &&
                ValidRefusal(*static_cast<const QuitRefusal*>(body));
        break;
    case ControlOp::Ready:
        valid = body_size == sizeof(Ready) && body != nullptr &&
                ValidReady(*static_cast<const Ready*>(body));
        break;
    case ControlOp::Stuck:
        valid = body_size == sizeof(Stuck) && body != nullptr &&
                ValidStuck(*static_cast<const Stuck*>(body));
        break;
    case ControlOp::DropGrant:
        valid = body_size == sizeof(DropGrant) && body != nullptr &&
                ValidDropGrant(*static_cast<const DropGrant*>(body));
        break;
    default:
        break;
    }
    if (!valid)
    {
        return 0;
    }
    const ControlDirection direction =
        to_compositor ? ControlDirection::ToCompositor : ControlDirection::ToDesktop;
    return EncodeFrame(Layouts(direction), LayoutCount(direction), static_cast<uint16_t>(op), body,
                       body_size, out, capacity);
}

size_t EncodeControlBare(ControlOp op, uint8_t* out, size_t capacity)
{
    return EncodeControl(op, nullptr, 0, out, capacity);
}

} // namespace FeatherOS::Desktop::Session

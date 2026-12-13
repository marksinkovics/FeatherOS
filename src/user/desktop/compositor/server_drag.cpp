#include "user/desktop/compositor/server.h"

#include "user/desktop/wire/encoder.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

constexpr uint32_t FilesKind = static_cast<uint32_t>(Wire::ClipboardKind::Files);

}

const Drag& Server::CurrentDrag() const
{
    return m_drag;
}

bool Server::DragGrabbing() const
{
    return m_drag_grab;
}

bool Server::Restricted(const Client* client) const
{
    // The session's user is the one the shell runs as; without a shell nobody is trusted.
    const Client* shell = FindClient(ShellClient());
    return !client->credentials || client->confined || client->set_id || shell == nullptr ||
           client->real_user != shell->real_user;
}

Server::Fault Server::OnDragStart(Client* client, const Wire::DragStart& start)
{
    if (!Wire::ValidDragStart(start))
    {
        return Failure(Wire::ErrorCode::BadMessage, "bad drag start");
    }
    const SurfaceId pressed = m_seat != nullptr ? m_seat->PressSurface(start.button) : 0;
    const Surf* surf = FindById(pressed);
    bool blocked = (m_observer != nullptr && m_observer->DragBlocked()) ||
                   (m_seat != nullptr && m_seat->IsGrabbing());
    for (const auto& entry : m_surfaces)
    {
        blocked = blocked || (entry.second->mapped && entry.second->role == Wire::RolePopup);
    }
    const DragGate gate{surf != nullptr && surf->client == client ? pressed : 0, !Closed(), blocked,
                        Restricted(client)};
    m_drag.Start(client->id, start, gate, m_now);
    return Fault();
}

Server::Fault Server::OnDragAccept(Surf* surf, const Wire::DragAccept& accept)
{
    if (!Wire::ValidDragAccept(accept))
    {
        return Failure(Wire::ErrorCode::BadMessage, "bad drag accept");
    }
    m_drag.Accept(surf->client->id, surf->id, accept);
    return Fault();
}

const Server::Surf* Server::DragTarget(SurfaceId under) const
{
    const Surf* surf = FindById(under);
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip)
    {
        return nullptr;
    }
    // A confined program has no way to open a dropped file until the portal grants it (R1).
    if (m_drag.State() == DragState::Dragging && m_drag.Offer().kind == FilesKind &&
        Restricted(surf->client))
    {
        return nullptr;
    }
    return surf;
}

void Server::DragOver(SurfaceId under, int32_t x, int32_t y, uint32_t modifiers)
{
    if (m_drag.State() != DragState::Dragging)
    {
        return;
    }
    const Surf* surf = DragTarget(under);
    if (surf == nullptr)
    {
        m_drag.Over(0, 0, 0, 0, modifiers, m_now);
        return;
    }
    m_drag.Over(surf->id, surf->client->id, x - surf->x, y - surf->y, modifiers, m_now);
}

void Server::DragGrabEnded(bool cancelled, SurfaceId under, int32_t x, int32_t y,
                           uint32_t modifiers)
{
    m_drag_grab = false;
    if (cancelled)
    {
        m_drag.Cancel(DragReason::LostInput);
        return;
    }
    const Surf* surf = DragTarget(under);
    m_drag.Release(m_drag.Button(), surf != nullptr ? surf->id : 0,
                   surf != nullptr ? x - surf->x : 0, surf != nullptr ? y - surf->y : 0, modifiers,
                   m_now);
}

void Server::DragButtonReleased(uint32_t button)
{
    if (m_drag.State() == DragState::Collecting)
    {
        m_drag.Release(button, 0, 0, 0, 0, m_now);
    }
}

void Server::CancelDrag(DragReason reason)
{
    m_drag.Cancel(reason);
}

bool Server::DragGrab(SurfaceId surface, uint32_t button)
{
    if (m_seat == nullptr || !m_seat->TakeGrab(surface, button, static_cast<uint32_t>(m_now)))
    {
        return false;
    }
    m_drag_grab = true;
    EndTooltips();
    return true;
}

void Server::DragEnter(SurfaceId surface, const DragOffer& offer, int32_t x, int32_t y)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr)
    {
        return;
    }
    Wire::DragEnter body = {offer.drag, offer.kind, offer.actions, offer.count, x, y};
    Queue(surf->client, surf->number, body);
}

void Server::DragMotion(SurfaceId surface, uint32_t drag, int32_t x, int32_t y, uint32_t modifiers)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr)
    {
        return;
    }
    surf->drag_motion_pending = true;
    surf->drag_motion = {drag, x, y, modifiers};
}

// Once a flush, and a newer one replaces the one still at the end of the queue.
void Server::FlushDragMotion(Surf* surf)
{
    if (!surf->drag_motion_pending)
    {
        return;
    }
    surf->drag_motion_pending = false;
    Client* client = surf->client;
    if (client->unresponsive || client->doomed)
    {
        return;
    }
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(surf->number, surf->drag_motion, message, sizeof(message));
    if (size == 0)
    {
        return;
    }
    bool stale = false;
#if FEATHEROS_TEST_BUILD
    stale = client->heard < m_ui;
#endif
    if (!stale && client->tail_start >= 0 && client->tail_opcode == Wire::Opcode::DragMotion &&
        client->tail_object == surf->number &&
        client->out.size() - static_cast<size_t>(client->tail_start) == size)
    {
        std::copy(message, message + size, client->out.begin() + client->tail_start);
        return;
    }
    Append(client, Wire::Opcode::DragMotion, surf->number, message, size);
}

void Server::DragLeave(SurfaceId surface, uint32_t drag)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr)
    {
        return;
    }
    FlushDragMotion(surf);
    Wire::DragLeave body = {drag};
    Queue(surf->client, surf->number, body);
}

void Server::DragDrop(SurfaceId surface, const DragOffer& offer, uint32_t action, int32_t x,
                      int32_t y, uint32_t modifiers, bool source_restricted,
                      const std::string& content)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr)
    {
        return;
    }
    FlushDragMotion(surf);
    Wire::DragDrop body = {offer.drag,
                           offer.kind,
                           action,
                           x,
                           y,
                           modifiers,
                           source_restricted ? Wire::DragSourceRestricted : 0U};
    Queue(surf->client, surf->number, body);
    surf->client->drag_send = {true, offer.drag, offer.kind, 0, content};
}

bool Server::PumpDrag(Client* client)
{
    Client::DragSend& send = client->drag_send;
    if (!send.active)
    {
        return false;
    }
    return PumpChunks(client, send.drag,
                      (send.kind << Wire::ClipboardKindShift) | Wire::ClipboardDrag, send.bytes,
                      &send.offset, &send.active);
}

void Server::DragRaise(SurfaceId surface)
{
    if (m_observer != nullptr)
    {
        m_observer->DragRaise(surface);
    }
}

void Server::DragEnd(uint32_t client_id, uint32_t id, uint32_t action, DragReason)
{
    Client* client = FindClient(client_id);
    if (client == nullptr || client->tearing)
    {
        return;
    }
    Wire::DragEnd body = {id, action};
    Queue(client, 0, body);
}

} // namespace FeatherOS::Desktop

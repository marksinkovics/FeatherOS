#include "user/desktop/compositor/server.h"

#include "user/desktop/wire/encoder.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

constexpr uint32_t FilesKind = static_cast<uint32_t>(Wire::ClipboardKind::Files);
constexpr size_t MaxDropGrants = 8;

bool OneGrantableFile(const std::string& content, UI::FileListEntry* file)
{
    std::vector<UI::FileListEntry> entries;
    if (!UI::DecodeFileList(content, &entries) || entries.size() != 1 ||
        entries[0].path.size() >= Session::DropGrantPathBytes)
    {
        *file = {};
        return false;
    }
    *file = entries[0];
    return true;
}

} // namespace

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
    if (m_drag.State() != DragState::Collecting && m_drag.State() != DragState::Dragging)
    {
        for (const auto& entry : m_surfaces)
        {
            entry.second->drag_types = entry.second->drop_types;
        }
    }
    m_drag.Start(client->id, start, gate, m_now);
    return Fault();
}

bool Server::Grantable(const Client* client) const
{
    const Client* shell = FindClient(ShellClient());
    return client->credentials && client->confined && !client->set_id && client->process != 0 &&
           shell != nullptr && client->real_user == shell->real_user;
}

Server::Fault Server::OnDragTypes(Surf* surf, const Wire::DragTypes& types)
{
    std::vector<std::string> extensions;
    if (!Wire::ParseDragTypes(types, &extensions))
    {
        return Failure(Wire::ErrorCode::BadMessage, "bad drag types");
    }
    surf->drop_types = std::move(extensions);
    return Fault();
}

const UI::FileListEntry* Server::SingleDragFile() const
{
    if (m_drag.State() != DragState::Dragging || m_drag.Offer().kind != FilesKind ||
        m_drag.Offer().count != 1)
    {
        return nullptr;
    }
    if (m_single_drag != m_drag.Offer().drag)
    {
        m_single_drag = m_drag.Offer().drag;
        m_single_found = OneGrantableFile(m_drag.Label(), &m_single_file);
    }
    return m_single_found ? &m_single_file : nullptr;
}

// G3: one file, of a type the surface declared, to a confined client of the session's user.
bool Server::TakesDrop(const Surf* surf) const
{
    const UI::FileListEntry* file = SingleDragFile();
    return file != nullptr && Grantable(surf->client) &&
           Wire::PathHasType(file->path, surf->drag_types);
}

bool Server::TakeDropGrant(Session::DropGrant* drop)
{
    if (m_drop_grants.empty())
    {
        return false;
    }
    *drop = m_drop_grants.front();
    m_drop_grants.pop_front();
    return true;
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
    // R1 for every restricted client but a confined one that takes this one file (G3).
    if (m_drag.State() == DragState::Dragging && m_drag.Offer().kind == FilesKind &&
        Restricted(surf->client) && !TakesDrop(surf))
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
    if (offer.kind == FilesKind && Restricted(surf->client))
    {
        // The path never goes to the app: `desktop` asks the portal, and the app asks the portal
        // for this drag number (G1, G2). The machine has left Dragging by now, so the content
        // passed in is checked, not the drag's.
        UI::FileListEntry one;
        const UI::FileListEntry* file = &one;
        if (!OneGrantableFile(content, &one) || !Grantable(surf->client) ||
            !Wire::PathHasType(one.path, surf->drop_types) || m_drop_grants.size() >= MaxDropGrants)
        {
            return;
        }
        Session::DropGrant grant = {};
        grant.process_low = static_cast<uint32_t>(surf->client->process);
        grant.process_high = static_cast<uint32_t>(surf->client->process >> 32);
        grant.drag = offer.drag;
        grant.volume_low = static_cast<uint32_t>(file->volume);
        grant.volume_high = static_cast<uint32_t>(file->volume >> 32);
        grant.node_low = static_cast<uint32_t>(file->node);
        grant.node_high = static_cast<uint32_t>(file->node >> 32);
        std::copy(file->path.begin(), file->path.end(), grant.path);
        if (!Session::ValidDropGrant(grant))
        {
            return;
        }
        m_drop_grants.push_back(grant);
        Wire::DragDrop granted = {offer.drag, offer.kind,         action, x, y,
                                  modifiers,  Wire::DragGrantDrop};
        Queue(surf->client, surf->number, granted);
        return;
    }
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

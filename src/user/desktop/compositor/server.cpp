#include "user/desktop/compositor/server.h"

#include "user/desktop/compositor/capture_policy.h"
#include "user/desktop/compositor/curtain.h"
#include "user/desktop/compositor/time_policy.h"
#include "user/desktop/session/lock.h"

#include "user/desktop/wire/encoder.h"
#include "user/desktop/wm/shortcuts.h"
#include "user/graphics/region.h"

#include <string.h>

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

using Wire::ErrorCode;
using Wire::Opcode;

// A protocol error may be queued past MaxQueuedOutput: it is the last message.
constexpr size_t ErrorSlack = Wire::HeaderSize + sizeof(Wire::Error);

bool ClipRectangle(const Graphics::Rectangle& rectangle, uint32_t width, uint32_t height,
                   Graphics::Rectangle* clipped)
{
    if (rectangle.width <= 0 || rectangle.height <= 0)
    {
        return false;
    }
    const int64_t left = std::max<int64_t>(rectangle.x, 0);
    const int64_t top = std::max<int64_t>(rectangle.y, 0);
    const int64_t right = std::min<int64_t>(int64_t{rectangle.x} + rectangle.width, width);
    const int64_t bottom = std::min<int64_t>(int64_t{rectangle.y} + rectangle.height, height);
    if (left >= right || top >= bottom)
    {
        return false;
    }
    *clipped =
        Graphics::Rectangle{static_cast<int32_t>(left), static_cast<int32_t>(top),
                            static_cast<int32_t>(right - left), static_cast<int32_t>(bottom - top)};
    return true;
}

int32_t ClampPosition(int64_t value)
{
    const int64_t limit = Graphics::Region::Limit;
    return static_cast<int32_t>(std::clamp<int64_t>(value, -limit, limit));
}

// The role a request needs, 0 for none: the shell's requests, and the reader's. An app's menus,
// notifications, flags and replies need none.
uint32_t RoleNeeded(Opcode opcode)
{
    switch (opcode)
    {
    case Opcode::SetLayer:
        return Session::RoleShell | Session::RoleLock;
    case Opcode::SetGuarded:
        return Session::RolePortal | Session::RoleSettings;
    case Opcode::ShellFocus:
    case Opcode::RegisterShortcut:
    case Opcode::ShellAttach:
    case Opcode::ShellAction:
    case Opcode::SetIconRect:
    case Opcode::SetLook:
    case Opcode::AppMenuChoose:
    case Opcode::SettingValue:
        return Session::RoleShell;
    case Opcode::SettingSet:
    case Opcode::ModesGet:
    case Opcode::ModeSet:
    case Opcode::ModeAnswer:
        return Session::RoleSettings;
    case Opcode::TasksAttach:
        return Session::RoleTasks;
    case Opcode::AccessAttach:
    case Opcode::AccessQuery:
    case Opcode::AccessAction:
    case Opcode::AccessHighlight:
        return Session::RoleAssistive;
    case Opcode::Capture:
        return Session::RoleCapture | Session::RoleTester;
    default:
        return 0;
    }
}

// "Its first window may take the focus" lasts this long after the grant, and a window the shell
// asked for or activated may take it this long after (M42 1.4).
constexpr int64_t FirstWindowFocusMs = 60000;
constexpr int64_t AskedFocusMs = 10000;

struct Limits
{
    uint32_t surfaces;
    uint32_t buffers;
    uint32_t mapped_bytes;
};

// The Shell role's limits are larger (1.3), the Lock role's smaller (M43 1.2); the other clients'
// are M39's.
Limits LimitsFor(bool shell, bool lock)
{
    if (shell)
    {
        return {Wire::MaxShellSurfaces, Wire::MaxShellBuffers, Wire::MaxShellMappedBytes};
    }
    if (lock)
    {
        return {Wire::MaxLockSurfaces, Wire::MaxLockBuffers, Wire::MaxLockMappedBytes};
    }
    return {Wire::MaxSurfacesPerClient, Wire::MaxBuffersPerClient, Wire::MaxMappedBytesPerClient};
}

Layer SceneLayerOf(uint32_t kind)
{
    switch (kind)
    {
    case Wire::LayerDesktop:
        return Layer::Desktop;
    case Wire::LayerDock:
        return Layer::Dock;
    case Wire::LayerBar:
        return Layer::Bar;
    case Wire::LayerPopover:
        return Layer::Overlay;
    case Wire::LayerNotice:
        return Layer::Notice;
    case Wire::LayerLock:
        return Layer::Lock;
    default:
        return Layer::Modal;
    }
}

LayerRules RulesOf(const Wire::SetLayer& layer)
{
    return LayerRules{layer.edges,
                      {layer.margin[0], layer.margin[1], layer.margin[2], layer.margin[3]},
                      {layer.inset[0], layer.inset[1], layer.inset[2], layer.inset[3]}};
}

void AddZones(Wm::Reserved* total, const Sides& sides)
{
    total->left =
        static_cast<int32_t>(std::min<int64_t>(int64_t{total->left} + sides.left, INT32_MAX));
    total->top =
        static_cast<int32_t>(std::min<int64_t>(int64_t{total->top} + sides.top, INT32_MAX));
    total->right =
        static_cast<int32_t>(std::min<int64_t>(int64_t{total->right} + sides.right, INT32_MAX));
    total->bottom =
        static_cast<int32_t>(std::min<int64_t>(int64_t{total->bottom} + sides.bottom, INT32_MAX));
}

} // namespace

// Closes a descriptor on every way out of a request, once.
class Server::DescriptorGuard
{
public:
    DescriptorGuard(Transport* transport, int descriptor)
        : m_transport(transport), m_descriptor(descriptor)
    {
    }
    DescriptorGuard(const DescriptorGuard&) = delete;
    DescriptorGuard& operator=(const DescriptorGuard&) = delete;
    ~DescriptorGuard()
    {
        if (m_descriptor >= 0)
        {
            m_transport->CloseDescriptor(m_descriptor);
        }
    }

    bool Held() const
    {
        return m_descriptor >= 0;
    }
    int Get() const
    {
        return m_descriptor;
    }

private:
    Transport* m_transport;
    int m_descriptor;
};

Server::Client::Client(ClientId client_id, Transport* transport)
    : id(client_id), decoder(Wire::Direction::Requests), slot(&Server::CloseThunk, transport)
{
}

void Server::CloseThunk(void* context, int descriptor)
{
    static_cast<Transport*>(context)->CloseDescriptor(descriptor);
}

Server::Fault Server::Failure(ErrorCode code, const char* text)
{
    Fault fault;
    fault.failed = true;
    fault.code = code;
    fault.text = text;
    return fault;
}

Server::Server(Transport* transport, Scene* scene) : m_transport(transport), m_scene(scene) {}

Server::~Server()
{
    Shutdown();
}

// Lookups

bool Server::IsPopup(const Surf* surf)
{
    return surf->role == Wire::RolePopup || surf->role == Wire::RoleTooltip;
}

// A window, or a layer that the policy gave the keyboard to.
bool Server::TakesKeys(const Surf* surf)
{
    return surf->role == Wire::RoleWindow || surf->role == Wire::RoleLayer;
}

Server::Client* Server::FindClient(ClientId id) const
{
    const auto found = m_clients.find(id);
    return found == m_clients.end() ? nullptr : found->second.get();
}

Server::Surf* Server::FindSurf(Client& client, uint32_t number) const
{
    for (const auto& surf : client.surfaces)
    {
        if (surf->number == number)
        {
            return surf.get();
        }
    }
    return nullptr;
}

Server::Surf* Server::FindById(SurfaceId id) const
{
    const auto found = m_surfaces.find(id);
    return found == m_surfaces.end() ? nullptr : found->second;
}

Server::Buffer* Server::FindBuffer(Client& client, uint32_t number) const
{
    for (const auto& buffer : client.buffers)
    {
        if (buffer->live && buffer->number == number)
        {
            return buffer.get();
        }
    }
    return nullptr;
}

// Clients

bool Server::Accept(ClientId client, int64_t process, int64_t now, bool service, uint32_t user,
                    uint32_t real_user, bool set_id, bool credentials, bool confined)
{
    AdvanceTo(now);
    if (client == 0 || FindClient(client) != nullptr)
    {
        return false;
    }
    const uint64_t peer = process > 0 ? static_cast<uint64_t>(process) : 0;
    // Only the shell, a reader and the lock's greeter may take the places kept for roles: settings
    // apps are as many as the registry has and are ordinary programs for this.
    const uint32_t granted = m_roles.Of(peer);
    const uint32_t usable = service ? granted : granted & ~Session::RolesNeedingService;
    const bool holds_role = peer != 0 && (usable & Session::RolesKeepingAPlace) != 0;
    const size_t room = holds_role ? Wire::MaxClients : Wire::MaxClients - m_kept_for_roles;
    size_t of_process = 0;
    for (const auto& entry : m_clients)
    {
        of_process += peer != 0 && entry.second->process == peer ? 1 : 0;
    }
    const bool process_full = peer != 0 && of_process >= m_per_process;
    // A set-id start's credentials say nothing about the program that now runs: a process granted
    // the lock that is one is not served (security I21).
    const bool unfit_for_lock =
        (granted & Session::RoleLock) != 0 &&
        Session::JudgeLockSurface({credentials, user, real_user, set_id, service}) ==
            Session::LockVerdict::Disconnect;
    if (m_shutdown || unfit_for_lock || m_clients.size() >= room || process_full)
    {
        Wire::Error body = {};
        body.code = static_cast<uint32_t>(ErrorCode::TooManyClients);
        Wire::CopyString(body.text, Wire::ErrorTextLength,
                         unfit_for_lock ? "not permitted"
                         : process_full ? "too many connections of this program"
                                        : "too many clients");
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::Encode(0, body, message, sizeof(message));
        if (size != 0)
        {
            m_transport->Send(client, message, size);
        }
        m_transport->Disconnect(client);
        ++m_gone;
        return false;
    }
    auto created = std::make_unique<Client>(client, m_transport);
    created->connected_at = m_now;
    created->last_answer = m_now;
    created->process = peer;
    created->service = service;
    created->user = user;
    created->real_user = real_user;
    created->set_id = set_id;
    created->credentials = credentials;
    created->confined = confined;
    m_clients[client] = std::move(created);
    return true;
}

void Server::SetClientLimits(uint32_t kept_for_roles, uint32_t per_process)
{
    m_kept_for_roles = kept_for_roles;
    m_per_process = per_process;
}

void Server::SetParentLookup(ParentLookup lookup)
{
    m_parent_lookup = lookup;
}

bool Server::StartedBy(uint64_t process, uint64_t ancestor) const
{
    constexpr int MaxDepth = 8;
    for (int depth = 0; depth < MaxDepth && m_parent_lookup != nullptr && process > 1; ++depth)
    {
        process = m_parent_lookup(process);
        if (process == 0)
        {
            return false;
        }
        if (process == ancestor)
        {
            return true;
        }
    }
    return false;
}

void Server::SetCurtain(Curtain* curtain)
{
    m_curtain = curtain;
    ApplyPhase();
}

void Server::SetSessionChannel(bool present)
{
    m_has_channel = present;
    m_phase = present ? Session::SessionPhase::Greeting : Session::SessionPhase::Active;
    m_curtain_look = Session::SessionLook::Wallpaper;
    ApplyPhase();
}

bool Server::SetSession(const Session::SetSession& session)
{
    if (!Session::ValidSetSession(session))
    {
        return false;
    }
    const bool other_session = session.session != m_session;
    m_phase = static_cast<Session::SessionPhase>(session.phase);
    m_curtain_look = static_cast<Session::SessionLook>(session.look);
    m_session = session.session;
    m_session_told = true;
    // An end asked for is over once the screen is closed or another session has begun.
    if (m_phase != Session::SessionPhase::Active || other_session)
    {
        m_ending = false;
    }
    ApplyPhase();
    if (other_session)
    {
        // A program being ended may have set it after EndClients cleared it.
        m_clipboard.Clear();
        DropClientsOfOtherSessions();
    }
    return true;
}

Session::SessionPhase Server::Phase() const
{
    return m_phase;
}

bool Server::Closed() const
{
    return m_phase != Session::SessionPhase::Active;
}

uint32_t Server::SessionNumber() const
{
    return m_session;
}

// The phase changes before anything else is looked at: the next event of the same batch finds the
// screen closed (I2), and `desktop` learns of it after (LockAsked).
bool Server::CloseForLock()
{
    if (m_phase != Session::SessionPhase::Active || !m_has_channel)
    {
        return false;
    }
    m_phase = Session::SessionPhase::Locked;
    m_curtain_look = Session::SessionLook::Wallpaper;
    m_lock_asked = true;
    ApplyPhase();
    return true;
}

bool Server::TakeLockAsked()
{
    const bool asked = m_lock_asked;
    m_lock_asked = false;
    return asked;
}

// The curtain, and the lock's surfaces, follow the phase at once; only a fade (not built yet) would
// follow later.
void Server::ApplyPhase()
{
    const bool closed = Closed();
    m_ring_wanted = false;
    HideRing();
    if (closed)
    {
        m_drag.Cancel(DragReason::Closed);
    }
    if (m_curtain != nullptr)
    {
        if (closed)
        {
            m_curtain->Show(m_curtain_look == Session::SessionLook::Dark
                                ? Curtain::Look::Dark
                                : Curtain::Look::Wallpaper);
        }
        else
        {
            m_curtain->Hide();
        }
    }
    for (const auto& entry : m_surfaces)
    {
        const Surf* surf = entry.second;
        if (!surf->mapped || surf->node == 0)
        {
            continue;
        }
        if (IsLockLayer(surf))
        {
            const bool shown = LayerShown(surf);
            m_scene->SetVisible(surf->node, shown);
            if (surf->scrim_node != 0)
            {
                m_scene->SetVisible(surf->scrim_node, shown);
            }
        }
        else if (IsPopup(surf) && PopupSceneLayer(surf) == Layer::Lock)
        {
            m_scene->SetVisible(surf->node, closed);
        }
    }
}

// Whatever outlived the session that ended must not show in the next (I18): a client whose process
// was granted under another session number is disconnected.
void Server::DropClientsOfOtherSessions()
{
    std::vector<ClientId> ids;
    for (const auto& entry : m_clients)
    {
        const uint64_t process = entry.second->process;
        if (process != 0 && m_roles.AppOf(process) != nullptr &&
            m_roles.SessionOf(process) != m_session)
        {
            ids.push_back(entry.first);
        }
    }
    for (const ClientId id : ids)
    {
        if (Client* client = FindClient(id); client != nullptr)
        {
            Terminate(client, true, ErrorCode::NotPermitted, "the session ended");
        }
    }
}

bool Server::GrantRole(const Session::Grant& grant, int64_t now)
{
    const bool granted = m_roles.Grant(grant);
    if (granted)
    {
        const uint64_t asker = Session::ProcessOf(grant.asker_low, grant.asker_high);
        const Surf* typing = FindById(m_focused);
        const bool from_focused = asker != 0 && typing != nullptr &&
                                  static_cast<uint64_t>(typing->client->process) == asker;
        m_grant_times.push_back({Session::ProcessOf(grant.process_low, grant.process_high),
                                 now >= 0 ? now : m_now, from_focused ? asker : 0});
        EndStaleLayers();
    }
    if (granted && (grant.roles & (Session::RoleShell | Session::RoleAssistive)) != 0)
    {
        const int64_t at = now >= 0 ? now : m_now;
        m_role_watch.push_back(
            {Session::ProcessOf(grant.process_low, grant.process_high), at + RoleGreetingMs});
    }
    return granted;
}

uint32_t Server::RolesOfProcess(uint64_t process) const
{
    return m_roles.Of(process);
}

void Server::Deliver(const Session::Deliver& deliver, int64_t now)
{
    const uint64_t asker = Session::ProcessOf(deliver.asker_low, deliver.asker_high);
    const Surf* typing = FindById(m_focused);
    const bool from_focused =
        asker != 0 && typing != nullptr && static_cast<uint64_t>(typing->client->process) == asker;
    if (m_pending_documents.size() >= MaxPendingDocuments)
    {
        m_pending_documents.erase(m_pending_documents.begin());
    }
    m_pending_documents.push_back({deliver, from_focused ? asker : 0, now >= 0 ? now : m_now});
    FlushDocuments();
}

void Server::FlushDocuments()
{
    for (auto entry = m_pending_documents.begin(); entry != m_pending_documents.end();)
    {
        if (m_now - entry->at > FirstWindowFocusMs)
        {
            entry = m_pending_documents.erase(entry);
            continue;
        }
        const uint64_t process =
            Session::ProcessOf(entry->deliver.process_low, entry->deliver.process_high);
        Client* app = nullptr;
        for (const auto& [id, client] : m_clients)
        {
            if (static_cast<uint64_t>(client->process) == process &&
                (client->app_flags & Wire::AppTakesDocuments) != 0)
            {
                app = client.get();
                break;
            }
        }
        if (app == nullptr)
        {
            ++entry;
            continue;
        }
        Wire::OpenDocument body = {};
        body.grant = entry->deliver.grant;
        static_assert(sizeof(body.text) == sizeof(entry->deliver.text));
        memcpy(body.text, entry->deliver.text, sizeof(body.text));
        m_grant_times.push_back({process, m_now, entry->focused_asker, true,
                                 (entry->deliver.flags & Session::GrantByUser) != 0});
        entry = m_pending_documents.erase(entry);
        // Also to an app that has stopped answering: its launcher was told it has it.
        Queue(app, 0, body);
    }
}

void Server::RevokeRole(uint64_t process)
{
    std::erase_if(m_pending_documents,
                  [process](const PendingDocument& entry)
                  {
                      return Session::ProcessOf(entry.deliver.process_low,
                                                entry.deliver.process_high) == process;
                  });
    m_roles.Revoke(process);
    if (const Client* injecting = FindClient(m_injecting);
        injecting != nullptr && static_cast<uint64_t>(injecting->process) == process)
    {
        EndInjection();
    }
    m_grant_times.erase(std::remove_if(m_grant_times.begin(), m_grant_times.end(),
                                       [process](const GrantTime& entry)
                                       { return entry.process == process; }),
                        m_grant_times.end());
    EndStaleLayers();
    m_role_watch.erase(std::remove_if(m_role_watch.begin(), m_role_watch.end(),
                                      [process](const RoleWatch& watch)
                                      { return watch.process == process; }),
                       m_role_watch.end());
}

void Server::TakeUngreetedRoleHolders(std::vector<uint64_t>* processes)
{
    processes->swap(m_ungreeted);
    m_ungreeted.clear();
}

void Server::TakeStuckRoleHolders(std::vector<uint64_t>* processes)
{
    processes->swap(m_stuck);
    m_stuck.clear();
}

void Server::ReportShellStuck()
{
    const uint32_t role = Closed() ? Session::RoleLock : Session::RoleShell;
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        if (client->greeted && !client->stuck_reported && HoldsRole(client, role) &&
            std::find(m_stuck.begin(), m_stuck.end(), static_cast<uint64_t>(client->process)) ==
                m_stuck.end())
        {
            client->stuck_reported = true;
            m_stuck.push_back(static_cast<uint64_t>(client->process));
        }
    }
}

uint32_t Server::RolesOf(ClientId client) const
{
    const Client* found = FindClient(client);
    return found == nullptr ? 0 : HeldRoles(found);
}

void Server::EndClients()
{
    m_ending = true;
    m_clipboard.Clear();
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        // The greeter is no part of the session being ended, and the shell outlives the apps.
        if (client->greeted && !client->doomed && !HoldsRole(client, Session::RoleLock) &&
            !HoldsRole(client, Session::RoleShell))
        {
            AskToQuit(client);
        }
    }
}

void Server::AskToQuit(Client* client)
{
    client->quit_asks = std::min(client->quit_asks + 1, MaxQuitAsks);
    client->quit_asked_at = m_now;
    QueueBare(client, Opcode::QuitRequested, 0);
}

Server::Fault Server::OnDocumentDropped(Client* client)
{
    if ((client->app_flags & Wire::AppTakesDocuments) == 0)
    {
        return Failure(ErrorCode::BadMessage, "takes no documents");
    }
    const auto entry =
        std::find_if(m_grant_times.begin(), m_grant_times.end(), [client](const GrantTime& one)
                     { return one.delivery && one.process == client->process; });
    if (entry != m_grant_times.end())
    {
        m_grant_times.erase(entry);
    }
    return Fault();
}

Server::Fault Server::OnQuitRefuse(Client* client)
{
    if (client->quit_asks == 0)
    {
        return Failure(ErrorCode::BadMessage, "not asked to quit");
    }
    --client->quit_asks;
    // Late is not a fault: a slow app that lost its connection would lose what it kept running for.
    if (m_now - client->quit_asked_at > QuitRefuseMs || m_phase != Session::SessionPhase::Active)
    {
        return Fault();
    }
    if (!m_ending)
    {
        ShowRefuser(client);
    }
    else if (client->process != 0)
    {
        m_refusals.push_back(client->process);
    }
    return Fault();
}

void Server::TakeQuitRefusals(std::vector<uint64_t>* processes)
{
    processes->clear();
    processes->swap(m_refusals);
}

void Server::EndCancelled(uint64_t process)
{
    m_ending = false;
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        if (client->process == process && process != 0 && !client->doomed && HasAppSurface(client))
        {
            ShowRefuser(client);
            break;
        }
    }
}

void Server::ShowRefuser(Client* client)
{
    for (const auto& surf : client->surfaces)
    {
        if (surf->role == Wire::RoleWindow && surf->mapped && m_observer != nullptr)
        {
            client->asked_at = m_now;
            Wire::ShellAction activate = {};
            activate.action = Wire::ActionActivate;
            activate.window = surf->id;
            m_observer->ShellActed(activate);
            return;
        }
    }
}

void Server::ClientGone(ClientId client)
{
    Client* found = FindClient(client);
    if (found == nullptr)
    {
        return;
    }
    Teardown(found);
    m_clients.erase(client);
    ++m_gone;
}

void Server::Teardown(Client* client)
{
    client->tearing = true;
    ReleaseHold(client);
    m_drag.ClientGone(client->id);
    if (client->id == m_injecting)
    {
        EndInjection();
    }
    m_settings.DropClient(client->id);
    m_modes.DropClient(client->id);
    if (client->id == m_reader)
    {
        DropReader();
    }
    {
        std::vector<AccessRelay::Pending> gone;
        m_access.DropApp(client->id, &gone);
        for (const AccessRelay::Pending& pending : gone)
        {
            ReplyToReader(pending.reply, pending.reader_serial, Wire::AccessGone);
        }
    }
    if (!client->superseded && m_roles.Holds(client->process, Session::RoleShell))
    {
        // A shell that is started again is asked again by the Settings clients (1.6).
        m_settings.Clear();
    }
    if (client->shell_attached)
    {
        client->shell_attached = false;
        DropIconRects();
    }
    // The shell's end leaves its zones for a while, so that windows stay where they are while it
    // is started again (I9).
    if (!m_shutdown)
    {
        KeepZones(ZonesOf(client));
    }
    while (!client->surfaces.empty())
    {
        DestroySurf(client->surfaces.back().get());
    }
    while (!client->buffers.empty())
    {
        FreeBuffer(client, client->buffers.back().get());
    }
    client->slot.Discard();
}

void Server::Terminate(Client* client, bool send_error, ErrorCode code, const char* text)
{
    const ClientId id = client->id;
    if (send_error && !client->doomed)
    {
        Wire::Error body = {};
        body.code = static_cast<uint32_t>(code);
        Wire::CopyString(body.text, Wire::ErrorTextLength, text);
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::Encode(0, body, message, sizeof(message));
        if (size != 0 && client->out.size() + size <= Wire::MaxQueuedOutput + ErrorSlack)
        {
            client->out.insert(client->out.end(), message, message + size);
            client->tail_start = -1;
        }
        TryFlush(client);
    }
    // Gone from the table before Disconnect, which may call ClientGone for it.
    Teardown(client);
    m_clients.erase(id);
    ++m_gone;
    m_transport->Disconnect(id);
}

void Server::ReapDoomed()
{
    std::vector<ClientId> doomed;
    for (const auto& entry : m_clients)
    {
        if (entry.second->doomed)
        {
            doomed.push_back(entry.first);
        }
    }
    for (const ClientId id : doomed)
    {
        Client* client = FindClient(id);
        if (client != nullptr)
        {
            Terminate(client, false, ErrorCode::LimitExceeded, "");
        }
    }
}

void Server::Shutdown()
{
    if (m_shutdown)
    {
        return;
    }
    m_shutdown = true;
    HideRing();
    std::vector<ClientId> ids;
    ids.reserve(m_clients.size());
    for (const auto& entry : m_clients)
    {
        ids.push_back(entry.first);
    }
    for (const ClientId id : ids)
    {
        Client* client = FindClient(id);
        if (client == nullptr)
        {
            continue;
        }
        for (const auto& surf : client->surfaces)
        {
            // Under `desktop` a shutdown may be a restart, which the apps outlive: it asks them to
            // quit itself when it means that.
            if (surf->role == Wire::RoleWindow && !m_has_channel)
            {
                QueueBare(client, Opcode::Close, surf->number);
            }
            else if (IsPopup(surf.get()) && surf->placed)
            {
                EndPopup(surf.get());
            }
        }
        if (!client->doomed)
        {
            TryFlush(client);
        }
        Teardown(client);
        m_clients.erase(id);
        ++m_gone;
        m_transport->Disconnect(id);
    }
}

// Output

bool Server::TryFlush(Client* client)
{
    if (client->out.empty())
    {
        return true;
    }
    const int64_t sent = m_transport->Send(client->id, client->out.data(), client->out.size());
    if (sent < 0)
    {
        client->doomed = true;
        return false;
    }
    const auto took = std::min(sent, static_cast<int64_t>(client->out.size()));
    client->out.erase(client->out.begin(), client->out.begin() + static_cast<std::ptrdiff_t>(took));
    if (client->tail_start >= 0)
    {
        client->tail_start = client->tail_start < took ? -1 : client->tail_start - took;
    }
    return true;
}

bool Server::Append(Client* client, Opcode opcode, uint32_t object, const uint8_t* data,
                    size_t size)
{
    if (client->doomed)
    {
        return false;
    }
#if FEATHEROS_TEST_BUILD
    // I2: every event follows the Time of the moment it was queued.
    if (client->heard < m_ui)
    {
        SendTime(client);
        if (client->doomed)
        {
            return false;
        }
    }
#endif
    if (client->out.size() + size > Wire::MaxQueuedOutput)
    {
        client->doomed = true;
        return false;
    }
    client->tail_start = static_cast<int64_t>(client->out.size());
    client->tail_opcode = opcode;
    client->tail_object = object;
    client->out.insert(client->out.end(), data, data + size);
    ++client->sent;
    return true;
}

void Server::QueueBare(Client* client, Opcode opcode, uint32_t object)
{
    uint8_t message[Wire::HeaderSize];
    const size_t size = Wire::EncodeBare(opcode, object, message, sizeof(message));
    if (size != 0)
    {
        Append(client, opcode, object, message, size);
    }
}

void Server::FlushMotion(Surf* surf)
{
    if (!surf->motion_pending)
    {
        return;
    }
    surf->motion_pending = false;
    Client* client = surf->client;
    if (client->unresponsive || client->doomed)
    {
        return;
    }
    Wire::PointerMotion body = {};
    body.x = surf->motion_x;
    body.y = surf->motion_y;
    body.time = surf->motion_time;
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(surf->number, body, message, sizeof(message));
    if (size == 0)
    {
        return;
    }
    // A motion queued before ui moved on is not rewritten: the new one must follow a Time (I2).
    bool stale = false;
#if FEATHEROS_TEST_BUILD
    stale = client->heard < m_ui;
#endif
    if (!stale && client->tail_start >= 0 && client->tail_opcode == Opcode::PointerMotion &&
        client->tail_object == surf->number &&
        client->out.size() - static_cast<size_t>(client->tail_start) == size)
    {
        std::copy(message, message + size, client->out.begin() + client->tail_start);
        return;
    }
    Append(client, Opcode::PointerMotion, surf->number, message, size);
}

void Server::Flush()
{
    ReapDoomed();
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        for (const auto& surf : client->surfaces)
        {
            FlushMotion(surf.get());
            FlushDragMotion(surf.get());
        }
        // A chunk is sent only into room, so a client that reads slowly is not doomed by a big
        // text; what goes out at once makes room for the next round of this loop.
        bool progressed = false;
        do
        {
            const size_t queued_before = client->out.size();
            progressed = PumpClipboard(client);
            progressed = PumpDrag(client) || progressed;
            TryFlush(client);
            progressed = progressed || client->out.size() < queued_before;
        } while (progressed && (client->clipboard_send.active || client->drag_send.active) &&
                 client->out.empty() && !client->doomed);
        FlushConfigure(client);
        FlushClose(client);
    }
    ReapDoomed();
}

// A Configure is appended only to an empty queue, so a client that does not read holds back at
// most the one in the queue and one waiting here per surface, and nothing already queued is ever
// touched: its first message may be half sent.
void Server::FlushConfigure(Client* client)
{
    for (const auto& surf : client->surfaces)
    {
        if (client->doomed || !client->out.empty())
        {
            return;
        }
        if (!surf->configure_wanted || !HasConfigure(surf.get()))
        {
            continue;
        }
        surf->configure_wanted = false;
        SendConfigure(surf.get(), surf->configure_width, surf->configure_height,
                      surf->configure_state);
        TryFlush(client);
    }
}

bool Server::ConfigureWaiting() const
{
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (client->doomed || !client->out.empty())
        {
            continue;
        }
        for (const auto& surf : client->surfaces)
        {
            if (surf->configure_wanted && HasConfigure(surf.get()))
            {
                return true;
            }
        }
    }
    return false;
}

uint32_t Server::Configure(SurfaceId surface, uint32_t width, uint32_t height, uint32_t state)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || surf->role != Wire::RoleWindow || surf->client->doomed)
    {
        return 0;
    }
    surf->configure_wanted = true;
    surf->configure_width = width;
    surf->configure_height = height;
    surf->configure_state = state;
    return surf->configure_serial + 1;
}

void Server::FlushClose(Client* client)
{
    if (client->doomed || client->unresponsive || !client->out.empty())
    {
        return;
    }
    bool queued = false;
    for (const auto& surf : client->surfaces)
    {
        if (surf->close_wanted && surf->mapped && surf->role == Wire::RoleWindow)
        {
            QueueBare(client, Opcode::Close, surf->number);
            queued = true;
        }
        surf->close_wanted = false;
    }
    if (queued)
    {
        TryFlush(client);
    }
}

void Server::SendGreeting(Client* client)
{
    Wire::Welcome welcome = {};
    welcome.version = Wire::Version;
    const Limits limits =
        LimitsFor(HoldsRole(client, Session::RoleShell), HoldsRole(client, Session::RoleLock));
    welcome.max_surfaces = limits.surfaces;
    welcome.max_buffers = limits.buffers;
    welcome.max_buffer_side = Wire::MaxBufferSide;
    welcome.max_buffer_pixels = Wire::MaxBufferPixels;
    welcome.max_mapped_bytes = limits.mapped_bytes;
    welcome.max_damage = Wire::MaxPendingDamage;
    Queue(client, 0, welcome);
    Wire::Output output = {};
    output.width = static_cast<uint32_t>(m_output_width);
    output.height = static_cast<uint32_t>(m_output_height);
    output.scale = m_scale;
    Queue(client, 0, output);
    Wire::Theme theme = {};
    theme.theme = m_theme;
    theme.accent = m_accent;
    theme.flags = m_theme_flags;
    Queue(client, 0, theme);
    SendAccessState(client);
}

void Server::SetScale(uint32_t scale)
{
    m_scale = scale;
}

void Server::SetOutput(int32_t width, int32_t height)
{
    const bool changed = std::max<int32_t>(width, 0) != m_output_width ||
                         std::max<int32_t>(height, 0) != m_output_height;
    m_output_width = std::max<int32_t>(width, 0);
    m_output_height = std::max<int32_t>(height, 0);
    if (changed)
    {
        EndPopups(0);
        FollowLayers();
    }
    Wire::Output output = {};
    output.width = static_cast<uint32_t>(m_output_width);
    output.height = static_cast<uint32_t>(m_output_height);
    output.scale = m_scale;
    for (const auto& entry : m_clients)
    {
        if (entry.second->greeted)
        {
            Queue(entry.second.get(), 0, output);
        }
    }
}

void Server::SetTheme(uint32_t theme, uint32_t accent, uint32_t flags)
{
    m_theme = theme;
    m_accent = accent;
    m_theme_flags = flags;
    Wire::Theme body = {};
    body.theme = theme;
    body.accent = accent;
    body.flags = flags;
    for (const auto& entry : m_clients)
    {
        if (entry.second->greeted)
        {
            Queue(entry.second.get(), 0, body);
        }
    }
}

// Time

void Server::AdvanceTo(int64_t now)
{
    m_now = std::max(m_now, now);
}

bool Server::HoldsWatchedRole(const Client* client) const
{
    return (HeldRoles(client) & (Session::RoleShell | Session::RoleAssistive)) != 0;
}

// Whether a ping of a client that holds the Shell or the Assistive role is out and Stuck is not
// reported yet: the loop is asked to wake every LoopWatchStep meanwhile.
bool Server::WatchedPingOutstanding() const
{
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (client->greeted && client->ping_outstanding && !client->stuck_reported &&
            HoldsWatchedRole(client))
        {
            return true;
        }
    }
    return false;
}

void Server::Tick(int64_t now)
{
    const int64_t watched = m_watch_due;
    AdvanceTo(now);
    m_clipboard.Expire(m_now);
    m_drag.Tick(m_now);
    m_settings.Expire(m_now);
    SendModeResult(m_modes.Expire(m_now));
    ExpireAccess();
    UpdateGuards();
    UpdateRing();
    const bool late = watched >= 0 && m_now - watched > LoopLateAfter;
    if (m_grace_active && m_now >= m_grace_until)
    {
        m_grace_active = false;
    }
    for (size_t index = 0; index < m_role_watch.size();)
    {
        if (m_now < m_role_watch[index].due)
        {
            ++index;
            continue;
        }
        const uint64_t process = m_role_watch[index].process;
        bool greeted = false;
        for (const auto& entry : m_clients)
        {
            greeted = greeted || (entry.second->process == process && entry.second->greeted);
        }
        if (!greeted)
        {
            m_ungreeted.push_back(process);
        }
        m_role_watch.erase(m_role_watch.begin() + static_cast<std::ptrdiff_t>(index));
    }
    std::vector<ClientId> silent;
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        if (!client->greeted)
        {
            if (m_now - client->connected_at >= UnresponsiveAfter)
            {
                silent.push_back(entry.first);
            }
            continue;
        }
        const bool watched_role = HoldsWatchedRole(client);
        if (client->ping_outstanding)
        {
            if (late && watched_role)
            {
                client->ping_sent = m_now;
            }
            if (m_now - client->ping_sent >= UnresponsiveAfter && !client->unresponsive)
            {
                client->unresponsive = true;
                EndPopupsOf(client);
                if (watched_role)
                {
                    EndLayers(LayerEnd::Unresponsive);
                    ++client->ping_serial;
                    ++client->pings_unanswered;
                    Wire::Ping ping = {};
                    ping.serial = client->ping_serial;
                    Queue(client, 0, ping);
                }
            }
            if (watched_role && client->unresponsive && !client->stuck_reported &&
                client->pings_unanswered >= 2 && m_now - client->ping_sent >= StuckAfter)
            {
                client->stuck_reported = true;
                m_stuck.push_back(static_cast<uint64_t>(client->process));
            }
            continue;
        }
        // A window, a role or the app flags (M42 1.3): an app without a window can hang too.
        bool has_window = watched_role || client->app_flags != 0;
        for (const auto& surf : client->surfaces)
        {
            has_window = has_window || surf->mapped;
        }
        if (has_window && m_now - client->last_answer >= PingInterval)
        {
            ++client->ping_serial;
            client->pings_unanswered = 1;
            client->ping_outstanding = true;
            client->ping_sent = m_now;
            Wire::Ping ping = {};
            ping.serial = client->ping_serial;
            Queue(client, 0, ping);
        }
    }
    m_watch_due = WatchedPingOutstanding() ? m_now + LoopWatchStep : -1;
    for (const ClientId id : silent)
    {
        Terminate(FindClient(id), true, ErrorCode::BadMessage, "no hello");
    }
    ReapDoomed();
}

int64_t Server::NextDeadline() const
{
    int64_t next = m_grace_active ? m_grace_until : -1;
    if (const int64_t due = m_clipboard.Deadline(); due >= 0 && (next < 0 || due < next))
    {
        next = due;
    }
    if (const int64_t due = m_drag.Deadline(); due >= 0 && (next < 0 || due < next))
    {
        next = due;
    }
    if (const int64_t due = m_settings.Deadline(); due >= 0 && (next < 0 || due < next))
    {
        next = due;
    }
    if (const int64_t due = m_modes.Deadline(); due >= 0 && (next < 0 || due < next))
    {
        next = due;
    }
    if (const int64_t due = m_access.Deadline(); due >= 0 && (next < 0 || due < next))
    {
        next = due;
    }
    if (m_watch_due >= 0 && WatchedPingOutstanding())
    {
        next = next < 0 || m_watch_due < next ? m_watch_due : next;
    }
    for (const RoleWatch& watch : m_role_watch)
    {
        if (next < 0 || watch.due < next)
        {
            next = watch.due;
        }
    }
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (!client->greeted)
        {
            const int64_t deadline = client->connected_at + UnresponsiveAfter;
            if (next < 0 || deadline < next)
            {
                next = deadline;
            }
            continue;
        }
        bool has_window = HoldsWatchedRole(client) || client->app_flags != 0;
        for (const auto& surf : client->surfaces)
        {
            has_window = has_window || surf->mapped;
        }
        if (!has_window)
        {
            continue;
        }
        int64_t due = -1;
        if (client->ping_outstanding)
        {
            if (!client->unresponsive)
            {
                due = client->ping_sent + UnresponsiveAfter;
            }
            else if (HoldsWatchedRole(client) && !client->stuck_reported)
            {
                due = client->ping_sent + StuckAfter;
            }
        }
        else
        {
            due = client->last_answer + PingInterval;
        }
        if (due >= 0 && (next < 0 || due < next))
        {
            next = due;
        }
    }
    return next;
}

// Frames

// A frame is owed to a mapped surface that asked for one and is not covered. Whether it is covered
// is one pass over the scene for all of them, and none when nothing is owed: a client's windows
// and requests cannot make the loop's cost grow with their number.
bool Server::AnyFrameOwed() const
{
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (surf->frame_wanted && surf->mapped)
            {
                return true;
            }
        }
    }
    return false;
}

bool Server::FrameOwedTo(const Surf* surf, const std::vector<NodeId>& visible) const
{
    if (!surf->frame_wanted || !surf->mapped)
    {
        return false;
    }
    if (std::binary_search(visible.begin(), visible.end(), surf->node))
    {
        return true;
    }
    // A covered window whose thumbnail is shown counts as drawn, at an interval of its own. Held
    // time has no real-time throttle: the frame is owed at the next tick of the grid, or an
    // Advance could end with it still owed.
    return std::binary_search(m_thumbnailed.begin(), m_thumbnailed.end(), surf->id) &&
           (m_pacer.Held() || m_now - surf->frame_sent_at >= ThumbnailFrameInterval);
}

bool Server::NeedsFrame() const
{
    if (!AnyFrameOwed())
    {
        return false;
    }
    const std::vector<NodeId> visible = m_scene->VisibleNodes();
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (FrameOwedTo(surf.get(), visible))
            {
                return true;
            }
        }
    }
    return false;
}

void Server::Presented(uint32_t time_ms)
{
    if (AnyFrameOwed())
    {
        const std::vector<NodeId> visible = m_scene->VisibleNodes();
        for (const auto& entry : m_clients)
        {
            Client* client = entry.second.get();
            for (const auto& surf : client->surfaces)
            {
                if (FrameOwedTo(surf.get(), visible))
                {
                    surf->frame_wanted = false;
                    surf->frame_sent_at = m_now;
                    Wire::Frame frame = {};
                    frame.time = time_ms;
                    FlushMotion(surf.get());
                    Queue(client, surf->number, frame);
                }
            }
        }
    }
    ReapDoomed();
}

void Server::SetThumbnailed(const std::vector<SurfaceId>& surfaces)
{
    m_thumbnailed = surfaces;
    std::sort(m_thumbnailed.begin(), m_thumbnailed.end());
    m_thumbnailed.erase(std::unique(m_thumbnailed.begin(), m_thumbnailed.end()),
                        m_thumbnailed.end());
}

int64_t Server::FrameWake() const
{
    if (m_thumbnailed.empty() || !AnyFrameOwed() || m_pacer.Held())
    {
        return -1;
    }
    const std::vector<NodeId> visible = m_scene->VisibleNodes();
    int64_t next = -1;
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (!surf->frame_wanted || !surf->mapped ||
                std::binary_search(visible.begin(), visible.end(), surf->node) ||
                !std::binary_search(m_thumbnailed.begin(), m_thumbnailed.end(), surf->id))
            {
                continue;
            }
            const int64_t due = surf->frame_sent_at + ThumbnailFrameInterval;
            if (due > m_now && (next < 0 || due < next))
            {
                next = due;
            }
        }
    }
    return next;
}

// Requests

void Server::Receive(ClientId client_id, const uint8_t* bytes, size_t length,
                     const int* descriptors, size_t descriptor_count, bool truncated, int64_t now)
{
    AdvanceTo(now);
    Client* client = FindClient(client_id);
    if (client == nullptr || client->doomed)
    {
        for (size_t index = 0; index < descriptor_count; ++index)
        {
            if (descriptors[index] >= 0)
            {
                m_transport->CloseDescriptor(descriptors[index]);
            }
        }
        return;
    }
    // D5: a descriptor belongs to the message at the read's first byte, so it may not arrive while
    // a partial message is pending.
    bool refused = truncated;
    for (size_t index = 0; index < descriptor_count; ++index)
    {
        if (!client->slot.Arrived(descriptors[index], client->decoder.Empty()))
        {
            refused = true;
        }
    }
    if (refused)
    {
        Terminate(client, true, ErrorCode::BadDescriptor,
                  truncated ? "descriptors cut off" : "unexpected descriptor");
        return;
    }

    size_t offset = 0;
    while (offset < length)
    {
        const size_t taken = client->decoder.Feed(bytes + offset, length - offset);
        offset += taken;
        for (;;)
        {
            Wire::Message message;
            const Wire::DecodeStatus status = client->decoder.Next(&message);
            if (status == Wire::DecodeStatus::Need)
            {
                break;
            }
            if (status == Wire::DecodeStatus::Bad)
            {
                Terminate(client, true, ErrorCode::BadMessage, "bad message");
                return;
            }
            const Fault fault = Handle(client, message);
            if (fault.failed)
            {
                Terminate(client, true, fault.code, fault.text);
                return;
            }
            if (client->doomed)
            {
                ReapDoomed();
                return;
            }
        }
        if (taken == 0)
        {
            Terminate(client, true, ErrorCode::BadMessage, "bad message");
            return;
        }
    }
    ReapDoomed();
}

Server::Fault Server::Handle(Client* client, const Wire::Message& message)
{
    if (!client->greeted && message.opcode != Opcode::Hello)
    {
        return Failure(ErrorCode::BadMessage, "hello first");
    }
    if (message.opcode != Opcode::CreateBuffer && client->slot.Holds())
    {
        return Failure(ErrorCode::BadDescriptor, "descriptor with a message that takes none");
    }
    if ((message.opcode == Opcode::Wait || message.opcode == Opcode::Advance) &&
        !TimeRequestPermitted(message.opcode, HeldRoles(client)))
    {
        return Failure(ErrorCode::NotPermitted, "not permitted");
    }
    if ((message.opcode == Opcode::InjectKey || message.opcode == Opcode::InjectPointer) &&
        !InjectPermitted(message.opcode, HeldRoles(client)))
    {
        return Failure(ErrorCode::NotPermitted, "not permitted");
    }
    if (client->timed)
    {
        m_busy_requests += TimedQuiet(client) ? 0 : 1;
        if (message.opcode != Opcode::Wait && message.opcode != Opcode::Pong)
        {
            ++m_timed_requests;
        }
    }
    if (message.opcode != Opcode::Wait && message.opcode != Opcode::Pong)
    {
        client->quiet = false;
    }
    if (const uint32_t needed = RoleNeeded(message.opcode); needed != 0)
    {
        // Asked of the table at every request, by the process the kernel named at accept (I1).
        if ((HeldRoles(client) & needed) == 0 ||
            (needed == Session::RoleShell && client->superseded))
        {
            return Failure(ErrorCode::NotPermitted, "needs a role");
        }
    }
    if (message.opcode == Opcode::Capture &&
        !CapturePermitted(HeldRoles(client), m_roles.ByUser(client->process)))
    {
        return Failure(ErrorCode::NotPermitted, "not permitted");
    }
    const Wire::Body& body = message.body;
    switch (message.opcode)
    {
    case Opcode::Hello:
        return OnHello(client, body.hello);
    case Opcode::CreateSurface:
        return OnCreateSurface(client, message.object, body.create_surface);
    case Opcode::CreateBuffer:
        return OnCreateBuffer(client, message.object, body.create_buffer);
    case Opcode::DestroyBuffer:
        return OnDestroyBuffer(client, message.object);
    case Opcode::Pong:
        return OnPong(client, body.pong.serial);
#if FEATHEROS_TEST_BUILD
    case Opcode::Wait:
        return OnWait(client, body.wait);
    case Opcode::Advance:
        return OnAdvance(client, body.advance);
    case Opcode::InjectKey:
        return OnInjectKey(client, body.inject_key);
    case Opcode::InjectPointer:
        return OnInjectPointer(client, body.inject_pointer);
#endif
    case Opcode::ShellAttach:
        return OnShellAttach(client, body.shell_attach);
    case Opcode::TasksAttach:
        return OnTasksAttach(client);
    case Opcode::ShellAction:
        return OnShellAction(client, body.shell_action);
    case Opcode::QuitRefuse:
        return OnQuitRefuse(client);
    case Opcode::DocumentDropped:
        return OnDocumentDropped(client);
    case Opcode::SetIconRect:
        return OnSetIconRect(client, body.set_icon_rect);
    case Opcode::SetAppFlags:
        if (!Wire::ValidSetAppFlags(body.set_app_flags))
        {
            return Failure(ErrorCode::BadMessage, "bad app flags");
        }
        client->app_flags = body.set_app_flags.flags;
        FlushDocuments();
        return Fault();
    case Opcode::MenuBegin:
        return OnMenuBegin(client, body.menu_begin);
    case Opcode::MenuItem:
        return OnMenuItem(client, body.menu_item);
    case Opcode::MenuEnd:
        return OnMenuEnd(client, body.menu_end);
    case Opcode::MenuState:
        return OnMenuState(client, body.menu_state);
    case Opcode::AppMenuChoose:
        return OnAppMenuChoose(client, body.app_menu_choose);
    case Opcode::ClipboardSet:
        return OnClipboardSet(client, body.clipboard_set);
    case Opcode::ClipboardGet:
        return OnClipboardGet(client, body.clipboard_get);
    case Opcode::DragStart:
        return OnDragStart(client, body.drag_start);
    case Opcode::DragCancel:
        m_drag.CancelBySource(client->id, body.drag_cancel.id);
        return Fault();
    case Opcode::Notify:
        return OnNotify(client, body.notify);
    case Opcode::SettingSet:
        return OnSettingSet(client, body.setting_set);
    case Opcode::ModesGet:
        return OnModesGet(client);
    case Opcode::RaiseWindow:
        return OnRaiseWindow(client, body.raise_window);
    case Opcode::ModeSet:
        return OnModeSet(client, body.mode_set);
    case Opcode::ModeAnswer:
        return OnModeAnswer(client, body.mode_answer);
    case Opcode::SettingValue:
        return OnSettingValue(body.setting_value);
    case Opcode::RegisterShortcut:
        return OnRegisterShortcut(client, body.register_shortcut);
    case Opcode::SetLook:
        return OnSetLook(client, body.set_look);
    case Opcode::AccessAttach:
        return OnAccessAttach(client, body.access_attach);
    case Opcode::AccessQuery:
        return OnAccessQuery(client, body.access_query);
    case Opcode::AccessAction:
        return OnAccessAction(client, body.access_action);
    case Opcode::AccessHighlight:
        return OnAccessHighlight(client, body.access_highlight);
    case Opcode::AccessEvent:
        return OnAccessEvent(client, message.object, body.access_event);
    case Opcode::AccessAnnounce:
        return OnAccessAnnounce(client, body.access_announce);
    case Opcode::AccessNode:
        return OnAccessNode(client, message.object, body.access_node);
    case Opcode::AccessChildren:
        return OnAccessChildren(client, message.object, body.access_children);
    case Opcode::AccessString:
        return OnAccessString(client, message.object, body.access_string);
    case Opcode::AccessRange:
        return OnAccessRange(client, message.object, body.access_range);
    case Opcode::AccessDone:
        return OnAccessDone(client, message.object, body.access_done);
    case Opcode::Capture:
        return OnCapture(client, body.capture);
    default:
        break;
    }

    Surf* surf = FindSurf(*client, message.object);
    if (surf == nullptr)
    {
        return Failure(ErrorCode::BadObject, "no such surface");
    }
    // What the client sent before it read PopupDone is not an error and changes nothing.
    if (surf->ended && message.opcode != Opcode::DestroySurface)
    {
        return Fault();
    }
    switch (message.opcode)
    {
    case Opcode::DestroySurface:
        DestroySurf(surf);
        return Fault();
    case Opcode::DragAccept:
        return OnDragAccept(surf, body.drag_accept);
    case Opcode::DragTypes:
        return OnDragTypes(surf, body.drag_types);
    case Opcode::SetGuarded:
        return OnSetGuarded(surf);
    case Opcode::PlacePopup:
        return OnPlacePopup(client, surf, body.place_popup);
    case Opcode::SetLayer:
        return OnSetLayer(surf, body.set_layer);
    case Opcode::ShellFocus:
        return OnShellFocus(surf, body.shell_focus);
    case Opcode::SetTitle:
        if (surf->role != Wire::RoleWindow)
        {
            return Failure(ErrorCode::BadMessage, "title on a popup");
        }
        Wire::CopyString(surf->title, Wire::TitleLength, body.set_title.title);
        if (m_observer != nullptr)
        {
            m_observer->WindowChanged(surf->id);
        }
        return Fault();
    case Opcode::SetSizeLimits:
        if (surf->role != Wire::RoleWindow)
        {
            return Failure(ErrorCode::BadMessage, "size limits on a popup");
        }
        surf->limits[0] = std::min(body.set_size_limits.min_width, Wire::MaxBufferSide);
        surf->limits[1] = std::min(body.set_size_limits.min_height, Wire::MaxBufferSide);
        surf->limits[2] = std::min(body.set_size_limits.max_width, Wire::MaxBufferSide);
        surf->limits[3] = std::min(body.set_size_limits.max_height, Wire::MaxBufferSide);
        if (m_observer != nullptr)
        {
            m_observer->WindowChanged(surf->id);
        }
        return Fault();
    case Opcode::Attach:
        return OnAttach(surf, body.attach.buffer);
    case Opcode::Damage:
        // Only the count past the limit matters, so the list stays short.
        if (surf->damage_requests < Wire::MaxPendingDamage)
        {
            surf->damage.push_back(Graphics::Rectangle{body.damage.x, body.damage.y,
                                                       body.damage.width, body.damage.height});
        }
        if (surf->damage_requests <= Wire::MaxPendingDamage)
        {
            ++surf->damage_requests;
        }
        return Fault();
    case Opcode::SetOpaque:
        return OnSetOpaque(surf, body.set_opaque);
    case Opcode::RequestFrame:
        surf->frame_pending = true;
        return Fault();
    case Opcode::Commit:
        return OnCommit(surf, body.commit.serial);
    case Opcode::SetPointer:
        if (!Wire::ValidPointerShape(body.set_pointer.shape))
        {
            return Failure(ErrorCode::BadMessage, "bad pointer shape");
        }
        surf->shape = body.set_pointer.shape;
        return Fault();
    case Opcode::SetFullscreen:
        if (surf->role != Wire::RoleWindow || body.set_fullscreen.on > 1)
        {
            return Failure(ErrorCode::BadMessage, "bad full screen request");
        }
        surf->fullscreen_request = body.set_fullscreen.on != 0 ? 1 : 2;
        if (m_observer != nullptr)
        {
            m_observer->WindowChanged(surf->id);
        }
        return Fault();
    default:
        return Failure(ErrorCode::BadMessage, "unexpected message");
    }
}

Server::Fault Server::OnHello(Client* client, const Wire::Hello& hello)
{
    if (client->greeted)
    {
        return Failure(ErrorCode::BadMessage, "second hello");
    }
    if (hello.magic != Wire::Magic)
    {
        return Failure(ErrorCode::BadMessage, "bad magic");
    }
    if (hello.version != Wire::Version)
    {
        return Failure(ErrorCode::BadVersion, "unsupported version");
    }
    Wire::CopyString(client->app_id, Wire::AppIdLength, hello.app_id);
    client->greeted = true;
    client->last_answer = m_now;
    SendGreeting(client);
    if (m_ending && !HoldsRole(client, Session::RoleLock) && !HoldsRole(client, Session::RoleShell))
    {
        AskToQuit(client);
    }
    return Fault();
}

Server::Fault Server::OnCreateSurface(Client* client, uint32_t number,
                                      const Wire::CreateSurface& request)
{
    if (!Wire::ValidRole(request.role))
    {
        return Failure(ErrorCode::BadMessage, "bad role");
    }
    if (request.role == Wire::RoleLayer)
    {
        if (!HoldsLayers(client))
        {
            return Failure(ErrorCode::NotPermitted, "layer without the shell role");
        }
    }
    else if (request.role == Wire::RoleWindow && HoldsRole(client, Session::RoleLock))
    {
        return Failure(ErrorCode::NotPermitted, "the lock role has no window");
    }
    if (FindSurf(*client, number) != nullptr)
    {
        return Failure(ErrorCode::BadObject, "surface number in use");
    }
    if (client->surfaces.size() >=
        LimitsFor(HoldsRole(client, Session::RoleShell), HoldsRole(client, Session::RoleLock))
            .surfaces)
    {
        return Failure(ErrorCode::LimitExceeded, "too many surfaces");
    }
    auto surf = std::make_unique<Surf>();
    surf->client = client;
    surf->number = number;
    surf->id = NextSurfaceId();
    surf->role = request.role;
    m_surfaces[surf->id] = surf.get();
    if (surf->role == Wire::RoleWindow)
    {
        surf->node = m_scene->Add(Layer::Normal);
        m_nodes[surf->node] = surf.get();
        SendConfigure(surf.get(), 0, 0, 0);
    }
    client->surfaces.push_back(std::move(surf));
    return Fault();
}

void Server::SendConfigure(Surf* surf, uint32_t width, uint32_t height, uint32_t state)
{
    ++surf->configure_serial;
    Wire::Configure configure = {};
    configure.serial = surf->configure_serial;
    configure.width = width;
    configure.height = height;
    configure.state = state;
    Queue(surf->client, surf->number, configure);
}

Server::Fault Server::OnCreateBuffer(Client* client, uint32_t number,
                                     const Wire::CreateBuffer& request)
{
    const DescriptorGuard descriptor(m_transport, client->slot.Take());
    if (!descriptor.Held())
    {
        return Failure(ErrorCode::BadDescriptor, "buffer without descriptor");
    }
    if (!Wire::ValidBufferFormat(request.format))
    {
        return Failure(ErrorCode::BadMessage, "bad format");
    }
    uint64_t bytes = 0;
    if (!Wire::BufferBytes(request.width, request.height, &bytes))
    {
        return Failure(ErrorCode::LimitExceeded, "buffer size");
    }
    if (FindBuffer(*client, number) != nullptr)
    {
        return Failure(ErrorCode::BadObject, "buffer number in use");
    }
    const bool shell = HoldsRole(client, Session::RoleShell);
    const Limits limits = LimitsFor(shell, HoldsRole(client, Session::RoleLock));
    // The shell's buffers are kept room for: the others share what is left of the 160.
    size_t shell_buffers = 0;
    for (const auto& entry : m_clients)
    {
        if (HoldsRole(entry.second.get(), Session::RoleShell))
        {
            shell_buffers += entry.second->buffers.size();
        }
    }
    const size_t others = m_total_buffers - shell_buffers;
    if (client->buffers.size() >= limits.buffers ||
        (shell ? m_total_buffers >= Wire::MaxBuffersInAll
               : others >= Wire::MaxBuffersInAll - Wire::MaxShellBuffers) ||
        client->mapped_bytes + bytes > limits.mapped_bytes)
    {
        return Failure(ErrorCode::LimitExceeded, "buffer limit");
    }
    uint32_t* pixels = nullptr;
    // A capture writes into the client's ARGB buffer; nothing else is ever written.
    const bool writable = request.format == Wire::FormatPremultipliedArgb;
    Transport::MapError mapped = m_transport->Map(descriptor.Get(), bytes, writable, &pixels);
    if (mapped == Transport::MapError::NoMemory && m_observer != nullptr)
    {
        m_observer->MemoryTight();
        mapped = m_transport->Map(descriptor.Get(), bytes, writable, &pixels);
    }
    if (mapped == Transport::MapError::NoMemory)
    {
        return Failure(ErrorCode::NoMemory, "no memory");
    }
    if (mapped != Transport::MapError::None || pixels == nullptr)
    {
        return Failure(ErrorCode::BadDescriptor, "not a buffer");
    }
    auto buffer = std::make_unique<Buffer>();
    buffer->number = number;
    buffer->width = request.width;
    buffer->height = request.height;
    buffer->format = request.format;
    buffer->pixels = pixels;
    buffer->bytes = bytes;
    buffer->view = Graphics::Surface::View(
        pixels, static_cast<int32_t>(request.width), static_cast<int32_t>(request.height),
        request.format == Wire::FormatXrgb ? Graphics::PixelFormat::Xrgb
                                           : Graphics::PixelFormat::PremultipliedArgb);
    if (!buffer->view.Valid())
    {
        m_transport->Unmap(pixels, bytes);
        return Failure(ErrorCode::BadMessage, "buffer size");
    }
    client->mapped_bytes += bytes;
    ++m_total_buffers;
    client->buffers.push_back(std::move(buffer));
    return Fault();
}

Server::Fault Server::OnDestroyBuffer(Client* client, uint32_t number)
{
    Buffer* buffer = FindBuffer(*client, number);
    if (buffer == nullptr)
    {
        return Failure(ErrorCode::BadObject, "no such buffer");
    }
    buffer->live = false;
    FreeIfUnused(client, buffer);
    return Fault();
}

Server::Fault Server::OnAttach(Surf* surf, uint32_t buffer_number)
{
    Client* client = surf->client;
    if (buffer_number == 0)
    {
        ClearPending(surf, true);
        surf->attach_pending = true;
        return Fault();
    }
    Buffer* buffer = FindBuffer(*client, buffer_number);
    if (buffer == nullptr)
    {
        return Failure(ErrorCode::BadObject, "no such buffer");
    }
    if (buffer->current_on != surf && buffer->pending_on != surf &&
        (buffer->current_on != nullptr || buffer->pending_on != nullptr))
    {
        return Failure(ErrorCode::BadObject, "buffer in use");
    }
    if (surf->pending != buffer)
    {
        ClearPending(surf, true);
    }
    surf->attach_pending = true;
    surf->pending = buffer;
    buffer->pending_on = surf;
    return Fault();
}

Server::Fault Server::OnSetOpaque(Surf* surf, const Wire::SetOpaque& request)
{
    // Pending like the rest and taken whatever buffer comes: ApplyOpaque ignores it for an XRGB
    // one, which is opaque whole.
    surf->opaque_pending = true;
    if (request.width <= 0 || request.height <= 0)
    {
        surf->opaque_next = Graphics::Rectangle{0, 0, 0, 0};
    }
    else
    {
        surf->opaque_next =
            Graphics::Rectangle{request.x, request.y, request.width, request.height};
    }
    return Fault();
}

Server::Fault Server::OnCommit(Surf* surf, uint32_t serial)
{
    if (serial > surf->configure_serial)
    {
        return Failure(ErrorCode::BadMessage, "serial never sent");
    }
    if (IsPopup(surf) && !surf->placed && surf->attach_pending && surf->pending != nullptr)
    {
        return Failure(ErrorCode::BadMessage, "popup not placed");
    }
    // Asked at every commit, as the role of any request is (I1): a shell that lost it has no layer.
    if (surf->role == Wire::RoleLayer &&
        (surf->layer_set ? !LayerPermitted(surf->client, surf->layer.layer)
                         : !HoldsLayers(surf->client)))
    {
        return Failure(ErrorCode::NotPermitted, "layer without the shell role");
    }
    if (surf->role == Wire::RoleLayer && !surf->layer_set && !surf->layer_next_set &&
        surf->attach_pending && surf->pending != nullptr)
    {
        return Failure(ErrorCode::BadMessage, "layer not placed");
    }
    ApplyCommit(surf, serial);
    return Fault();
}

Server::Fault Server::OnPong(Client* client, uint32_t serial)
{
    if (serial == 0 || serial > client->ping_serial)
    {
        return Failure(ErrorCode::BadMessage, "pong for a ping never sent");
    }
    // An answer to any ping since the last one answered clears all of them.
    if (client->ping_outstanding && serial + client->pings_unanswered > client->ping_serial)
    {
        client->ping_outstanding = false;
        client->unresponsive = false;
        client->pings_unanswered = 0;
        client->stuck_reported = false;
        client->last_answer = m_now;
    }
    return Fault();
}

// Surface state (1.4)

void Server::ClearPending(Surf* surf, bool release)
{
    Buffer* pending = surf->pending;
    surf->pending = nullptr;
    if (pending == nullptr)
    {
        return;
    }
    pending->pending_on = nullptr;
    // Never released while it is the surface's current buffer (I8).
    if (release && pending->live && pending->current_on != surf)
    {
        QueueBare(surf->client, Opcode::Release, pending->number);
    }
    FreeIfUnused(surf->client, pending);
}

void Server::ApplyCommit(Surf* surf, uint32_t serial)
{
    Client* client = surf->client;
    if (surf->role == Wire::RoleLayer)
    {
        ApplyLayerCommit(surf);
        return;
    }
    if (IsPopup(surf) && !ApplyPopupBuffer(surf))
    {
        return;
    }
    if (surf->attach_pending)
    {
        Buffer* next = surf->pending;
        Buffer* old = surf->current;
        surf->attach_pending = false;
        surf->pending = nullptr;
        if (next != nullptr)
        {
            next->pending_on = nullptr;
        }
        if (next != old)
        {
            const bool opens = next != nullptr && !surf->mapped;
            if (opens)
            {
                MapWindow(surf);
            }
            if (old != nullptr && next != nullptr &&
                (old->width != next->width || old->height != next->height))
            {
                EndChildrenOf(surf);
            }
            if (next == nullptr && surf->mapped && surf->role == Wire::RoleWindow &&
                m_observer != nullptr)
            {
                m_observer->WindowUnmapping(surf->id);
            }
            // I2: the node stops pointing at the old buffer before it can be unmapped.
            surf->current = next;
            if (next != nullptr)
            {
                next->current_on = surf;
            }
            m_scene->SetSource(surf->node, next != nullptr ? &next->view : nullptr);
            if (opens && m_observer != nullptr)
            {
                m_observer->WindowMapped(surf->id, next->width, next->height);
            }
            if (next == nullptr && surf->mapped)
            {
                UnmapWindow(surf);
            }
            if (old != nullptr)
            {
                old->current_on = nullptr;
                if (old->live)
                {
                    QueueBare(client, Opcode::Release, old->number);
                }
                FreeIfUnused(client, old);
            }
        }
    }
    ApplyOpaque(surf);
    ApplyDamage(surf);
    if (surf->frame_pending)
    {
        surf->frame_pending = false;
        if (surf->mapped)
        {
            surf->frame_wanted = true;
        }
    }
    if (surf->role == Wire::RoleWindow && surf->mapped && surf->current != nullptr &&
        m_observer != nullptr)
    {
        m_observer->WindowCommitted(surf->id, serial, surf->current->width, surf->current->height);
    }
}

void Server::MapWindow(Surf* surf)
{
    surf->mapped = true;
    if (surf->guarded)
    {
        surf->guard_until = m_now + GuardedInputDelayMs;
    }
    PushAction(SeatAction::Kind::Refresh, 0);
}

void Server::UnmapWindow(Surf* surf)
{
    EndChildrenOf(surf);
    if (m_focused == surf->id)
    {
        m_focused = 0;
    }
    surf->mapped = false;
    surf->frame_wanted = false;
    surf->close_wanted = false;
    surf->configure_wanted = false;
    surf->opaque = Graphics::Rectangle{0, 0, 0, 0};
    PushAction(SeatAction::Kind::Removed, surf->id);
    PushAction(SeatAction::Kind::Refresh, 0);
    if (m_observer != nullptr)
    {
        m_observer->WindowUnmapped(surf->id);
    }
}

void Server::ApplyOpaque(Surf* surf)
{
    if (surf->opaque_pending)
    {
        surf->opaque = surf->opaque_next;
        surf->opaque_pending = false;
    }
    Graphics::Region claim;
    const Buffer* current = surf->current;
    if (current != nullptr && current->format == Wire::FormatPremultipliedArgb)
    {
        Graphics::Rectangle clipped = {0, 0, 0, 0};
        if (ClipRectangle(surf->opaque, current->width, current->height, &clipped))
        {
            claim = Graphics::Region(clipped);
        }
    }
    m_scene->SetOpaque(surf->node, claim);
}

void Server::ApplyDamage(Surf* surf)
{
    const Buffer* current = surf->current;
    if (current != nullptr)
    {
        if (surf->damage_requests > Wire::MaxPendingDamage)
        {
            m_scene->Damage(surf->node,
                            Graphics::Rectangle{0, 0, static_cast<int32_t>(current->width),
                                                static_cast<int32_t>(current->height)});
        }
        else
        {
            for (const Graphics::Rectangle& rectangle : surf->damage)
            {
                Graphics::Rectangle clipped = {0, 0, 0, 0};
                if (ClipRectangle(rectangle, current->width, current->height, &clipped))
                {
                    m_scene->Damage(surf->node, clipped);
                }
            }
        }
    }
    surf->damage.clear();
    surf->damage_requests = 0;
}

void Server::DestroySurf(Surf* surf)
{
    Client* client = surf->client;
    EndChildrenOf(surf);
    if (m_focused == surf->id)
    {
        m_focused = 0;
    }
    if (m_shell_focus == surf->id)
    {
        m_shell_focus = 0;
    }
    if (surf->mapped && surf->role == Wire::RoleWindow && m_observer != nullptr)
    {
        m_observer->WindowUnmapping(surf->id);
    }
    if (surf->role == Wire::RoleLayer)
    {
        DropLayerNodes(surf);
    }
    m_scene->SetSource(surf->node, nullptr);
    m_scene->Remove(surf->node);
    m_nodes.erase(surf->node);
    m_surfaces.erase(surf->id);
    m_thumbnailed.erase(std::remove(m_thumbnailed.begin(), m_thumbnailed.end(), surf->id),
                        m_thumbnailed.end());
    if (surf->mapped)
    {
        PushAction(SeatAction::Kind::Removed, surf->id);
        PushAction(SeatAction::Kind::Refresh, 0);
        if (m_observer != nullptr && surf->role == Wire::RoleWindow)
        {
            m_observer->WindowUnmapped(surf->id);
        }
    }
    Buffer* current = surf->current;
    Buffer* pending = surf->pending;
    surf->current = nullptr;
    surf->pending = nullptr;
    if (current != nullptr)
    {
        current->current_on = nullptr;
    }
    if (pending != nullptr)
    {
        pending->pending_on = nullptr;
    }
    if (current != nullptr)
    {
        FreeIfUnused(client, current);
    }
    if (pending != nullptr && pending != current)
    {
        FreeIfUnused(client, pending);
    }
    for (auto at = client->surfaces.begin(); at != client->surfaces.end(); ++at)
    {
        if (at->get() == surf)
        {
            client->surfaces.erase(at);
            break;
        }
    }
}

void Server::FreeIfUnused(Client* client, Buffer* buffer)
{
    if (!buffer->live && buffer->current_on == nullptr && buffer->pending_on == nullptr)
    {
        FreeBuffer(client, buffer);
    }
}

// Only called with no surface showing or waiting for the buffer.
void Server::FreeBuffer(Client* client, Buffer* buffer)
{
    m_transport->Unmap(buffer->pixels, buffer->bytes);
    client->mapped_bytes -= buffer->bytes;
    --m_total_buffers;
    for (auto at = client->buffers.begin(); at != client->buffers.end(); ++at)
    {
        if (at->get() == buffer)
        {
            client->buffers.erase(at);
            return;
        }
    }
}

// Popups and tooltips (M41 1.8.1)

Server::Fault Server::OnPlacePopup(Client* client, Surf* surf, const Wire::PlacePopup& request)
{
    if (!IsPopup(surf))
    {
        return Failure(ErrorCode::BadMessage, "place popup on a window");
    }
    if (surf->placed)
    {
        return Failure(ErrorCode::BadMessage, "popup placed twice");
    }
    if (!Wire::ValidSide(request.side))
    {
        return Failure(ErrorCode::BadMessage, "bad popup side");
    }
    const Surf* parent = FindSurf(*client, request.parent);
    // An ended popup is no error: the client has not read its PopupDone yet. A popup unmapped by
    // its own Attach 0 is the client's ordering, and nothing on the server unmaps one unended.
    if (parent == nullptr || parent == surf || (!parent->mapped && !parent->ended))
    {
        return Failure(ErrorCode::BadObject, "no such parent");
    }
    // A popup belongs to a window or layer, or to a popup of the same client (FindSurf above).
    if (parent->role == Wire::RoleTooltip)
    {
        return Failure(ErrorCode::BadObject, "parent cannot have a popup");
    }
    surf->placed = true;
    surf->parent = parent->id;
    surf->anchor =
        Graphics::Rectangle{request.anchor_x, request.anchor_y, std::max(request.anchor_width, 0),
                            std::max(request.anchor_height, 0)};
    surf->side = static_cast<PopupSide>(request.side);
    const auto margin = [](int32_t value)
    { return std::clamp<int32_t>(value, 0, static_cast<int32_t>(Wire::MaxBufferSide)); };
    surf->margin = PopupMargin{margin(request.margin_left), margin(request.margin_top),
                               margin(request.margin_right), margin(request.margin_bottom)};
    size_t depth = 1;
    for (const Surf* up = parent; up != nullptr && IsPopup(up) && depth <= Wire::MaxPopupDepth;
         up = FindById(up->parent))
    {
        ++depth;
    }
    if (parent->ended || depth > Wire::MaxPopupDepth)
    {
        EndPopup(surf);
    }
    return Fault();
}

// Called with the commit that would map the popup. False when the popup has ended instead: its
// parent has no focus, and what it had pending is gone.
bool Server::OpenPopup(Surf* surf)
{
    const Surf* parent = FindById(surf->parent);
    const Surf* window = RootOf(surf);
    // A layer's popup needs no focus of the parent; the keyboard follows the popup (M42 1.4).
    const bool allowed =
        window != nullptr && (window->role == Wire::RoleLayer ? LayerParentAllowsPopup(surf, window)
                                                              : m_focused == window->id);
    if (parent == nullptr || !parent->mapped || parent->ended || !allowed ||
        surf->client->unresponsive ||
        (surf->role == Wire::RolePopup && surf->client->popups_blocked))
    {
        EndPopup(surf);
        return false;
    }
    for (const auto& other : surf->client->surfaces)
    {
        if (other.get() != surf && other->role == surf->role && other->placed && !other->ended &&
            !IsAncestor(other.get(), surf))
        {
            EndPopup(other.get());
        }
    }
    return true;
}

void Server::PositionPopup(Surf* surf, const Buffer& buffer)
{
    const Surf* parent = FindById(surf->parent);
    int64_t origin_x = 0;
    int64_t origin_y = 0;
    if (parent != nullptr)
    {
        origin_x = parent->x;
        origin_y = parent->y;
    }
    const auto narrow = [](int64_t value)
    { return static_cast<int32_t>(std::clamp<int64_t>(value, INT32_MIN, INT32_MAX)); };
    const Graphics::Rectangle anchor{narrow(origin_x + surf->anchor.x),
                                     narrow(origin_y + surf->anchor.y), surf->anchor.width,
                                     surf->anchor.height};
    const PopupPosition at = PlacePopup(
        anchor, static_cast<int32_t>(buffer.width), static_cast<int32_t>(buffer.height),
        surf->margin, Graphics::Rectangle{0, 0, m_output_width, m_output_height}, surf->side);
    surf->x = ClampPosition(at.x);
    surf->y = ClampPosition(at.y);
    m_scene->SetPosition(surf->node, surf->x, surf->y);
    // The shadow margin is drawn and takes no input: it can lie over the parent's menu bar.
    const int64_t left = std::max(surf->margin.left, 0);
    const int64_t top = std::max(surf->margin.top, 0);
    const int64_t right = std::max(surf->margin.right, 0);
    const int64_t bottom = std::max(surf->margin.bottom, 0);
    m_scene->SetInputRect(surf->node,
                          {narrow(left), narrow(top),
                           narrow(std::max<int64_t>(0, int64_t{buffer.width} - left - right)),
                           narrow(std::max<int64_t>(0, int64_t{buffer.height} - top - bottom))});
}

// The buffer part of a popup's commit. Opening needs the parent's focus; a buffer of 0 unmaps
// without ending the popup.
bool Server::ApplyPopupBuffer(Surf* surf)
{
    if (!surf->attach_pending)
    {
        return true;
    }
    Buffer* next = surf->pending;
    const bool opens = next != nullptr && !surf->mapped;
    if (opens && !OpenPopup(surf))
    {
        return false;
    }
    Buffer* old = surf->current;
    surf->attach_pending = false;
    surf->pending = nullptr;
    if (next != nullptr)
    {
        next->pending_on = nullptr;
    }
    if (next == old)
    {
        return true;
    }
    if (next == nullptr)
    {
        surf->current = nullptr;
        UnmapPopup(surf);
    }
    else
    {
        const bool resized =
            old != nullptr && (old->width != next->width || old->height != next->height);
        if (opens)
        {
            surf->node = m_scene->Add(PopupSceneLayer(surf));
            m_nodes[surf->node] = surf;
            m_scene->SetInput(surf->node, surf->role == Wire::RolePopup);
            surf->mapped = true;
            PushAction(SeatAction::Kind::Refresh, 0);
        }
        if (opens || resized)
        {
            PositionPopup(surf, *next);
            if (m_observer != nullptr)
            {
                m_observer->PopupMapped(surf->id, surf->x, surf->y, next->width, next->height);
            }
        }
        surf->current = next;
        next->current_on = surf;
        m_scene->SetSource(surf->node, &next->view);
    }
    if (old != nullptr)
    {
        old->current_on = nullptr;
        if (old->live)
        {
            QueueBare(surf->client, Opcode::Release, old->number);
        }
        FreeIfUnused(surf->client, old);
    }
    return true;
}

// A popup or tooltip of a lock layer lies in the layer Lock, above the curtain; any other is the
// shell's Overlay.
Layer Server::PopupSceneLayer(const Surf* popup) const
{
    const Surf* root = RootOf(popup);
    return root != nullptr && IsLockLayer(root) ? Layer::Lock : Layer::Overlay;
}

// I2: the node leaves the scene, and stops pointing at the buffer, before the buffer can go.
void Server::UnmapPopup(Surf* surf)
{
    EndChildrenOf(surf);
    if (!surf->mapped)
    {
        return;
    }
    surf->mapped = false;
    surf->frame_wanted = false;
    surf->opaque = Graphics::Rectangle{0, 0, 0, 0};
    m_scene->SetSource(surf->node, nullptr);
    m_scene->Remove(surf->node);
    m_nodes.erase(surf->node);
    surf->node = 0;
    PushAction(SeatAction::Kind::Removed, surf->id);
    PushAction(SeatAction::Kind::Refresh, 0);
}

void Server::DetachCurrent(Surf* surf)
{
    Buffer* old = surf->current;
    if (old == nullptr)
    {
        return;
    }
    surf->current = nullptr;
    old->current_on = nullptr;
    if (old->live)
    {
        QueueBare(surf->client, Opcode::Release, old->number);
    }
    FreeIfUnused(surf->client, old);
}

// The one place that tells the client its popup is over, at most once: the surface stays, mapped
// no more and ignoring every request but DestroySurface, until the client destroys it.
void Server::EndPopup(Surf* surf)
{
    if (!IsPopup(surf) || surf->ended)
    {
        return;
    }
    surf->ended = true;
    EndChildrenOf(surf);
    UnmapPopup(surf);
    // The pending buffer first: while it is still the current one (a re-attach) it is released
    // by DetachCurrent, once (I8).
    ClearPending(surf, true);
    DetachCurrent(surf);
    surf->attach_pending = false;
    surf->damage.clear();
    surf->damage_requests = 0;
    surf->opaque_pending = false;
    surf->frame_pending = false;
    surf->frame_wanted = false;
    surf->motion_pending = false;
    if (!surf->client->tearing)
    {
        QueueBare(surf->client, Opcode::PopupDone, surf->number);
    }
}

void Server::EndChildrenOf(const Surf* parent)
{
    for (const auto& surf : parent->client->surfaces)
    {
        if (IsPopup(surf.get()) && !surf->ended && surf->placed && surf->parent == parent->id)
        {
            EndPopup(surf.get());
        }
    }
}

void Server::EndTooltips()
{
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (surf->role == Wire::RoleTooltip && !surf->ended && surf->placed)
            {
                EndPopup(surf.get());
            }
        }
    }
}

void Server::EndPopupsOutsideLock()
{
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (IsPopup(surf.get()) && surf->placed && !surf->ended &&
                PopupSceneLayer(surf.get()) != Layer::Lock)
            {
                EndPopup(surf.get());
            }
        }
    }
}

void Server::EndPopupsOf(Client* client)
{
    for (const auto& surf : client->surfaces)
    {
        if (IsPopup(surf.get()) && surf->placed && !surf->ended)
        {
            EndPopup(surf.get());
        }
    }
}

void Server::EndPopups(SurfaceId window)
{
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (IsPopup(surf.get()) && surf->placed && !surf->ended)
            {
                const Surf* owner = RootOf(surf.get());
                if (window == 0 || (owner != nullptr && owner->id == window))
                {
                    EndPopup(surf.get());
                }
            }
        }
    }
}

// Any press ends a tooltip. A press on neither a popup nor a surface of the popup's client
// dismisses that popup and goes nowhere; one on the client's own surfaces (the parent included, so
// a menu can track) is delivered.
bool Server::DismissPopups(SurfaceId under)
{
    EndTooltips();
    const Surf* hit = under != 0 ? FindById(under) : nullptr;
    bool dismissed = false;
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (surf->role == Wire::RolePopup && surf->mapped && !surf->ended &&
                (hit == nullptr || hit->client != surf->client))
            {
                EndPopup(surf.get());
                surf->client->popups_blocked = true;
                dismissed = true;
            }
            // A popover is dismissed as a popup is: by a press on no surface of the shell's.
            else if (surf->role == Wire::RoleLayer && surf->mapped && !surf->ended &&
                     surf->layer_set && surf->layer.layer == Wire::LayerPopover &&
                     (surf->layer.flags & Wire::LayerDismissable) != 0 &&
                     (hit == nullptr || hit->client != surf->client))
            {
                EndLayer(surf.get());
                dismissed = true;
            }
        }
    }
    return dismissed;
}

// Layers (M42 1.3)

bool Server::HasConfigure(const Surf* surf)
{
    return surf->role == Wire::RoleWindow || surf->role == Wire::RoleLayer;
}

Server::Fault Server::OnSetLayer(Surf* surf, const Wire::SetLayer& request)
{
    if (surf->role != Wire::RoleLayer)
    {
        return Failure(ErrorCode::BadMessage, "layer placement on a surface that is no layer");
    }
    if (!Wire::ValidLayer(request))
    {
        return Failure(ErrorCode::BadMessage, "bad layer");
    }
    // Layer 7 is the Lock role's alone, and that role has no other layer (I4).
    if (!LayerPermitted(surf->client, request.layer))
    {
        return Failure(ErrorCode::NotPermitted, request.layer == Wire::LayerLock
                                                    ? "the lock layer needs the Lock role"
                                                    : "layer without the shell role");
    }
    surf->layer_next = request;
    surf->layer_next_set = true;
    return Fault();
}

// A commit of a layer: the SetLayer and the buffer that wait take effect together. A SetLayer
// with no buffer moves the node and nothing else.
void Server::ApplyLayerCommit(Surf* surf)
{
    Client* client = surf->client;
    bool placed = false;
    bool scrim_due = false;
    if (surf->layer_next_set)
    {
        const bool rebuild =
            surf->mapped &&
            (surf->layer.layer != surf->layer_next.layer ||
             ((surf->layer.flags ^ surf->layer_next.flags) & Wire::LayerScrim) != 0);
        if (rebuild)
        {
            DropLayerNodes(surf);
        }
        surf->layer = surf->layer_next;
        surf->layer_set = true;
        surf->layer_next_set = false;
        placed = true;
        scrim_due = true;
        if (rebuild)
        {
            BuildLayerNodes(surf);
            if (surf->current != nullptr)
            {
                m_scene->SetSource(surf->node, &surf->current->view);
            }
        }
        else if (surf->mapped)
        {
            m_scene->SetInput(surf->node, (surf->layer.flags & Wire::LayerNoInput) == 0);
        }
        WantLayerConfigure(surf);
    }
    if (surf->attach_pending)
    {
        Buffer* next = surf->pending;
        Buffer* old = surf->current;
        surf->attach_pending = false;
        surf->pending = nullptr;
        if (next != nullptr)
        {
            next->pending_on = nullptr;
        }
        if (next != old)
        {
            const bool opens = next != nullptr && !surf->mapped;
            if (opens)
            {
                surf->mapped = true;
                surf->layer_order = ++m_layer_orders;
                m_grace_active = false;
                SupersedeOthers(client);
                BuildLayerNodes(surf);
                scrim_due = true;
                PushAction(SeatAction::Kind::Refresh, 0);
                if (surf->layer.layer == Wire::LayerModal &&
                    surf->layer.keyboard == Wire::KeyboardWhileMapped)
                {
                    EndPopupsOfOtherLayers(surf);
                }
            }
            if (old != nullptr && next != nullptr &&
                (old->width != next->width || old->height != next->height))
            {
                EndChildrenOf(surf);
            }
            // I2: the node stops pointing at the old buffer before it can be unmapped.
            surf->current = next;
            if (next != nullptr)
            {
                next->current_on = surf;
                m_scene->SetSource(surf->node, &next->view);
            }
            else if (surf->mapped)
            {
                UnmapLayer(surf);
            }
            placed = placed || next != nullptr;
            if (old != nullptr)
            {
                old->current_on = nullptr;
                if (old->live)
                {
                    QueueBare(client, Opcode::Release, old->number);
                }
                FreeIfUnused(client, old);
            }
        }
    }
    if (surf->mapped && placed)
    {
        FollowLayer(surf);
    }
    if (surf->mapped && scrim_due)
    {
        FollowScrim(surf);
    }
    ApplyOpaque(surf);
    ApplyDamage(surf);
    if (surf->frame_pending)
    {
        surf->frame_pending = false;
        if (surf->mapped)
        {
            surf->frame_wanted = true;
        }
    }
}

// The scrim first, so that it is below the layer's own node (the same scene layer, later is
// higher).
void Server::BuildLayerNodes(Surf* surf)
{
    const Layer layer = SceneLayerOf(surf->layer.layer);
    if ((surf->layer.flags & Wire::LayerScrim) != 0)
    {
        surf->scrim = std::make_unique<ScrimPainter>();
        surf->scrim_node = m_scene->Add(layer);
        m_scene->SetInput(surf->scrim_node, false);
    }
    surf->node = m_scene->Add(layer);
    m_nodes[surf->node] = surf;
    m_scene->SetInput(surf->node, (surf->layer.flags & Wire::LayerNoInput) == 0);
}

// I2: the node leaves the scene, and stops pointing at the buffer, before the buffer can go. The
// painter outlives its node.
void Server::DropLayerNodes(Surf* surf)
{
    if (surf->node != 0)
    {
        m_scene->SetSource(surf->node, nullptr);
        m_scene->Remove(surf->node);
        m_nodes.erase(surf->node);
        surf->node = 0;
    }
    if (surf->scrim_node != 0)
    {
        m_scene->Remove(surf->scrim_node);
        surf->scrim_node = 0;
    }
    surf->scrim.reset();
}

void Server::UnmapLayer(Surf* surf)
{
    if (m_shell_focus == surf->id)
    {
        m_shell_focus = 0;
    }
    EndChildrenOf(surf);
    DropLayerNodes(surf);
    surf->mapped = false;
    surf->frame_wanted = false;
    surf->close_wanted = false;
    surf->configure_wanted = false;
    surf->opaque = Graphics::Rectangle{0, 0, 0, 0};
    PushAction(SeatAction::Kind::Removed, surf->id);
    PushAction(SeatAction::Kind::Refresh, 0);
}

void Server::FollowLayer(Surf* surf)
{
    const Buffer* current = surf->current;
    if (!surf->mapped || current == nullptr || surf->node == 0)
    {
        return;
    }
    const LayerPlace place =
        PlaceLayer(RulesOf(surf->layer), static_cast<int32_t>(current->width),
                   static_cast<int32_t>(current->height), m_output_width, m_output_height);
    const int32_t x = ClampPosition(place.x);
    const int32_t y = ClampPosition(place.y);
    const bool moved = x != surf->x || y != surf->y || place.box.x != surf->box.x ||
                       place.box.y != surf->box.y || place.box.width != surf->box.width ||
                       place.box.height != surf->box.height;
    surf->x = x;
    surf->y = y;
    surf->box = place.box;
    m_scene->SetPosition(surf->node, x, y);
    m_scene->SetVisible(surf->node, LayerShown(surf));
    m_scene->SetInputRect(surf->node, place.input);
    if (moved)
    {
        PushAction(SeatAction::Kind::Refresh, 0);
    }
}

void Server::FollowScrim(Surf* surf)
{
    if (surf->scrim_node == 0)
    {
        return;
    }
    const bool recoloured = surf->scrim->Color() != surf->layer.scrim;
    surf->scrim->SetColor(surf->layer.scrim);
    m_scene->SetPainter(surf->scrim_node, surf->scrim.get(), m_output_width, m_output_height);
    m_scene->SetPosition(surf->scrim_node, 0, 0);
    m_scene->SetVisible(surf->scrim_node, LayerShown(surf));
    if (recoloured)
    {
        m_scene->Damage(surf->scrim_node,
                        Graphics::Rectangle{0, 0, m_output_width, m_output_height});
    }
}

// A layer that spans an axis is told the size the output leaves it, as a Configure that follows
// the policy's rule of one waiting per surface.
void Server::WantLayerConfigure(Surf* surf)
{
    const LayerSize size = SpannedSize(RulesOf(surf->layer), m_output_width, m_output_height);
    if (size.width == 0 && size.height == 0)
    {
        return;
    }
    surf->configure_wanted = true;
    surf->configure_width = static_cast<uint32_t>(size.width);
    surf->configure_height = static_cast<uint32_t>(size.height);
    surf->configure_state = 0;
}

void Server::FollowLayers()
{
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (surf->role == Wire::RoleLayer && surf->layer_set)
            {
                FollowLayer(surf.get());
                if (surf->mapped)
                {
                    FollowScrim(surf.get());
                    WantLayerConfigure(surf.get());
                }
            }
        }
    }
}

// The zones stay for LayerGraceMs after their layers end for any reason but the shell's own
// request, so that windows do not move while it is started again (I9).
void Server::KeepZones(const Wm::Reserved& zones)
{
    if (zones == Wm::Reserved{})
    {
        return;
    }
    m_grace.left = std::max(m_grace_active ? m_grace.left : 0, zones.left);
    m_grace.top = std::max(m_grace_active ? m_grace.top : 0, zones.top);
    m_grace.right = std::max(m_grace_active ? m_grace.right : 0, zones.right);
    m_grace.bottom = std::max(m_grace_active ? m_grace.bottom : 0, zones.bottom);
    m_grace_active = true;
    m_grace_until = m_now + LayerGraceMs;
}

// The roles that give the shell's powers need the peer's `Service` right as well as the grant: by
// design 13 of the security design every uid 0 program has it, so the grant alone must say which
// role, and `Service` only keeps out a peer `desktop` started without it (an app).
uint32_t Server::HeldRoles(const Client* client) const
{
    const uint32_t granted = m_roles.Of(client->process);
    uint32_t held = client->service ? granted : granted & ~Session::RolesNeedingService;
    // The lock role is a grant of `desktop` AND a peer that is `_greeter`; each alone is nothing.
    if ((held & Session::RoleLock) != 0 &&
        Session::JudgeLockSurface({client->credentials, client->user, client->real_user,
                                   client->set_id, client->service}) !=
            Session::LockVerdict::Allowed)
    {
        held &= ~Session::RoleLock;
    }
    return held;
}

bool Server::HoldsRole(const Client* client, uint32_t role) const
{
    return role != 0 && (HeldRoles(client) & role) == role;
}

bool Server::IsShell(const Client* client) const
{
    return !client->superseded && HoldsRole(client, Session::RoleShell);
}

// The Lock role takes the layer of kind 7 and no other; the Shell role takes the rest.
bool Server::LayerPermitted(const Client* client, uint32_t kind) const
{
    if (kind == Wire::LayerLock)
    {
        return !client->superseded && HoldsRole(client, Session::RoleLock);
    }
    return IsShell(client);
}

bool Server::HoldsLayers(const Client* client) const
{
    return IsShell(client) || (!client->superseded && HoldsRole(client, Session::RoleLock));
}

bool Server::IsLockLayer(const Surf* surf) const
{
    return surf->role == Wire::RoleLayer && surf->layer_set && surf->layer.layer == Wire::LayerLock;
}

// A lock layer outlives the closed phase only in the connection of a greeter `desktop` has yet to
// end, and must not show over the desk then (I3 is about the closed phase, but nothing of the lock
// may stay on an open one).
bool Server::LayerShown(const Surf* surf) const
{
    return !IsLockLayer(surf) || m_phase != Session::SessionPhase::Active;
}

// The layers of a client end: the nodes go before the buffers, as for any unmap (I2), and the
// zones are kept for the grace.
void Server::EndLayersOf(Client* client)
{
    KeepZones(ZonesOf(client));
    for (const auto& surf : client->surfaces)
    {
        DropLayer(surf.get());
    }
}

void Server::DropLayer(Surf* surf)
{
    if (surf->role != Wire::RoleLayer || !surf->mapped)
    {
        return;
    }
    UnmapLayer(surf);
    ClearPending(surf, true);
    DetachCurrent(surf);
    surf->attach_pending = false;
    surf->layer_next_set = false;
    surf->damage.clear();
    surf->damage_requests = 0;
    surf->opaque_pending = false;
    surf->frame_pending = false;
}

// A client that no longer holds the Shell role (revoked, or another process was granted it) loses
// its layers, and its later commits of a layer are NotPermitted.
void Server::EndStaleLayers()
{
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        if (!HoldsLayers(client))
        {
            EndLayersOf(client);
            continue;
        }
        // A grant that changes Lock to Shell keeps the connection but not its lock layers.
        for (const auto& surf : client->surfaces)
        {
            if (surf->layer_set && !LayerPermitted(client, surf->layer.layer))
            {
                DropLayer(surf.get());
            }
        }
    }
}

// The shell's new connection gets the layers: the old one's end and its requests are NotPermitted
// (design 4), so the zones of two connections never add up.
void Server::SupersedeOthers(const Client* client)
{
    for (const auto& entry : m_clients)
    {
        Client* other = entry.second.get();
        if (other == client || other->process != client->process || other->superseded)
        {
            continue;
        }
        bool mapped = false;
        for (const auto& surf : other->surfaces)
        {
            mapped = mapped || (surf->role == Wire::RoleLayer && surf->mapped);
        }
        if (mapped)
        {
            other->superseded = true;
            EndLayersOf(other);
        }
    }
    // The new connection's layers map at once: nothing is kept for the old one's.
    m_grace_active = false;
}

Wm::Reserved Server::ZonesOf(const Client* client) const
{
    Wm::Reserved zones;
    for (const auto& surf : client->surfaces)
    {
        if (surf->role == Wire::RoleLayer && surf->mapped && surf->layer_set)
        {
            AddZones(&zones, ReservedBy(surf->layer.edges, surf->layer.exclusive));
        }
    }
    return zones;
}

// What a role holder's mapped layers reserve: a connection that does not hold the Shell role has
// no layer left (EndStaleLayers), and none of its would count, so that two never add up.
Wm::Reserved Server::LayerReserved() const
{
    Wm::Reserved zones;
    for (const auto& entry : m_clients)
    {
        if (!IsShell(entry.second.get()))
        {
            continue;
        }
        const Wm::Reserved part = ZonesOf(entry.second.get());
        AddZones(&zones, Sides{part.left, part.top, part.right, part.bottom});
    }
    if (m_grace_active)
    {
        AddZones(&zones, Sides{m_grace.left, m_grace.top, m_grace.right, m_grace.bottom});
    }
    return zones;
}

void Server::LayersOf(std::vector<LayerInfo>* layers) const
{
    layers->clear();
    for (const auto& entry : m_surfaces)
    {
        const Surf* surf = entry.second;
        if (surf->role != Wire::RoleLayer || !surf->mapped || surf->current == nullptr)
        {
            continue;
        }
        layers->push_back(LayerInfo{
            surf->id, surf->layer.layer,
            Graphics::Rectangle{surf->x, surf->y, static_cast<int32_t>(surf->current->width),
                                static_cast<int32_t>(surf->current->height)},
            surf->box, surf->layer.keyboard, surf->layer.exclusive, surf->layer.flags,
            surf->layer.scrim});
    }
}

SurfaceId Server::LayerAt(int32_t x, int32_t y) const
{
    const auto found = m_nodes.find(m_scene->NodeAt(x, y));
    if (found == m_nodes.end() || !found->second->mapped ||
        found->second->role != Wire::RoleLayer || (Closed() && !IsLockLayer(found->second)))
    {
        return 0;
    }
    return found->second->id;
}

uint32_t Server::LayerKindOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->role == Wire::RoleLayer && surf->layer_set ? surf->layer.layer
                                                                               : 0;
}

Server::Fault Server::OnShellFocus(Surf* surf, const Wire::ShellFocus& request)
{
    if (surf->role != Wire::RoleLayer || !Wire::ValidShellFocus(request) || !surf->layer_set ||
        surf->layer.keyboard != Wire::KeyboardOnDemand)
    {
        return Failure(ErrorCode::BadMessage, "shell focus on a surface that takes none");
    }
    if (request.focus == 0)
    {
        if (m_shell_focus == surf->id)
        {
            m_shell_focus = 0;
        }
    }
    else if (surf->mapped && !surf->client->unresponsive)
    {
        m_shell_focus = surf->id;
    }
    return Fault();
}

// The shell link (M42 1.5)

Server::Client* Server::FindApp(ClientId id) const
{
    Client* found = FindClient(id);
    if (found == nullptr || !found->greeted || found->doomed ||
        (HeldRoles(found) & (Session::RoleShell | Session::RoleAssistive)) != 0)
    {
        return nullptr;
    }
    return found;
}

bool Server::HasAppSurface(const Client* client) const
{
    for (const auto& surf : client->surfaces)
    {
        if (surf->role == Wire::RoleWindow && surf->mapped)
        {
            return true;
        }
    }
    return false;
}

Server::Fault Server::OnShellAttach(Client* client, const Wire::ShellAttach& request)
{
    if (request.flags != 0)
    {
        return Failure(ErrorCode::BadMessage, "bad attach flags");
    }
    if (client->shell_attached)
    {
        return Failure(ErrorCode::BadMessage, "second attach");
    }
    // The newest connection of the process gets the shell's place (design 4).
    for (const auto& entry : m_clients)
    {
        Client* other = entry.second.get();
        if (other != client && other->process == client->process && other->shell_attached)
        {
            other->shell_attached = false;
            other->superseded = true;
            EndLayersOf(other);
        }
    }
    DropIconRects();
    client->shell_attached = true;
    return Fault();
}

Server::Fault Server::OnTasksAttach(Client* client)
{
    if (Closed())
    {
        return Failure(ErrorCode::NotPermitted, "the desk is closed");
    }
    if (client->tasks_attached)
    {
        return Failure(ErrorCode::BadMessage, "second attach");
    }
    for (const auto& entry : m_clients)
    {
        Client* other = entry.second.get();
        if (other != client && other->process == client->process && other->tasks_attached)
        {
            other->tasks_attached = false;
        }
    }
    client->tasks_attached = true;
    return Fault();
}

Server::Fault Server::OnShellAction(Client* client, const Wire::ShellAction& action)
{
    // Who may ask: the Shell role (checked for every request in Handle) and a connection that
    // attached, so that the lists it acts on were sent to it.
    if (!client->shell_attached)
    {
        return Failure(ErrorCode::BadMessage, "attach first");
    }
    if (!Wire::ValidShellAction(action))
    {
        return Failure(ErrorCode::BadMessage, "bad action");
    }
    switch (action.action)
    {
    case Wire::ActionOpenWindow:
    case Wire::ActionQuit:
    {
        // An app that has stopped answering is sent nothing it would not read.
        Client* app = FindApp(action.app);
        if (app != nullptr && !app->unresponsive)
        {
            if (action.action == Wire::ActionOpenWindow)
            {
                app->asked_at = m_now;
                QueueBare(app, Opcode::OpenWindow, 0);
            }
            else
            {
                AskToQuit(app);
            }
        }
        return Fault();
    }
    case Wire::ActionForceQuit:
        ForceQuit(action.app);
        return Fault();
    case Wire::ActionLock:
        CloseForLock();
        return Fault();
    case Wire::ActionNotifyActivated:
    {
        // As a choice from a menu: one that does not read is not given more.
        Client* app = FindApp(action.app);
        if (app != nullptr && !app->unresponsive && app->out.size() < Wire::MaxQueuedOutput / 2)
        {
            Queue(app, 0, Wire::NotifyActivated{action.value});
        }
        return Fault();
    }
    default:
        break;
    }
    if (action.action == Wire::ActionActivate)
    {
        const Surf* surf = FindById(action.window);
        if (surf != nullptr && surf->role == Wire::RoleWindow)
        {
            surf->client->asked_at = m_now;
        }
    }
    if (m_observer != nullptr)
    {
        m_observer->ShellActed(action);
    }
    return Fault();
}

Server::Fault Server::OnSetIconRect(Client* client, const Wire::SetIconRect& request)
{
    if (!client->shell_attached)
    {
        return Failure(ErrorCode::BadMessage, "attach first");
    }
    if (!Wire::ValidSetIconRect(request))
    {
        return Failure(ErrorCode::BadMessage, "bad icon rectangle");
    }
    // The app may have gone since the shell last looked.
    Client* app = FindApp(request.app);
    if (app == nullptr)
    {
        return Fault();
    }
    if (request.width == 0 || request.height == 0)
    {
        app->has_icon = false;
        return Fault();
    }
    if (!app->has_icon)
    {
        size_t held = 0;
        for (const auto& entry : m_clients)
        {
            held += entry.second->has_icon ? 1 : 0;
        }
        if (held >= Wire::MaxIconRects)
        {
            return Fault();
        }
    }
    app->has_icon = true;
    app->icon = Graphics::Rectangle{request.x, request.y, request.width, request.height};
    return Fault();
}

// Menus (M42 1.6, D8). A list is sent as MenuBegin, `count` MenuItem and MenuEnd; only a complete
// one replaces the client's list, so a client keeps at most two, each at most MaxMenuItems long.

Server::Fault Server::OnMenuBegin(Client* client, const Wire::MenuBegin& begin)
{
    if (!Wire::ValidMenuBegin(begin))
    {
        return Failure(ErrorCode::BadMessage, "bad menu count");
    }
    Client::MenuBuild& build = client->menu_build;
    build.active = true;
    build.serial = begin.serial;
    build.count = begin.count;
    build.titles = 0;
    build.max_menu = 0;
    build.items.clear();
    build.items.reserve(begin.count);
    return Fault();
}

Server::Fault Server::OnMenuItem(Client* client, const Wire::MenuItem& item)
{
    Client::MenuBuild& build = client->menu_build;
    if (!build.active || item.serial != build.serial)
    {
        return Failure(ErrorCode::BadMessage, "menu item of no list");
    }
    if (!Wire::ValidMenuItem(item))
    {
        return Failure(ErrorCode::BadMessage, "bad menu item");
    }
    if (build.items.size() >= build.count || item.index != build.items.size())
    {
        return Failure(ErrorCode::BadMessage, "menu item out of order");
    }
    if (item.menu == 0)
    {
        if (++build.titles > Wire::MaxMenus)
        {
            return Failure(ErrorCode::BadMessage, "too many menus");
        }
    }
    else
    {
        build.max_menu = std::max(build.max_menu, item.menu);
    }
    build.items.push_back(item);
    return Fault();
}

Server::Fault Server::OnMenuEnd(Client* client, const Wire::MenuEnd& end)
{
    Client::MenuBuild& build = client->menu_build;
    if (!build.active || end.serial != build.serial || build.items.size() != build.count)
    {
        return Failure(ErrorCode::BadMessage, "menu list incomplete");
    }
    if (build.max_menu > build.titles)
    {
        return Failure(ErrorCode::BadMessage, "item of a menu with no title");
    }
    Client::MenuList& list = client->menu;
    list.items.swap(build.items);
    list.serial = build.serial;
    list.generation = ++m_menu_generation;
    list.states = 0;
    build.active = false;
    build.items.clear();
    return Fault();
}

namespace
{

// A state is for the first item with the id; the shell's copy follows the same rule.
bool SetMenuFlags(std::vector<Wire::MenuItem>* items, uint32_t id, uint32_t flags)
{
    for (Wire::MenuItem& item : *items)
    {
        if (item.id == id && item.kind != Wire::MenuKindSeparator)
        {
            const bool changed = item.flags != flags;
            item.flags = flags;
            return changed;
        }
    }
    return false;
}

} // namespace

Server::Fault Server::OnMenuState(Client* client, const Wire::MenuState& state)
{
    if (!Wire::ValidMenuState(state))
    {
        return Failure(ErrorCode::BadMessage, "bad menu flags");
    }
    // A state for a list that was replaced meanwhile is not an error: the client could not know.
    if (client->menu.generation != 0 && state.serial == client->menu.serial &&
        SetMenuFlags(&client->menu.items, state.id, state.flags))
    {
        ++client->menu.states;
    }
    // A client that gives its next list the serial of the last one means both.
    if (client->menu_build.active && state.serial == client->menu_build.serial)
    {
        SetMenuFlags(&client->menu_build.items, state.id, state.flags);
    }
    return Fault();
}

bool Server::OwnsKeyboard(const Client* client) const
{
    const auto found = m_surfaces.find(m_focused);
    return found != m_surfaces.end() && found->second->client == client;
}

// Focus moves between a key and the request it caused, so a request without the keyboard is
// ignored, not an error (I3).
Server::Fault Server::OnClipboardSet(Client* client, const Wire::ClipboardSet& chunk)
{
    // A drag needs no keyboard focus: the press it names is what Start checked.
    if ((chunk.flags & Wire::ClipboardDrag) != 0)
    {
        if (!Wire::ValidDragChunk(chunk))
        {
            return Failure(ErrorCode::BadMessage, "bad drag chunk");
        }
        m_drag.Content(client->id, chunk, m_now);
        return Fault();
    }
    if (!Wire::ValidClipboardChunk(chunk))
    {
        return Failure(ErrorCode::BadMessage, "bad clipboard chunk");
    }
    // A closed screen's keyboard is the greeter's, which is not the session's user.
    if (!OwnsKeyboard(client) || Closed())
    {
        m_clipboard.Abandon(client->id);
        return Fault();
    }
    m_clipboard.Set(client->id, chunk, m_now);
    return Fault();
}

Server::Fault Server::OnClipboardGet(Client* client, const Wire::ClipboardGet& get)
{
    if (!OwnsKeyboard(client) || Closed())
    {
        return Fault();
    }
    client->clipboard_send = {true, get.serial, 0, m_clipboard.Generation()};
    return Fault();
}

bool Server::PumpClipboard(Client* client)
{
    Client::ClipboardSend& send = client->clipboard_send;
    if (!send.active)
    {
        return false;
    }
    if (send.generation != m_clipboard.Generation())
    {
        send.generation = m_clipboard.Generation();
        send.offset = 0;
    }
    return PumpChunks(client, send.serial,
                      static_cast<uint32_t>(m_clipboard.Kind()) << Wire::ClipboardKindShift,
                      m_clipboard.Bytes(), &send.offset, &send.active);
}

bool Server::PumpChunks(Client* client, uint32_t serial, uint32_t flags, const std::string& text,
                        size_t* offset, bool* active)
{
    if (client->doomed || client->unresponsive)
    {
        return false;
    }
    bool queued = false;
    while (client->out.size() + Wire::MaxMessageSize <= Wire::MaxQueuedOutput / 2)
    {
        Wire::ClipboardSet body = {};
        body.serial = serial;
        const size_t take = std::min<size_t>(Wire::ClipboardChunkLength, text.size() - *offset);
        body.length = static_cast<uint32_t>(take);
        memcpy(body.text, text.data() + *offset, take);
        const bool last = *offset + take == text.size();
        body.flags =
            (*offset == 0 ? Wire::ClipboardFirst : 0U) | (last ? Wire::ClipboardLast : 0U) | flags;
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::EncodeRelayed(0, body, message, sizeof(message));
        if (size == 0 || !Append(client, Opcode::ClipboardData, 0, message, size))
        {
            *active = false;
            return queued;
        }
        queued = true;
        *offset += take;
        if (last)
        {
            *active = false;
            return true;
        }
    }
    return queued;
}

Server::Fault Server::OnAppMenuChoose(Client* client, const Wire::AppMenuChoose& choose)
{
    if (!client->shell_attached)
    {
        return Failure(ErrorCode::BadMessage, "attach first");
    }
    // The app may have gone, or its list changed under the pointer (I12): what the shell chose
    // from is not what the app shows now.
    Client* app = FindApp(choose.app);
    if (app == nullptr || app->menu.generation == 0 || choose.serial != app->menu.serial)
    {
        return Fault();
    }
    // With a serial the client reused, the id is what tells the list it chose from: only an item
    // that is there and enabled is chosen.
    bool offered = false;
    for (const Wire::MenuItem& item : app->menu.items)
    {
        offered =
            offered || (item.id == choose.id && item.menu != 0 && item.kind == Wire::MenuKindItem &&
                        (item.flags & Wire::MenuEnabled) != 0);
    }
    if (!offered)
    {
        return Fault();
    }
    // One that does not read is not given more: a choice never dooms the app.
    if (app->unresponsive || app->out.size() >= Wire::MaxQueuedOutput / 2)
    {
        return Fault();
    }
    Queue(app, 0, Wire::MenuChosen{choose.serial, choose.id});
    return Fault();
}

// Notifications (M42 1.9). What a client sends is bounded by its own rate before anything is kept,
// and what is kept by the ring, so that no client fills the shell's queue or the server's memory.

Server::Fault Server::OnNotify(Client* client, const Wire::Notify& notify)
{
    if (!Wire::ValidNotify(notify))
    {
        return Failure(ErrorCode::BadMessage, "bad notification");
    }
    constexpr int64_t Whole = 1000;
    constexpr int64_t Capacity = int64_t{Wire::NoticeBurst} * Whole;
    // NoticesPerSecond per second is that many thousandths per millisecond.
    if (client->notice_at >= 0)
    {
        client->notice_tokens =
            std::min(Capacity, client->notice_tokens +
                                   (m_now - client->notice_at) * int64_t{Wire::NoticesPerSecond});
    }
    client->notice_at = m_now;
    if (client->notice_tokens < Whole)
    {
        ++m_notices_dropped;
        return Fault();
    }
    client->notice_tokens -= Whole;
    Wire::Notify kept = notify;
    if (!client->captured && !ShowFolderPermitted(HeldRoles(client)))
    {
        kept.flags &= ~(Wire::NoticeShowFolder | Wire::NoticeShowFile);
    }
    if ((notify.flags & Wire::NoticeReplaces) != 0)
    {
        for (Notice& waiting : m_notices)
        {
            if (waiting.app == client->id && waiting.body.id == notify.id)
            {
                waiting.body = kept;
                return Fault();
            }
        }
    }
    if (m_notices.size() >= Wire::MaxPendingNotices)
    {
        m_notices.pop_front();
        ++m_notices_dropped;
    }
    m_notices.push_back({client->id, kept});
    return Fault();
}

const Server::Notice* Server::NoticeFront() const
{
    return m_notices.empty() ? nullptr : &m_notices.front();
}

void Server::PopNotice()
{
    if (!m_notices.empty())
    {
        m_notices.pop_front();
    }
}

size_t Server::NoticeCount() const
{
    return m_notices.size();
}

uint64_t Server::NoticesDropped() const
{
    return m_notices_dropped;
}

// Settings (M44 1.6): the role is checked before this runs, and the text again here, so that what
// reaches the shell is a bounded key and value whoever sent it (I16).

Server::Fault Server::OnSettingSet(Client* client, const Wire::SettingSet& set)
{
    if (!Wire::ValidSetting(set))
    {
        return Failure(ErrorCode::BadMessage, "bad setting");
    }
    m_settings.Accept(client->id, set, m_now);
    return Fault();
}

Server::Fault Server::OnSettingValue(const Wire::SettingValue& value)
{
    if (!Wire::ValidSettingValue(value))
    {
        return Failure(ErrorCode::BadMessage, "bad setting value");
    }
    uint32_t asker = 0;
    uint32_t asker_serial = 0;
    // A number that is not pending (late, or the shell's own change) is still the shell's value.
    const bool asked = m_settings.Answer(value.serial, &asker, &asker_serial);
    for (const auto& entry : m_clients)
    {
        Client* client = entry.second.get();
        if (!client->greeted || client->doomed || client->unresponsive ||
            !m_roles.Holds(client->process, Session::RoleSettings) ||
            client->out.size() + Wire::MaxMessageSize > Wire::MaxQueuedOutput / 2)
        {
            continue;
        }
        Wire::SettingValue body = value;
        body.serial = asked && client->id == asker ? asker_serial : 0;
        uint8_t message[Wire::MaxMessageSize];
        const size_t size = Wire::EncodeRelayed(0, body, message, sizeof(message));
        if (size != 0)
        {
            Append(client, Opcode::SettingChanged, 0, message, size);
        }
    }
    return Fault();
}

const SettingsRelay::Ask* Server::SettingUnsent() const
{
    return m_settings.Unsent();
}

void Server::MarkSettingSent()
{
    m_settings.MarkSent();
}

size_t Server::SettingsUnsent() const
{
    return m_settings.UnsentCount();
}

size_t Server::SettingsPending() const
{
    return m_settings.Count();
}

uint64_t Server::SettingsDropped() const
{
    return m_settings.Dropped();
}

// Shortcuts (M42 1.4): the shell names keys; the compositor only matches them. A key the window
// table takes is the policy's, and a refused registration is not an error: the shell is told
// nothing and the count is for the log.

Server::Fault Server::OnRegisterShortcut(Client* client, const Wire::RegisterShortcut& request)
{
    if (!client->shell_attached)
    {
        return Failure(ErrorCode::BadMessage, "attach first");
    }
    if (!Wire::ValidShortcut(request))
    {
        return Failure(ErrorCode::BadMessage, "bad shortcut");
    }
    if (Wm::IsTableKey(static_cast<uint16_t>(request.code), request.modifiers))
    {
        ++m_shortcuts_refused;
        return Fault();
    }
    Client::ShortcutEntry* own = nullptr;
    for (Client::ShortcutEntry& entry : client->shortcuts)
    {
        if (entry.code == request.code && entry.modifiers == request.modifiers &&
            entry.id != request.id)
        {
            ++m_shortcuts_refused;
            return Fault();
        }
        if (entry.id == request.id)
        {
            own = &entry;
        }
    }
    if (own == nullptr && client->shortcuts.size() >= Wire::MaxShortcuts)
    {
        ++m_shortcuts_refused;
        return Fault();
    }
    const Client::ShortcutEntry entry = {request.id, request.code, request.modifiers,
                                         request.flags};
    if (own != nullptr)
    {
        *own = entry;
    }
    else
    {
        client->shortcuts.push_back(entry);
    }
    return Fault();
}

bool Server::MatchShortcut(uint16_t code, uint32_t modifiers, uint32_t* id, uint32_t* flags) const
{
    const Client* shell = FindClient(ShellClient());
    if (shell == nullptr)
    {
        return false;
    }
    for (const Client::ShortcutEntry& entry : shell->shortcuts)
    {
        if (entry.code == code && entry.modifiers == modifiers)
        {
            *id = entry.id;
            *flags = entry.flags;
            return true;
        }
    }
    return false;
}

bool Server::SendShortcut(uint32_t id, uint32_t time_ms)
{
    Client* shell = FindClient(ShellClient());
    if (shell == nullptr || shell->unresponsive || shell->out.size() >= Wire::MaxQueuedOutput / 2)
    {
        return false;
    }
    Queue(shell, 0, Wire::Shortcut{id, time_ms});
    return true;
}

bool Server::SendBackgroundPress(int32_t x, int32_t y, uint32_t button, uint32_t modifiers)
{
    Client* shell = FindClient(ShellClient());
    if (shell == nullptr || shell->unresponsive || shell->out.size() >= Wire::MaxQueuedOutput / 2)
    {
        return false;
    }
    Queue(shell, 0, Wire::BackgroundPress{x, y, button, modifiers});
    return true;
}

size_t Server::ShortcutCount() const
{
    const Client* shell = FindClient(ShellClient());
    return shell == nullptr ? 0 : shell->shortcuts.size();
}

uint64_t Server::ShortcutsRefused() const
{
    return m_shortcuts_refused;
}

// The look (M42 1.12): checked by the wire, sent to every client as Theme when its part of it
// changed, and handed to the policy, which keeps the rest. The same look again does nothing.
Server::Fault Server::OnSetLook(Client* client, const Wire::SetLook& look)
{
    if (!client->shell_attached)
    {
        return Failure(ErrorCode::BadMessage, "attach first");
    }
    if (!Wire::ValidSetLook(look))
    {
        return Failure(ErrorCode::BadMessage, "bad look");
    }
    if (memcmp(&look, &m_look, sizeof(look)) == 0)
    {
        return Fault();
    }
    m_look = look;
    const uint32_t flags =
        ((look.flags & Wire::LookReduceMotion) != 0 ? Wire::ThemeFlagReduceMotion : 0) |
        (((look.flags & Wire::LookLayoutMask) >> Wire::LookLayoutShift)
         << Wire::ThemeFlagLayoutShift);
    if (look.theme != m_theme || look.accent != m_accent || flags != m_theme_flags)
    {
        SetTheme(look.theme, look.accent, flags);
    }
    if (m_observer != nullptr)
    {
        m_observer->ShellLooked(look);
    }
    return Fault();
}

bool Server::MenuOf(ClientId client, MenuInfo* info) const
{
    const Client* found = FindClient(client);
    if (found == nullptr || found->menu.generation == 0)
    {
        return false;
    }
    info->generation = found->menu.generation;
    info->serial = found->menu.serial;
    info->count = static_cast<uint32_t>(found->menu.items.size());
    info->states = found->menu.states;
    return true;
}

const Wire::MenuItem* Server::MenuItemOf(ClientId client, uint32_t index) const
{
    const Client* found = FindClient(client);
    if (found == nullptr || found->menu.generation == 0 || index >= found->menu.items.size())
    {
        return nullptr;
    }
    return &found->menu.items[index];
}

size_t Server::MenuBytesOf(ClientId client) const
{
    const Client* found = FindClient(client);
    return found == nullptr ? 0
                            : (found->menu.items.capacity() + found->menu_build.items.capacity()) *
                                  sizeof(Wire::MenuItem);
}

void Server::DropIconRects()
{
    for (const auto& entry : m_clients)
    {
        entry.second->has_icon = false;
    }
}

bool Server::IconRectOf(ClientId client, Graphics::Rectangle* rectangle) const
{
    const Client* found = FindClient(client);
    if (found == nullptr || !found->has_icon)
    {
        return false;
    }
    *rectangle = found->icon;
    return true;
}

ClientId Server::ShellClient() const
{
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (client->shell_attached && !client->doomed && IsShell(client))
        {
            return client->id;
        }
    }
    return 0;
}

ClientId Server::TasksClient() const
{
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (client->tasks_attached && !client->doomed && HoldsRole(client, Session::RoleTasks))
        {
            return client->id;
        }
    }
    return 0;
}

ClientId Server::ClientOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? 0 : surf->client->id;
}

bool Server::Granted(uint64_t process) const
{
    return process != 0 && m_roles.AppOf(process) != nullptr;
}

void Server::AppsOf(std::vector<AppInfo>* apps) const
{
    apps->clear();
    for (const auto& entry : m_clients)
    {
        const Client* client = entry.second.get();
        if (FindApp(client->id) == nullptr)
        {
            continue;
        }
        const char* granted = m_roles.AppOf(client->process);
        const bool launched = client->process != 0 && granted != nullptr;
        uint32_t windows = 0;
        for (const auto& surf : client->surfaces)
        {
            windows += surf->role == Wire::RoleWindow && surf->mapped ? 1 : 0;
        }
        if (windows == 0 && client->app_flags == 0 && !launched)
        {
            continue;
        }
        AppInfo info = {};
        info.client = client->id;
        info.process = client->process;
        info.windows = windows;
        // A name `desktop` gave is the program's; what the program says of itself is only a name
        // (D10), and `launched` is what tells them apart.
        Wire::CopyString(info.app_id, Wire::AppIdLength, launched ? granted : client->app_id);
        info.flags =
            (client->unresponsive ? Wire::ShellAppUnresponsive : 0) |
            ((client->app_flags & Wire::AppOpensWindows) != 0 ? Wire::ShellAppOpensWindows : 0) |
            (launched ? Wire::ShellAppLaunched : 0) |
            ((client->app_flags & Wire::AppQuitsWithLastWindow) != 0
                 ? Wire::ShellAppQuitsWithLastWindow
                 : 0) |
            (client->attention ? Wire::ShellAppAttention : 0) |
            (!client->menu.items.empty() ? Wire::ShellAppHasMenus : 0);
        apps->push_back(info);
    }
}

void Server::WindowsOf(ClientId client, std::vector<SurfaceId>* windows) const
{
    windows->clear();
    const Client* found = FindClient(client);
    if (found == nullptr)
    {
        return;
    }
    for (const auto& surf : found->surfaces)
    {
        if (surf->role == Wire::RoleWindow && surf->mapped)
        {
            windows->push_back(surf->id);
        }
    }
}

bool Server::SendEvent(ClientId client, Opcode opcode, uint32_t object, const uint8_t* message,
                       size_t size)
{
    Client* found = FindClient(client);
    return found != nullptr && Append(found, opcode, object, message, size);
}

bool Server::FocusOnMap(SurfaceId window, SurfaceId focused)
{
    const Surf* surf = FindById(window);
    if (surf == nullptr)
    {
        return true;
    }
    Client* client = surf->client;
    const bool first = client->windows_taken++ == 0;
    const Surf* having = focused != 0 ? FindById(focused) : nullptr;
    const auto allows = [having](const GrantTime& entry, bool by_user)
    {
        return by_user || (entry.focused_asker != 0 && having != nullptr &&
                           static_cast<uint64_t>(having->client->process) == entry.focused_asker);
    };
    const auto current = [this, client](const GrantTime& entry)
    { return entry.process == client->process && m_now - entry.at <= FirstWindowFocusMs; };
    bool take = false;
    // Each window a process maps uses up one delivery, whoever has the focus.
    const auto delivery =
        std::find_if(m_grant_times.begin(), m_grant_times.end(), [&current](const GrantTime& entry)
                     { return entry.delivery && current(entry); });
    if (delivery != m_grant_times.end())
    {
        take = allows(*delivery, delivery->by_user);
        m_grant_times.erase(delivery);
    }
    // The Full Disk Access dialog shows above what asked for it (folder-grants.md D8).
    if (ShellClient() == 0 || focused == 0 || surf->guarded)
    {
        return true;
    }
    if (having != nullptr && having->client == client)
    {
        return true;
    }
    if (first)
    {
        for (const GrantTime& entry : m_grant_times)
        {
            take = take || (!entry.delivery && current(entry) &&
                            allows(entry, m_roles.ByUser(client->process)));
        }
    }
    if (take)
    {
        return true;
    }
    // A program the focused app started (the editor's Run) is the user's own doing.
    if (first && having != nullptr && client->process != 0 && having->client->process != 0 &&
        m_now - client->connected_at <= FirstWindowFocusMs &&
        StartedBy(client->process, having->client->process))
    {
        return true;
    }
    if (client->asked_at >= 0 && m_now - client->asked_at <= AskedFocusMs)
    {
        return true;
    }
    client->attention = true;
    return false;
}

// The one place that tells the shell its layer is over, at most once: the surface stays, mapped no
// more and ignoring every request but DestroySurface, as an ended popup does.
void Server::EndLayer(Surf* surf)
{
    if (surf->role != Wire::RoleLayer || surf->ended)
    {
        return;
    }
    surf->ended = true;
    if (m_shell_focus == surf->id)
    {
        m_shell_focus = 0;
    }
    if (surf->mapped)
    {
        UnmapLayer(surf);
    }
    ClearPending(surf, true);
    DetachCurrent(surf);
    surf->attach_pending = false;
    surf->layer_next_set = false;
    surf->damage.clear();
    surf->damage_requests = 0;
    surf->opaque_pending = false;
    surf->frame_pending = false;
    surf->motion_pending = false;
    if (!surf->client->tearing)
    {
        QueueBare(surf->client, Opcode::LayerDone, surf->number);
    }
}

void Server::EndLayers(LayerEnd which)
{
    std::vector<Surf*> ending;
    for (const auto& entry : m_surfaces)
    {
        Surf* surf = entry.second;
        if (surf->role != Wire::RoleLayer || !surf->mapped || surf->ended || !surf->layer_set)
        {
            continue;
        }
        const uint32_t kind = surf->layer.layer;
        const bool dismissable = (surf->layer.flags & Wire::LayerDismissable) != 0;
        bool ends = false;
        switch (which)
        {
        case LayerEnd::Dismissable:
            ends = dismissable;
            break;
        case LayerEnd::Modals:
            ends = dismissable && kind == Wire::LayerModal;
            break;
        case LayerEnd::Unresponsive:
            ends = surf->client->unresponsive &&
                   (kind == Wire::LayerModal || kind == Wire::LayerPopover);
            break;
        }
        if (ends)
        {
            ending.push_back(surf);
        }
    }
    for (Surf* surf : ending)
    {
        EndLayer(surf);
    }
}

// The popups and tooltips of every layer but `keep`: a modal layer took the keyboard.
void Server::EndPopupsOfOtherLayers(const Surf* keep)
{
    for (const auto& entry : m_clients)
    {
        for (const auto& surf : entry.second->surfaces)
        {
            if (!IsPopup(surf.get()) || !surf->placed || surf->ended)
            {
                continue;
            }
            const Surf* owner = RootOf(surf.get());
            if (owner != nullptr && owner->role == Wire::RoleLayer && owner != keep)
            {
                EndPopup(surf.get());
            }
        }
    }
}

// Whether a popup or tooltip whose parent is `layer` may open now (M42 1.3): not during a grab or a
// view, not while another modal layer holds the keyboard, and a popup (not a tooltip) only on a
// layer that can take the keyboard.
bool Server::LayerParentAllowsPopup(const Surf* popup, const Surf* layer) const
{
    if (!layer->mapped || layer->ended || !layer->layer_set || m_layer_popups_blocked ||
        !LayerShown(layer))
    {
        return false;
    }
    if (const SurfaceId modal = ModalLayer(); modal != 0 && modal != layer->id)
    {
        return false;
    }
    return popup->role != Wire::RolePopup || layer->layer.keyboard >= Wire::KeyboardOnDemand;
}

void Server::SetLayerPopupsBlocked(bool blocked)
{
    m_layer_popups_blocked = blocked;
}

SurfaceId Server::TopLayerWithKeyboard(uint32_t kind) const
{
    const Surf* top = nullptr;
    for (const auto& entry : m_surfaces)
    {
        const Surf* surf = entry.second;
        if (surf->role == Wire::RoleLayer && surf->mapped && !surf->ended && surf->layer_set &&
            surf->layer.layer == kind && surf->layer.keyboard == Wire::KeyboardWhileMapped &&
            !surf->client->unresponsive &&
            (kind != Wire::LayerLock || HoldsRole(surf->client, Session::RoleLock)) &&
            (top == nullptr || surf->layer_order > top->layer_order))
        {
            top = surf;
        }
    }
    return top != nullptr ? top->id : 0;
}

SurfaceId Server::ModalLayer() const
{
    return TopLayerWithKeyboard(Wire::LayerModal);
}

SurfaceId Server::PopoverWithKeyboard() const
{
    return TopLayerWithKeyboard(Wire::LayerPopover);
}

SurfaceId Server::PopupLayerParent() const
{
    const Surf* newest = nullptr;
    const Surf* layer = nullptr;
    for (const auto& entry : m_surfaces)
    {
        const Surf* surf = entry.second;
        if (surf->role != Wire::RolePopup || !surf->mapped || surf->ended || !surf->placed)
        {
            continue;
        }
        const Surf* parent = FindById(surf->parent);
        if (parent != nullptr && parent->role == Wire::RoleLayer && parent->mapped &&
            !parent->ended && parent->layer_set && LayerShown(parent) &&
            !parent->client->unresponsive && parent->layer.keyboard >= Wire::KeyboardOnDemand &&
            (newest == nullptr || surf->id > newest->id))
        {
            newest = surf;
            layer = parent;
        }
    }
    return layer != nullptr ? layer->id : 0;
}

SurfaceId Server::LockKeyboardOwner() const
{
    const Surf* newest = nullptr;
    const Surf* layer = nullptr;
    for (const auto& entry : m_surfaces)
    {
        const Surf* surf = entry.second;
        if (surf->role != Wire::RolePopup || !surf->mapped || surf->ended || !surf->placed)
        {
            continue;
        }
        const Surf* parent = FindById(surf->parent);
        if (parent != nullptr && IsLockLayer(parent) && parent->mapped && !parent->ended &&
            HoldsRole(parent->client, Session::RoleLock) && !parent->client->unresponsive &&
            parent->layer.keyboard >= Wire::KeyboardOnDemand &&
            (newest == nullptr || surf->id > newest->id))
        {
            newest = surf;
            layer = parent;
        }
    }
    return layer != nullptr ? layer->id : TopLayerWithKeyboard(Wire::LayerLock);
}

bool Server::ScreenWhole() const
{
    if (m_has_channel && !m_session_told)
    {
        return false;
    }
    if (m_phase != Session::SessionPhase::Active)
    {
        return LockKeyboardOwner() != 0;
    }
    for (const auto& entry : m_surfaces)
    {
        const Surf* surf = entry.second;
        if (surf->role == Wire::RoleLayer && surf->layer.layer == Wire::LayerBar && surf->mapped &&
            !surf->ended)
        {
            return true;
        }
    }
    return false;
}

SurfaceId Server::ShellFocusLayer() const
{
    const Surf* surf = FindById(m_shell_focus);
    return surf != nullptr && surf->mapped && !surf->client->unresponsive ? surf->id : 0;
}

void Server::ReturnShellFocus()
{
    m_shell_focus = 0;
}

uint32_t Server::LayerFlagsOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->role == Wire::RoleLayer && surf->layer_set ? surf->layer.flags
                                                                               : 0;
}

// Seat

void Server::PushAction(SeatAction::Kind kind, SurfaceId surface)
{
    if (kind == SeatAction::Kind::Removed)
    {
        m_drag.SurfaceRemoved(surface);
    }
    if (kind == SeatAction::Kind::Refresh)
    {
        if (!m_actions.empty() && m_actions.back().kind == SeatAction::Kind::Refresh)
        {
            return;
        }
    }
    else
    {
        for (const SeatAction& queued : m_actions)
        {
            if (queued.kind == kind && queued.surface == surface)
            {
                return;
            }
        }
    }
    m_actions.push_back(SeatAction{kind, surface});
}

void Server::ApplySeatActions(Seat* seat)
{
    m_seat = seat;
    if (m_injection_release)
    {
        m_injection_release = false;
        m_injecting_now = true;
        m_injector.Release(*seat, static_cast<uint32_t>(m_ui));
        m_injecting_now = false;
    }
    while (!m_actions.empty())
    {
        const SeatAction action = m_actions.front();
        m_actions.pop_front();
        if (action.kind == SeatAction::Kind::Refresh)
        {
            seat->Refresh();
            continue;
        }
        seat->SurfaceRemoved(action.surface);
    }
}

bool Server::SeatActionsPending() const
{
    return !m_actions.empty() || m_injection_release;
}

void Server::SetObserver(WindowObserver* observer)
{
    m_observer = observer;
}

SurfaceId Server::NextSurfaceId()
{
    do
    {
        m_last_surface = m_last_surface == UINT32_MAX ? 1 : m_last_surface + 1;
    } while (m_surfaces.count(m_last_surface) != 0);
    return m_last_surface;
}

SurfaceId Server::SurfaceAt(int32_t x, int32_t y) const
{
    const auto found = m_nodes.find(m_scene->NodeAt(x, y));
    if (found == m_nodes.end() || !found->second->mapped ||
        (Closed() && !IsLockSurface(found->second->id)))
    {
        return 0;
    }
    return found->second->id;
}

bool Server::IsLockSurface(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    if (surf == nullptr)
    {
        return false;
    }
    return IsPopup(surf) ? PopupSceneLayer(surf) == Layer::Lock : IsLockLayer(surf);
}

bool Server::SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) const
{
    const Surf* surf = FindById(surface);
    if (surf == nullptr)
    {
        return false;
    }
    *x = surf->x;
    *y = surf->y;
    return true;
}

void Server::PlaceSurface(SurfaceId surface, int32_t x, int32_t y)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || surf->role != Wire::RoleWindow)
    {
        return;
    }
    const int32_t at_x = ClampPosition(x);
    const int32_t at_y = ClampPosition(y);
    if ((at_x != surf->x || at_y != surf->y) && surf->mapped)
    {
        EndChildrenOf(surf);
    }
    surf->x = at_x;
    surf->y = at_y;
    m_scene->SetPosition(surf->node, at_x, at_y);
    PushAction(SeatAction::Kind::Refresh, 0);
}

void Server::RequestClose(SurfaceId surface)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || surf->role != Wire::RoleWindow)
    {
        return;
    }
    surf->close_wanted = true;
}

bool Server::SurfaceUnresponsive(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->client->unresponsive;
}

bool Server::ForceQuitWindow(SurfaceId surface)
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && ForceQuit(surf->client->id);
}

bool Server::ForceQuit(ClientId client)
{
    Client* found = FindClient(client);
    // The shell's ShellApp may be older than the last answer: asked again here, at the moment the
    // process is to die (the second check).
    if (found == nullptr || !found->greeted || !found->unresponsive)
    {
        return false;
    }
    // A process with a role is `desktop`'s to end (I5), whatever the connection says.
    if (m_roles.Of(found->process) != 0)
    {
        return false;
    }
    // By what the kernel attested at accept, never by a number the shell or the client sent.
    if (Session::RefusesForceQuit(found->service, found->user, found->real_user, found->set_id))
    {
        m_transport->ForceQuitRefused(found->id);
        return false;
    }
    if (!m_transport->Kill(found->id))
    {
        return false;
    }
    m_force_quits[m_force_quit_next++ % MaxForceQuitsKept] = found->process;
    Terminate(found, false, ErrorCode::LimitExceeded, "");
    return true;
}

bool Server::TakeForceQuit(uint64_t process)
{
    if (process == 0 || std::find(std::begin(m_force_quits), std::end(m_force_quits), process) ==
                            std::end(m_force_quits))
    {
        return false;
    }
    std::replace(std::begin(m_force_quits), std::end(m_force_quits), process, uint64_t{0});
    return true;
}

const char* Server::AppIdOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? "" : surf->client->app_id;
}

bool Server::ArgbOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->current != nullptr &&
           surf->current->format == Wire::FormatPremultipliedArgb;
}

// Delivery

void Server::SendPointerEnter(SurfaceId surface, int32_t x, int32_t y)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip)
    {
        return;
    }
    FlushMotion(surf);
    Wire::PointerEnter body = {};
    body.x = x;
    body.y = y;
    Queue(surf->client, surf->number, body);
}

void Server::SendPointerLeave(SurfaceId surface)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip)
    {
        return;
    }
    FlushMotion(surf);
    QueueBare(surf->client, Opcode::PointerLeave, surf->number);
}

void Server::SendPointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip ||
        surf->client->unresponsive)
    {
        return;
    }
    surf->motion_pending = true;
    surf->motion_x = x;
    surf->motion_y = y;
    surf->motion_time = time_ms;
}

void Server::SendPointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                               uint32_t modifiers)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip ||
        GuardBlocks(surf, InjectedKey(0)))
    {
        return;
    }
    FlushMotion(surf);
    if (pressed)
    {
        surf->client->popups_blocked = false;
    }
    Wire::PointerButton body = {};
    body.button = button;
    body.pressed = pressed ? 1 : 0;
    body.time = time_ms;
    body.modifiers = modifiers;
    Queue(surf->client, surf->number, body);
}

void Server::SendPointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                               uint32_t time_ms)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip ||
        GuardBlocks(surf, InjectedKey(0)))
    {
        return;
    }
    FlushMotion(surf);
    Wire::PointerScroll body = {};
    body.horizontal = horizontal;
    body.vertical = vertical;
    body.time = time_ms;
    Queue(surf->client, surf->number, body);
}

void Server::SendKeyEnter(SurfaceId surface, uint32_t modifiers)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || !TakesKeys(surf))
    {
        return;
    }
    m_focused = surface;
    if (surf->role == Wire::RoleWindow)
    {
        surf->client->attention = false;
    }
    FlushMotion(surf);
    Wire::KeyEnter body = {};
    body.modifiers = modifiers;
    Queue(surf->client, surf->number, body);
}

void Server::SendKeyLeave(SurfaceId surface)
{
    Surf* surf = FindById(surface);
    if (m_focused == surface)
    {
        m_focused = 0;
    }
    if (surf == nullptr || !surf->mapped || !TakesKeys(surf))
    {
        return;
    }
    EndChildrenOf(surf);
    FlushMotion(surf);
    QueueBare(surf->client, Opcode::KeyLeave, surf->number);
}

void Server::SendKey(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
                     uint32_t time_ms)
{
    EndTooltips();
    Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->mapped || !TakesKeys(surf) ||
        GuardBlocks(surf, InjectedKey(code)))
    {
        return;
    }
    FlushMotion(surf);
    if (kind == KeyKind::Press)
    {
        surf->client->popups_blocked = false;
    }
    Wire::Key body = {};
    body.code = code;
    body.kind = static_cast<uint32_t>(kind);
    body.modifiers = modifiers;
    body.time = time_ms;
    Queue(surf->client, surf->number, body);
}

// State

size_t Server::ClientCount() const
{
    return m_clients.size();
}

uint64_t Server::ClientsGone() const
{
    return m_gone;
}

bool Server::HasClient(ClientId client) const
{
    return FindClient(client) != nullptr;
}

bool Server::Greeted(ClientId client) const
{
    const Client* found = FindClient(client);
    return found != nullptr && found->greeted;
}

bool Server::Unresponsive(ClientId client) const
{
    const Client* found = FindClient(client);
    return found != nullptr && found->unresponsive;
}

size_t Server::SurfaceCount(ClientId client) const
{
    const Client* found = FindClient(client);
    return found == nullptr ? 0 : found->surfaces.size();
}

size_t Server::BufferCount(ClientId client) const
{
    const Client* found = FindClient(client);
    return found == nullptr ? 0 : found->buffers.size();
}

uint64_t Server::MappedBytes(ClientId client) const
{
    const Client* found = FindClient(client);
    return found == nullptr ? 0 : found->mapped_bytes;
}

size_t Server::QueuedBytes(ClientId client) const
{
    const Client* found = FindClient(client);
    return found == nullptr ? 0 : found->out.size();
}

size_t Server::TotalBuffers() const
{
    return m_total_buffers;
}

SurfaceId Server::FindSurface(ClientId client, uint32_t number) const
{
    Client* found = FindClient(client);
    if (found == nullptr)
    {
        return 0;
    }
    const Surf* surf = FindSurf(*found, number);
    return surf == nullptr ? 0 : surf->id;
}

bool Server::SurfaceExists(SurfaceId surface) const
{
    return FindById(surface) != nullptr;
}

NodeId Server::NodeOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? 0 : surf->node;
}

bool Server::IsMapped(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->mapped;
}

uint32_t Server::CurrentBuffer(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr || surf->current == nullptr ? 0 : surf->current->number;
}

uint32_t Server::PendingBuffer(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr || surf->pending == nullptr ? 0 : surf->pending->number;
}

bool Server::HasPendingAttach(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->attach_pending;
}

bool Server::FramePending(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->frame_wanted;
}

const char* Server::TitleOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? "" : surf->title;
}

void Server::SizeLimitsOf(SurfaceId surface, uint32_t limits[4]) const
{
    const Surf* surf = FindById(surface);
    for (size_t index = 0; index < 4; ++index)
    {
        limits[index] = surf == nullptr ? 0 : surf->limits[index];
    }
}

uint32_t Server::PointerShapeOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? static_cast<uint32_t>(Wire::PointerShape::Arrow) : surf->shape;
}

bool Server::TakeFullscreen(SurfaceId surface, bool* on)
{
    Surf* surf = FindById(surface);
    if (surf == nullptr || surf->fullscreen_request == 0)
    {
        return false;
    }
    *on = surf->fullscreen_request == 1;
    surf->fullscreen_request = 0;
    return true;
}

uint32_t Server::ConfigureSerial(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? 0 : surf->configure_serial;
}

uint32_t Server::RoleOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? 0 : surf->role;
}

bool Server::PopupEnded(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf != nullptr && surf->ended;
}

SurfaceId Server::ParentOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    return surf == nullptr ? 0 : surf->parent;
}

// The window or layer under a popup chain; null when the chain is broken.
const Server::Surf* Server::RootOf(const Surf* popup) const
{
    const Surf* surf = popup;
    // The bound stops a cycle.
    for (size_t depth = 0; surf != nullptr && depth <= m_surfaces.size(); ++depth)
    {
        surf = FindById(surf->parent);
        if (surf == nullptr || !IsPopup(surf))
        {
            return surf;
        }
    }
    return nullptr;
}

bool Server::IsAncestor(const Surf* ancestor, const Surf* popup) const
{
    const Surf* surf = popup;
    for (size_t depth = 0; surf != nullptr && depth <= m_surfaces.size(); ++depth)
    {
        surf = FindById(surf->parent);
        if (surf == ancestor)
        {
            return surf != nullptr;
        }
    }
    return false;
}

SurfaceId Server::PopupOwnerOf(SurfaceId surface) const
{
    const Surf* surf = FindById(surface);
    if (surf == nullptr || !IsPopup(surf))
    {
        return 0;
    }
    const Surf* root = RootOf(surf);
    return root != nullptr ? root->id : 0;
}

SurfaceId Server::FocusedSurface() const
{
    return m_focused;
}

} // namespace FeatherOS::Desktop

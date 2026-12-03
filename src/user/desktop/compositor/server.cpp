#include "user/desktop/compositor/server.h"

#include "user/desktop/wire/encoder.h"
#include "user/graphics/region.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

using Wire::ErrorCode;
using Wire::Opcode;

constexpr uint32_t ScaleThousandths = 1000;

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

bool Server::Accept(ClientId client, int64_t now)
{
    AdvanceTo(now);
    if (client == 0 || FindClient(client) != nullptr)
    {
        return false;
    }
    if (m_shutdown || m_clients.size() >= Wire::MaxClients)
    {
        Wire::Error body = {};
        body.code = static_cast<uint32_t>(ErrorCode::TooManyClients);
        Wire::CopyString(body.text, Wire::ErrorTextLength, "too many clients");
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
    m_clients[client] = std::move(created);
    return true;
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
            if (surf->role == Wire::RoleWindow)
            {
                QueueBare(client, Opcode::Close, surf->number);
            }
            else if (surf->placed)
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
    if (client->out.size() + size > Wire::MaxQueuedOutput)
    {
        client->doomed = true;
        return false;
    }
    client->tail_start = static_cast<int64_t>(client->out.size());
    client->tail_opcode = opcode;
    client->tail_object = object;
    client->out.insert(client->out.end(), data, data + size);
    return true;
}

template <typename Body> void Server::Queue(Client* client, uint32_t object, const Body& body)
{
    uint8_t message[Wire::MaxMessageSize];
    const size_t size = Wire::Encode(object, body, message, sizeof(message));
    if (size != 0)
    {
        Append(client, Body::Op, object, message, size);
    }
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
    if (client->tail_start >= 0 && client->tail_opcode == Opcode::PointerMotion &&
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
        }
        TryFlush(client);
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
        if (!surf->configure_wanted || surf->role != Wire::RoleWindow)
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
            if (surf->configure_wanted && surf->role == Wire::RoleWindow)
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
    welcome.max_surfaces = Wire::MaxSurfacesPerClient;
    welcome.max_buffers = Wire::MaxBuffersPerClient;
    welcome.max_buffer_side = Wire::MaxBufferSide;
    welcome.max_buffer_pixels = Wire::MaxBufferPixels;
    welcome.max_mapped_bytes = Wire::MaxMappedBytesPerClient;
    welcome.max_damage = Wire::MaxPendingDamage;
    Queue(client, 0, welcome);
    Wire::Output output = {};
    output.width = static_cast<uint32_t>(m_output_width);
    output.height = static_cast<uint32_t>(m_output_height);
    output.scale = ScaleThousandths;
    Queue(client, 0, output);
    Wire::Theme theme = {};
    theme.theme = m_theme;
    theme.accent = m_accent;
    theme.flags = m_theme_flags;
    Queue(client, 0, theme);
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
    }
    Wire::Output output = {};
    output.width = static_cast<uint32_t>(m_output_width);
    output.height = static_cast<uint32_t>(m_output_height);
    output.scale = ScaleThousandths;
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

void Server::Tick(int64_t now)
{
    AdvanceTo(now);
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
        if (client->ping_outstanding)
        {
            if (m_now - client->ping_sent >= UnresponsiveAfter && !client->unresponsive)
            {
                client->unresponsive = true;
                EndPopupsOf(client);
            }
            continue;
        }
        bool has_window = false;
        for (const auto& surf : client->surfaces)
        {
            has_window = has_window || surf->mapped;
        }
        if (has_window && m_now - client->last_answer >= PingInterval)
        {
            ++client->ping_serial;
            client->ping_outstanding = true;
            client->ping_sent = m_now;
            Wire::Ping ping = {};
            ping.serial = client->ping_serial;
            Queue(client, 0, ping);
        }
    }
    for (const ClientId id : silent)
    {
        Terminate(FindClient(id), true, ErrorCode::BadMessage, "no hello");
    }
    ReapDoomed();
}

int64_t Server::NextDeadline() const
{
    int64_t next = -1;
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
        bool has_window = false;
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
    // A covered window whose thumbnail is shown counts as drawn, at an interval of its own.
    return std::binary_search(m_thumbnailed.begin(), m_thumbnailed.end(), surf->id) &&
           m_now - surf->frame_sent_at >= ThumbnailFrameInterval;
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
    if (m_thumbnailed.empty() || !AnyFrameOwed())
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
    case Opcode::PlacePopup:
        return OnPlacePopup(client, surf, body.place_popup);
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
    return Fault();
}

Server::Fault Server::OnCreateSurface(Client* client, uint32_t number,
                                      const Wire::CreateSurface& request)
{
    if (!Wire::ValidRole(request.role))
    {
        return Failure(ErrorCode::BadMessage, "bad role");
    }
    if (FindSurf(*client, number) != nullptr)
    {
        return Failure(ErrorCode::BadObject, "surface number in use");
    }
    if (client->surfaces.size() >= Wire::MaxSurfacesPerClient)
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
    if (client->buffers.size() >= Wire::MaxBuffersPerClient ||
        m_total_buffers >= Wire::MaxBuffersInAll ||
        client->mapped_bytes + bytes > Wire::MaxMappedBytesPerClient)
    {
        return Failure(ErrorCode::LimitExceeded, "buffer limit");
    }
    uint32_t* pixels = nullptr;
    Transport::MapError mapped = m_transport->Map(descriptor.Get(), bytes, &pixels);
    if (mapped == Transport::MapError::NoMemory && m_observer != nullptr)
    {
        m_observer->MemoryTight();
        mapped = m_transport->Map(descriptor.Get(), bytes, &pixels);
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
    if (surf->role != Wire::RoleWindow && !surf->placed && surf->attach_pending &&
        surf->pending != nullptr)
    {
        return Failure(ErrorCode::BadMessage, "popup not placed");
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
    if (client->ping_outstanding && serial == client->ping_serial)
    {
        client->ping_outstanding = false;
        client->unresponsive = false;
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
    if (surf->role != Wire::RoleWindow && !ApplyPopupBuffer(surf))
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
    if (surf->mapped && surf->role == Wire::RoleWindow && m_observer != nullptr)
    {
        m_observer->WindowUnmapping(surf->id);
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
    if (surf->role == Wire::RoleWindow)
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
    // A popup belongs to a window; a tooltip to a window or to the client's open popup.
    if (parent->role == Wire::RoleTooltip ||
        (parent->role == Wire::RolePopup && surf->role != Wire::RoleTooltip))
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
    if (parent->ended)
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
    const Surf* window = parent;
    if (parent != nullptr && parent->role != Wire::RoleWindow)
    {
        window = FindById(parent->parent);
    }
    if (parent == nullptr || !parent->mapped || parent->ended || window == nullptr ||
        m_focused != window->id || surf->client->unresponsive ||
        (surf->role == Wire::RolePopup && surf->client->popups_blocked))
    {
        EndPopup(surf);
        return false;
    }
    for (const auto& other : surf->client->surfaces)
    {
        if (other.get() != surf && other->role == surf->role && other->placed && !other->ended)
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
            surf->node = m_scene->Add(Layer::Overlay);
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
    if (surf->role == Wire::RoleWindow || surf->ended)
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
        if (surf->role != Wire::RoleWindow && !surf->ended && surf->placed &&
            surf->parent == parent->id)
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

void Server::EndPopupsOf(Client* client)
{
    for (const auto& surf : client->surfaces)
    {
        if (surf->role != Wire::RoleWindow && surf->placed && !surf->ended)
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
            if (surf->role != Wire::RoleWindow && surf->placed && !surf->ended)
            {
                const Surf* parent = FindById(surf->parent);
                const Surf* owner = parent != nullptr && parent->role != Wire::RoleWindow
                                        ? FindById(parent->parent)
                                        : parent;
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
        }
    }
    return dismissed;
}

// Seat

void Server::PushAction(SeatAction::Kind kind, SurfaceId surface)
{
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
    return !m_actions.empty();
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
    if (found == m_nodes.end() || !found->second->mapped)
    {
        return 0;
    }
    return found->second->id;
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

bool Server::ForceQuit(SurfaceId surface)
{
    const Surf* surf = FindById(surface);
    if (surf == nullptr || !surf->client->unresponsive)
    {
        return false;
    }
    Client* client = surf->client;
    m_transport->Kill(client->id);
    Terminate(client, false, ErrorCode::LimitExceeded, "");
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
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip)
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
    if (surf == nullptr || !surf->mapped || surf->role == Wire::RoleTooltip)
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
    if (surf == nullptr || !surf->mapped || surf->role != Wire::RoleWindow)
    {
        return;
    }
    m_focused = surface;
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
    if (surf == nullptr || !surf->mapped || surf->role != Wire::RoleWindow)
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
    if (surf == nullptr || !surf->mapped || surf->role != Wire::RoleWindow)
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

SurfaceId Server::FocusedSurface() const
{
    return m_focused;
}

} // namespace FeatherOS::Desktop

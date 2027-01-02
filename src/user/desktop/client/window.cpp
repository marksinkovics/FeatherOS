#include "user/desktop/client/window.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/client/peer.h"

#include <string.h>

#include <algorithm>

#include <utility>

namespace FeatherOS::Desktop
{

namespace
{

using Graphics::Rectangle;
using Graphics::Region;

bool SizeAllowed(const ServerLimits& limits, uint32_t width, uint32_t height)
{
    uint64_t bytes = 0;
    // A window draws into one buffer while the compositor shows the other, so it needs two.
    return Wire::BufferBytes(width, height, &bytes) && width <= limits.max_buffer_side &&
           height <= limits.max_buffer_side &&
           uint64_t{width} * height <= limits.max_buffer_pixels &&
           2 * bytes <= limits.max_mapped_bytes;
}

uint32_t WireFormat(Graphics::PixelFormat format)
{
    return format == Graphics::PixelFormat::Xrgb ? Wire::FormatXrgb : Wire::FormatPremultipliedArgb;
}

} // namespace

Window::~Window()
{
    Destroy();
}

bool Window::Usable() const
{
    return m_connection != nullptr && !m_ended && m_known && m_connection->Alive();
}

bool Window::Finish(bool sent)
{
    m_connection->Kick();
    return sent && m_connection->Alive();
}

bool Window::Valid() const
{
    // A window waiting for the next compositor is still the program's.
    return m_connection != nullptr && !m_ended && m_connection->Connected();
}

uint32_t Window::Number() const
{
    return m_number;
}

uint32_t Window::Role() const
{
    return m_role;
}

bool Window::Create(Connection* connection, uint32_t width, uint32_t height,
                    Graphics::PixelFormat format, uint32_t role)
{
    if (m_connection != nullptr || connection == nullptr || !connection->Welcomed() ||
        !Wire::ValidRole(role) || !SizeAllowed(connection->Limits(), width, height) ||
        connection->WindowCount() >= connection->Limits().max_surfaces)
    {
        return false;
    }
    m_number = connection->NextSurface();
    m_connection = connection;
    connection->Register(this);
    m_format = format;
    m_role = role;
    m_ended = false;
    m_known = true;
    m_titled = m_limited = m_pointed = m_opaque_set = m_fullscreen = m_guarded = false;
    m_width = width;
    m_height = height;
    m_next_width = width;
    m_next_height = height;
    m_newest = nullptr;
    m_drawing = nullptr;
    m_frame_requested = false;
    m_commits = 0;
    m_committed_serial = 0;
    m_acknowledged = 0;
    for (Region& past : m_history)
    {
        past.Clear();
    }
    m_zombie = false;
    m_zombie_bytes = 0;
    m_configured = false;
    m_serial = 0;
    m_configured_width = 0;
    m_configured_height = 0;
    m_configured_state = 0;
    if (!Finish(connection->Send(m_number, Wire::CreateSurface{role})))
    {
        connection->Unregister(this);
        m_connection = nullptr;
        return false;
    }
    return true;
}

bool Window::SetTitle(const char* title)
{
    if (m_connection == nullptr || m_role != Wire::RoleWindow)
    {
        return false;
    }
    m_title = {};
    Wire::CopyString(m_title.title, Wire::TitleLength, title != nullptr ? title : "");
    m_titled = true;
    return Usable() && Finish(m_connection->Send(m_number, m_title));
}

bool Window::SetSizeLimits(uint32_t min_width, uint32_t min_height, uint32_t max_width,
                           uint32_t max_height)
{
    if (m_connection == nullptr || m_role != Wire::RoleWindow)
    {
        return false;
    }
    m_size_limits = {min_width, min_height, max_width, max_height};
    m_limited = true;
    return Usable() && Finish(m_connection->Send(m_number, m_size_limits));
}

bool Window::SetPointer(Wire::PointerShape shape)
{
    if (m_connection == nullptr || !Wire::ValidPointerShape(static_cast<uint32_t>(shape)))
    {
        return false;
    }
    m_pointer = {static_cast<uint32_t>(shape)};
    m_pointed = true;
    return Usable() && Finish(m_connection->Send(m_number, m_pointer));
}

bool Window::SetFullscreen(bool on)
{
    if (m_connection == nullptr || m_role != Wire::RoleWindow)
    {
        return false;
    }
    m_fullscreen = on;
    return Usable() && Finish(m_connection->Send(m_number, Wire::SetFullscreen{on ? 1U : 0U}));
}

bool Window::RaiseWindow(const Window& other)
{
    if (m_connection == nullptr || other.m_connection != m_connection ||
        other.m_role != Wire::RoleWindow)
    {
        return false;
    }
    return Usable() && Finish(m_connection->RaiseWindow(other.m_number));
}

bool Window::SetGuarded()
{
    if (m_connection == nullptr || m_role != Wire::RoleWindow)
    {
        return false;
    }
    m_guarded = true;
    return Usable() && Finish(m_connection->SendBare(Wire::Opcode::SetGuarded, m_number));
}

bool Window::SetOpaque(const Rectangle& area)
{
    if (m_connection == nullptr)
    {
        return false;
    }
    m_opaque = {area.x, area.y, area.width, area.height};
    m_opaque_set = true;
    return Usable() && Finish(m_connection->Send(m_number, m_opaque));
}

bool Window::SetLayer(const Wire::SetLayer& placement)
{
    return Usable() && m_role == Wire::RoleLayer && Finish(m_connection->Send(m_number, placement));
}

bool Window::SetShellFocus(bool focus)
{
    return Usable() && m_role == Wire::RoleLayer &&
           Finish(m_connection->Send(m_number, Wire::ShellFocus{focus ? 1U : 0U}));
}

bool Window::CommitNow()
{
    if (!Usable() || m_drawing != nullptr)
    {
        return false;
    }
    m_committed_serial = CommitSerial();
    return Finish(m_connection->Send(m_number, Wire::Commit{m_committed_serial}));
}

bool Window::PlacePopup(const Wire::PlacePopup& request)
{
    return Usable() && Finish(m_connection->Send(m_number, request));
}

bool Window::Resize(uint32_t width, uint32_t height)
{
    if (!Usable() || !SizeAllowed(m_connection->Limits(), width, height))
    {
        return false;
    }
    m_next_width = width;
    m_next_height = height;
    return true;
}

uint32_t Window::Width() const
{
    return m_next_width;
}

uint32_t Window::Height() const
{
    return m_next_height;
}

bool Window::Configured() const
{
    return m_configured;
}

uint32_t Window::ConfigureSerial() const
{
    return m_serial;
}

uint32_t Window::ConfiguredWidth() const
{
    return m_configured_width;
}

uint32_t Window::ConfiguredHeight() const
{
    return m_configured_height;
}

uint32_t Window::ConfiguredState() const
{
    return m_configured_state;
}

bool Window::ResizePending() const
{
    return m_next_width != m_width || m_next_height != m_height;
}

// What a commit that attaches nothing sends: the acknowledgement counts only for the size the
// newest committed buffer has.
uint32_t Window::CommitSerial() const
{
    return m_newest != nullptr && !ResizePending() ? m_acknowledged : m_committed_serial;
}

bool Window::Acknowledge(uint32_t serial)
{
    if (!Usable() || serial > m_serial)
    {
        return false;
    }
    if (serial <= m_acknowledged)
    {
        return true;
    }
    m_acknowledged = serial;
    if (m_drawing != nullptr)
    {
        if (!ResizePending())
        {
            m_draw_serial = serial;
        }
        return true;
    }
    if (m_newest == nullptr || ResizePending())
    {
        return true;
    }
    m_committed_serial = serial;
    return Finish(m_connection->Send(m_number, Wire::Commit{serial}));
}

uint32_t Window::DrawingBuffer() const
{
    return m_drawing != nullptr ? m_drawing->number : 0;
}

uint32_t Window::BufferCount() const
{
    uint32_t count = m_zombie ? 1 : 0;
    for (const Slot& slot : m_slots)
    {
        count += slot.used ? 1 : 0;
    }
    return count;
}

void Window::NoteConfigure(uint32_t serial, uint32_t width, uint32_t height, uint32_t state)
{
    m_configured = true;
    if (serial > m_serial)
    {
        m_serial = serial;
    }
    m_configured_width = width;
    m_configured_height = height;
    m_configured_state = state;
}

void Window::NoteEnded()
{
    m_ended = true;
}

bool Window::Ended() const
{
    return m_ended;
}

// The server never releases the buffer it shows, and releases a buffer once per attach; anything
// else is ignored rather than trusted, since drawing into a buffer it still holds shows as tearing.
bool Window::NoteRelease(uint32_t buffer)
{
    for (Slot& slot : m_slots)
    {
        if (slot.used && slot.number == buffer)
        {
            if (slot.state == State::Held && &slot != m_newest)
            {
                slot.state = State::Free;
            }
            return true;
        }
    }
    return false;
}

Rectangle Window::Whole() const
{
    return Rectangle{0, 0, static_cast<int32_t>(m_width), static_cast<int32_t>(m_height)};
}

// Drawing

Window::Slot* Window::ChooseFree()
{
    Slot* best = nullptr;
    for (Slot& slot : m_slots)
    {
        if (slot.used && slot.state == State::Free &&
            (best == nullptr || slot.content < best->content))
        {
            best = &slot;
        }
    }
    return best;
}

Window::Slot* Window::MakeSlot()
{
    Slot* slot = nullptr;
    uint32_t used = 0;
    for (Slot& candidate : m_slots)
    {
        if (candidate.used)
        {
            ++used;
        }
        else if (slot == nullptr)
        {
            slot = &candidate;
        }
    }
    if (slot == nullptr)
    {
        return nullptr;
    }
    uint64_t bytes = 0;
    if (!Wire::BufferBytes(m_width, m_height, &bytes) ||
        !m_connection->ReserveBuffer(bytes, used >= 2))
    {
        return nullptr;
    }
    Peer* peer = m_connection->PeerOf();
    int descriptor = -1;
    uint32_t* pixels = nullptr;
    if (!peer->CreateMemory(bytes, &descriptor, &pixels) || pixels == nullptr)
    {
        m_connection->ReturnBuffer(bytes);
        return nullptr;
    }
    const uint32_t number = m_connection->NextBuffer();
    // The connection owns the descriptor from here on and closes it once it was sent.
    if (!m_connection->SendBuffer(
            number, Wire::CreateBuffer{m_width, m_height, WireFormat(m_format)}, descriptor))
    {
        peer->Unmap(pixels, bytes);
        m_connection->ReturnBuffer(bytes);
        return nullptr;
    }
    slot->used = true;
    slot->state = State::Free;
    slot->number = number;
    slot->pixels = pixels;
    slot->bytes = bytes;
    slot->content = 0;
    slot->view = Graphics::Surface::View(pixels, static_cast<int32_t>(m_width),
                                         static_cast<int32_t>(m_height), m_format);
    m_connection->Kick();
    return slot;
}

void Window::DropSlot(Slot* slot, bool server_knows)
{
    const bool alive = Usable();
    const bool shown = slot == m_newest && slot->state == State::Held;
    if (alive && server_knows)
    {
        m_connection->SendBare(Wire::Opcode::DestroyBuffer, slot->number);
    }
    m_connection->PeerOf()->Unmap(slot->pixels, slot->bytes);
    if (alive && server_knows && shown)
    {
        m_zombie = true;
        m_zombie_bytes = slot->bytes;
    }
    else
    {
        m_connection->ReturnBuffer(slot->bytes);
    }
    if (slot == m_newest)
    {
        m_newest = nullptr;
    }
    slot->view = Graphics::Surface::View(nullptr, 0, 0);
    slot->pixels = nullptr;
    slot->used = false;
    slot->state = State::Free;
}

void Window::ReturnZombie()
{
    if (m_zombie)
    {
        m_connection->ReturnBuffer(m_zombie_bytes);
        m_zombie = false;
    }
}

void Window::ApplyResize()
{
    for (Slot& slot : m_slots)
    {
        if (slot.used)
        {
            DropSlot(&slot, true);
        }
    }
    m_newest = nullptr;
    m_commits = 0;
    for (Region& past : m_history)
    {
        past.Clear();
    }
    m_width = m_next_width;
    m_height = m_next_height;
}

void Window::ComputeStale(const Slot* slot, Region* stale, bool* copy) const
{
    const Region whole(Whole());
    stale->Clear();
    *copy = false;
    if (m_newest == nullptr)
    {
        *stale = whole;
        return;
    }
    if (slot->content == m_commits)
    {
        return;
    }
    *copy = true;
    if (slot->content == 0 || m_commits - slot->content > HistoryDepth)
    {
        *stale = whole;
        return;
    }
    for (uint64_t commit = slot->content + 1; commit <= m_commits; ++commit)
    {
        stale->Add(m_history[commit % HistoryDepth]);
    }
    stale->Intersect(whole);
}

Graphics::Surface* Window::BeginDraw(Region* stale)
{
    if (!Usable())
    {
        return nullptr;
    }
    if (m_drawing != nullptr)
    {
        if (stale != nullptr)
        {
            *stale = m_draw_stale;
        }
        return &m_drawing->view;
    }
    if (ResizePending())
    {
        ApplyResize();
    }
    Slot* slot = ChooseFree();
    if (slot == nullptr)
    {
        slot = MakeSlot();
    }
    // Making a buffer writes to the socket, which may have just failed.
    if (slot == nullptr || !Usable())
    {
        return nullptr;
    }
    bool copy = false;
    ComputeStale(slot, &m_draw_stale, &copy);
    if (copy)
    {
        const size_t width = m_width;
        for (size_t index = 0; index < m_draw_stale.RectangleCount(); ++index)
        {
            const Rectangle part = m_draw_stale.RectangleAt(index);
            for (int32_t row = part.y; row < part.y + part.height; ++row)
            {
                const size_t offset =
                    static_cast<size_t>(row) * width + static_cast<size_t>(part.x);
                memcpy(slot->pixels + offset, m_newest->pixels + offset,
                       static_cast<size_t>(part.width) * sizeof(uint32_t));
            }
        }
    }
    slot->state = State::Drawing;
    m_drawing = slot;
    m_draw_serial = m_acknowledged;
    if (stale != nullptr)
    {
        *stale = m_draw_stale;
    }
    return &slot->view;
}

bool Window::EndDraw(const Region& damage)
{
    Slot* slot = m_drawing;
    if (slot == nullptr)
    {
        return false;
    }
    m_drawing = nullptr;
    const bool frame = m_frame_requested;
    m_frame_requested = false;
    if (!Usable())
    {
        slot->state = State::Free;
        return false;
    }
    Region clipped = damage;
    clipped.Intersect(Whole());
    bool sent = true;
    if (clipped.Empty())
    {
        slot->state = State::Free;
        slot->content = m_commits;
        if (frame)
        {
            m_committed_serial = CommitSerial();
            sent = m_connection->SendBare(Wire::Opcode::RequestFrame, m_number) &&
                   m_connection->Send(m_number, Wire::Commit{m_committed_serial});
        }
        return Finish(sent);
    }
    sent = m_connection->Send(m_number, Wire::Attach{slot->number});
    const ServerLimits& limits = m_connection->Limits();
    if (clipped.RectangleCount() <= limits.max_damage)
    {
        for (size_t index = 0; index < clipped.RectangleCount() && sent; ++index)
        {
            const Rectangle part = clipped.RectangleAt(index);
            sent =
                m_connection->Send(m_number, Wire::Damage{part.x, part.y, part.width, part.height});
        }
    }
    else if (sent)
    {
        const Rectangle part = clipped.Bounds();
        sent = m_connection->Send(m_number, Wire::Damage{part.x, part.y, part.width, part.height});
    }
    if (sent && frame)
    {
        sent = m_connection->SendBare(Wire::Opcode::RequestFrame, m_number);
    }
    if (sent)
    {
        sent = m_connection->Send(m_number, Wire::Commit{m_draw_serial});
    }
    slot->state = State::Held;
    m_committed_serial = m_draw_serial;
    ++m_commits;
    m_history[m_commits % HistoryDepth] = std::move(clipped);
    slot->content = m_commits;
    m_newest = slot;
    // The server applies the commit after every earlier request, so a destroyed buffer it still
    // showed is gone with it.
    ReturnZombie();
    return Finish(sent);
}

bool Window::RequestFrame()
{
    if (!Usable())
    {
        return false;
    }
    if (m_drawing != nullptr)
    {
        m_frame_requested = true;
        return true;
    }
    m_committed_serial = CommitSerial();
    return Finish(m_connection->SendBare(Wire::Opcode::RequestFrame, m_number) &&
                  m_connection->Send(m_number, Wire::Commit{m_committed_serial}));
}

void Window::Destroy()
{
    Connection* connection = m_connection;
    if (connection == nullptr)
    {
        return;
    }
    const bool alive = connection->Alive() && m_known;
    if (alive)
    {
        connection->SendBare(Wire::Opcode::DestroySurface, m_number);
    }
    for (Slot& slot : m_slots)
    {
        if (slot.used)
        {
            if (alive)
            {
                connection->SendBare(Wire::Opcode::DestroyBuffer, slot.number);
            }
            connection->PeerOf()->Unmap(slot.pixels, slot.bytes);
            connection->ReturnBuffer(slot.bytes);
            slot.view = Graphics::Surface::View(nullptr, 0, 0);
            slot.pixels = nullptr;
            slot.used = false;
            slot.state = State::Free;
        }
    }
    ReturnZombie();
    m_newest = nullptr;
    m_drawing = nullptr;
    m_frame_requested = false;
    m_ended = false;
    connection->Unregister(this);
    m_connection = nullptr;
    m_number = 0;
    connection->Kick();
}

void Window::NoteLost()
{
    m_known = false;
    if (m_role == Wire::RoleWindow)
    {
        return;
    }
    for (Slot& slot : m_slots)
    {
        if (slot.used)
        {
            DropSlot(&slot, false);
        }
    }
    m_drawing = nullptr;
    ReturnZombie();
}

// The new compositor gets the surface again under its number and the newest picture in a new
// buffer, so a program that only draws what changes needs to do nothing.
void Window::Restore()
{
    if (m_role != Wire::RoleWindow || m_ended)
    {
        return;
    }
    m_known = true;
    m_configured = false;
    m_serial = 0;
    m_acknowledged = 0;
    m_committed_serial = 0;
    m_draw_serial = 0;
    m_frame_requested = false;
    m_zombie = false;
    m_commits = 0;
    for (Region& past : m_history)
    {
        past.Clear();
    }
    m_connection->Send(m_number, Wire::CreateSurface{m_role});
    if (m_titled)
    {
        m_connection->Send(m_number, m_title);
    }
    if (m_limited)
    {
        m_connection->Send(m_number, m_size_limits);
    }
    if (m_pointed)
    {
        m_connection->Send(m_number, m_pointer);
    }
    if (m_fullscreen)
    {
        m_connection->Send(m_number, Wire::SetFullscreen{1U});
    }
    if (m_guarded)
    {
        m_connection->SendBare(Wire::Opcode::SetGuarded, m_number);
    }
    Slot picture;
    for (Slot& slot : m_slots)
    {
        if (&slot == m_newest)
        {
            picture = slot;
        }
        else if (slot.used)
        {
            m_connection->PeerOf()->Unmap(slot.pixels, slot.bytes);
        }
        slot = Slot{};
    }
    m_newest = nullptr;
    if (!picture.used)
    {
        return;
    }
    Slot* slot = MakeSlot();
    if (slot == nullptr)
    {
        m_connection->PeerOf()->Unmap(picture.pixels, picture.bytes);
        return;
    }
    // m_width may have changed only with m_newest given up, so the sizes agree.
    memcpy(slot->pixels, picture.pixels, std::min(slot->bytes, picture.bytes));
    m_connection->PeerOf()->Unmap(picture.pixels, picture.bytes);
    slot->state = State::Held;
    slot->content = ++m_commits;
    m_history[m_commits % HistoryDepth] = Region(Whole());
    m_newest = slot;
    if (m_opaque_set)
    {
        m_connection->Send(m_number, m_opaque);
    }
    const Rectangle whole = Whole();
    m_connection->Send(m_number, Wire::Attach{slot->number});
    m_connection->Send(m_number, Wire::Damage{whole.x, whole.y, whole.width, whole.height});
    // A frame asked of the old compositor never comes.
    m_connection->SendBare(Wire::Opcode::RequestFrame, m_number);
    m_connection->Send(m_number, Wire::Commit{0});
}

void Window::Detach()
{
    for (Slot& slot : m_slots)
    {
        if (slot.used)
        {
            m_connection->PeerOf()->Unmap(slot.pixels, slot.bytes);
            slot.view = Graphics::Surface::View(nullptr, 0, 0);
            slot.pixels = nullptr;
            slot.used = false;
        }
    }
    m_newest = nullptr;
    m_drawing = nullptr;
    m_connection = nullptr;
    m_number = 0;
}

} // namespace FeatherOS::Desktop

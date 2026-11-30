#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_SERVER_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_SERVER_H

#include "user/desktop/compositor/seat.h"
#include "user/desktop/placement.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/descriptor_slot.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/dirty_region.h"
#include "user/graphics/surface.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <map>
#include <memory>
#include <vector>

namespace FeatherOS::Desktop
{

// 0 is none. The transport hands them out, one per connection, and never reuses an id while the
// server could still hold it (until Disconnect, or the ClientGone that ended it): ClientGone and
// Receive name a client by it, so a reused id would end or feed the wrong one.
using ClientId = uint32_t;

// Time is the loop's milliseconds on one monotonic clock. The loop calls Tick(now) first in each
// iteration; Accept, Receive and Tick all take `now` and never move the server's clock back, so
// no call acts on a stale time (a stale answer time would send a ping early).
//
// 3.1: a ping goes out every PingInterval while a client has a window and its last answer is in;
// a client that has not answered for UnresponsiveAfter is unresponsive.
constexpr int64_t PingInterval = 2000;
constexpr int64_t UnresponsiveAfter = 5000;

// Everything the server needs from the system. The server runs in the compositor's one loop and
// every call returns at once. A descriptor passed to Map or CloseDescriptor is closed by the
// server (CloseDescriptor) exactly once whatever Map says; Map itself never closes it.
class Transport
{
public:
    enum class MapError : uint8_t
    {
        None,
        NoMemory, // the compositor's own limits (ENOMEM)
        Invalid,  // not a memory object, or smaller than bytes (ENODEV, EINVAL)
    };

    Transport() = default;
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;
    virtual ~Transport() = default;

    // Writes what the client's socket takes now and returns how many bytes that was, or a negative
    // number when the socket failed. Never blocks.
    virtual int64_t Send(ClientId client, const uint8_t* bytes, size_t length) = 0;
    // Maps the object read-only for bytes bytes from offset 0. bytes is width * height * 4, checked
    // in 64 bits against the limits of 1.5 before this call.
    virtual MapError Map(int descriptor, uint64_t bytes, uint32_t** pixels) = 0;
    virtual void Unmap(uint32_t* pixels, uint64_t bytes) = 0;
    virtual void CloseDescriptor(int descriptor) = 0;
    // Closes the connection. The transport may report it again with ClientGone; the server ignores
    // that.
    virtual void Disconnect(ClientId client) = 0;
};

// What the loop wants to hear about windows, for its log. Called while the server changes state:
// the observer may not call the server.
class WindowObserver
{
public:
    WindowObserver() = default;
    WindowObserver(const WindowObserver&) = delete;
    WindowObserver& operator=(const WindowObserver&) = delete;
    virtual ~WindowObserver() = default;

    virtual void WindowMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                              uint32_t height) = 0;
    // A mapped window went: unmapped by its client, or its surface or client ended.
    virtual void WindowUnmapped(SurfaceId surface) = 0;
    // A popup or tooltip opened, or a buffer of another size placed it anew: the buffer's place,
    // its margins included (M41 1.8.1).
    virtual void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                             uint32_t height) = 0;
};

// The compositor's server side (M39 section 3): clients, surfaces, buffers, the limits of 1.5 and
// the state rules of 1.4, over a Scene and a Transport, with no system header. One thread.
//
// - What a client sends is checked before it is used as a size, an index or a count. A protocol
//   error sends Error, disconnects that client and unmaps what it had; nobody else is touched.
// - I2: a node's source is cleared before the mapping it points at goes, on every path.
// - Seat callbacks never call the seat. What the server wants of the seat is queued as actions
//   and applied by ApplySeatActions, which the loop calls after each seat call and each request.
// - A client whose output queue would pass MaxQueuedOutput is marked and disconnected at the next
//   Flush; nothing iterates over clients while one is removed.
//
// Surface and buffer numbers are the client's own; SurfaceId is global and never reused.
class Server
{
public:
    Server(Transport* transport, Scene* scene);
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    ~Server();

    // A new connection. False when it was refused: the 33rd client or one after Shutdown (it has
    // been sent an Error and disconnected), or an id that is already a client or 0 (nothing is
    // sent or disconnected: the id belongs to the live client). A connection that sends no good
    // Hello within UnresponsiveAfter gets Error and is disconnected by Tick.
    bool Accept(ClientId client, int64_t now);
    // The socket ended or failed. Everything of the client goes; nothing is sent.
    void ClientGone(ClientId client);
    // What one read gave: its bytes and the descriptors that came with them (taken over: every
    // one is closed or mapped and closed here), whether the kernel cut some off (MSG_CTRUNC). The
    // caller reads at most MaxReadPerWake bytes per client and wake.
    void Receive(ClientId client, const uint8_t* bytes, size_t length, const int* descriptors,
                 size_t descriptor_count, bool truncated, int64_t now);
    // Moves queued output to the sockets and removes the clients that failed or overflowed.
    void Flush();
    // Pings, unresponsive clients and connections that never said Hello.
    void Tick(int64_t now);
    // Absolute time of the next ping, unresponsive check or Hello deadline, -1 (NoDeadline) for
    // none.
    int64_t NextDeadline() const;
    // A request for a frame can be answered by presenting: its surface is mapped and not covered.
    bool NeedsFrame() const;
    // A frame was painted and presented: every surface that asked for one and is not covered gets
    // Frame, once. Not called while the console is hidden.
    void Presented(uint32_t time_ms);
    // Clients get Close for their windows, then everything is torn down.
    void Shutdown();

    void SetObserver(WindowObserver* observer);

    // The output and theme as sent in Welcome, and to every client when they change (D14).
    void SetOutput(int32_t width, int32_t height);
    void SetTheme(uint32_t theme, uint32_t accent, uint32_t flags);

    // Applies what callbacks and requests decided to the seat, in order.
    void ApplySeatActions(Seat* seat);
    // The seat's host for M39's policy: raise on press, move with Super. Its Press ends popups
    // (M41 1.8.1 rules 4 and 7).
    SeatHost* Host();

    // Popups and tooltips (M41 1.8.1): PopupDone for every one of the window's, or of all windows
    // when the window is 0, that has not ended yet. For what ends them that the server does not
    // see itself: the console went away, the policy moved, resized, hid or unfocused the window.
    void EndPopups(SurfaceId window);

    // The topmost surface that takes input at the point, 0 for none; the surface's top-left.
    SurfaceId SurfaceAt(int32_t x, int32_t y) const;
    bool SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) const;
    void RaiseSurface(SurfaceId surface);
    void MoveSurface(SurfaceId surface, int32_t dx, int32_t dy);
    // The newest mapped surface, 0 for none.
    SurfaceId TopSurface() const;

    // Delivery to the client of a surface; unknown surfaces and unresponsive clients' motion are
    // dropped silently. Motion is held until another event for the surface or Flush, and a newer
    // one replaces it.
    void SendPointerEnter(SurfaceId surface, int32_t x, int32_t y);
    void SendPointerLeave(SurfaceId surface);
    void SendPointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms);
    void SendPointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                           uint32_t modifiers);
    void SendPointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                           uint32_t time_ms);
    void SendKeyEnter(SurfaceId surface, uint32_t modifiers);
    void SendKeyLeave(SurfaceId surface);
    void SendKey(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
                 uint32_t time_ms);

    // State, for the loop, the policy and the tests.
    size_t ClientCount() const;
    // Connections that are over: clients that ended for any reason and connections turned away,
    // never reset. The loop's resource report is due whenever it changes, also when the count of
    // clients came back to what it was.
    uint64_t ClientsGone() const;
    bool HasClient(ClientId client) const;
    bool Greeted(ClientId client) const;
    bool Unresponsive(ClientId client) const;
    size_t SurfaceCount(ClientId client) const;
    size_t BufferCount(ClientId client) const;
    uint64_t MappedBytes(ClientId client) const;
    size_t QueuedBytes(ClientId client) const;
    size_t TotalBuffers() const;
    SurfaceId FindSurface(ClientId client, uint32_t number) const;
    bool SurfaceExists(SurfaceId surface) const;
    NodeId NodeOf(SurfaceId surface) const;
    bool IsMapped(SurfaceId surface) const;
    // Buffer numbers, 0 for none. The pending one is what an Attach asked for and Commit has not
    // applied.
    uint32_t CurrentBuffer(SurfaceId surface) const;
    uint32_t PendingBuffer(SurfaceId surface) const;
    bool HasPendingAttach(SurfaceId surface) const;
    bool FramePending(SurfaceId surface) const;
    const char* TitleOf(SurfaceId surface) const;
    // minimum width, minimum height, maximum width, maximum height, each cut to MaxBufferSide.
    void SizeLimitsOf(SurfaceId surface, uint32_t limits[4]) const;
    // A Wire::PointerShape number.
    uint32_t PointerShapeOf(SurfaceId surface) const;
    uint32_t ConfigureSerial(SurfaceId surface) const;
    // Wire::RoleWindow, RolePopup or RoleTooltip; 0 for an unknown surface.
    uint32_t RoleOf(SurfaceId surface) const;
    // A popup that has ended is mapped no more and answers to nothing but DestroySurface.
    bool PopupEnded(SurfaceId surface) const;
    // 0 until PlacePopup.
    SurfaceId ParentOf(SurfaceId surface) const;
    // The surface that has the keyboard as the seat last told the server, 0 for none.
    SurfaceId FocusedSurface() const;

private:
    struct Client;
    struct Surf;

    struct Buffer
    {
        uint32_t number = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t format = 0;
        uint32_t* pixels = nullptr;
        uint64_t bytes = 0;
        Graphics::Surface view{0, 0};
        // A buffer the client destroyed while a surface still shows it or waits to: it keeps its
        // mapping until that ends, answers to no number and is never released.
        bool live = true;
        Surf* current_on = nullptr;
        Surf* pending_on = nullptr;
    };

    struct Surf
    {
        Client* client = nullptr;
        uint32_t number = 0;
        SurfaceId id = 0;
        NodeId node = 0;
        bool mapped = false;
        int32_t x = 0;
        int32_t y = 0;
        Buffer* current = nullptr;

        bool attach_pending = false;
        Buffer* pending = nullptr;
        std::vector<Graphics::Rectangle> damage;
        uint32_t damage_requests = 0;
        bool opaque_pending = false;
        Graphics::Rectangle opaque_next = {0, 0, 0, 0};
        Graphics::Rectangle opaque = {0, 0, 0, 0};
        bool frame_pending = false;
        bool frame_wanted = false;

        uint32_t configure_serial = 0;
        // Popups and tooltips. A popup that ended keeps its number until the client destroys it.
        uint32_t role = Wire::RoleWindow;
        bool placed = false;
        bool ended = false;
        SurfaceId parent = 0;
        Graphics::Rectangle anchor = {0, 0, 0, 0};
        PopupSide side = PopupSide::Below;
        PopupMargin margin = {0, 0, 0, 0};
        char title[Wire::TitleLength] = {};
        uint32_t limits[4] = {};
        uint32_t shape = static_cast<uint32_t>(Wire::PointerShape::Arrow);

        bool motion_pending = false;
        int32_t motion_x = 0;
        int32_t motion_y = 0;
        uint32_t motion_time = 0;
    };

    struct Client
    {
        Client(ClientId client_id, Transport* transport);

        ClientId id;
        Wire::Decoder decoder;
        Wire::DescriptorSlot slot;
        bool greeted = false;
        bool doomed = false;
        char app_id[Wire::AppIdLength] = {};
        std::vector<std::unique_ptr<Surf>> surfaces;
        std::vector<std::unique_ptr<Buffer>> buffers;
        uint64_t mapped_bytes = 0;
        bool tearing = false;
        // Set when a press dismissed one of its popups; no popup of the client opens again until
        // a press or a key press has been delivered to one of its surfaces, so a client cannot
        // swallow every click by reopening a popup each time.
        bool popups_blocked = false;

        std::vector<uint8_t> out;
        // Where the newest message in out starts, -1 when none or when part of it has been sent.
        int64_t tail_start = -1;
        Wire::Opcode tail_opcode = Wire::Opcode::Hello;
        uint32_t tail_object = 0;

        int64_t connected_at = 0;
        int64_t last_answer = 0;
        int64_t ping_sent = 0;
        bool ping_outstanding = false;
        uint32_t ping_serial = 0;
        bool unresponsive = false;
    };

    struct Fault
    {
        bool failed = false;
        Wire::ErrorCode code = Wire::ErrorCode::BadMessage;
        const char* text = "";
    };

    struct SeatAction
    {
        enum class Kind : uint8_t
        {
            Refresh,
            Removed,
        };
        Kind kind;
        SurfaceId surface;
    };

    class DescriptorGuard;
    class SeatAdapter;

    static void CloseThunk(void* context, int descriptor);
    static Fault Failure(Wire::ErrorCode code, const char* text);

    Client* FindClient(ClientId id) const;
    Surf* FindSurf(Client& client, uint32_t number) const;
    Surf* FindById(SurfaceId id) const;
    Buffer* FindBuffer(Client& client, uint32_t number) const;

    // Sends Error when asked and the queue allows, then disconnects and removes the client.
    void Terminate(Client* client, bool send_error, Wire::ErrorCode code, const char* text);
    bool AnyFrameOwed() const;
    void Teardown(Client* client);
    void ReapDoomed();
    void AdvanceTo(int64_t now);
    bool TryFlush(Client* client);

    bool Append(Client* client, Wire::Opcode opcode, uint32_t object, const uint8_t* data,
                size_t size);
    template <typename Body> void Queue(Client* client, uint32_t object, const Body& body);
    void QueueBare(Client* client, Wire::Opcode opcode, uint32_t object);
    void FlushMotion(Surf* surf);
    void SendGreeting(Client* client);

    Fault Handle(Client* client, const Wire::Message& message);
    Fault OnHello(Client* client, const Wire::Hello& hello);
    Fault OnCreateSurface(Client* client, uint32_t number, const Wire::CreateSurface& request);
    Fault OnCreateBuffer(Client* client, uint32_t number, const Wire::CreateBuffer& request);
    Fault OnDestroyBuffer(Client* client, uint32_t number);
    Fault OnAttach(Surf* surf, uint32_t buffer_number);
    Fault OnSetOpaque(Surf* surf, const Wire::SetOpaque& request);
    Fault OnCommit(Surf* surf, uint32_t serial);
    Fault OnPong(Client* client, uint32_t serial);
    Fault OnPlacePopup(Client* client, Surf* surf, const Wire::PlacePopup& request);

    void SendConfigure(Surf* surf, uint32_t width, uint32_t height, uint32_t state);
    void DestroySurf(Surf* surf);
    void Detach(Surf* surf);
    void ClearPending(Surf* surf, bool release);
    void ApplyCommit(Surf* surf);
    bool ApplyPopupBuffer(Surf* surf);
    bool OpenPopup(Surf* surf);
    void PositionPopup(Surf* surf, const Buffer& buffer);
    void UnmapPopup(Surf* surf);
    void DetachCurrent(Surf* surf);
    void EndPopup(Surf* surf);
    void EndChildrenOf(const Surf* parent);
    void EndTooltips();
    void EndPopupsOf(Client* client);
    PressOutcome OnPress(SurfaceId target);
    void ApplyOpaque(Surf* surf);
    void ApplyDamage(Surf* surf);
    void MapWindow(Surf* surf);
    void UnmapWindow(Surf* surf);
    void FreeBuffer(Client* client, Buffer* buffer);
    void FreeIfUnused(Client* client, Buffer* buffer);

    void PushAction(SeatAction::Kind kind, SurfaceId surface);
    void RemoveFromStack(SurfaceId surface);
    SurfaceId NextSurfaceId();

    Transport* m_transport;
    Scene* m_scene;
    WindowObserver* m_observer = nullptr;
    std::map<ClientId, std::unique_ptr<Client>> m_clients;
    std::map<SurfaceId, Surf*> m_surfaces;
    std::map<NodeId, Surf*> m_nodes;
    std::vector<SurfaceId> m_stack; // mapped surfaces, bottom to top
    std::deque<SeatAction> m_actions;
    size_t m_total_buffers = 0;
    uint64_t m_gone = 0;
    SurfaceId m_last_surface = 0;
    SurfaceId m_focused = 0;
    uint32_t m_placed = 0;
    int64_t m_now = 0;
    bool m_shutdown = false;
    int32_t m_output_width = 0;
    int32_t m_output_height = 0;
    uint32_t m_theme = 0;
    uint32_t m_accent = 0;
    uint32_t m_theme_flags = 0;
    std::unique_ptr<SeatHost> m_host;
};

} // namespace FeatherOS::Desktop

#endif

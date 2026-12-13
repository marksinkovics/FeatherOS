#ifndef FEATHEROS_TESTS_UNIT_USER_DESKTOP_FAKE_PEER_H
#define FEATHEROS_TESTS_UNIT_USER_DESKTOP_FAKE_PEER_H

#include <catch2/catch_test_macros.hpp>

#include "user/desktop/client/connection.h"
#include "user/desktop/client/peer.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace FakePeers
{

namespace W = FeatherOS::Desktop::Wire;
using FeatherOS::Desktop::Connection;
using FeatherOS::Desktop::Peer;

using Bytes = std::vector<uint8_t>;
using Memory = std::shared_ptr<std::vector<uint32_t>>;

// A server and its socket in one: what the client writes is decoded and obeyed at once, as the
// compositor would, and what the server says waits in `incoming` for the client's reads. It
// keeps the picture a compositor would show (only the damaged parts of the current buffer, copied
// at each commit), so a damage that is too small shows as a wrong picture, and it counts every
// rule the client could break.
class FakePeer final : public Peer
{
public:
    struct Rect
    {
        int32_t x;
        int32_t y;
        int32_t width;
        int32_t height;
    };

    struct ServerBuffer
    {
        Memory memory;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t format = 0;
        bool live = true;
        bool current = false;
        bool ever_attached = false;
        // The stream offset after the Release event, 0 for none sent since the last attach.
        uint64_t release_end = 0;
    };

    struct ServerSurface
    {
        uint32_t current = 0;
        bool attach_pending = false;
        uint32_t pending = 0;
        std::vector<Rect> damage;
        bool frame_pending = false;
        uint32_t picture_width = 0;
        uint32_t picture_height = 0;
        std::vector<uint32_t> picture;
        uint32_t commits = 0;
        uint32_t last_serial = 0;
        // Popups and tooltips (M41 1.8.1)
        uint32_t role = W::RoleWindow;
        bool placed = false;
        W::PlacePopup place = {};
        bool ended = false;
        // Layers (M42 1.3): the SetLayer that waits for a commit, and the one applied.
        bool layer_pending = false;
        W::SetLayer layer_next = {};
        bool layer_set = false;
        W::SetLayer layer = {};
    };

    // The client's side
    std::map<int, Memory> descriptors; // open on the client
    std::map<uint32_t*, Memory> mappings;
    int next_descriptor = 100;
    int bad_closes = 0;
    int bad_unmaps = 0;
    bool fail_memory = false;
    bool closed_by_client = false;
    int close_calls = 0;

    // Scripts
    Rejoin rejoin = Rejoin::Joined;
    int reconnects = 0;
    bool block_writes = false;
    size_t write_limit = 0; // bytes per write call, 0 for any
    size_t read_chunk = Connection::ReadChunk;
    int fail_write_at = -1; // the nth write call fails
    int write_calls = 0;
    bool fail_reads = false;
    bool write_closed = false; // every write finds the socket closed (EPIPE)
    bool server_eof = false;
    bool answer_hello = true;
    // Buffers are not tied to a surface until attached, so the per-window cap is checked on all.
    bool one_window = true;
    int waits = 0;
    int hung_waits = 0;
    int64_t now = 1000;

    // The server's side
    W::Welcome welcome = {W::Version,
                          W::MaxSurfacesPerClient,
                          W::MaxBuffersPerClient,
                          W::MaxBufferSide,
                          W::MaxBufferPixels,
                          W::MaxMappedBytesPerClient,
                          W::MaxPendingDamage};
    std::map<uint32_t, ServerBuffer> buffers;
    std::map<uint32_t, ServerSurface> surfaces;
    std::vector<W::Message> requests;
    std::vector<std::string> violations;
    Bytes incoming;
    uint64_t out_total = 0;
    uint64_t consumed = 0;
    uint32_t configure_serial = 1;
    uint32_t pongs = 0;
    uint32_t last_pong = 0;
    // Compositor time: the Wait and Advance requests read, in order. Time is never sent unasked,
    // so a client's clock stays the peer's; an Advance is answered Done at `now` unless
    // answer_advance is off.
    std::vector<W::Wait> wait_requests;
    std::vector<W::Advance> advance_requests;
    // The timeout of every Wait, and a hook run at its start; spurious_ready makes the next one
    // report Readable with nothing to read.
    std::vector<int> wait_timeouts;
    std::function<void()> on_wait;
    bool spurious_ready = false;
    bool answer_advance = true;
    // Every Capture is answered with capture_answer, under the request's serial, unless
    // answer_capture is off.
    std::vector<W::Capture> capture_requests;
    W::Captured capture_answer = {0, W::CaptureDone, 0, 0, 1, 1, W::CapturedOpaque};
    bool answer_capture = true;
    // Every injection read, each answered Done.
    std::vector<W::InjectKey> key_injections;
    std::vector<W::InjectPointer> pointer_injections;

    FakePeer() : m_decoder(W::Direction::Requests) {}

    // Peer

    Io Read(uint8_t* buffer, size_t capacity, size_t* count) override
    {
        if (closed_by_client)
        {
            return Io::Closed;
        }
        if (fail_reads)
        {
            return Io::Failed;
        }
        if (incoming.empty())
        {
            return server_eof ? Io::Closed : Io::WouldBlock;
        }
        const size_t take = std::min({capacity, read_chunk, incoming.size(), size_t{2048}});
        std::memcpy(buffer, incoming.data(), take);
        incoming.erase(incoming.begin(), incoming.begin() + static_cast<std::ptrdiff_t>(take));
        consumed += take;
        *count = take;
        return Io::Done;
    }

    Io Write(const uint8_t* bytes, size_t length, size_t* count) override
    {
        return Accept(bytes, length, -1, count);
    }

    Io WriteWithDescriptor(const uint8_t* bytes, size_t length, int descriptor,
                           size_t* count) override
    {
        return Accept(bytes, length, descriptor, count);
    }

    uint32_t Wait(uint32_t interest, int timeout_ms) override
    {
        ++waits;
        wait_timeouts.push_back(timeout_ms);
        if (on_wait)
        {
            on_wait();
        }
        uint32_t ready = 0;
        if (spurious_ready)
        {
            spurious_ready = false;
            ready |= Readable;
        }
        if ((interest & Readable) != 0 && (!incoming.empty() || server_eof || fail_reads))
        {
            ready |= Readable;
        }
        if ((interest & Writable) != 0 && !block_writes)
        {
            ready |= Writable;
        }
        if (ready == 0)
        {
            if (timeout_ms < 0)
            {
                ++hung_waits;
                return Broken;
            }
            now += timeout_ms;
        }
        return ready;
    }

    // A new server: it knows nothing of the old connection.
    Rejoin Reconnect() override
    {
        ++reconnects;
        if (rejoin != Rejoin::Joined)
        {
            return rejoin;
        }
        closed_by_client = false;
        server_eof = false;
        incoming.clear();
        surfaces.clear();
        buffers.clear();
        requests.clear();
        out_total = 0;
        consumed = 0;
        configure_serial = 1;
        m_decoder = W::Decoder(W::Direction::Requests);
        m_slot.reset();
        return rejoin;
    }

    int64_t NowMilliseconds() override { return now; }
    int Descriptor() const override { return closed_by_client ? -1 : 3; }

    void Close() override
    {
        ++close_calls;
        closed_by_client = true;
    }

    bool CreateMemory(uint64_t bytes, int* descriptor, uint32_t** pixels) override
    {
        if (fail_memory)
        {
            return false;
        }
        auto memory = std::make_shared<std::vector<uint32_t>>((bytes + 4095) / 4096 * 1024, 0);
        const int fd = next_descriptor++;
        descriptors[fd] = memory;
        mappings[memory->data()] = memory;
        *descriptor = fd;
        *pixels = memory->data();
        return true;
    }

    void Unmap(uint32_t* pixels, uint64_t) override
    {
        if (mappings.erase(pixels) == 0)
        {
            ++bad_unmaps;
        }
    }

    void CloseDescriptor(int descriptor) override
    {
        if (descriptors.erase(descriptor) == 0)
        {
            ++bad_closes;
        }
    }

    // The server

    template <typename Body> void Say(uint32_t object, const Body& body)
    {
        uint8_t message[W::MaxMessageSize];
        const size_t size = W::Encode(object, body, message, sizeof(message));
        REQUIRE(size != 0);
        PushRaw(Bytes(message, message + size));
    }

    // An event that has an opcode of its own beside the request's (EventOp).
    template <typename Body> void SayRelayed(uint32_t object, const Body& body)
    {
        uint8_t message[W::MaxMessageSize];
        const size_t size = W::EncodeRelayed(object, body, message, sizeof(message));
        REQUIRE(size != 0);
        PushRaw(Bytes(message, message + size));
    }

    void SayTime(int64_t now)
    {
        Say(0, W::Time{static_cast<uint32_t>(now), static_cast<uint32_t>(now >> 32)});
    }

    void SayBare(W::Opcode opcode, uint32_t object)
    {
        uint8_t message[W::MaxMessageSize];
        const size_t size = W::EncodeBare(opcode, object, message, sizeof(message));
        REQUIRE(size != 0);
        PushRaw(Bytes(message, message + size));
    }

    void PushRaw(const Bytes& bytes)
    {
        incoming.insert(incoming.end(), bytes.begin(), bytes.end());
        out_total += bytes.size();
    }

    void Configure(uint32_t surface, uint32_t width, uint32_t height, uint32_t state = 0)
    {
        ++configure_serial;
        Say(surface, W::Configure{configure_serial, width, height, state});
    }

    // The server ends a popup: PopupDone, and from then on every request but DestroySurface and
    // DestroyBuffer that reaches it after the client has read this is a violation of the client's.
    void EndPopup(uint32_t surface)
    {
        surfaces.at(surface).ended = true;
        SayBare(W::Opcode::PopupDone, surface);
    }

    bool ClientKnowsFree(uint32_t number) const
    {
        const ServerBuffer& buffer = buffers.at(number);
        if (!buffer.ever_attached)
        {
            return true;
        }
        return buffer.release_end != 0 && consumed >= buffer.release_end;
    }

    const ServerBuffer* BufferOf(const uint32_t* pixels) const
    {
        for (const auto& entry : buffers)
        {
            if (entry.second.memory->data() == pixels)
            {
                return &entry.second;
            }
        }
        return nullptr;
    }

    size_t LiveServerBuffers() const { return buffers.size(); }

    size_t Count(W::Opcode opcode) const
    {
        return static_cast<size_t>(
            std::count_if(requests.begin(), requests.end(),
                          [opcode](const W::Message& message) { return message.opcode == opcode; }));
    }

private:
    Io Accept(const uint8_t* bytes, size_t length, int descriptor, size_t* count)
    {
        if (closed_by_client)
        {
            return Io::Closed;
        }
        ++write_calls;
        if (write_closed)
        {
            return Io::Closed;
        }
        if (fail_write_at >= 0 && write_calls - 1 == fail_write_at)
        {
            return Io::Failed;
        }
        if (block_writes)
        {
            return Io::WouldBlock;
        }
        size_t take = write_limit != 0 ? std::min(length, write_limit) : length;
        if (take == 0)
        {
            return Io::WouldBlock;
        }
        if (descriptor >= 0)
        {
            const auto found = descriptors.find(descriptor);
            if (found == descriptors.end())
            {
                violations.push_back("a descriptor that is not open was sent");
            }
            else
            {
                if (m_slot != nullptr)
                {
                    violations.push_back("two descriptors");
                }
                m_slot = found->second;
            }
        }
        std::size_t used = 0;
        while (used < take)
        {
            const size_t fed = m_decoder.Feed(bytes + used, take - used);
            used += fed;
            for (;;)
            {
                W::Message message;
                const W::DecodeStatus status = m_decoder.Next(&message);
                if (status == W::DecodeStatus::Need)
                {
                    break;
                }
                if (status == W::DecodeStatus::Bad)
                {
                    violations.push_back("the client sent a bad message");
                    return Io::Failed;
                }
                Handle(message);
            }
            if (fed == 0)
            {
                break;
            }
        }
        *count = take;
        return Io::Done;
    }

    void Handle(const W::Message& message)
    {
        requests.push_back(message);
        if (message.opcode != W::Opcode::CreateBuffer && m_slot != nullptr)
        {
            violations.push_back("a descriptor with another message");
            m_slot.reset();
        }
        switch (message.opcode)
        {
        case W::Opcode::Hello:
            if (answer_hello)
            {
                Say(0, welcome);
                Say(0, W::Output{640, 480, 1000});
                Say(0, W::Theme{1, 2, 0});
            }
            break;
        case W::Opcode::CreateSurface:
            surfaces[message.object] = ServerSurface{};
            surfaces[message.object].role = message.body.create_surface.role;
            if (message.body.create_surface.role == W::RoleWindow)
            {
                Say(message.object, W::Configure{configure_serial, 0, 0, 0});
            }
            break;
        case W::Opcode::PlacePopup:
            PlacePopup(message);
            break;
        case W::Opcode::SetLayer:
            if (Surface(message.object) != nullptr)
            {
                ServerSurface* surface = Surface(message.object);
                if (surface->role != W::RoleLayer || !W::ValidLayer(message.body.set_layer))
                {
                    violations.push_back("a SetLayer on a surface that is no layer, or a bad one");
                }
                surface->layer_pending = true;
                surface->layer_next = message.body.set_layer;
            }
            break;
        case W::Opcode::SetTitle:
        case W::Opcode::SetSizeLimits:
            if (Surface(message.object) != nullptr &&
                Surface(message.object)->role != W::RoleWindow)
            {
                violations.push_back("SetTitle or SetSizeLimits on a popup");
            }
            break;
        case W::Opcode::DestroySurface:
            DestroySurface(message.object);
            break;
        case W::Opcode::CreateBuffer:
            CreateBuffer(message);
            break;
        case W::Opcode::DestroyBuffer:
            DestroyBuffer(message.object);
            break;
        case W::Opcode::Attach:
            if (Surface(message.object) != nullptr)
            {
                Surface(message.object)->attach_pending = true;
                Surface(message.object)->pending = message.body.attach.buffer;
            }
            break;
        case W::Opcode::Damage:
            if (Surface(message.object) != nullptr)
            {
                const W::Damage& d = message.body.damage;
                Surface(message.object)->damage.push_back(Rect{d.x, d.y, d.width, d.height});
            }
            break;
        case W::Opcode::RequestFrame:
            if (Surface(message.object) != nullptr)
            {
                Surface(message.object)->frame_pending = true;
            }
            break;
        case W::Opcode::Commit:
            Commit(message.object, message.body.commit.serial);
            break;
        case W::Opcode::Pong:
            ++pongs;
            last_pong = message.body.pong.serial;
            break;
        case W::Opcode::Wait:
            if (!W::ValidWait(message.body.wait))
            {
                violations.push_back("a bad Wait");
            }
            wait_requests.push_back(message.body.wait);
            break;
        case W::Opcode::Advance:
            if (!W::ValidAdvance(message.body.advance))
            {
                violations.push_back("a bad Advance");
            }
            advance_requests.push_back(message.body.advance);
            if (answer_advance)
            {
                W::Advanced answer = {};
                answer.serial = message.body.advance.serial;
                answer.status = W::AdvanceDone;
                answer.now_low = static_cast<uint32_t>(now);
                Say(0, answer);
            }
            break;
        case W::Opcode::InjectKey:
            if (!W::ValidInjectKey(message.body.inject_key))
            {
                violations.push_back("a bad InjectKey");
            }
            key_injections.push_back(message.body.inject_key);
            Say(0, W::Injected{message.body.inject_key.serial, W::InjectDone});
            break;
        case W::Opcode::InjectPointer:
            if (!W::ValidInjectPointer(message.body.inject_pointer))
            {
                violations.push_back("a bad InjectPointer");
            }
            pointer_injections.push_back(message.body.inject_pointer);
            Say(0, W::Injected{message.body.inject_pointer.serial, W::InjectDone});
            break;
        case W::Opcode::Capture:
        {
            const W::Capture& request = message.body.capture;
            const auto into = buffers.find(request.buffer);
            if (!W::ValidCapture(request) || into == buffers.end() || !into->second.live ||
                into->second.current || into->second.format != W::FormatPremultipliedArgb)
            {
                violations.push_back("a bad Capture");
            }
            capture_requests.push_back(request);
            if (answer_capture)
            {
                W::Captured answer = capture_answer;
                answer.serial = request.serial;
                Say(0, answer);
            }
            break;
        }
        default:
            break;
        }
    }

    ServerSurface* Surface(uint32_t number)
    {
        const auto found = surfaces.find(number);
        if (found == surfaces.end())
        {
            violations.push_back("a request for a surface that is not there");
            return nullptr;
        }
        return &found->second;
    }

    void PlacePopup(const W::Message& message)
    {
        ServerSurface* surface = Surface(message.object);
        if (surface == nullptr)
        {
            return;
        }
        const auto parent = surfaces.find(message.body.place_popup.parent);
        if (surface->role == W::RoleWindow || surface->placed || parent == surfaces.end() ||
            parent->second.ended)
        {
            violations.push_back("a bad PlacePopup");
        }
        else if (surface->current != 0 || surface->attach_pending)
        {
            violations.push_back("PlacePopup after a buffer");
        }
        surface->placed = true;
        surface->place = message.body.place_popup;
    }

    void CreateBuffer(const W::Message& message)
    {
        Memory memory = m_slot;
        m_slot.reset();
        if (memory == nullptr)
        {
            violations.push_back("CreateBuffer without a descriptor");
            return;
        }
        if (buffers.count(message.object) != 0)
        {
            violations.push_back("buffer number reused");
        }
        if (buffers.size() >= welcome.max_buffers)
        {
            violations.push_back("more buffers than the limit");
        }
        // A buffer is made only when the client knows of none that is free.
        for (const auto& entry : buffers)
        {
            if (entry.second.live && ClientKnowsFree(entry.first))
            {
                violations.push_back("a buffer made while another was known to be free");
            }
        }
        uint32_t live = 0;
        for (const auto& entry : buffers)
        {
            live += entry.second.live ? 1 : 0;
        }
        if (one_window && live >= 3)
        {
            violations.push_back("a fourth live buffer");
        }
        const W::CreateBuffer& body = message.body.create_buffer;
        if (memory->size() * 4 < uint64_t{body.width} * body.height * 4)
        {
            violations.push_back("an object smaller than its buffer");
        }
        ServerBuffer buffer;
        buffer.memory = memory;
        buffer.width = body.width;
        buffer.height = body.height;
        buffer.format = body.format;
        buffers[message.object] = buffer;
    }

    void DestroyBuffer(uint32_t number)
    {
        const auto found = buffers.find(number);
        if (found == buffers.end())
        {
            violations.push_back("DestroyBuffer of a buffer that is not there");
            return;
        }
        found->second.live = false;
        if (!found->second.current)
        {
            buffers.erase(found);
        }
    }

    void DestroySurface(uint32_t number)
    {
        const auto found = surfaces.find(number);
        if (found == surfaces.end())
        {
            violations.push_back("DestroySurface of a surface that is not there");
            return;
        }
        const uint32_t current = found->second.current;
        surfaces.erase(found);
        const auto buffer = buffers.find(current);
        if (current != 0 && buffer != buffers.end())
        {
            buffer->second.current = false;
            if (!buffer->second.live)
            {
                buffers.erase(buffer);
            }
        }
    }

    void Commit(uint32_t number, uint32_t serial)
    {
        ServerSurface* surface = Surface(number);
        if (surface == nullptr)
        {
            return;
        }
        if (serial > configure_serial)
        {
            violations.push_back("a serial never sent");
        }
        const bool popup = surface->role == W::RolePopup || surface->role == W::RoleTooltip;
        if (popup && (serial != 0 || (surface->attach_pending && !surface->placed)))
        {
            violations.push_back("a popup commit with a serial, or before PlacePopup");
        }
        if (surface->layer_pending)
        {
            surface->layer_pending = false;
            surface->layer = surface->layer_next;
            surface->layer_set = true;
        }
        if (surface->role == W::RoleLayer && surface->attach_pending && !surface->layer_set)
        {
            violations.push_back("a layer's buffer committed before its SetLayer");
        }
        surface->last_serial = serial;
        ++surface->commits;
        bool whole = false;
        if (surface->attach_pending)
        {
            surface->attach_pending = false;
            const auto next = buffers.find(surface->pending);
            if (next == buffers.end())
            {
                violations.push_back("attach of a buffer that is not there");
                return;
            }
            if (surface->pending != surface->current)
            {
                if (next->second.current || (next->second.ever_attached &&
                                             !ClientKnowsFree(surface->pending)))
                {
                    violations.push_back("attach of a buffer the server holds");
                }
                const uint32_t old = surface->current;
                surface->current = surface->pending;
                next->second.current = true;
                next->second.ever_attached = true;
                next->second.release_end = 0;
                if (next->second.width != surface->picture_width ||
                    next->second.height != surface->picture_height)
                {
                    surface->picture_width = next->second.width;
                    surface->picture_height = next->second.height;
                    surface->picture.assign(
                        static_cast<size_t>(surface->picture_width) * surface->picture_height, 0);
                    whole = true;
                }
                const auto previous = buffers.find(old);
                if (old != 0 && previous != buffers.end())
                {
                    previous->second.current = false;
                    if (previous->second.live)
                    {
                        SayBare(W::Opcode::Release, old);
                        previous->second.release_end = out_total;
                    }
                    else
                    {
                        buffers.erase(previous);
                    }
                }
            }
        }
        if (surface->current != 0)
        {
            const ServerBuffer& shown = buffers.at(surface->current);
            std::vector<Rect> parts = surface->damage;
            if (whole || parts.size() > W::MaxPendingDamage)
            {
                parts = {Rect{0, 0, static_cast<int32_t>(shown.width),
                              static_cast<int32_t>(shown.height)}};
            }
            for (const Rect& part : parts)
            {
                const int32_t x0 = std::max(part.x, 0);
                const int32_t y0 = std::max(part.y, 0);
                const int32_t x1 = std::min<int32_t>(part.x + part.width, shown.width);
                const int32_t y1 = std::min<int32_t>(part.y + part.height, shown.height);
                for (int32_t y = y0; y < y1; ++y)
                {
                    for (int32_t x = x0; x < x1; ++x)
                    {
                        const size_t at = static_cast<size_t>(y) * shown.width + x;
                        surface->picture[at] = (*shown.memory)[at];
                    }
                }
            }
        }
        surface->damage.clear();
        if (surface->frame_pending)
        {
            surface->frame_pending = false;
            Say(number, W::Frame{static_cast<uint32_t>(now)});
        }
    }

    W::Decoder m_decoder;
    Memory m_slot;
};

} // namespace FakePeers

#endif

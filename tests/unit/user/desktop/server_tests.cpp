#include <catch2/catch_test_macros.hpp>

#include "libc/include/featheros/input.h"
#include "fake_transport.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Testing;
namespace W = FeatherOS::Desktop::Wire;
namespace G = FeatherOS::Graphics;

namespace
{

using Msgs = std::vector<W::Message>;
constexpr int32_t OutputWidth = 640;
constexpr int32_t OutputHeight = 480;

template <typename Body> Bytes Make(uint32_t object, const Body& body)
{
    Bytes out(W::MaxMessageSize);
    const size_t size = W::Encode(object, body, out.data(), out.size());
    REQUIRE(size != 0);
    out.resize(size);
    return out;
}

Bytes MakeBare(W::Opcode opcode, uint32_t object)
{
    Bytes out(W::MaxMessageSize);
    const size_t size = W::EncodeBare(opcode, object, out.data(), out.size());
    REQUIRE(size != 0);
    out.resize(size);
    return out;
}

Bytes Raw(uint16_t opcode, uint16_t size, uint32_t object, const Bytes& body = {})
{
    Bytes out(8 + body.size());
    std::memcpy(out.data(), &opcode, 2);
    std::memcpy(out.data() + 2, &size, 2);
    std::memcpy(out.data() + 4, &object, 4);
    std::copy(body.begin(), body.end(), out.begin() + 8);
    return out;
}

// Like Make, but with no check of the object rule: what a hostile client may send.
template <typename Body> Bytes Loose(uint32_t object, const Body& body)
{
    const auto* raw = reinterpret_cast<const uint8_t*>(&body);
    return Raw(static_cast<uint16_t>(Body::Op), static_cast<uint16_t>(W::HeaderSize + sizeof(Body)),
               object, Bytes(raw, raw + sizeof(Body)));
}

Bytes Cat(const std::vector<Bytes>& parts)
{
    Bytes out;
    for (const Bytes& part : parts)
    {
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

// The window policy these tests run the server under: M39's, which the server had until the desk
// took it over (design M40 1.9): the cascade placement, the stack, raise on a press, the focus
// moving to the top window after a removal and the Super drag. The real policy is Desk's, and
// desk_tests.cpp tests that one over the same server. Unlike the desk, this one places a window
// inside the observer call, so that a request leaves the window where the tests look for it.
class TestPolicy final : public SeatHost, public WindowObserver
{
public:
    TestPolicy(Server* server, Scene* scene) : m_server(server), m_scene(scene)
    {
        m_server->SetObserver(this);
    }
    ~TestPolicy() override
    {
        m_server->SetObserver(nullptr);
    }

    SurfaceId Top() const
    {
        return m_stack.empty() ? 0 : m_stack.back();
    }

    void Raise(SurfaceId surface)
    {
        if (m_server->RoleOf(surface) != W::RoleWindow || !m_server->IsMapped(surface))
        {
            return;
        }
        m_scene->Raise(m_server->NodeOf(surface));
        m_stack.erase(std::remove(m_stack.begin(), m_stack.end(), surface), m_stack.end());
        m_stack.push_back(surface);
    }

    void Move(SurfaceId surface, int32_t dx, int32_t dy)
    {
        int32_t x = 0;
        int32_t y = 0;
        if (m_server->RoleOf(surface) != W::RoleWindow || !m_server->IsMapped(surface) ||
            !m_server->SurfaceOrigin(surface, &x, &y))
        {
            return;
        }
        const auto narrow = [](int64_t value)
        { return static_cast<int32_t>(std::clamp<int64_t>(value, INT32_MIN, INT32_MAX)); };
        m_server->PlaceSurface(surface, narrow(int64_t{x} + dx), narrow(int64_t{y} + dy));
    }

    // What the loop does after each seat call and request.
    void Settle(Seat* seat)
    {
        const SurfaceId focus = seat->Focus();
        m_server->ApplySeatActions(seat);
        if (focus != 0 && seat->Focus() == 0 && !m_server->IsMapped(focus))
        {
            seat->SetFocus(Top());
        }
        if (m_grab != 0 && !m_server->IsMapped(m_grab))
        {
            m_grab = 0;
            seat->CancelGrab(0);
        }
    }

    void WindowMapped(SurfaceId surface, uint32_t, uint32_t) override
    {
        const int32_t at = 64 + 32 * static_cast<int32_t>(m_placed++ % 8);
        m_server->PlaceSurface(surface, at, at);
        m_scene->Raise(m_server->NodeOf(surface));
        m_stack.push_back(surface);
    }
    void WindowCommitted(SurfaceId, uint32_t, uint32_t, uint32_t) override {}
    void WindowChanged(SurfaceId) override {}
    void WindowUnmapping(SurfaceId) override {}
    void WindowUnmapped(SurfaceId surface) override
    {
        m_stack.erase(std::remove(m_stack.begin(), m_stack.end(), surface), m_stack.end());
    }
    void PopupMapped(SurfaceId, int32_t, int32_t, uint32_t, uint32_t) override {}

    SurfaceId SurfaceAt(int32_t x, int32_t y) override
    {
        return m_server->SurfaceAt(x, y);
    }
    bool SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) override
    {
        return m_server->SurfaceOrigin(surface, x, y);
    }
    void PointerEnter(SurfaceId surface, int32_t x, int32_t y) override
    {
        m_server->SendPointerEnter(surface, x, y);
    }
    void PointerLeave(SurfaceId surface) override
    {
        m_server->SendPointerLeave(surface);
    }
    void PointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms) override
    {
        m_server->SendPointerMotion(surface, x, y, time_ms);
    }
    void PointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                       uint32_t modifiers) override
    {
        m_server->SendPointerButton(surface, button, pressed, time_ms, modifiers);
    }
    void PointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                       uint32_t time_ms) override
    {
        m_server->SendPointerScroll(surface, horizontal, vertical, time_ms);
    }
    void KeyEnter(SurfaceId surface, uint32_t modifiers) override
    {
        m_server->SendKeyEnter(surface, modifiers);
    }
    void KeyLeave(SurfaceId surface) override
    {
        m_server->SendKeyLeave(surface);
    }
    void Key(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
             uint32_t time_ms) override
    {
        m_server->SendKey(surface, code, kind, modifiers, time_ms);
    }
    PressResult Press(int32_t x, int32_t y, uint32_t button, uint32_t, uint32_t) override
    {
        const SurfaceId under = m_server->SurfaceAt(x, y);
        if (m_server->DismissPopups(under) || under == 0)
        {
            return {PressAction::Swallow, false, 0};
        }
        Raise(under);
        const SurfaceId focus =
            m_server->RoleOf(under) != W::RoleWindow ? m_server->ParentOf(under) : under;
        if (button == BTN_LEFT && m_super)
        {
            m_grab = under;
            m_last_x = x;
            m_last_y = y;
            return {PressAction::Grab, focus != 0, focus};
        }
        return {PressAction::Deliver, focus != 0, focus};
    }
    void GrabMotion(int32_t x, int32_t y, uint32_t) override
    {
        Move(m_grab, x - m_last_x, y - m_last_y);
        m_last_x = x;
        m_last_y = y;
    }
    void GrabEnd(bool, uint32_t) override
    {
        m_grab = 0;
    }
    void Hover(int32_t, int32_t) override {}
    bool TakeKey(uint16_t, KeyKind, uint32_t, uint32_t) override
    {
        return false;
    }
    void ModifiersChanged(uint32_t, bool super_held) override
    {
        m_super = super_held;
    }

private:
    Server* m_server;
    Scene* m_scene;
    std::vector<SurfaceId> m_stack; // bottom to top
    uint32_t m_placed = 0;
    bool m_super = false;
    SurfaceId m_grab = 0;
    int32_t m_last_x = 0;
    int32_t m_last_y = 0;
};

struct Rig;
bool CleanPicture(Rig& rig);

struct Rig
{
    FakeTransport fake;
    Scene scene;
    Server server;
    TestPolicy policy;
    std::map<ClientId, size_t> seen;
    int stale_reads = 0;
    int unmaps_seen = 0;
    int64_t now = 0;
    std::function<void(const G::Surface&)> on_picture;

    Rig() : server(&fake, &scene), policy(&server, &scene)
    {
        scene.SetOutput(OutputWidth, OutputHeight);
        server.SetOutput(OutputWidth, OutputHeight);
        server.SetTheme(3, 1, 0);
    }

    bool Accept(ClientId client)
    {
        return server.Accept(client, now);
    }

    // After every `every`th unmap, the whole scene is painted: a node that still showed the
    // memory just unmapped would read poison.
    void WatchUnmaps(int every)
    {
        fake.after_unmap = [this, every]
        {
            if (++unmaps_seen % every == 0 && !CleanPicture(*this))
            {
                ++stale_reads;
            }
        };
    }

    void Send(ClientId client, const Bytes& bytes, const std::vector<int>& descriptors = {},
              bool truncated = false)
    {
        server.Receive(client, bytes.data(), bytes.size(), descriptors.data(), descriptors.size(),
                       truncated, now);
    }

    template <typename Body>
    void Req(ClientId client, uint32_t object, const Body& body,
             const std::vector<int>& descriptors = {})
    {
        Send(client, Make(object, body), descriptors);
    }

    void Bare(ClientId client, W::Opcode opcode, uint32_t object)
    {
        Send(client, MakeBare(opcode, object));
    }

    void Hello(ClientId client)
    {
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, "test");
        Req(client, 0, hello);
    }

    void Connect(ClientId client)
    {
        REQUIRE(Accept(client));
        Hello(client);
        New(client);
    }

    void CreateSurface(ClientId client, uint32_t number)
    {
        Req(client, number, W::CreateSurface{W::RoleWindow});
    }

    int CreateBuffer(ClientId client, uint32_t number, uint32_t width, uint32_t height,
                     uint32_t format = W::FormatXrgb)
    {
        const int descriptor = fake.Open(uint64_t{width} * height * 4);
        Req(client, number, W::CreateBuffer{width, height, format}, {descriptor});
        return descriptor;
    }

    void Attach(ClientId client, uint32_t surface, uint32_t buffer)
    {
        Req(client, surface, W::Attach{buffer});
    }

    void Damage(ClientId client, uint32_t surface, int32_t x, int32_t y, int32_t width,
                int32_t height)
    {
        Req(client, surface, W::Damage{x, y, width, height});
    }

    void Commit(ClientId client, uint32_t surface, uint32_t serial = 1)
    {
        Req(client, surface, W::Commit{serial});
    }

    void Window(ClientId client, uint32_t surface, uint32_t buffer, uint32_t width,
                uint32_t height, uint32_t format = W::FormatXrgb)
    {
        CreateSurface(client, surface);
        CreateBuffer(client, buffer, width, height, format);
        Attach(client, surface, buffer);
        Commit(client, surface);
    }

    Msgs Decode(ClientId client)
    {
        W::Decoder decoder(W::Direction::Events);
        const Bytes& bytes = fake.sent[client];
        Msgs messages;
        size_t offset = 0;
        while (offset < bytes.size())
        {
            offset += decoder.Feed(bytes.data() + offset, bytes.size() - offset);
            for (;;)
            {
                W::Message message;
                const W::DecodeStatus status = decoder.Next(&message);
                if (status == W::DecodeStatus::Bad)
                {
                    FAIL("the server sent a message its own decoder refuses");
                }
                if (status == W::DecodeStatus::Need)
                {
                    break;
                }
                messages.push_back(message);
            }
        }
        return messages;
    }

    // What the client received since the last call, after the queue was flushed.
    Msgs New(ClientId client)
    {
        server.Flush();
        const Msgs all = Decode(client);
        Msgs fresh(all.begin() + static_cast<std::ptrdiff_t>(std::min(seen[client], all.size())),
                   all.end());
        seen[client] = all.size();
        return fresh;
    }

    SurfaceId Id(ClientId client, uint32_t surface)
    {
        return server.FindSurface(client, surface);
    }
};

size_t Count(const Msgs& messages, W::Opcode opcode, uint32_t object = UINT32_MAX)
{
    size_t count = 0;
    for (const W::Message& message : messages)
    {
        count += message.opcode == opcode && (object == UINT32_MAX || message.object == object);
    }
    return count;
}

std::vector<uint32_t> Objects(const Msgs& messages, W::Opcode opcode)
{
    std::vector<uint32_t> objects;
    for (const W::Message& message : messages)
    {
        if (message.opcode == opcode)
        {
            objects.push_back(message.object);
        }
    }
    return objects;
}

// Nothing of a mapped window reads memory that was unmapped.
bool CleanPicture(Rig& rig)
{
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.SetOutput(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    if (rig.on_picture)
    {
        rig.on_picture(target);
    }
    const uint32_t* pixels = target.Pixels();
    for (size_t index = 0; index < size_t{OutputWidth} * OutputHeight; ++index)
    {
        if ((pixels[index] & 0x00FFFFFFU) == Poison)
        {
            return false;
        }
    }
    return true;
}

// The Error is the client's last message, the client is gone and nothing of it is left (I2, I3,
// I7): a disconnect, no state, and (with one client) no mapping, descriptor or node.
void ExpectDisconnected(Rig& rig, ClientId client, W::ErrorCode code)
{
    const Msgs events = rig.New(client);
    REQUIRE(!events.empty());
    CHECK(events.back().opcode == W::Opcode::Error);
    CHECK(events.back().body.error.code == static_cast<uint32_t>(code));
    CHECK(Count(events, W::Opcode::Error) == 1);
    CHECK(!rig.server.HasClient(client));
    CHECK(rig.fake.Disconnects(client) == 1);
    CHECK(rig.server.SurfaceCount(client) == 0);
    CHECK(rig.server.BufferCount(client) == 0);
    CHECK(rig.server.MappedBytes(client) == 0);
}

void ExpectNothingLeft(Rig& rig)
{
    CHECK(rig.server.ClientCount() == 0);
    CHECK(rig.server.TotalBuffers() == 0);
    CHECK(rig.fake.objects.empty());
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(rig.fake.double_closes == 0);
    CHECK(rig.fake.bad_unmaps == 0);
    CHECK(rig.fake.unknown_maps == 0);
    CHECK(rig.stale_reads == 0);
    CHECK(rig.scene.NodeAt(100, 100) == 0);
    CHECK(rig.scene.NodeAt(320, 240) == 0);
    CHECK(CleanPicture(rig));
}

constexpr uint32_t A = 1;
constexpr uint32_t B = 2;

} // namespace

// ----------------------------------------------------------------------------------------------
// T7: the state rules of 1.4

TEST_CASE("server sends the welcome, the output and the theme after a good hello", "[server]")
{
    Rig rig;
    REQUIRE(rig.Accept(A));
    CHECK(!rig.server.Greeted(A));
    rig.Hello(A);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 3);
    CHECK(events[0].opcode == W::Opcode::Welcome);
    CHECK(events[0].body.welcome.version == W::Version);
    CHECK(events[0].body.welcome.max_surfaces == 8);
    CHECK(events[0].body.welcome.max_buffers == 16);
    CHECK(events[0].body.welcome.max_buffer_side == 4096);
    CHECK(events[0].body.welcome.max_buffer_pixels == 16U * 1024 * 1024);
    CHECK(events[0].body.welcome.max_mapped_bytes == 64U * 1024 * 1024);
    CHECK(events[0].body.welcome.max_damage == 32);
    CHECK(events[1].opcode == W::Opcode::Output);
    CHECK(events[1].body.output.width == 640);
    CHECK(events[1].body.output.height == 480);
    CHECK(events[1].body.output.scale == 1000);
    CHECK(events[2].opcode == W::Opcode::Theme);
    CHECK(events[2].body.theme.theme == 3);
    CHECK(events[2].body.theme.accent == 1);
    CHECK(rig.server.Greeted(A));
}

TEST_CASE("server tells greeted clients, and only them, when the output or the theme changes",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    REQUIRE(rig.Accept(B));
    rig.server.SetOutput(800, 600);
    rig.server.SetTheme(5, 2, W::ThemeFlagReduceMotion);
    const Msgs a = rig.New(A);
    REQUIRE(a.size() == 2);
    CHECK(a[0].opcode == W::Opcode::Output);
    CHECK(a[0].body.output.width == 800);
    CHECK(a[0].body.output.height == 600);
    CHECK(a[1].opcode == W::Opcode::Theme);
    CHECK(a[1].body.theme.flags == W::ThemeFlagReduceMotion);
    CHECK(rig.New(B).empty());
    rig.Hello(B);
    const Msgs b = rig.New(B);
    REQUIRE(b.size() == 3);
    CHECK(b[1].body.output.width == 800);
    CHECK(b[2].body.theme.theme == 5);
}

TEST_CASE("server creates a surface with Configure serial 1 and size 0x0", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.CreateSurface(A, 7);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Configure);
    CHECK(events[0].object == 7);
    CHECK(events[0].body.configure.serial == 1);
    CHECK(events[0].body.configure.width == 0);
    CHECK(events[0].body.configure.height == 0);
    CHECK(events[0].body.configure.state == 0);
    const SurfaceId surface = rig.Id(A, 7);
    REQUIRE(surface != 0);
    CHECK(rig.server.SurfaceExists(surface));
    CHECK(!rig.server.IsMapped(surface));
    CHECK(rig.server.ConfigureSerial(surface) == 1);
    CHECK(rig.server.SurfaceAt(100, 100) == 0);
}

TEST_CASE("server keeps attach, damage, opaque and frame pending until the commit", "[server]")
{
    Rig rig;
    rig.Connect(A);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    rig.CreateSurface(A, 1);
    rig.CreateBuffer(A, 1, 64, 48, W::FormatPremultipliedArgb);
    rig.Attach(A, 1, 1);
    rig.Damage(A, 1, 0, 0, 10, 10);
    rig.Req(A, 1, W::SetOpaque{0, 0, 32, 32});
    rig.Bare(A, W::Opcode::RequestFrame, 1);
    const SurfaceId surface = rig.Id(A, 1);
    CHECK(rig.server.HasPendingAttach(surface));
    CHECK(rig.server.PendingBuffer(surface) == 1);
    CHECK(rig.server.CurrentBuffer(surface) == 0);
    CHECK(!rig.server.IsMapped(surface));
    CHECK(rig.scene.Damaged().Empty());
    CHECK(rig.server.SurfaceAt(70, 70) == 0);
    CHECK(!rig.server.FramePending(surface));
    CHECK(!rig.server.NeedsFrame());

    rig.Commit(A, 1);
    CHECK(!rig.server.HasPendingAttach(surface));
    CHECK(rig.server.CurrentBuffer(surface) == 1);
    CHECK(rig.server.IsMapped(surface));
    CHECK(rig.server.SurfaceAt(70, 70) == surface);
    CHECK(!rig.scene.Damaged().Empty());
    CHECK(rig.server.FramePending(surface));
    CHECK(rig.server.NeedsFrame());
}

TEST_CASE("server applies title, size limits and pointer shape at once", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.CreateSurface(A, 1);
    const SurfaceId surface = rig.Id(A, 1);
    CHECK(std::string(rig.server.TitleOf(surface)).empty());
    CHECK(rig.server.PointerShapeOf(surface) == static_cast<uint32_t>(W::PointerShape::Arrow));

    W::SetTitle title = {};
    W::CopyString(title.title, W::TitleLength, "h\xC3\xA9llo");
    rig.Req(A, 1, title);
    CHECK(std::string(rig.server.TitleOf(surface)) == "h\xC3\xA9llo");
    // A full-length title keeps its terminator.
    W::SetTitle long_title = {};
    std::memset(long_title.title, 'x', W::TitleLength - 1);
    rig.Req(A, 1, long_title);
    CHECK(std::strlen(rig.server.TitleOf(surface)) == W::TitleLength - 1);

    rig.Req(A, 1, W::SetSizeLimits{10, 20, 0, 0xFFFFFFFFU});
    uint32_t limits[4];
    rig.server.SizeLimitsOf(surface, limits);
    CHECK(limits[0] == 10);
    CHECK(limits[1] == 20);
    CHECK(limits[2] == 0);
    CHECK(limits[3] == 4096);

    rig.Req(A, 1, W::SetPointer{static_cast<uint32_t>(W::PointerShape::Text)});
    CHECK(rig.server.PointerShapeOf(surface) == static_cast<uint32_t>(W::PointerShape::Text));
    CHECK(rig.server.HasClient(A));
}

TEST_CASE("server places windows at 64 plus 32 for each one mapped", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(A, 2, 2, 100, 80);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(A, 1), &x, &y));
    CHECK(x == 64);
    CHECK(y == 64);
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(A, 2), &x, &y));
    CHECK(x == 96);
    CHECK(y == 96);
    // The newer one is on top where they overlap.
    CHECK(rig.server.SurfaceAt(100, 100) == rig.Id(A, 2));
    CHECK(rig.server.SurfaceAt(70, 70) == rig.Id(A, 1));
    CHECK(rig.policy.Top() == rig.Id(A, 2));
}

TEST_CASE("server wraps the placement after eight windows", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    for (uint32_t index = 1; index <= 8; ++index)
    {
        rig.Window(index % 2 == 0 ? A : B, index, index, 20, 20);
    }
    rig.Window(A, 20, 20, 20, 20);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(A, 20), &x, &y));
    CHECK(x == 64);
    CHECK(y == 64);
}

TEST_CASE("server shows the window's pixels and treats the size as the buffer's", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 50, 30);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    CHECK((target.PixelAt(64, 64) & 0xFFFFFF) == (0xFF102030U + 100 & 0xFFFFFF));
    CHECK((target.PixelAt(64 + 49, 64 + 29) & 0xFFFFFF) == (0xFF102030U + 100 & 0xFFFFFF));
    CHECK(rig.server.SurfaceAt(64 + 49, 64 + 29) == rig.Id(A, 1));
    CHECK(rig.server.SurfaceAt(64 + 50, 64) == 0);
    CHECK(rig.server.SurfaceAt(64, 64 + 30) == 0);
    // A different size than the Configure's (0x0, "the client's choice") is allowed, with no
    // scaling; a bigger buffer on the next commit is shown as it is.
    rig.CreateBuffer(A, 2, 120, 90);
    rig.Attach(A, 1, 2);
    rig.Commit(A, 1);
    CHECK(rig.server.SurfaceAt(64 + 119, 64 + 89) == rig.Id(A, 1));
    CHECK(rig.server.SurfaceAt(64 + 120, 64) == 0);
}

TEST_CASE("server releases the old buffer at the commit that replaces it, not at the attach",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.CreateBuffer(A, 2, 40, 40);
    rig.New(A);
    rig.Attach(A, 1, 2);
    CHECK(Count(rig.New(A), W::Opcode::Release) == 0);
    rig.Damage(A, 1, 0, 0, 40, 40);
    CHECK(Count(rig.New(A), W::Opcode::Release) == 0);
    rig.Commit(A, 1);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Release);
    CHECK(events[0].object == 1);
    CHECK(rig.server.CurrentBuffer(rig.Id(A, 1)) == 2);
    // Neither the current buffer nor the released one is sent again by later commits.
    rig.Commit(A, 1);
    CHECK(rig.New(A).empty());
}

TEST_CASE("server re-attaching the current buffer gives no release", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    rig.Attach(A, 1, 1);
    rig.Damage(A, 1, 0, 0, 10, 10);
    rig.Commit(A, 1);
    CHECK(rig.New(A).empty());
    CHECK(rig.server.CurrentBuffer(rig.Id(A, 1)) == 1);
    CHECK(rig.fake.map_calls == 1);
    // Attach another, then the current one again before the commit: the other one is released
    // (its attach never took effect) and the current one is not.
    rig.CreateBuffer(A, 2, 40, 40);
    rig.New(A);
    rig.Attach(A, 1, 2);
    rig.Attach(A, 1, 1);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Release);
    CHECK(events[0].object == 2);
    rig.Commit(A, 1);
    CHECK(rig.New(A).empty());
    CHECK(rig.server.CurrentBuffer(rig.Id(A, 1)) == 1);
}

TEST_CASE("server never releases the current buffer, also when its re-attach is replaced",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.CreateBuffer(A, 2, 40, 40);
    rig.New(A);
    rig.Attach(A, 1, 1);
    rig.Attach(A, 1, 2);
    CHECK(rig.New(A).empty());
    // Buffer 2 was pending and is dropped for attach 0: released, the current one is not.
    rig.Attach(A, 1, 0);
    const Msgs dropped = rig.New(A);
    REQUIRE(dropped.size() == 1);
    CHECK(dropped[0].object == 2);
    rig.Attach(A, 1, 1);
    rig.Attach(A, 1, 0);
    CHECK(rig.New(A).empty());
    rig.Attach(A, 1, 2);
    CHECK(rig.New(A).empty());
    rig.Commit(A, 1);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Release);
    CHECK(events[0].object == 1);
}

TEST_CASE("server attaching a buffer another surface holds is an error", "[server]")
{
    SECTION("current on another surface")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.CreateSurface(A, 2);
        rig.Attach(A, 2, 1);
        ExpectDisconnected(rig, A, W::ErrorCode::BadObject);
        ExpectNothingLeft(rig);
    }
    SECTION("pending on another surface")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.CreateSurface(A, 2);
        rig.CreateBuffer(A, 1, 40, 40);
        rig.Attach(A, 1, 1);
        rig.Attach(A, 2, 1);
        ExpectDisconnected(rig, A, W::ErrorCode::BadObject);
        ExpectNothingLeft(rig);
    }
    SECTION("free again after its surface replaced it")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.CreateBuffer(A, 2, 40, 40);
        rig.Attach(A, 1, 2);
        rig.Commit(A, 1);
        rig.CreateSurface(A, 2);
        rig.Attach(A, 2, 1);
        rig.Commit(A, 2);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.CurrentBuffer(rig.Id(A, 2)) == 1);
    }
}

TEST_CASE("server releases a pending attach that a later attach replaces", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.CreateBuffer(A, 2, 40, 40);
    rig.CreateBuffer(A, 3, 40, 40);
    rig.New(A);
    rig.Attach(A, 1, 2);
    CHECK(rig.New(A).empty());
    rig.Attach(A, 1, 3);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Release);
    CHECK(events[0].object == 2);
    rig.Commit(A, 1);
    const Msgs after = rig.New(A);
    REQUIRE(after.size() == 1);
    CHECK(after[0].object == 1);
    CHECK(rig.server.CurrentBuffer(rig.Id(A, 1)) == 3);
    // Buffer 2 is free again and can be attached.
    rig.Attach(A, 1, 2);
    CHECK(rig.server.HasClient(A));
}

TEST_CASE("server attach 0 and commit unmaps the window and releases its buffer", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);
    REQUIRE(rig.server.IsMapped(surface));
    rig.Attach(A, 1, 0);
    CHECK(rig.server.IsMapped(surface));
    CHECK(rig.New(A).empty());
    rig.Commit(A, 1);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Release);
    CHECK(events[0].object == 1);
    CHECK(!rig.server.IsMapped(surface));
    CHECK(rig.server.CurrentBuffer(surface) == 0);
    CHECK(rig.server.SurfaceAt(70, 70) == 0);
    CHECK(rig.policy.Top() == 0);
    CHECK(CleanPicture(rig));
    // The buffer is still the client's, and a window can come back: placed anew.
    rig.Attach(A, 1, 1);
    rig.Commit(A, 1);
    CHECK(rig.server.IsMapped(surface));
    CHECK(rig.New(A).empty());
}

TEST_CASE("server keeps a destroyed buffer mapped while it is current, without a release",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.CreateBuffer(A, 2, 40, 40);
    rig.New(A);
    rig.Bare(A, W::Opcode::DestroyBuffer, 1);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.BufferCount(A) == 2);
    CHECK(rig.server.MappedBytes(A) == 2 * 40 * 40 * 4);
    CHECK(rig.fake.LiveMappings() == 2);
    CHECK(rig.fake.unmap_calls == 0);
    CHECK(CleanPicture(rig));
    // Its number is free again while it lives on.
    rig.CreateBuffer(A, 1, 8, 8);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.BufferCount(A) == 3);
    rig.Attach(A, 1, 2);
    rig.Commit(A, 1);
    // No Release for a buffer the client destroyed, and the mapping goes at the commit.
    CHECK(Count(rig.New(A), W::Opcode::Release) == 0);
    CHECK(rig.server.BufferCount(A) == 2);
    CHECK(rig.fake.unmap_calls == 1);
    CHECK(rig.fake.LiveMappings() == 2);
    CHECK(CleanPicture(rig));
}

TEST_CASE("server keeps a destroyed buffer mapped until its surface ends", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.Bare(A, W::Opcode::DestroyBuffer, 1);
    CHECK(rig.fake.LiveMappings() == 1);
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(rig.server.BufferCount(A) == 0);
    CHECK(rig.server.MappedBytes(A) == 0);
    CHECK(CleanPicture(rig));
}

TEST_CASE("server frees an unused buffer at once and one on a destroyed pending attach later",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.CreateSurface(A, 1);
    rig.CreateBuffer(A, 1, 40, 40);
    rig.Bare(A, W::Opcode::DestroyBuffer, 1);
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(rig.server.BufferCount(A) == 0);

    rig.CreateBuffer(A, 1, 40, 40);
    rig.Attach(A, 1, 1);
    rig.Bare(A, W::Opcode::DestroyBuffer, 1);
    CHECK(rig.fake.LiveMappings() == 1);
    // Attach then destroy before the commit: the commit still shows it, and nothing leaks.
    rig.Commit(A, 1);
    CHECK(rig.server.IsMapped(rig.Id(A, 1)));
    CHECK(rig.New(A).size() == 1);
    rig.Attach(A, 1, 0);
    rig.Commit(A, 1);
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(Count(rig.New(A), W::Opcode::Release) == 0);
    CHECK(CleanPicture(rig));
}

TEST_CASE("server destroying a surface with a pending attach frees both buffers", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.CreateBuffer(A, 2, 40, 40);
    rig.Attach(A, 1, 2);
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(rig.server.SurfaceCount(A) == 0);
    CHECK(rig.server.BufferCount(A) == 2);
    CHECK(rig.fake.LiveMappings() == 2);
    // Both are free for a new surface, and the old node is gone.
    CHECK(rig.server.SurfaceAt(70, 70) == 0);
    rig.CreateSurface(A, 1);
    rig.Attach(A, 1, 1);
    rig.Commit(A, 1);
    CHECK(rig.server.HasClient(A));
    CHECK(CleanPicture(rig));
}

TEST_CASE("server serial rules: old accepted, a serial never sent is an error", "[server]")
{
    SECTION("the sent serial and an older one")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.Commit(A, 1, 1);
        rig.Commit(A, 1, 0);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("a serial never sent")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.Commit(A, 1, 2);
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
    SECTION("a huge serial")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.Commit(A, 1, 0xFFFFFFFFU);
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
}

TEST_CASE("server clips damage to the buffer and ignores what is left of nothing", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 100);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    REQUIRE(rig.scene.Damaged().Empty());

    // Empty, negative, and outside: nothing is damaged.
    rig.Damage(A, 1, 10, 10, 0, 5);
    rig.Damage(A, 1, 10, 10, -5, 5);
    rig.Damage(A, 1, 10, 10, 5, -5);
    rig.Damage(A, 1, -50, -50, 50, 50);
    rig.Damage(A, 1, 100, 0, 10, 10);
    rig.Damage(A, 1, 0, 100, 10, 10);
    rig.Damage(A, 1, INT32_MAX, INT32_MAX, INT32_MAX, INT32_MAX);
    rig.Damage(A, 1, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX);
    rig.Commit(A, 1);
    CHECK(rig.scene.Damaged().Empty());

    // Partly outside: the part inside, in the screen's coordinates.
    rig.Damage(A, 1, -10, 90, 30, 30);
    rig.Commit(A, 1);
    G::Region expected(G::Rectangle{64, 64 + 90, 20, 10});
    CHECK(rig.scene.Damaged() == expected);
    rig.scene.Paint(&target);

    // A whole-int32 rectangle covers the buffer, not more.
    rig.Damage(A, 1, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX);
    rig.Damage(A, 1, -1, -1, INT32_MAX, INT32_MAX);
    rig.Commit(A, 1);
    CHECK(rig.scene.Damaged() == G::Region(G::Rectangle{64, 64, 100, 100}));
    CHECK(rig.server.HasClient(A));
}

TEST_CASE("server more than 32 damage rectangles in one commit become the whole surface",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 100);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);

    for (int count = 0; count < 32; ++count)
    {
        rig.Damage(A, 1, 0, 0, 1, 1);
    }
    rig.Commit(A, 1);
    CHECK(rig.scene.Damaged() == G::Region(G::Rectangle{64, 64, 1, 1}));
    rig.scene.Paint(&target);

    for (int count = 0; count < 33; ++count)
    {
        rig.Damage(A, 1, 0, 0, 1, 1);
    }
    rig.Commit(A, 1);
    CHECK(rig.scene.Damaged() == G::Region(G::Rectangle{64, 64, 100, 100}));
    rig.scene.Paint(&target);

    // The count starts again after each commit.
    rig.Damage(A, 1, 5, 5, 1, 1);
    rig.Commit(A, 1);
    CHECK(rig.scene.Damaged() == G::Region(G::Rectangle{69, 69, 1, 1}));
}

TEST_CASE("server damages the old and the new area when the buffer's size changes", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 60);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    rig.CreateBuffer(A, 2, 40, 120);
    rig.Attach(A, 1, 2);
    rig.Commit(A, 1);
    G::Region expected(G::Rectangle{64, 64, 100, 60});
    expected.Add(G::Rectangle{64, 64, 40, 120});
    CHECK(rig.scene.Damaged() == expected);
}

TEST_CASE("server takes an opaque area whatever the buffer and uses it only for ARGB", "[server]")
{
    SECTION("an xrgb buffer ignores a claim, in either order with the attach")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        G::Surface target(OutputWidth, OutputHeight);
        rig.scene.Paint(&target);
        rig.Req(A, 1, W::SetOpaque{0, 0, 10, 10});
        rig.Commit(A, 1);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.scene.Damaged().Empty());
        rig.CreateSurface(A, 2);
        rig.CreateBuffer(A, 2, 40, 40);
        rig.Req(A, 2, W::SetOpaque{0, 0, 10, 10});
        rig.Attach(A, 2, 2);
        rig.Req(A, 2, W::SetOpaque{0, 0, 10, 10});
        rig.Commit(A, 2);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("clearing, empty and negative areas are fine")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.Req(A, 1, W::SetOpaque{0, 0, 0, 0});
        rig.Req(A, 1, W::SetOpaque{5, 5, -3, 10});
        rig.Commit(A, 1);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("a claim made before an ARGB buffer comes counts at its commit")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.CreateBuffer(A, 2, 40, 40, W::FormatPremultipliedArgb);
        rig.Req(A, 1, W::SetOpaque{0, 0, 20, 20});
        rig.Attach(A, 1, 2);
        G::Surface target(OutputWidth, OutputHeight);
        rig.scene.Paint(&target);
        // Pending: nothing of the claim shows before the commit.
        CHECK(rig.scene.Damaged().Empty());
        rig.Commit(A, 1);
        CHECK(rig.server.HasClient(A));
        rig.scene.Paint(&target);
        // Opaque claimed: the covered pixels are painted from the buffer, not blended over the
        // desk, so the top-left pixel is the buffer's own.
        CHECK((target.PixelAt(64, 64) & 0xFFFFFF) == (0xFF102030U + 101 & 0xFFFFFF));
    }
    SECTION("argb takes it, clipped to the buffer, and the claim shows in the picture")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        const int descriptor = rig.CreateBuffer(A, 1, 40, 40, W::FormatPremultipliedArgb);
        rig.Attach(A, 1, 1);
        rig.Req(A, 1, W::SetOpaque{-10, -10, INT32_MAX, INT32_MAX});
        rig.Commit(A, 1);
        CHECK(rig.server.HasClient(A));
        G::Surface target(OutputWidth, OutputHeight);
        rig.scene.Paint(&target);
        CHECK((target.PixelAt(64, 64) & 0xFFFFFF) == (0xFF102030U + descriptor & 0xFFFFFF));
        rig.Req(A, 1, W::SetOpaque{0, 0, 0, 0});
        rig.Commit(A, 1);
        CHECK(rig.server.HasClient(A));
    }
}

TEST_CASE("server sends Frame once, after a presented frame that shows the surface", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    SECTION("only what asked, once")
    {
        rig.server.Presented(1234);
        CHECK(rig.New(A).empty());
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.server.Presented(1250);
        CHECK(rig.New(A).empty());
        rig.Commit(A, 1);
        CHECK(rig.server.NeedsFrame());
        rig.server.Presented(1300);
        const Msgs events = rig.New(A);
        REQUIRE(events.size() == 1);
        CHECK(events[0].opcode == W::Opcode::Frame);
        CHECK(events[0].object == 1);
        CHECK(events[0].body.frame.time == 1300);
        CHECK(!rig.server.NeedsFrame());
        rig.server.Presented(1320);
        CHECK(rig.New(A).empty());
    }
    SECTION("two requests before one present give one frame")
    {
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Commit(A, 1);
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Commit(A, 1);
        rig.server.Presented(1);
        CHECK(Count(rig.New(A), W::Opcode::Frame) == 1);
        rig.server.Presented(2);
        CHECK(rig.New(A).empty());
    }
    SECTION("a request on a surface with no window waits for one")
    {
        rig.CreateSurface(A, 2);
        rig.Bare(A, W::Opcode::RequestFrame, 2);
        rig.Commit(A, 2);
        rig.New(A);
        CHECK(!rig.server.NeedsFrame());
        rig.server.Presented(10);
        CHECK(rig.New(A).empty());
        rig.CreateBuffer(A, 5, 20, 20);
        rig.Attach(A, 2, 5);
        rig.Bare(A, W::Opcode::RequestFrame, 2);
        rig.Commit(A, 2);
        rig.server.Presented(20);
        CHECK(Count(rig.New(A), W::Opcode::Frame, 2) == 1);
    }
    SECTION("unmapping drops the request")
    {
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Attach(A, 1, 0);
        rig.Commit(A, 1);
        rig.New(A);
        rig.server.Presented(10);
        CHECK(Count(rig.New(A), W::Opcode::Frame) == 0);
    }
}

TEST_CASE("server sends no Frame to a covered window until it would be drawn", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 40, 40);
    // B's window is opaque and larger, on top, at (96, 96): A at (64, 64) is only partly hidden;
    // move B over A by hand through the seat's host.
    rig.Window(B, 1, 1, 200, 200);
    rig.policy.Move(rig.Id(B, 1), -32, -32);
    rig.New(A);
    rig.New(B);
    REQUIRE(rig.scene.Covered(rig.server.NodeOf(rig.Id(A, 1))));

    rig.Bare(A, W::Opcode::RequestFrame, 1);
    rig.Commit(A, 1);
    CHECK(!rig.server.NeedsFrame());
    rig.server.Presented(100);
    CHECK(Count(rig.New(A), W::Opcode::Frame) == 0);
    CHECK(rig.server.FramePending(rig.Id(A, 1)));

    // Uncover it: it is drawn, so the frame goes.
    rig.policy.Move(rig.Id(B, 1), 300, 0);
    CHECK(rig.server.NeedsFrame());
    rig.server.Presented(200);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Frame);
    CHECK(events[0].body.frame.time == 200);
}

TEST_CASE("server sends Frame to a covered window whose thumbnail is shown, at most every 100 ms",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 40, 40);
    rig.Window(B, 1, 1, 200, 200);
    rig.policy.Move(rig.Id(B, 1), -32, -32);
    const SurfaceId covered = rig.Id(A, 1);
    REQUIRE(rig.scene.Covered(rig.server.NodeOf(covered)));
    const auto ask = [&](int64_t time)
    {
        rig.now = time;
        rig.server.Tick(time);
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Commit(A, 1);
    };
    const auto frames = [&](uint32_t time)
    {
        rig.server.Presented(time);
        return Count(rig.New(A), W::Opcode::Frame);
    };
    rig.New(A);
    rig.New(B);

    SECTION("a window that is not thumbnailed waits to be uncovered")
    {
        ask(1000);
        CHECK(!rig.server.NeedsFrame());
        CHECK(rig.server.FrameWake() == -1);
        CHECK(frames(1000) == 0);
    }
    SECTION("the first frame goes at once, the next after the interval")
    {
        rig.server.SetThumbnailed({covered});
        ask(1000);
        CHECK(rig.server.NeedsFrame());
        CHECK(rig.server.FrameWake() == -1);
        CHECK(frames(1000) == 1);
        CHECK(!rig.server.NeedsFrame());

        ask(1050);
        CHECK(!rig.server.NeedsFrame());
        CHECK(rig.server.FrameWake() == 1100);
        CHECK(frames(1050) == 0);
        rig.server.Tick(1099);
        CHECK(!rig.server.NeedsFrame());
        CHECK(rig.server.FrameWake() == 1100);
        rig.server.Tick(1100);
        CHECK(rig.server.NeedsFrame());
        CHECK(rig.server.FrameWake() == -1);
        CHECK(frames(1100) == 1);
        // Asking again at once starts the next interval from the frame sent.
        ask(1101);
        CHECK(rig.server.FrameWake() == 1200);
        CHECK(frames(1150) == 0);
        rig.server.Tick(1200);
        CHECK(frames(1200) == 1);
        // Nothing asked, nothing owed: the loop may sleep.
        CHECK(rig.server.FrameWake() == -1);
        CHECK(!rig.server.NeedsFrame());
    }
    SECTION("a flood of requests is answered once per interval")
    {
        rig.server.SetThumbnailed({covered});
        size_t sent = 0;
        for (int64_t time = 1000; time < 3000; ++time)
        {
            ask(time);
            if (rig.server.NeedsFrame())
            {
                sent += frames(static_cast<uint32_t>(time));
            }
        }
        CHECK(sent == 20);
    }
    SECTION("taking the window off the list ends it, and so does a window that goes")
    {
        rig.server.SetThumbnailed({covered});
        ask(1000);
        CHECK(frames(1000) == 1);
        ask(1010);
        CHECK(rig.server.FrameWake() == 1100);
        rig.server.SetThumbnailed({});
        CHECK(rig.server.FrameWake() == -1);
        CHECK(!rig.server.NeedsFrame());
        rig.server.Tick(1200);
        CHECK(frames(1200) == 0);

        rig.server.SetThumbnailed({covered, covered, 9999});
        CHECK(rig.server.NeedsFrame());
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        CHECK(!rig.server.NeedsFrame());
        CHECK(rig.server.FrameWake() == -1);
    }
    SECTION("a window that unmaps is owed nothing")
    {
        rig.server.SetThumbnailed({covered});
        ask(1000);
        CHECK(frames(1000) == 1);
        ask(1010);
        rig.Attach(A, 1, 0);
        rig.Commit(A, 1);
        CHECK(rig.server.FrameWake() == -1);
        CHECK(!rig.server.NeedsFrame());
        rig.server.Tick(1500);
        CHECK(frames(1500) == 0);
    }
}

TEST_CASE("server keeps sending Frame at every present to a window that shows by itself",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    rig.server.SetThumbnailed({rig.Id(A, 1)});
    for (int64_t time = 1000; time < 1060; time += 10)
    {
        rig.now = time;
        rig.server.Tick(time);
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Commit(A, 1);
        CHECK(rig.server.NeedsFrame());
        CHECK(rig.server.FrameWake() == -1);
        rig.server.Presented(static_cast<uint32_t>(time));
        CHECK(Count(rig.New(A), W::Opcode::Frame) == 1);
    }
}

TEST_CASE("server asks for no frame while the console is hidden because the loop does not present",
          "[server]")
{
    // The loop calls Presented only after a present, and none happens while hidden: damage and
    // the request wait, and the next present answers.
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.Bare(A, W::Opcode::RequestFrame, 1);
    rig.Commit(A, 1);
    rig.New(A);
    CHECK(rig.server.NeedsFrame());
    CHECK(rig.server.FramePending(rig.Id(A, 1)));
    CHECK(Count(rig.New(A), W::Opcode::Frame) == 0);
    rig.server.Presented(5);
    CHECK(Count(rig.New(A), W::Opcode::Frame) == 1);
}

TEST_CASE("server destroying a surface removes its node and its window", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    const SurfaceId surface = rig.Id(A, 1);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(!rig.server.SurfaceExists(surface));
    CHECK(rig.server.SurfaceAt(70, 70) == 0);
    CHECK(!rig.scene.Damaged().Empty());
    CHECK(rig.fake.LiveMappings() == 1);
    CHECK(rig.policy.Top() == 0);
    // The number is free; the buffer is still the client's.
    rig.CreateSurface(A, 1);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.Id(A, 1) != surface);
}

TEST_CASE("server ignores the buffer's contents changing under it", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    // The client writes into its current buffer: its own pixels tear, nothing else happens.
    rig.fake.mappings.front()->storage[5] = 0xFF123456;
    rig.Commit(A, 1);
    CHECK(rig.server.HasClient(A));
    CHECK(CleanPicture(rig));
}

// ----------------------------------------------------------------------------------------------
// Pings, unresponsive clients, motion and the output queue

TEST_CASE("server pings a client with a window every 2 s and waits for the answer", "[server]")
{
    Rig rig;
    rig.server.Tick(1000);
    rig.Connect(A);
    rig.server.Tick(1000);
    CHECK(rig.New(A).empty());
    CHECK(rig.server.NextDeadline() == -1);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    CHECK(rig.server.NextDeadline() == 3000);
    rig.server.Tick(2999);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    rig.server.Tick(3000);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Ping);
    CHECK(events[0].object == 0);
    CHECK(events[0].body.ping.serial == 1);
    CHECK(rig.server.NextDeadline() == 8000);

    // No second ping while one is out.
    rig.server.Tick(5000);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    CHECK(!rig.server.Unresponsive(A));
    rig.Req(A, 0, W::Pong{1});
    CHECK(rig.server.HasClient(A));
    rig.server.Tick(5500);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    rig.server.Tick(7000);
    const Msgs again = rig.New(A);
    REQUIRE(again.size() == 1);
    CHECK(again[0].body.ping.serial == 2);
}

TEST_CASE("server marks a client that does not answer for 5 s and clears it at the answer",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.server.Tick(2000);
    rig.New(A);
    rig.server.Tick(6999);
    CHECK(!rig.server.Unresponsive(A));
    rig.server.Tick(7000);
    CHECK(rig.server.Unresponsive(A));
    CHECK(rig.server.NextDeadline() == -1);
    CHECK(rig.server.HasClient(A));
    // Still not disconnected, and its window is still there.
    rig.server.Tick(60000);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.IsMapped(rig.Id(A, 1)));
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    rig.Req(A, 0, W::Pong{1});
    CHECK(!rig.server.Unresponsive(A));
    CHECK(rig.server.NextDeadline() == 62000);
}

TEST_CASE("server a pong for a ping never sent is an error, an old one is not", "[server]")
{
    SECTION("never sent")
    {
        Rig rig;
        rig.Connect(A);
        rig.Req(A, 0, W::Pong{1});
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
    SECTION("zero")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.server.Tick(2000);
        rig.Req(A, 0, W::Pong{0});
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
    SECTION("answered twice")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.server.Tick(2000);
        rig.Req(A, 0, W::Pong{1});
        rig.Req(A, 0, W::Pong{1});
        CHECK(rig.server.HasClient(A));
    }
}

TEST_CASE("server merges pointer motion to the newest and keeps the order around other events",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);
    SeatHost* host = &rig.policy;
    host->PointerEnter(surface, 1, 1);
    for (int32_t step = 0; step < 100; ++step)
    {
        host->PointerMotion(surface, step, step, 1000 + static_cast<uint32_t>(step));
    }
    host->PointerButton(surface, 0x110, true, 2000, 0);
    host->PointerMotion(surface, 7, 8, 2001);
    host->PointerMotion(surface, 9, 10, 2002);
    host->PointerLeave(surface);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 5);
    CHECK(events[0].opcode == W::Opcode::PointerEnter);
    CHECK(events[1].opcode == W::Opcode::PointerMotion);
    CHECK(events[1].body.pointer_motion.x == 99);
    CHECK(events[1].body.pointer_motion.time == 1099);
    CHECK(events[2].opcode == W::Opcode::PointerButton);
    CHECK(events[2].body.pointer_button.pressed == 1);
    CHECK(events[3].opcode == W::Opcode::PointerMotion);
    CHECK(events[3].body.pointer_motion.x == 9);
    CHECK(events[3].body.pointer_motion.y == 10);
    CHECK(events[4].opcode == W::Opcode::PointerLeave);
}

TEST_CASE("server keeps a slow client's queue short by replacing unsent motion", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    rig.fake.capacity[A] = 0;
    const SurfaceId surface = rig.Id(A, 1);
    SeatHost* host = &rig.policy;
    host->PointerEnter(surface, 1, 1);
    rig.server.Flush();
    const size_t base = rig.server.QueuedBytes(A);
    for (int32_t round = 0; round < 1000; ++round)
    {
        host->PointerMotion(surface, round, round, static_cast<uint32_t>(round));
        rig.server.Flush();
    }
    CHECK(rig.server.QueuedBytes(A) == base + W::HeaderSize + sizeof(W::PointerMotion));
    CHECK(rig.server.HasClient(A));
    rig.fake.capacity.erase(A);
    const Msgs events = rig.New(A);
    REQUIRE(!events.empty());
    CHECK(Count(events, W::Opcode::PointerMotion) == 1);
    CHECK(events.back().body.pointer_motion.x == 999);
}

TEST_CASE("server drops motion for an unresponsive client and keeps its buttons", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 40, 40);
    rig.Window(B, 1, 1, 40, 40);
    rig.server.Tick(2000);
    rig.server.Tick(8000);
    rig.New(A);
    rig.New(B);
    REQUIRE(rig.server.Unresponsive(A));
    REQUIRE(rig.server.Unresponsive(B));
    rig.Req(B, 0, W::Pong{1});
    SeatHost* host = &rig.policy;
    host->PointerEnter(rig.Id(A, 1), 1, 1);
    host->PointerMotion(rig.Id(A, 1), 2, 2, 1);
    host->PointerButton(rig.Id(A, 1), 0x110, true, 2, 0);
    host->PointerMotion(rig.Id(A, 1), 3, 3, 3);
    host->PointerButton(rig.Id(A, 1), 0x110, false, 4, 0);
    host->PointerLeave(rig.Id(A, 1));
    host->PointerMotion(rig.Id(B, 1), 5, 5, 5);
    const Msgs a = rig.New(A);
    CHECK(Count(a, W::Opcode::PointerMotion) == 0);
    CHECK(Count(a, W::Opcode::PointerEnter) == 1);
    CHECK(Count(a, W::Opcode::PointerButton) == 2);
    CHECK(Count(a, W::Opcode::PointerLeave) == 1);
    CHECK(Count(rig.New(B), W::Opcode::PointerMotion) == 1);
}

TEST_CASE("server disconnects a client whose queue passes 64 KiB and nobody else", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 40, 40);
    rig.Window(B, 1, 1, 40, 40);
    rig.fake.capacity[A] = 0;
    SeatHost* host = &rig.policy;
    size_t sent = 0;
    while (rig.server.HasClient(A) && sent < 100000)
    {
        host->KeyEnter(rig.Id(A, 1), 0);
        host->Key(rig.Id(A, 1), 30, KeyKind::Press, 0, 1);
        host->KeyLeave(rig.Id(A, 1));
        host->KeyEnter(rig.Id(B, 1), 0);
        ++sent;
        CHECK(rig.server.QueuedBytes(A) <= W::MaxQueuedOutput);
        rig.New(B);
    }
    rig.server.Flush();
    CHECK(!rig.server.HasClient(A));
    CHECK(rig.server.HasClient(B));
    CHECK(rig.fake.Disconnects(A) == 1);
    CHECK(rig.fake.Disconnects(B) == 0);
    CHECK(rig.fake.LiveMappings() == 1);
    CHECK(rig.server.BufferCount(B) == 1);
    CHECK(rig.server.IsMapped(rig.Id(B, 1)));
}

TEST_CASE("server bounds the output a flood of requests can cause", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.fake.capacity[A] = 0;
    // Create and destroy surfaces without end: each creation queues a Configure, and the client
    // that never reads is disconnected before the queue passes its limit.
    Bytes burst;
    for (uint32_t round = 0; round < 3000; ++round)
    {
        const Bytes create = Make(1, W::CreateSurface{W::RoleWindow});
        burst.insert(burst.end(), create.begin(), create.end());
        const Bytes destroy = MakeBare(W::Opcode::DestroySurface, 1);
        burst.insert(burst.end(), destroy.begin(), destroy.end());
    }
    rig.Send(A, burst);
    rig.server.Flush();
    CHECK(!rig.server.HasClient(A));
    CHECK(rig.fake.Disconnects(A) == 1);
    ExpectNothingLeft(rig);
}

TEST_CASE("server removes a client whose socket fails when it is flushed", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 40, 40);
    rig.fake.failing.insert(A);
    rig.CreateSurface(A, 2);
    rig.server.Flush();
    CHECK(!rig.server.HasClient(A));
    CHECK(rig.fake.Disconnects(A) == 1);
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(rig.server.HasClient(B));
}

TEST_CASE("server partial sends keep the rest of the message", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    rig.fake.capacity[A] = 5;
    rig.server.Presented(1);
    rig.Bare(A, W::Opcode::RequestFrame, 1);
    rig.Commit(A, 1);
    rig.server.Presented(77);
    rig.server.Flush();
    CHECK(rig.server.QueuedBytes(A) == W::HeaderSize + sizeof(W::Frame) - 5);
    rig.fake.capacity[A] = 1000;
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Frame);
    CHECK(events[0].body.frame.time == 77);
}

// ----------------------------------------------------------------------------------------------
// The seat

namespace
{

void SeatMove(Seat& seat, int32_t x, int32_t y, uint32_t time)
{
    seat.MouseRecord(EV_REL, REL_X, x - seat.X(), time);
    seat.MouseRecord(EV_REL, REL_Y, y - seat.Y(), time);
    seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time);
}

void SeatButton(Seat& seat, bool pressed, uint32_t time)
{
    seat.MouseRecord(EV_KEY, BTN_LEFT, pressed ? 1 : 0, time);
    seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time);
}

} // namespace

TEST_CASE("server with a seat: a press raises and focuses, and the actions wait for the loop",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 100, 100);
    rig.Window(B, 1, 1, 100, 100);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    rig.New(A);
    rig.New(B);
    REQUIRE(rig.policy.Top() == rig.Id(B, 1));

    SeatMove(seat, 70, 70, 10);
    CHECK(seat.Over() == rig.Id(A, 1));
    SeatButton(seat, true, 20);
    CHECK(seat.Focus() == rig.Id(A, 1));
    CHECK(rig.policy.Top() == rig.Id(A, 1));
    rig.policy.Settle(&seat);
    SeatButton(seat, false, 30);
    const Msgs a = rig.New(A);
    CHECK(Count(a, W::Opcode::PointerEnter) == 1);
    CHECK(Count(a, W::Opcode::KeyEnter) == 1);
    CHECK(Count(a, W::Opcode::PointerButton) == 2);
    CHECK(Count(rig.New(B), W::Opcode::PointerButton) == 0);
    // The scene's order matches: the point where they overlap is A's now.
    CHECK(rig.server.SurfaceAt(120, 120) == rig.Id(A, 1));
}

TEST_CASE("server with a seat: Super and the left button move the window and the client sees none",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 100);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    SeatMove(seat, 100, 100, 10);
    rig.policy.Settle(&seat);
    rig.New(A);
    seat.KeyEvent(125, KeyKind::Press, ModSuper, 15);
    SeatButton(seat, true, 20);
    SeatMove(seat, 130, 120, 30);
    SeatButton(seat, false, 40);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(A, 1), &x, &y));
    CHECK(x == 94);
    CHECK(y == 84);
    rig.policy.Settle(&seat);
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::PointerButton) == 0);
    CHECK(Count(events, W::Opcode::PointerMotion) == 0);
}

TEST_CASE("server with a seat: unmapping the focused window moves the focus below, later",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 100, 100);
    rig.Window(B, 1, 1, 100, 100);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    seat.SetFocus(rig.Id(B, 1));
    rig.New(A);
    rig.New(B);

    rig.Attach(B, 1, 0);
    rig.Commit(B, 1);
    // Nothing called the seat from inside the request.
    CHECK(seat.Focus() == rig.Id(B, 1));
    rig.policy.Settle(&seat);
    CHECK(seat.Focus() == rig.Id(A, 1));
    CHECK(Count(rig.New(A), W::Opcode::KeyEnter) == 1);
    // The unmapped surface heard nothing more of the seat.
    CHECK(Count(rig.New(B), W::Opcode::KeyLeave) == 0);
}

TEST_CASE("server with a seat: a client that goes with a button held ends the press", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 200);
    rig.Window(A, 1, 1, 100, 100);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    SeatMove(seat, 100, 100, 10);
    SeatButton(seat, true, 20);
    rig.policy.Settle(&seat);
    REQUIRE(seat.Over() == rig.Id(A, 1));
    rig.New(A);
    rig.New(B);

    rig.server.ClientGone(A);
    rig.policy.Settle(&seat);
    // The press ended, the pointer entered what is below, and the release goes nowhere.
    CHECK(seat.Over() == rig.Id(B, 1));
    CHECK(seat.Focus() == rig.Id(B, 1));
    CHECK(Count(rig.New(B), W::Opcode::PointerEnter) == 1);
    SeatButton(seat, false, 30);
    CHECK(Count(rig.New(B), W::Opcode::PointerButton) == 0);
    CHECK(rig.fake.LiveMappings() == 1);
    CHECK(rig.fake.double_closes == 0);
    CHECK(CleanPicture(rig));
}

TEST_CASE("server with a seat: a flood of map and unmap toggles applies cleanly", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.CreateSurface(A, 1);
    rig.CreateBuffer(A, 1, 10, 10);
    Bytes burst;
    for (int round = 0; round < 500; ++round)
    {
        const Bytes attach = Make(1, W::Attach{1});
        const Bytes commit = Make(1, W::Commit{1});
        const Bytes detach = Make(1, W::Attach{0});
        for (const Bytes* part : {&attach, &commit, &detach, &commit})
        {
            burst.insert(burst.end(), part->begin(), part->end());
        }
    }
    rig.Send(A, burst);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    CHECK(rig.server.HasClient(A));
    CHECK(!rig.server.IsMapped(rig.Id(A, 1)));
}

TEST_CASE("server shutdown sends Close, clears every source and unmaps everything", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 40, 40);
    rig.CreateSurface(A, 2);
    rig.Window(B, 1, 1, 40, 40);
    rig.New(A);
    rig.New(B);
    rig.server.Shutdown();
    const Msgs a = rig.Decode(A);
    CHECK(Count(a, W::Opcode::Close, 1) == 1);
    CHECK(Count(a, W::Opcode::Close, 2) == 1);
    CHECK(Count(rig.Decode(B), W::Opcode::Close, 1) == 1);
    CHECK(rig.fake.Disconnects(A) == 1);
    CHECK(rig.fake.Disconnects(B) == 1);
    ExpectNothingLeft(rig);
    // No new client after it.
    CHECK(!rig.Accept(3));
}

// ----------------------------------------------------------------------------------------------
// T8: every row of section 7 that concerns a client. After each: the Error is the last message,
// the client is disconnected, and no mapping, descriptor, node or state is left (I2, I3, I7).

namespace
{

Bytes HelloBytes(uint32_t magic, uint32_t version)
{
    W::Hello hello = {};
    hello.magic = magic;
    hello.version = version;
    W::CopyString(hello.app_id, W::AppIdLength, "x");
    return Make(0, hello);
}

} // namespace

TEST_CASE("server refuses a first message that is not Hello", "[server]")
{
    Rig rig;
    REQUIRE(rig.Accept(A));
    rig.CreateSurface(A, 1);
    ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    ExpectNothingLeft(rig);
}

TEST_CASE("server refuses a Hello with the wrong magic or version", "[server]")
{
    SECTION("magic")
    {
        Rig rig;
        REQUIRE(rig.Accept(A));
        rig.Send(A, HelloBytes(W::Magic + 1, W::Version));
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
        ExpectNothingLeft(rig);
    }
    SECTION("version")
    {
        Rig rig;
        REQUIRE(rig.Accept(A));
        rig.Send(A, HelloBytes(W::Magic, W::Version + 1));
        ExpectDisconnected(rig, A, W::ErrorCode::BadVersion);
        ExpectNothingLeft(rig);
    }
    SECTION("version 0")
    {
        Rig rig;
        REQUIRE(rig.Accept(A));
        rig.Send(A, HelloBytes(W::Magic, 0));
        ExpectDisconnected(rig, A, W::ErrorCode::BadVersion);
    }
}

TEST_CASE("server refuses a second Hello", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Hello(A);
    ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    ExpectNothingLeft(rig);
}

TEST_CASE("server refuses malformed messages", "[server]")
{
    Rig rig;
    const Bytes title_bad = [&]
    {
        Bytes body(W::TitleLength, 0);
        body[0] = 0xFF;
        return Raw(static_cast<uint16_t>(W::Opcode::SetTitle), 8 + W::TitleLength, 1, body);
    }();
    const std::vector<std::pair<const char*, Bytes>> cases = {
        {"unknown opcode", Raw(999, 8, 0)},
        {"opcode 0", Raw(0, 8, 0)},
        {"wrong size", Raw(static_cast<uint16_t>(W::Opcode::Attach), 16, 1, Bytes(8, 0))},
        {"size not a multiple of 4", Raw(static_cast<uint16_t>(W::Opcode::Attach), 11, 1, Bytes(3, 0))},
        {"size above 1024", Raw(static_cast<uint16_t>(W::Opcode::Attach), 2000, 1, Bytes(4, 0))},
        {"size below 8", Raw(static_cast<uint16_t>(W::Opcode::Attach), 4, 1, Bytes(4, 0))},
        {"surface number 0", Raw(static_cast<uint16_t>(W::Opcode::CreateSurface), 12, 0,
                                 Bytes{1, 0, 0, 0})},
        {"buffer number 0", Raw(static_cast<uint16_t>(W::Opcode::DestroyBuffer), 8, 0)},
        {"object on Pong", Raw(static_cast<uint16_t>(W::Opcode::Pong), 12, 5, Bytes(4, 0))},
        {"an event as a request", MakeBare(W::Opcode::Close, 1)},
        {"a bad string", title_bad},
    };
    for (const auto& entry : cases)
    {
        INFO(entry.first);
        Rig fresh;
        fresh.Connect(A);
        fresh.CreateSurface(A, 1);
        fresh.Send(A, entry.second);
        ExpectDisconnected(fresh, A, W::ErrorCode::BadMessage);
        ExpectNothingLeft(fresh);
    }
}

TEST_CASE("server a bad message ends the batch: what follows is not run", "[server]")
{
    Rig rig;
    rig.Connect(A);
    const int descriptor = rig.fake.Open(40 * 40 * 4);
    const Bytes batch = Cat({
        Make(1, W::CreateBuffer{40, 40, W::FormatXrgb}),
        Make(1, W::CreateSurface{W::RoleWindow}),
        Make(1, W::Attach{1}),
        Make(1, W::Commit{1}),
        Raw(999, 8, 0),
        Make(2, W::CreateSurface{W::RoleWindow}),
    });
    rig.Send(A, batch, {descriptor});
    ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    ExpectNothingLeft(rig);
    CHECK(rig.fake.map_calls == 1);
    CHECK(rig.fake.unmap_calls == 1);
    CHECK(rig.fake.closes == 1);
}

TEST_CASE("server object numbers: in use, unknown, or another client's", "[server]")
{
    SECTION("a surface number in use")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.CreateSurface(A, 1);
        ExpectDisconnected(rig, A, W::ErrorCode::BadObject);
        ExpectNothingLeft(rig);
    }
    SECTION("a buffer number in use closes the descriptor")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateBuffer(A, 1, 10, 10);
        rig.CreateBuffer(A, 1, 10, 10);
        ExpectDisconnected(rig, A, W::ErrorCode::BadObject);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.map_calls == 1);
    }
    SECTION("unknown objects")
    {
        const std::vector<Bytes> requests = {
            MakeBare(W::Opcode::DestroySurface, 3), MakeBare(W::Opcode::DestroyBuffer, 3),
            Make(3, W::Attach{0}),                  Make(3, W::Commit{1}),
            MakeBare(W::Opcode::RequestFrame, 3),   Make(3, W::Damage{0, 0, 1, 1}),
            Make(3, W::SetOpaque{0, 0, 0, 0}),      Make(3, W::SetPointer{1}),
            Make(3, W::SetSizeLimits{0, 0, 0, 0}),
        };
        for (const Bytes& request : requests)
        {
            Rig fresh;
            fresh.Connect(A);
            fresh.CreateSurface(A, 1);
            fresh.Send(A, request);
            ExpectDisconnected(fresh, A, W::ErrorCode::BadObject);
            ExpectNothingLeft(fresh);
        }
    }
    SECTION("attach of a buffer that does not exist")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.Attach(A, 1, 9);
        ExpectDisconnected(rig, A, W::ErrorCode::BadObject);
        ExpectNothingLeft(rig);
    }
    SECTION("a destroyed buffer's number names nothing")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 10, 10);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        ExpectDisconnected(rig, A, W::ErrorCode::BadObject);
        ExpectNothingLeft(rig);
    }
    SECTION("another client's objects are not reachable, and it is unaffected")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 40, 40);
        rig.CreateSurface(B, 1);
        rig.Attach(B, 1, 1);
        ExpectDisconnected(rig, B, W::ErrorCode::BadObject);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.IsMapped(rig.Id(A, 1)));
        CHECK(rig.server.BufferCount(A) == 1);
        CHECK(rig.fake.LiveMappings() == 1);
        CHECK(CleanPicture(rig));
        CHECK(Count(rig.New(A), W::Opcode::Error) == 0);
    }
    SECTION("both clients use the same numbers")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 40, 40);
        rig.Window(B, 1, 1, 40, 40);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.HasClient(B));
        CHECK(rig.Id(A, 1) != rig.Id(B, 1));
    }
}

TEST_CASE("server descriptors: every one is mapped and closed, or closed, once", "[server]")
{
    SECTION("a good buffer is mapped and closed")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateBuffer(A, 1, 10, 10);
        CHECK(rig.fake.map_calls == 1);
        CHECK(rig.fake.closes == 1);
        CHECK(rig.fake.objects.empty());
        CHECK(rig.fake.LiveMappings() == 1);
        rig.server.ClientGone(A);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.unmap_calls == 1);
    }
    SECTION("CreateBuffer without a descriptor")
    {
        Rig rig;
        rig.Connect(A);
        rig.Req(A, 1, W::CreateBuffer{10, 10, W::FormatXrgb});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.map_calls == 0);
    }
    SECTION("a descriptor with a message that takes none")
    {
        const std::vector<Bytes> requests = {
            Make(1, W::CreateSurface{W::RoleWindow}), MakeBare(W::Opcode::DestroySurface, 1),
            Make(0, W::Pong{1}),                      Make(1, W::Commit{1}),
        };
        for (const Bytes& request : requests)
        {
            Rig fresh;
            fresh.Connect(A);
            fresh.CreateSurface(A, 1);
            const int descriptor = fresh.fake.Open(64);
            fresh.Send(A, request, {descriptor});
            ExpectDisconnected(fresh, A, W::ErrorCode::BadDescriptor);
            ExpectNothingLeft(fresh);
            CHECK(fresh.fake.closes == 1);
        }
    }
    SECTION("a descriptor with Hello")
    {
        Rig rig;
        REQUIRE(rig.Accept(A));
        const int descriptor = rig.fake.Open(64);
        rig.Send(A, HelloBytes(W::Magic, W::Version), {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
    }
    SECTION("several descriptors with one message")
    {
        for (const size_t count : {2U, 3U, 8U})
        {
            Rig rig;
            rig.Connect(A);
            std::vector<int> descriptors;
            for (size_t index = 0; index < count; ++index)
            {
                descriptors.push_back(rig.fake.Open(40 * 40 * 4));
            }
            rig.Send(A, Make(1, W::CreateBuffer{40, 40, W::FormatXrgb}), descriptors);
            ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
            ExpectNothingLeft(rig);
            CHECK(rig.fake.closes == static_cast<int>(count));
            CHECK(rig.fake.map_calls == 0);
        }
    }
    SECTION("MSG_CTRUNC")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(40 * 40 * 4);
        rig.Send(A, Make(1, W::CreateBuffer{40, 40, W::FormatXrgb}), {descriptor}, true);
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.closes == 1);
        CHECK(rig.fake.map_calls == 0);
    }
    SECTION("MSG_CTRUNC with none left")
    {
        Rig rig;
        rig.Connect(A);
        rig.Send(A, Make(1, W::CreateSurface{W::RoleWindow}), {}, true);
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
    }
    SECTION("a descriptor that arrives with a partial message pending")
    {
        Rig rig;
        rig.Connect(A);
        const Bytes message = Make(1, W::CreateBuffer{40, 40, W::FormatXrgb});
        rig.Send(A, Bytes(message.begin(), message.begin() + 6));
        const int descriptor = rig.fake.Open(40 * 40 * 4);
        rig.Send(A, Bytes(message.begin() + 6, message.end()), {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.closes == 1);
    }
    SECTION("a descriptor with a partial message belongs to it when it completes")
    {
        Rig rig;
        rig.Connect(A);
        const Bytes message = Make(1, W::CreateBuffer{40, 40, W::FormatXrgb});
        const int descriptor = rig.fake.Open(40 * 40 * 4);
        rig.Send(A, Bytes(message.begin(), message.begin() + 6), {descriptor});
        CHECK(rig.fake.closes == 0);
        rig.Send(A, Bytes(message.begin() + 6, message.end()));
        CHECK(rig.server.HasClient(A));
        CHECK(rig.fake.closes == 1);
        CHECK(rig.server.BufferCount(A) == 1);
    }
    SECTION("a descriptor with a header that is not a CreateBuffer, one byte at a time")
    {
        Rig rig;
        rig.Connect(A);
        const Bytes message = Make(1, W::CreateSurface{W::RoleWindow});
        const int descriptor = rig.fake.Open(64);
        rig.Send(A, Bytes(message.begin(), message.begin() + 1), {descriptor});
        for (size_t index = 1; index < message.size(); ++index)
        {
            rig.Send(A, Bytes(message.begin() + static_cast<std::ptrdiff_t>(index),
                              message.begin() + static_cast<std::ptrdiff_t>(index) + 1));
        }
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
    }
    SECTION("a second CreateBuffer in one read has no descriptor")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(10 * 10 * 4);
        rig.Send(A,
                 Cat({Make(1, W::CreateBuffer{10, 10, W::FormatXrgb}),
                      Make(2, W::CreateBuffer{10, 10, W::FormatXrgb})}),
                 {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.map_calls == 1);
        CHECK(rig.fake.unmap_calls == 1);
    }
    SECTION("queued at a disconnect")
    {
        Rig rig;
        rig.Connect(A);
        const Bytes message = Make(1, W::CreateBuffer{40, 40, W::FormatXrgb});
        const int descriptor = rig.fake.Open(40 * 40 * 4);
        rig.Send(A, Bytes(message.begin(), message.begin() + 3), {descriptor});
        CHECK(rig.fake.objects.size() == 1);
        rig.server.ClientGone(A);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.closes == 1);
    }
    SECTION("queued when the server shuts down")
    {
        Rig rig;
        rig.Connect(A);
        const Bytes message = Make(1, W::CreateBuffer{40, 40, W::FormatXrgb});
        const int descriptor = rig.fake.Open(40 * 40 * 4);
        rig.Send(A, Bytes(message.begin(), message.begin() + 3), {descriptor});
        rig.server.Shutdown();
        ExpectNothingLeft(rig);
    }
    SECTION("for a client that is gone")
    {
        Rig rig;
        const int first = rig.fake.Open(64);
        const int second = rig.fake.Open(64);
        rig.server.Receive(7, nullptr, 0, std::vector<int>{first, second, -1}.data(), 3, false, 0);
        CHECK(rig.fake.objects.empty());
        CHECK(rig.fake.closes == 2);
        CHECK(rig.fake.double_closes == 0);
    }
    SECTION("a negative descriptor is refused without a close")
    {
        Rig rig;
        rig.Connect(A);
        const int none = -1;
        rig.server.Receive(A, nullptr, 0, &none, 1, false, 0);
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        CHECK(rig.fake.closes == 0);
    }
    SECTION("a file, pipe or terminal")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(1 << 20, false);
        rig.Send(A, Make(1, W::CreateBuffer{10, 10, W::FormatXrgb}), {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.closes == 1);
    }
    SECTION("an object smaller than the buffer")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(10 * 10 * 4 - 4);
        rig.Send(A, Make(1, W::CreateBuffer{10, 10, W::FormatXrgb}), {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
    }
    SECTION("an object not yet sized")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(0);
        rig.Send(A, Make(1, W::CreateBuffer{1, 1, W::FormatXrgb}), {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
    }
    SECTION("an object larger than the buffer is mapped for the buffer's size only")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(1 << 20);
        rig.Send(A, Make(1, W::CreateBuffer{10, 10, W::FormatXrgb}), {descriptor});
        CHECK(rig.server.HasClient(A));
        CHECK(rig.fake.LiveBytes() == 400);
        CHECK(rig.server.MappedBytes(A) == 400);
    }
    SECTION("no memory")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(B, 1, 1, 10, 10);
        rig.fake.map_limit = 400;
        rig.CreateBuffer(A, 1, 10, 10);
        ExpectDisconnected(rig, A, W::ErrorCode::NoMemory);
        CHECK(rig.fake.LiveMappings() == 1);
        CHECK(rig.server.HasClient(B));
        CHECK(rig.fake.objects.empty());
        CHECK(rig.fake.double_closes == 0);
    }
    SECTION("a bad format closes the descriptor")
    {
        for (const uint32_t format : {0U, 3U, 0xFFFFFFFFU})
        {
            Rig rig;
            rig.Connect(A);
            rig.CreateBuffer(A, 1, 10, 10, format);
            ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
            ExpectNothingLeft(rig);
            CHECK(rig.fake.map_calls == 0);
        }
    }
    SECTION("a bad role and a bad pointer shape")
    {
        Rig rig;
        rig.Connect(A);
        rig.Req(A, 1, W::CreateSurface{4});
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
        Rig other;
        other.Connect(A);
        other.CreateSurface(A, 1);
        other.Req(A, 1, W::SetPointer{0});
        ExpectDisconnected(other, A, W::ErrorCode::BadMessage);
        Rig third;
        third.Connect(A);
        third.CreateSurface(A, 1);
        third.Req(A, 1, W::SetPointer{14});
        ExpectDisconnected(third, A, W::ErrorCode::BadMessage);
    }
}

TEST_CASE("server the size is checked in 64 bits before anything is mapped", "[server]")
{
    struct Size
    {
        uint32_t width;
        uint32_t height;
    };
    const Size sizes[] = {
        {0x10000, 0x10000},       {0x40000001U, 1},         {1, 0x40000001U},
        {0x80000000U, 2},         {0xFFFFFFFFU, 0xFFFFFFFFU}, {4097, 1},
        {1, 4097},                {4096, 4097},             {0, 5},
        {5, 0},                   {0, 0},                   {0x20000001U, 8},
        {65536, 16384 + 1},       {0x4000, 0x4000},
    };
    for (const Size& size : sizes)
    {
        INFO(size.width << "x" << size.height);
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(UINT64_MAX / 2);
        rig.Req(A, 1, W::CreateBuffer{size.width, size.height, W::FormatXrgb}, {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::LimitExceeded);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.map_calls == 0);
        CHECK(rig.fake.closes == 1);
    }
}

TEST_CASE("server accepts the largest buffer and maps exactly width * height * 4", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.CreateBuffer(A, 1, 4096, 4096);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.fake.LiveBytes() == uint64_t{4096} * 4096 * 4);
    CHECK(rig.server.MappedBytes(A) == 64U * 1024 * 1024);
    rig.CreateBuffer(A, 2, 1, 1);
    ExpectDisconnected(rig, A, W::ErrorCode::LimitExceeded);
    ExpectNothingLeft(rig);
}

TEST_CASE("server limits: surfaces, buffers and mapped bytes per client", "[server]")
{
    SECTION("the ninth surface")
    {
        Rig rig;
        rig.Connect(A);
        for (uint32_t number = 1; number <= 8; ++number)
        {
            rig.CreateSurface(A, number);
        }
        CHECK(rig.server.SurfaceCount(A) == 8);
        rig.CreateSurface(A, 9);
        ExpectDisconnected(rig, A, W::ErrorCode::LimitExceeded);
        ExpectNothingLeft(rig);
    }
    SECTION("a destroyed surface frees its place")
    {
        Rig rig;
        rig.Connect(A);
        for (uint32_t number = 1; number <= 8; ++number)
        {
            rig.CreateSurface(A, number);
        }
        rig.Bare(A, W::Opcode::DestroySurface, 3);
        rig.CreateSurface(A, 9);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("the 17th buffer")
    {
        Rig rig;
        rig.Connect(A);
        for (uint32_t number = 1; number <= 16; ++number)
        {
            rig.CreateBuffer(A, number, 1, 1);
        }
        CHECK(rig.server.BufferCount(A) == 16);
        rig.CreateBuffer(A, 17, 1, 1);
        ExpectDisconnected(rig, A, W::ErrorCode::LimitExceeded);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.closes == 17);
    }
    SECTION("a destroyed buffer that a window still shows still counts")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 4, 4);
        for (uint32_t number = 2; number <= 16; ++number)
        {
            rig.CreateBuffer(A, number, 1, 1);
        }
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        CHECK(rig.server.BufferCount(A) == 16);
        rig.CreateBuffer(A, 1, 1, 1);
        ExpectDisconnected(rig, A, W::ErrorCode::LimitExceeded);
        ExpectNothingLeft(rig);
    }
    SECTION("64 MiB of mappings, then one more byte, and the accounting follows destroys")
    {
        Rig rig;
        rig.Connect(A);
        for (uint32_t number = 1; number <= 3; ++number)
        {
            rig.CreateBuffer(A, number, 4096, 1024);
        }
        CHECK(rig.server.MappedBytes(A) == 48U * 1024 * 1024);
        rig.Bare(A, W::Opcode::DestroyBuffer, 2);
        CHECK(rig.server.MappedBytes(A) == 32U * 1024 * 1024);
        rig.CreateBuffer(A, 2, 4096, 1024);
        rig.CreateBuffer(A, 4, 4096, 1024);
        CHECK(rig.server.MappedBytes(A) == 64U * 1024 * 1024);
        CHECK(rig.server.HasClient(A));
        rig.CreateBuffer(A, 5, 1, 1);
        ExpectDisconnected(rig, A, W::ErrorCode::LimitExceeded);
        ExpectNothingLeft(rig);
    }
    SECTION("160 buffers in all")
    {
        Rig rig;
        for (ClientId client = 1; client <= 10; ++client)
        {
            rig.Connect(client);
            for (uint32_t number = 1; number <= 16; ++number)
            {
                rig.CreateBuffer(client, number, 1, 1);
            }
        }
        CHECK(rig.server.TotalBuffers() == 160);
        rig.Connect(11);
        rig.CreateBuffer(11, 1, 1, 1);
        ExpectDisconnected(rig, 11, W::ErrorCode::LimitExceeded);
        CHECK(rig.server.TotalBuffers() == 160);
        CHECK(rig.server.ClientCount() == 10);
        // A client's end gives its share back.
        rig.server.ClientGone(1);
        CHECK(rig.server.TotalBuffers() == 144);
        rig.Connect(12);
        rig.CreateBuffer(12, 1, 1, 1);
        CHECK(rig.server.HasClient(12));
    }
}

TEST_CASE("server refuses a 33rd client and keeps the 32", "[server]")
{
    Rig rig;
    for (ClientId client = 1; client <= 32; ++client)
    {
        rig.Connect(client);
        rig.Window(client, 1, 1, 8, 8);
    }
    CHECK(rig.server.ClientCount() == 32);
    CHECK(!rig.Accept(33));
    const Msgs events = rig.Decode(33);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Error);
    CHECK(events[0].body.error.code == static_cast<uint32_t>(W::ErrorCode::TooManyClients));
    CHECK(rig.fake.Disconnects(33) == 1);
    CHECK(rig.server.ClientCount() == 32);
    CHECK(!rig.server.HasClient(33));
    for (ClientId client = 1; client <= 32; ++client)
    {
        CHECK(rig.server.IsMapped(rig.Id(client, 1)));
    }
    // Data from the refused connection goes nowhere, and its descriptors close.
    const int descriptor = rig.fake.Open(64);
    rig.server.Receive(33, nullptr, 0, &descriptor, 1, false, 0);
    CHECK(rig.fake.double_closes == 0);
    CHECK(rig.fake.objects.empty());
    // A client that leaves makes room.
    rig.server.ClientGone(5);
    CHECK(rig.Accept(34));
    // The same number twice is the loop's mistake and changes nothing.
    CHECK(!rig.Accept(34));
    CHECK(rig.server.ClientCount() == 32);
}

TEST_CASE("server a commit on a surface that never had a buffer applies and shows nothing",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    rig.CreateSurface(A, 1);
    rig.Req(A, 1, W::SetOpaque{0, 0, 0, 0});
    rig.Bare(A, W::Opcode::RequestFrame, 1);
    rig.Damage(A, 1, 0, 0, 10, 10);
    rig.Commit(A, 1);
    rig.New(A);
    CHECK(rig.server.HasClient(A));
    CHECK(!rig.server.IsMapped(rig.Id(A, 1)));
    CHECK(rig.scene.Damaged().Empty());
    CHECK(!rig.server.NeedsFrame());
    rig.Attach(A, 1, 0);
    rig.Commit(A, 1);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.New(A).empty());
}

TEST_CASE("server a client that dies between attach and commit leaves no trace", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(B, 1, 1, 40, 40);
    rig.Window(A, 1, 1, 40, 40);
    rig.CreateBuffer(A, 2, 40, 40);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    rig.Attach(A, 1, 2);
    rig.Damage(A, 1, 0, 0, 40, 40);
    rig.Bare(A, W::Opcode::RequestFrame, 1);
    rig.New(B);
    rig.server.ClientGone(A);
    CHECK(rig.fake.LiveMappings() == 1);
    CHECK(rig.server.TotalBuffers() == 1);
    CHECK(CleanPicture(rig));
    rig.server.Presented(1);
    CHECK(Count(rig.New(B), W::Opcode::Frame) == 0);
    CHECK(rig.server.HasClient(B));
}

TEST_CASE("server a client that dies with a window up removes it and what it covered shows",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 100, 100);
    rig.Window(B, 1, 1, 100, 100);
    rig.server.ClientGone(B);
    CHECK(rig.server.SurfaceAt(120, 120) == rig.Id(A, 1));
    CHECK(rig.fake.LiveMappings() == 1);
    CHECK(rig.policy.Top() == rig.Id(A, 1));
    CHECK(CleanPicture(rig));
    rig.server.ClientGone(A);
    ExpectNothingLeft(rig);
}

TEST_CASE("server half a message from a client changes nothing for the others", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    const Bytes message = Make(1, W::CreateSurface{W::RoleWindow});
    rig.Send(A, Bytes(message.begin(), message.begin() + 7));
    rig.Window(B, 1, 1, 40, 40);
    rig.server.Tick(100);
    rig.server.Flush();
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.SurfaceCount(A) == 0);
    CHECK(rig.server.IsMapped(rig.Id(B, 1)));
    // It can still finish its message later.
    rig.Send(A, Bytes(message.begin() + 7, message.end()));
    CHECK(rig.server.SurfaceCount(A) == 1);
    // And an end with half a message pending leaves nothing.
    rig.Send(A, Bytes(message.begin(), message.begin() + 5));
    rig.server.ClientGone(A);
    CHECK(rig.server.HasClient(B));
    CHECK(rig.fake.LiveMappings() == 1);
}

TEST_CASE("server a client's error leaves the others' state alone", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 40, 40);
    rig.Window(B, 1, 1, 40, 40);
    rig.CreateBuffer(B, 2, 40, 40);
    rig.New(A);
    rig.New(B);
    const uint64_t mapped_a = rig.server.MappedBytes(A);
    const size_t placed_before = rig.fake.LiveMappings();
    rig.Send(B, Raw(999, 8, 0));
    ExpectDisconnected(rig, B, W::ErrorCode::BadMessage);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.MappedBytes(A) == mapped_a);
    CHECK(rig.fake.LiveMappings() == placed_before - 2);
    CHECK(rig.server.IsMapped(rig.Id(A, 1)));
    CHECK(rig.server.SurfaceAt(70, 70) == rig.Id(A, 1));
    CHECK(rig.New(A).empty());
    CHECK(CleanPicture(rig));
    // B's number space and its windows are gone: a new connection can reuse the id.
    rig.Connect(B);
    rig.Window(B, 1, 1, 40, 40);
    CHECK(rig.server.IsMapped(rig.Id(B, 1)));
}

TEST_CASE("server a client that stops reading, floods and sends garbage never delays another",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(B, 1, 1, 40, 40);
    rig.New(B);
    rig.fake.capacity[A] = 0;
    SeatHost* host = &rig.policy;
    rig.Window(A, 1, 1, 40, 40);
    for (int round = 0; round < 6000 && rig.server.HasClient(A); ++round)
    {
        host->PointerEnter(rig.Id(A, 1), round, round);
        host->PointerLeave(rig.Id(A, 1));
        host->PointerEnter(rig.Id(B, 1), round, round);
        host->PointerLeave(rig.Id(B, 1));
        rig.server.Flush();
        rig.Bare(B, W::Opcode::RequestFrame, 1);
        rig.Commit(B, 1);
        rig.server.Presented(static_cast<uint32_t>(round));
    }
    CHECK(!rig.server.HasClient(A));
    const Msgs events = rig.New(B);
    CHECK(Count(events, W::Opcode::Frame) > 0);
    CHECK(Count(events, W::Opcode::PointerEnter) == Count(events, W::Opcode::PointerLeave));
    CHECK(rig.server.HasClient(B));
}

TEST_CASE("server disconnects a connection that sends no Hello within 5 s", "[server]")
{
    SECTION("all 32 silent connections go and the places are free again")
    {
        Rig rig;
        for (ClientId client = 1; client <= 32; ++client)
        {
            REQUIRE(rig.Accept(client));
        }
        CHECK(rig.server.NextDeadline() == 5000);
        rig.server.Tick(4999);
        CHECK(rig.server.ClientCount() == 32);
        rig.server.Tick(5000);
        CHECK(rig.server.ClientCount() == 0);
        for (ClientId client = 1; client <= 32; ++client)
        {
            const Msgs events = rig.Decode(client);
            REQUIRE(events.size() == 1);
            CHECK(events[0].opcode == W::Opcode::Error);
            CHECK(rig.fake.Disconnects(client) == 1);
        }
        CHECK(rig.server.NextDeadline() == -1);
        CHECK(rig.Accept(33));
    }
    SECTION("a good Hello in time keeps the client, and a half Hello does not")
    {
        Rig rig;
        rig.now = 1000;
        REQUIRE(rig.Accept(A));
        REQUIRE(rig.Accept(B));
        CHECK(rig.server.NextDeadline() == 6000);
        rig.now = 5999;
        rig.Hello(A);
        const Bytes hello = HelloBytes(W::Magic, W::Version);
        rig.Send(B, Bytes(hello.begin(), hello.begin() + 20));
        rig.server.Tick(6000);
        CHECK(rig.server.HasClient(A));
        CHECK(!rig.server.HasClient(B));
        ExpectDisconnected(rig, B, W::ErrorCode::BadMessage);
        CHECK(rig.fake.objects.empty());
    }
    SECTION("a descriptor held by a silent connection is closed")
    {
        Rig rig;
        REQUIRE(rig.Accept(A));
        const Bytes hello = HelloBytes(W::Magic, W::Version);
        const int descriptor = rig.fake.Open(64);
        rig.Send(A, Bytes(hello.begin(), hello.begin() + 3), {descriptor});
        rig.server.Tick(6000);
        CHECK(!rig.server.HasClient(A));
        CHECK(rig.fake.objects.empty());
        CHECK(rig.fake.double_closes == 0);
    }
}

TEST_CASE("server never pings early because of a stale clock", "[server]")
{
    Rig rig;
    rig.now = 10000;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    // The loop's Tick comes first, but even without one the times passed in are used.
    rig.server.Tick(11999);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    rig.server.Tick(12000);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 1);
    rig.now = 20000;
    rig.Req(A, 0, W::Pong{1});
    rig.server.Tick(21999);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    rig.server.Tick(22000);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 1);
    // A time that goes back never moves the clock back.
    rig.server.Tick(5);
    CHECK(rig.server.NextDeadline() == 27000);
}

TEST_CASE("server key events keep their place after pending motion", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);
    SeatHost* host = &rig.policy;
    host->PointerMotion(surface, 3, 4, 10);
    host->KeyEnter(surface, 0);
    host->PointerMotion(surface, 5, 6, 11);
    host->Key(surface, 30, KeyKind::Press, 0, 12);
    host->PointerMotion(surface, 7, 8, 13);
    host->KeyLeave(surface);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 6);
    CHECK(events[0].opcode == W::Opcode::PointerMotion);
    CHECK(events[0].body.pointer_motion.x == 3);
    CHECK(events[1].opcode == W::Opcode::KeyEnter);
    CHECK(events[2].opcode == W::Opcode::PointerMotion);
    CHECK(events[2].body.pointer_motion.x == 5);
    CHECK(events[3].opcode == W::Opcode::Key);
    CHECK(events[4].opcode == W::Opcode::PointerMotion);
    CHECK(events[4].body.pointer_motion.x == 7);
    CHECK(events[5].opcode == W::Opcode::KeyLeave);
}

// ----------------------------------------------------------------------------------------------
// T9: random requests from four clients, one of them hostile

namespace
{

struct ModelBuffer
{
    uint32_t uid = 0;
    uint32_t number = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    bool live = true;
    uint32_t current_on = 0; // surface numbers
    uint32_t pending_on = 0;
    int descriptor = -1;
    std::vector<uint32_t> pixels; // the client's own picture of what it drew
};

// What a surface's event stream may do next: pointer and key brackets (I9).
struct StreamState
{
    bool pointer_in = false;
    bool key_in = false;
};

struct ModelSurface
{
    uint32_t number = 0;
    bool mapped = false;
    uint32_t current = 0; // buffer uids
    uint32_t pending = 0;
    bool attach_pending = false;
    bool frame_pending = false;
    bool frame_wanted = false;
};

using Event = std::pair<W::Opcode, uint32_t>;

// What a well-behaved client expects of the server, written from the rules of 1.4 alone.
class Model
{
public:
    ClientId id = 0;
    std::vector<ModelBuffer> buffers;
    std::vector<ModelSurface> surfaces;
    std::vector<Event> expected;
    std::map<uint32_t, StreamState> stream;
    uint32_t last_time = 0;
    uint32_t next_uid = 1;
    uint32_t ping_serial = 0;
    std::vector<std::string> trace;

    ModelBuffer* Live(uint32_t number)
    {
        for (ModelBuffer& buffer : buffers)
        {
            if (buffer.live && buffer.number == number)
            {
                return &buffer;
            }
        }
        return nullptr;
    }

    ModelBuffer* ByUid(uint32_t uid)
    {
        for (ModelBuffer& buffer : buffers)
        {
            if (buffer.uid == uid)
            {
                return &buffer;
            }
        }
        return nullptr;
    }

    ModelSurface* Surface(uint32_t number)
    {
        for (ModelSurface& surface : surfaces)
        {
            if (surface.number == number)
            {
                return &surface;
            }
        }
        return nullptr;
    }

    uint64_t Bytes() const
    {
        uint64_t total = 0;
        for (const ModelBuffer& buffer : buffers)
        {
            total += uint64_t{buffer.width} * buffer.height * 4;
        }
        return total;
    }

    void FreeIfUnused(uint32_t uid)
    {
        for (auto at = buffers.begin(); at != buffers.end(); ++at)
        {
            if (at->uid == uid && !at->live && at->current_on == 0 && at->pending_on == 0)
            {
                buffers.erase(at);
                return;
            }
        }
    }

    void CreateSurface(uint32_t number)
    {
        ModelSurface surface;
        surface.number = number;
        surfaces.push_back(surface);
        expected.emplace_back(W::Opcode::Configure, number);
    }

    void CreateBuffer(uint32_t number, uint32_t width, uint32_t height, uint32_t format,
                      int descriptor)
    {
        ModelBuffer buffer;
        buffer.descriptor = descriptor;
        buffer.pixels.assign(size_t{width} * height, 0xFF102030U + descriptor);
        buffer.uid = next_uid++;
        buffer.number = number;
        buffer.width = width;
        buffer.height = height;
        buffer.format = format;
        buffers.push_back(buffer);
    }

    void DestroyBuffer(uint32_t number)
    {
        ModelBuffer* buffer = Live(number);
        buffer->live = false;
        FreeIfUnused(buffer->uid);
    }

    void ClearPending(ModelSurface& surface, bool release)
    {
        if (surface.pending == 0)
        {
            return;
        }
        ModelBuffer* buffer = ByUid(surface.pending);
        surface.pending = 0;
        buffer->pending_on = 0;
        if (release && buffer->live && buffer->current_on != surface.number)
        {
            expected.emplace_back(W::Opcode::Release, buffer->number);
        }
        FreeIfUnused(buffer->uid);
    }

    void Attach(ModelSurface& surface, uint32_t number)
    {
        if (number == 0)
        {
            ClearPending(surface, true);
            surface.attach_pending = true;
            return;
        }
        const uint32_t uid = Live(number)->uid;
        if (surface.pending != uid)
        {
            ClearPending(surface, true);
        }
        surface.attach_pending = true;
        surface.pending = uid;
        ByUid(uid)->pending_on = surface.number;
    }

    void Commit(ModelSurface& surface)
    {
        if (surface.attach_pending)
        {
            const uint32_t next = surface.pending;
            const uint32_t old = surface.current;
            surface.attach_pending = false;
            surface.pending = 0;
            if (next != 0)
            {
                ByUid(next)->pending_on = 0;
            }
            if (next != old)
            {
                surface.current = next;
                if (next != 0)
                {
                    ByUid(next)->current_on = surface.number;
                    surface.mapped = true;
                }
                else
                {
                    surface.mapped = false;
                    surface.frame_wanted = false;
                    stream.erase(surface.number);
                }
                if (old != 0)
                {
                    ModelBuffer* gone = ByUid(old);
                    gone->current_on = 0;
                    if (gone->live)
                    {
                        expected.emplace_back(W::Opcode::Release, gone->number);
                    }
                    FreeIfUnused(old);
                }
            }
        }
        if (surface.frame_pending)
        {
            surface.frame_pending = false;
            if (surface.mapped)
            {
                surface.frame_wanted = true;
            }
        }
    }

    void DestroySurface(uint32_t number)
    {
        for (auto at = surfaces.begin(); at != surfaces.end(); ++at)
        {
            if (at->number != number)
            {
                continue;
            }
            const uint32_t current = at->current;
            const uint32_t pending = at->pending;
            if (current != 0)
            {
                ByUid(current)->current_on = 0;
            }
            if (pending != 0)
            {
                ByUid(pending)->pending_on = 0;
            }
            surfaces.erase(at);
            stream.erase(number);
            if (current != 0)
            {
                FreeIfUnused(current);
            }
            if (pending != 0 && pending != current)
            {
                FreeIfUnused(pending);
            }
            return;
        }
    }
};

class Simulation
{
public:
    explicit Simulation(uint32_t seed) : m_random(seed), m_seat(&rig.policy, false)
    {
        m_seat.SetOutput(OutputWidth, OutputHeight);
        rig.WatchUnmaps(32);
        // A full paint made inside the server (the unmap check) leaves the incremental picture
        // in step with the scene by taking its result.
        rig.on_picture = [this](const G::Surface& full)
        {
            m_inc = full;
            m_inc_steps = 0;
        };
    }

    ~Simulation()
    {
        rig.on_picture = nullptr;
        rig.fake.after_unmap = nullptr;
    }

    Rig rig;

    void Run(int steps)
    {
        for (ClientId slot = 0; slot < 3; ++slot)
        {
            StartGood(slot);
        }
        StartHostile();
        for (int step = 0; step < steps; ++step)
        {
            m_step = step;
            const uint32_t pick = m_random() % 100;
            if (pick < 22)
            {
                Hostile();
            }
            else if (pick < 28)
            {
                Environment();
            }
            else
            {
                Good(m_random() % 3);
            }
            CheckLimits();
            PaintStep();
            if (step % 400 == 0)
            {
                ComparePictures();
            }
            if (step % 2000 == 0)
            {
                REQUIRE(CleanPicture(rig));
                rig.fake.Trim();
            }
        }
        for (ClientId slot = 0; slot < 3; ++slot)
        {
            Verify(slot);
        }
        for (const auto& entry : std::vector<ClientId>{m_good[0].id, m_good[1].id, m_good[2].id,
                                                        m_hostile})
        {
            rig.server.ClientGone(entry);
        }
        ExpectNothingLeft(rig);
        // Windows were compared many times, and not only against the same scene.
        REQUIRE(m_compares > static_cast<size_t>(steps / 400) / 2);
        REQUIRE(m_samples > static_cast<size_t>(steps / 500));
    }

private:
    static constexpr uint32_t Numbers = 12;

    uint32_t Roll(uint32_t limit)
    {
        return m_random() % limit;
    }

    void StartGood(ClientId slot)
    {
        if (m_good.size() <= slot)
        {
            m_good.resize(slot + 1);
        }
        m_good[slot] = Model();
        m_good[slot].id = m_next_id++;
        rig.Connect(m_good[slot].id);
        rig.fake.sent[m_good[slot].id].clear();
    }

    void StartHostile()
    {
        m_hostile = m_next_id++;
        REQUIRE(rig.Accept(m_hostile));
        rig.Hello(m_hostile);
        if (Roll(4) == 0)
        {
            rig.fake.capacity[m_hostile] = 0;
        }
    }

    void Environment()
    {
        const uint32_t pick = Roll(7);
        if (pick == 0)
        {
            m_now += Roll(4000);
            rig.server.Tick(m_now);
        }
        else if (pick == 1)
        {
            rig.server.Presented(static_cast<uint32_t>(m_step));
            for (Model& model : m_good)
            {
                for (ModelSurface& surface : model.surfaces)
                {
                    const NodeId node = rig.server.NodeOf(rig.server.FindSurface(model.id, surface.number));
                    if (surface.frame_wanted && surface.mapped && !rig.scene.Covered(node))
                    {
                        surface.frame_wanted = false;
                        model.expected.emplace_back(W::Opcode::Frame, surface.number);
                    }
                }
            }
        }
        else if (pick == 2)
        {
            const Model& model = m_good[Roll(3)];
            if (!model.surfaces.empty())
            {
                const SurfaceId surface =
                    rig.server.FindSurface(model.id, model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))].number);
                if (Roll(2) == 0)
                {
                    rig.policy.Raise(surface);
                }
                else
                {
                    rig.policy.Move(surface, static_cast<int32_t>(Roll(200)) - 100,
                                                  static_cast<int32_t>(Roll(200)) - 100);
                }
            }
        }
        else if (pick == 3)
        {
            // Several reports between two reads of the client, so motion has a chance to merge.
            for (uint32_t count = 1 + Roll(4); count > 0; --count)
            {
                const uint32_t time = ++m_time;
                int32_t dx = static_cast<int32_t>(Roll(300)) - 150;
                int32_t dy = static_cast<int32_t>(Roll(300)) - 150;
                // Most moves aim at a window of a client, so events reach them.
                const Model& aim = m_good[Roll(3)];
                if (!aim.surfaces.empty() && Roll(4) != 0)
                {
                    const ModelSurface& target =
                        aim.surfaces[Roll(static_cast<uint32_t>(aim.surfaces.size()))];
                    int32_t origin_x = 0;
                    int32_t origin_y = 0;
                    const ModelBuffer* shown = const_cast<Model&>(aim).ByUid(target.current);
                    if (target.mapped && shown != nullptr &&
                        rig.server.SurfaceOrigin(rig.server.FindSurface(aim.id, target.number),
                                                 &origin_x, &origin_y))
                    {
                        dx = origin_x + static_cast<int32_t>(Roll(shown->width)) - m_seat.X();
                        dy = origin_y + static_cast<int32_t>(Roll(shown->height)) - m_seat.Y();
                    }
                }
                m_seat.MouseRecord(EV_REL, REL_X, dx, time);
                m_seat.MouseRecord(EV_REL, REL_Y, dy, time);
                m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time);
                if (Roll(4) == 0)
                {
                    const uint32_t press = ++m_time;
                    m_seat.MouseRecord(EV_KEY, BTN_LEFT, static_cast<int32_t>(Roll(2)), press);
                    m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, press);
                }
                if (Roll(8) == 0)
                {
                    const uint32_t wheel = ++m_time;
                    m_seat.MouseRecord(EV_REL, REL_WHEEL, 1, wheel);
                    m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, wheel);
                }
            }
            rig.policy.Settle(&m_seat);
        }
        else if (pick == 4)
        {
            rig.policy.Settle(&m_seat);
            rig.server.Flush();
        }
        else if (pick == 5)
        {
            const auto kind = Roll(3) == 0 ? KeyKind::Release : KeyKind::Press;
            m_seat.KeyEvent(30 + static_cast<uint16_t>(Roll(4)), kind, 0, ++m_time);
        }
        else
        {
            // A well-behaved client goes away without a word and comes back.
            const ClientId slot = Roll(3);
            rig.server.ClientGone(m_good[slot].id);
            StartGood(slot);
        }
        for (Model& model : m_good)
        {
            Collect(model);
        }
    }

    void Collect(Model& model)
    {
        rig.server.Flush();
        const Msgs events = rig.Decode(model.id);
        rig.fake.sent[model.id].clear();
        std::vector<Event> got;
        for (const W::Message& message : events)
        {
            if (message.opcode == W::Opcode::Release || message.opcode == W::Opcode::Frame ||
                message.opcode == W::Opcode::Configure)
            {
                got.emplace_back(message.opcode, message.object);
                m_releases += message.opcode == W::Opcode::Release;
                m_frames += message.opcode == W::Opcode::Frame;
            }
            else if (message.opcode == W::Opcode::Ping)
            {
                model.ping_serial = message.body.ping.serial;
            }
            REQUIRE(message.opcode != W::Opcode::Error);
            CheckStream(model, message);
        }
        REQUIRE(got == model.expected);
        model.expected.clear();
    }

    // The order of what a client is told (I9): enter before motion, buttons and scroll, leave
    // after, keys only between KeyEnter and KeyLeave, and times that never go back, which they
    // would if a held motion overtook a later event.
    void CheckStream(Model& model, const W::Message& message)
    {
        StreamState& state = model.stream[message.object];
        uint32_t time = 0;
        bool timed = false;
        bool ok = true;
        switch (message.opcode)
        {
        case W::Opcode::PointerEnter:
            ok = !state.pointer_in;
            state.pointer_in = true;
            break;
        case W::Opcode::PointerLeave:
            ok = state.pointer_in;
            state.pointer_in = false;
            break;
        case W::Opcode::PointerMotion:
            ok = state.pointer_in;
            time = message.body.pointer_motion.time;
            timed = true;
            break;
        case W::Opcode::PointerButton:
            ok = state.pointer_in;
            time = message.body.pointer_button.time;
            timed = true;
            break;
        case W::Opcode::PointerScroll:
            ok = state.pointer_in;
            time = message.body.pointer_scroll.time;
            timed = true;
            break;
        case W::Opcode::KeyEnter:
            ok = !state.key_in;
            state.key_in = true;
            break;
        case W::Opcode::KeyLeave:
            ok = state.key_in;
            state.key_in = false;
            break;
        case W::Opcode::Key:
            ok = state.key_in;
            time = message.body.key.time;
            timed = true;
            break;
        default:
            return;
        }
        if (timed)
        {
            ok = ok && time >= model.last_time;
            model.last_time = std::max(model.last_time, time);
        }
        if (!ok)
        {
            FAIL("event " << static_cast<int>(message.opcode) << " out of order for surface "
                          << message.object << " at step " << m_step);
        }
        ++m_ordered;
    }

    // The client draws into a buffer and, as the protocol asks, says where when something shows
    // it. It also says "all of it" for every buffer it attaches.
    void Write(Model& model)
    {
        if (model.buffers.empty())
        {
            return;
        }
        ModelBuffer& buffer = model.buffers[Roll(static_cast<uint32_t>(model.buffers.size()))];
        if (!buffer.live)
        {
            return;
        }
        const uint32_t x = Roll(buffer.width);
        const uint32_t y = Roll(buffer.height);
        const uint32_t width = 1 + Roll(buffer.width - x);
        const uint32_t height = 1 + Roll(buffer.height - y);
        uint32_t color = 0xFF000000U | (m_random() & 0xFFFFFFU);
        if ((color & 0xFFFFFFU) == Poison)
        {
            color ^= 1;
        }
        FakeTransport::Mapping* mapping = rig.fake.mapping_of.at(buffer.descriptor);
        for (uint32_t row = y; row < y + height; ++row)
        {
            for (uint32_t column = x; column < x + width; ++column)
            {
                buffer.pixels[size_t{row} * buffer.width + column] = color;
                mapping->storage[size_t{row} * buffer.width + column] = color;
            }
        }
        const uint32_t shown = buffer.current_on;
        const uint32_t waiting = buffer.pending_on;
        const int32_t area[4] = {static_cast<int32_t>(x), static_cast<int32_t>(y),
                                 static_cast<int32_t>(width), static_cast<int32_t>(height)};
        if (shown != 0)
        {
            rig.Damage(model.id, shown, area[0], area[1], area[2], area[3]);
        }
        if (waiting != 0 && waiting != shown)
        {
            rig.Damage(model.id, waiting, area[0], area[1], area[2], area[3]);
        }
        // And commits it, so what the picture holds is what the buffers hold.
        for (const uint32_t number : {shown, waiting})
        {
            ModelSurface* surface = number == 0 ? nullptr : model.Surface(number);
            if (surface != nullptr)
            {
                rig.Commit(model.id, number, 0);
                model.Commit(*surface);
            }
        }
    }

    void PaintStep()
    {
        rig.scene.Paint(&m_inc);
        ++m_inc_steps;
        // What a mapped XRGB window shows where it is on top is what its client drew.
        for (Model& model : m_good)
        {
            for (ModelSurface& surface : model.surfaces)
            {
                const ModelBuffer* current = model.ByUid(surface.current);
                if (!surface.mapped || current == nullptr || current->format != W::FormatXrgb)
                {
                    continue;
                }
                const SurfaceId id = rig.server.FindSurface(model.id, surface.number);
                int32_t origin_x = 0;
                int32_t origin_y = 0;
                if (!rig.server.SurfaceOrigin(id, &origin_x, &origin_y))
                {
                    continue;
                }
                const uint32_t x = Roll(current->width);
                const uint32_t y = Roll(current->height);
                const int64_t screen_x = int64_t{origin_x} + x;
                const int64_t screen_y = int64_t{origin_y} + y;
                if (screen_x < 0 || screen_y < 0 || screen_x >= OutputWidth ||
                    screen_y >= OutputHeight ||
                    rig.server.SurfaceAt(static_cast<int32_t>(screen_x),
                                         static_cast<int32_t>(screen_y)) != id)
                {
                    continue;
                }
                ++m_samples;
                const uint32_t shown = m_inc.PixelAt(static_cast<int32_t>(screen_x),
                                                     static_cast<int32_t>(screen_y));
                if ((shown & 0xFFFFFFU) != (current->pixels[size_t{y} * current->width + x] & 0xFFFFFFU))
                {
                    FAIL("the picture shows another pixel than the client drew, step " << m_step);
                }
            }
        }
    }

    // What the incremental paints left on the screen is what painting everything gives.
    void ComparePictures()
    {
        if (m_inc_steps < 10)
        {
            return;
        }
        G::Surface full(OutputWidth, OutputHeight);
        rig.scene.SetOutput(OutputWidth, OutputHeight);
        rig.scene.Paint(&full);
        size_t first = SIZE_MAX;
        for (size_t index = 0; first == SIZE_MAX && index < size_t{OutputWidth} * OutputHeight; ++index)
        {
            if (((full.Pixels()[index] ^ m_inc.Pixels()[index]) & 0xFFFFFFU) != 0)
            {
                first = index;
            }
        }
        if (first != SIZE_MAX)
        {
            FAIL("the incremental picture differs from a full repaint at step "
                 << m_step << " at " << first % OutputWidth << "," << first / OutputWidth << " incremental "
                 << std::hex << m_inc.Pixels()[first] << " full " << full.Pixels()[first]);
        }
        m_inc = full;
        m_inc_steps = 0;
        ++m_compares;
    }

    void Good(ClientId slot)
    {
        Model& model = m_good[slot];
        const ClientId id = model.id;
        // What others' doings queued for this client comes first.
        Collect(model);
        const uint32_t pick = Roll(104);
        if (pick >= 100)
        {
            Write(model);
        }
        else if (pick < 6)
        {
            if (model.surfaces.size() < 8)
            {
                const uint32_t number = 1 + Roll(Numbers);
                if (model.Surface(number) == nullptr)
                {
                    model.trace.push_back("create s" + std::to_string(number));
                    rig.CreateSurface(id, number);
                    model.CreateSurface(number);
                }
            }
        }
        else if (pick < 10)
        {
            if (!model.surfaces.empty())
            {
                const uint32_t number = model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))].number;
                model.trace.push_back("destroy s" + std::to_string(number));
                rig.Bare(id, W::Opcode::DestroySurface, number);
                model.DestroySurface(number);
            }
        }
        else if (pick < 22)
        {
            const uint32_t number = 1 + Roll(Numbers * 2);
            if (model.buffers.size() < 16 && model.Live(number) == nullptr)
            {
                const uint32_t width = 1 + Roll(40);
                const uint32_t height = 1 + Roll(40);
                const uint32_t format = 1 + Roll(2);
                model.trace.push_back("create b" + std::to_string(number));
                const int descriptor = rig.CreateBuffer(id, number, width, height, format);
                model.CreateBuffer(number, width, height, format, descriptor);
            }
        }
        else if (pick < 28)
        {
            const uint32_t number = 1 + Roll(Numbers * 2);
            if (model.Live(number) != nullptr)
            {
                model.trace.push_back("destroy b" + std::to_string(number));
                rig.Bare(id, W::Opcode::DestroyBuffer, number);
                model.DestroyBuffer(number);
            }
        }
        else if (pick < 50)
        {
            if (!model.surfaces.empty())
            {
                ModelSurface& surface = model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))];
                std::vector<uint32_t> candidates = {0};
                for (const ModelBuffer& buffer : model.buffers)
                {
                    const bool free = buffer.current_on == 0 && buffer.pending_on == 0;
                    if (buffer.live &&
                        (free || buffer.current_on == surface.number || buffer.pending_on == surface.number))
                    {
                        candidates.push_back(buffer.number);
                    }
                }
                const uint32_t number = candidates[Roll(static_cast<uint32_t>(candidates.size()))];
                model.trace.push_back("attach s" + std::to_string(surface.number) + " b" + std::to_string(number));
                rig.Attach(id, surface.number, number);
                model.Attach(surface, number);
                if (number != 0)
                {
                    const ModelBuffer* attached = model.Live(number);
                    rig.Damage(id, surface.number, 0, 0, static_cast<int32_t>(attached->width),
                               static_cast<int32_t>(attached->height));
                }
            }
        }
        else if (pick < 62)
        {
            if (!model.surfaces.empty())
            {
                const ModelSurface& surface = model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))];
                const int32_t extreme = Roll(10) == 0 ? INT32_MAX : 40;
                rig.Damage(id, surface.number, static_cast<int32_t>(Roll(100)) - 30,
                           static_cast<int32_t>(Roll(100)) - 30, static_cast<int32_t>(Roll(100)) - 10 + (extreme == INT32_MAX ? INT32_MAX - 100 : 0),
                           static_cast<int32_t>(Roll(60)) - 5);
            }
        }
        else if (pick < 68)
        {
            if (!model.surfaces.empty())
            {
                const ModelSurface& surface = model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))];
                W::SetOpaque opaque = {static_cast<int32_t>(Roll(50)) - 10, static_cast<int32_t>(Roll(50)) - 10,
                                       static_cast<int32_t>(Roll(60)) - 10, static_cast<int32_t>(Roll(60)) - 10};
                rig.Req(id, surface.number, opaque);
            }
        }
        else if (pick < 74)
        {
            if (!model.surfaces.empty())
            {
                ModelSurface& surface = model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))];
                rig.Bare(id, W::Opcode::RequestFrame, surface.number);
                surface.frame_pending = true;
            }
        }
        else if (pick < 92)
        {
            if (!model.surfaces.empty())
            {
                ModelSurface& surface = model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))];
                model.trace.push_back("commit s" + std::to_string(surface.number));
                rig.Commit(id, surface.number, Roll(2));
                model.Commit(surface);
            }
        }
        else if (pick < 94)
        {
            if (!model.surfaces.empty())
            {
                const ModelSurface& surface = model.surfaces[Roll(static_cast<uint32_t>(model.surfaces.size()))];
                W::SetTitle title = {};
                W::CopyString(title.title, W::TitleLength, Roll(2) == 0 ? "w\xC3\xA9" : "a title");
                rig.Req(id, surface.number, title);
                rig.Req(id, surface.number, W::SetPointer{1 + Roll(13)});
                rig.Req(id, surface.number, W::SetSizeLimits{Roll(100), Roll(100), Roll(0xFFFFFFFFU), 0});
            }
        }
        else if (model.ping_serial != 0)
        {
            rig.Req(id, 0, W::Pong{model.ping_serial});
        }
        rig.policy.Settle(&m_seat);
        if (!rig.server.HasClient(id))
        {
            const Msgs events = rig.Decode(id);
            std::string trace;
            for (size_t at = model.trace.size() > 12 ? model.trace.size() - 12 : 0; at < model.trace.size(); ++at)
            {
                trace += model.trace[at] + "; ";
            }
            for (const ModelBuffer& buffer : model.buffers)
            {
                trace += "[b" + std::to_string(buffer.number) + " live" + std::to_string(buffer.live) + " cur" + std::to_string(buffer.current_on) + " pend" + std::to_string(buffer.pending_on) + "] ";
            }
            for (const ModelSurface& surface : model.surfaces)
            {
                trace += "{s" + std::to_string(surface.number) + " cur" + std::to_string(surface.current) + " pend" + std::to_string(surface.pending) + " ap" + std::to_string(surface.attach_pending) + "} ";
            }
            FAIL(trace << "pick " << pick << " step " << m_step << " error "
                         << (events.empty() ? 0 : events.back().body.error.code) << " "
                         << (events.empty() ? "" : events.back().body.error.text));
        }
        Collect(model);
        Verify(slot);
    }

    void Verify(ClientId slot)
    {
        Model& model = m_good[slot];
        const ClientId id = model.id;
        REQUIRE(rig.server.HasClient(id));
        REQUIRE(rig.server.SurfaceCount(id) == model.surfaces.size());
        REQUIRE(rig.server.BufferCount(id) == model.buffers.size());
        REQUIRE(rig.server.MappedBytes(id) == model.Bytes());
        for (ModelSurface& surface : model.surfaces)
        {
            const SurfaceId server_surface = rig.server.FindSurface(id, surface.number);
            REQUIRE(server_surface != 0);
            const ModelBuffer* current = model.ByUid(surface.current);
            const ModelBuffer* pending = model.ByUid(surface.pending);
            const bool same =
                rig.server.IsMapped(server_surface) == surface.mapped &&
                rig.server.HasPendingAttach(server_surface) == surface.attach_pending &&
                rig.server.CurrentBuffer(server_surface) == (current != nullptr ? current->number : 0) &&
                rig.server.PendingBuffer(server_surface) == (pending != nullptr ? pending->number : 0);
            if (!same)
            {
                FAIL("surface " << surface.number << " differs from the model at step " << m_step);
            }
        }
    }

    void CheckLimits()
    {
        uint64_t mapped = 0;
        size_t buffers = 0;
        size_t clients = 0;
        bool within = true;
        for (const ClientId id : {m_good[0].id, m_good[1].id, m_good[2].id, m_hostile})
        {
            if (!rig.server.HasClient(id))
            {
                continue;
            }
            ++clients;
            within = within && rig.server.SurfaceCount(id) <= W::MaxSurfacesPerClient &&
                     rig.server.BufferCount(id) <= W::MaxBuffersPerClient &&
                     rig.server.MappedBytes(id) <= W::MaxMappedBytesPerClient &&
                     rig.server.QueuedBytes(id) <= W::MaxQueuedOutput;
            mapped += rig.server.MappedBytes(id);
            buffers += rig.server.BufferCount(id);
        }
        within = within && rig.server.ClientCount() == clients && rig.server.TotalBuffers() == buffers &&
                 buffers <= W::MaxBuffersInAll && rig.fake.LiveBytes() == mapped &&
                 rig.fake.LiveMappings() == buffers && rig.fake.objects.size() <= clients &&
                 rig.fake.double_closes == 0 && rig.fake.bad_unmaps == 0 && rig.fake.unknown_maps == 0 &&
                 rig.stale_reads == 0;
        if (!within)
        {
            FAIL("a limit or an accounting went wrong at step " << m_step);
        }
    }

    Bytes RandomBytes(size_t length)
    {
        Bytes out(length);
        for (uint8_t& byte : out)
        {
            byte = static_cast<uint8_t>(m_random());
        }
        return out;
    }

    // A request that is often right in form and often wrong in substance.
    Bytes RandomRequest(std::vector<int>* descriptors)
    {
        const uint32_t number = Roll(8);
        const uint32_t pick = Roll(16);
        switch (pick)
        {
        case 0:
            return Loose(number, W::CreateSurface{Roll(5) == 0 ? Roll(4) : 1});
        case 1:
            return Raw(static_cast<uint16_t>(W::Opcode::DestroySurface), 8, number);
        case 2:
        {
            W::SetTitle title = {};
            std::memset(title.title, 'a' + static_cast<int>(Roll(3)), Roll(129));
            return Raw(static_cast<uint16_t>(W::Opcode::SetTitle), 8 + W::TitleLength, number,
                       Bytes(reinterpret_cast<uint8_t*>(&title), reinterpret_cast<uint8_t*>(&title) + sizeof(title)));
        }
        case 3:
            return Loose(number, W::SetSizeLimits{Roll(0xFFFFFFFFU), Roll(5000), Roll(5000), Roll(9)});
        case 4:
        case 5:
        {
            const uint32_t sides[] = {1, 2, 7, 32, 64, 100, 300, 4096, 4097, 65536, 0, 0xFFFFFFFFU};
            const uint32_t width = sides[Roll(12)];
            const uint32_t height = sides[Roll(12)];
            const uint64_t needed = uint64_t{width} * height * 4;
            const uint64_t size = Roll(8) == 0 ? needed / 2 : needed;
            if (Roll(12) != 0)
            {
                descriptors->push_back(rig.fake.Open(size > (1U << 24) ? (1U << 24) : size, Roll(10) != 0));
            }
            return Loose(number, W::CreateBuffer{width, height, Roll(10) == 0 ? Roll(4) : 1 + Roll(2)});
        }
        case 6:
            return Raw(static_cast<uint16_t>(W::Opcode::DestroyBuffer), 8, number);
        case 7:
        case 8:
            return Loose(number, W::Attach{Roll(8)});
        case 9:
            return Loose(number, W::Damage{static_cast<int32_t>(m_random()), static_cast<int32_t>(m_random()),
                                          static_cast<int32_t>(m_random()), static_cast<int32_t>(m_random())});
        case 10:
            return Loose(number, W::SetOpaque{static_cast<int32_t>(Roll(50)), static_cast<int32_t>(Roll(50)),
                                             static_cast<int32_t>(Roll(100)), static_cast<int32_t>(Roll(100))});
        case 11:
            return Raw(static_cast<uint16_t>(W::Opcode::RequestFrame), 8, number);
        case 12:
        case 13:
            return Loose(number, W::Commit{Roll(4)});
        case 14:
            return Loose(number, W::SetPointer{Roll(16)});
        default:
            return Loose(0, W::Pong{Roll(3)});
        }
    }

    // A request that is right more often than not and carries its descriptor when it needs one:
    // the hostile client has to get deep into the server's state to hurt it.
    Bytes HostileOp(int* descriptor)
    {
        *descriptor = -1;
        const uint32_t k = 1 + Roll(8);
        const uint32_t j = k + 8 * Roll(2);
        const uint32_t kind = Roll(15);
        // What needs a surface or a buffer makes it first, so the client rarely trips over itself.
        if (kind >= 2 && kind != 3 && kind != 4 && kind != 5 && m_hs.count(k) == 0)
        {
            m_hs.insert(k);
            return Make(k, W::CreateSurface{W::RoleWindow});
        }
        switch (kind)
        {
        case 0:
        case 1:
            if (m_hs.insert(k).second)
            {
                return Make(k, W::CreateSurface{W::RoleWindow});
            }
            return MakeBare(W::Opcode::RequestFrame, k);
        case 2:
            m_hs.erase(k);
            return MakeBare(W::Opcode::DestroySurface, k);
        case 3:
        case 4:
        {
            if (!m_hb.insert(j).second)
            {
                return MakeBare(W::Opcode::RequestFrame, k);
            }
            const uint32_t big = Roll(20) == 0 ? 300 : 64;
            const uint32_t width = 1 + Roll(big);
            const uint32_t height = 1 + Roll(big);
            *descriptor = rig.fake.Open(uint64_t{width} * height * 4);
            return Make(j, W::CreateBuffer{width, height, 1 + Roll(2)});
        }
        case 5:
            if (m_hb.erase(j) == 0)
            {
                return MakeBare(W::Opcode::RequestFrame, k);
            }
            return MakeBare(W::Opcode::DestroyBuffer, j);
        case 6:
        case 7:
        case 8:
            return Make(k, W::Attach{Roll(5) == 0 || m_hb.count(j) == 0 ? 0 : j});
        case 9:
            return Make(k, W::Damage{static_cast<int32_t>(Roll(120)) - 20,
                                     static_cast<int32_t>(Roll(120)) - 20,
                                     static_cast<int32_t>(Roll(120)) - 20,
                                     static_cast<int32_t>(Roll(120)) - 20});
        case 10:
        case 11:
            return Make(k, W::Commit{Roll(2)});
        case 12:
            return MakeBare(W::Opcode::RequestFrame, k);
        case 13:
            return Make(k, W::SetOpaque{0, 0, static_cast<int32_t>(Roll(70)) - 5,
                                        static_cast<int32_t>(Roll(70)) - 5});
        default:
            return Make(k, W::SetPointer{1 + Roll(13)});
        }
    }

    void Hostile()
    {
        if (!rig.server.HasClient(m_hostile))
        {
            StartHostile();
            m_hs.clear();
            m_hb.clear();
        }
        const uint32_t pick = Roll(100);
        if (pick < 82)
        {
            // Several valid requests in one read; one with a descriptor goes by itself, since a
            // descriptor belongs to the first message of its read.
            Bytes burst;
            for (uint32_t count = 1 + (Roll(4) == 0 ? Roll(30) : 0); count > 0; --count)
            {
                int descriptor = -1;
                const Bytes one = HostileOp(&descriptor);
                if (descriptor >= 0)
                {
                    if (!burst.empty())
                    {
                        rig.Send(m_hostile, burst);
                        burst.clear();
                    }
                    rig.Send(m_hostile, one, {descriptor});
                }
                else
                {
                    burst.insert(burst.end(), one.begin(), one.end());
                }
            }
            rig.Send(m_hostile, burst);
        }
        else if (pick < 92)
        {
            std::vector<int> descriptors;
            const Bytes bytes = RandomRequest(&descriptors);
            rig.Send(m_hostile, bytes, descriptors);
        }
        else
        {
            std::vector<int> descriptors;
            Bytes bytes;
            if (pick < 95)
            {
                bytes = RandomBytes(1 + Roll(80));
                for (uint32_t count = Roll(3); count > 0; --count)
                {
                    descriptors.push_back(rig.fake.Open(Roll(1 << 16), Roll(4) != 0));
                }
            }
            else
            {
                int descriptor = -1;
                bytes = HostileOp(&descriptor);
                if (descriptor >= 0)
                {
                    descriptors.push_back(descriptor);
                }
            }
            if (Roll(5) == 0 && !descriptors.empty())
            {
                rig.server.Receive(m_hostile, bytes.data(), bytes.size(), descriptors.data(),
                                   descriptors.size(), true, 0);
            }
            else if (Roll(2) == 0 && bytes.size() > 3)
            {
                // Cut in two; a descriptor stays with the first part, so the second is a
                // continuation, and a stream that ends here leaves a partial message behind.
                const size_t cut = 1 + Roll(static_cast<uint32_t>(bytes.size() - 1));
                rig.Send(m_hostile,
                         Bytes(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut)),
                         descriptors);
                if (Roll(3) != 0)
                {
                    rig.Send(m_hostile,
                             Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(cut), bytes.end()));
                }
            }
            else
            {
                rig.Send(m_hostile, bytes, descriptors);
            }
        }
        rig.server.Flush();
        if (!rig.server.HasClient(m_hostile))
        {
            REQUIRE(rig.fake.Disconnects(m_hostile) == 1);
            ++m_hostile_gone;
        }
        m_hostile_buffers = std::max(m_hostile_buffers, rig.server.BufferCount(m_hostile));
        m_hostile_surfaces = std::max(m_hostile_surfaces, rig.server.SurfaceCount(m_hostile));
        m_hostile_mapped = std::max(m_hostile_mapped, rig.server.MappedBytes(m_hostile));
    }

    std::mt19937 m_random;
    Seat m_seat;
    std::vector<Model> m_good;
    ClientId m_hostile = 0;
    ClientId m_next_id = 1;
    int64_t m_now = 0;
    int m_step = 0;
    G::Surface m_inc{OutputWidth, OutputHeight};
    int m_inc_steps = 0;
    uint32_t m_time = 0;
    size_t m_compares = 0;
    size_t m_samples = 0;
    size_t m_ordered = 0;
    size_t m_releases = 0;
    size_t m_frames = 0;
    size_t m_hostile_gone = 0;
    size_t m_hostile_buffers = 0;
    size_t m_hostile_surfaces = 0;
    uint64_t m_hostile_mapped = 0;
    std::set<uint32_t> m_hs;
    std::set<uint32_t> m_hb;

public:
    size_t Releases() const
    {
        return m_releases;
    }
    size_t Frames() const
    {
        return m_frames;
    }
    size_t Ordered() const
    {
        return m_ordered;
    }
    size_t HostileGone() const
    {
        return m_hostile_gone;
    }
    size_t HostileBuffers() const
    {
        return m_hostile_buffers;
    }
    size_t HostileSurfaces() const
    {
        return m_hostile_surfaces;
    }
};

} // namespace

TEST_CASE("server 100000 random requests from four clients, one hostile, match the model",
          "[server][server-random]")
{
    Simulation simulation(12345);
    simulation.Run(100000);
    // The run was not vacuous: the model saw releases and frames, and the hostile client got deep
    // into the state before the server ended it, many times.
    CHECK(simulation.Releases() > 1000);
    CHECK(simulation.Frames() > 100);
    CHECK(simulation.Ordered() > 500);
    CHECK(simulation.HostileGone() > 1000);
    CHECK(simulation.HostileBuffers() >= 8);
    CHECK(simulation.HostileSurfaces() == 8);
}

TEST_CASE("server random requests with other seeds", "[server][server-random]")
{
    for (const uint32_t seed : {1U, 2U, 3U})
    {
        Simulation simulation(seed);
        simulation.Run(10000);
    }
}

// ----------------------------------------------------------------------------------------------
// I2: a mapping goes only after no node shows it, on every path that unmaps

TEST_CASE("server clears a node's source before the mapping it showed goes", "[server]")
{
    SECTION("a destroyed buffer replaced at a commit")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.CreateBuffer(A, 2, 40, 40);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Attach(A, 1, 2);
        rig.Commit(A, 1);
        CHECK(rig.fake.unmap_calls == 1);
        CHECK(rig.stale_reads == 0);
    }
    SECTION("a destroyed buffer replaced by a window of another size")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.CreateBuffer(A, 2, 90, 10, W::FormatPremultipliedArgb);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Attach(A, 1, 2);
        rig.Commit(A, 1);
        CHECK(rig.fake.unmap_calls == 1);
        CHECK(rig.stale_reads == 0);
    }
    SECTION("a destroyed buffer and attach 0")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Attach(A, 1, 0);
        rig.Commit(A, 1);
        CHECK(rig.fake.unmap_calls == 1);
        CHECK(rig.stale_reads == 0);
    }
    SECTION("a destroyed buffer and its surface")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        CHECK(rig.fake.unmap_calls == 1);
        CHECK(rig.stale_reads == 0);
    }
    SECTION("a client's death with windows up and buffers destroyed")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 40, 40);
        rig.Window(A, 2, 2, 40, 40);
        rig.CreateBuffer(A, 3, 40, 40);
        rig.Window(B, 1, 1, 40, 40);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.server.ClientGone(A);
        CHECK(rig.fake.unmap_calls == 3);
        CHECK(rig.stale_reads == 0);
        CHECK(rig.server.IsMapped(rig.Id(B, 1)));
    }
    SECTION("a protocol error")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.Window(A, 2, 2, 40, 40);
        rig.Send(A, Raw(999, 8, 0));
        CHECK(rig.fake.unmap_calls == 2);
        CHECK(rig.stale_reads == 0);
    }
    SECTION("a flood that overflows the queue")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.fake.capacity[A] = 0;
        SeatHost* host = &rig.policy;
        for (int round = 0; round < 4000 && rig.server.HasClient(A); ++round)
        {
            host->KeyEnter(rig.Id(A, 1), 0);
            host->KeyLeave(rig.Id(A, 1));
            rig.server.Flush();
        }
        CHECK(!rig.server.HasClient(A));
        CHECK(rig.fake.unmap_calls == 1);
        CHECK(rig.stale_reads == 0);
    }
    SECTION("the server's shutdown")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.Window(A, 2, 2, 40, 40);
        rig.Bare(A, W::Opcode::DestroyBuffer, 2);
        rig.server.Shutdown();
        CHECK(rig.fake.unmap_calls == 2);
        CHECK(rig.stale_reads == 0);
    }
    SECTION("the check itself sees a node that shows poisoned memory")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        std::fill(rig.fake.mappings.front()->storage.begin(), rig.fake.mappings.front()->storage.end(),
                  0xFF000000U | Poison);
        CHECK(!CleanPicture(rig));
    }
}

// ----------------------------------------------------------------------------------------------
// C2: a client that goes while it holds something, and clients that fail together

TEST_CASE("server with a seat: a client that goes in the middle of a Super drag ends the move",
          "[server][robust]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 200);
    rig.Window(A, 1, 1, 100, 100);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    SeatMove(seat, 120, 120, 10);
    rig.policy.Settle(&seat);
    seat.KeyEvent(125, KeyKind::Press, ModSuper, 15);
    SeatButton(seat, true, 20);
    SeatMove(seat, 130, 125, 30);
    rig.policy.Settle(&seat);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(A, 1), &x, &y));
    REQUIRE(x == 106);
    rig.New(A);
    rig.New(B);

    rig.server.ClientGone(A);
    rig.policy.Settle(&seat);
    // The policy cancelled the move, and the press stays swallowed up to its release: the rest of
    // the motion and the release reach no one, and then the pointer is B's.
    CHECK_FALSE(seat.IsGrabbing());
    CHECK(seat.Over() == 0);
    SeatMove(seat, 170, 170, 40);
    SeatButton(seat, false, 50);
    rig.policy.Settle(&seat);
    CHECK(seat.Over() == rig.Id(B, 1));
    const Msgs b = rig.New(B);
    CHECK(Count(b, W::Opcode::PointerEnter) >= 1);
    CHECK(Count(b, W::Opcode::PointerButton) == 0);
    CHECK(rig.server.SurfaceOrigin(rig.Id(B, 1), &x, &y));
    CHECK(x == 64);
    CHECK(y == 64);
    CHECK(rig.fake.LiveMappings() == 1);
    CHECK(rig.fake.double_closes == 0);
    CHECK(CleanPicture(rig));
}

TEST_CASE("server with a seat: a client that goes with the pointer over it gives it to what is below",
          "[server][robust]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 200);
    rig.Window(A, 1, 1, 100, 100);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    SeatMove(seat, 120, 120, 10);
    rig.policy.Settle(&seat);
    REQUIRE(seat.Over() == rig.Id(A, 1));
    rig.New(A);
    rig.New(B);

    rig.server.ClientGone(A);
    rig.policy.Settle(&seat);
    CHECK(seat.Over() == rig.Id(B, 1));
    const Msgs b = rig.New(B);
    REQUIRE(Count(b, W::Opcode::PointerEnter) == 1);
    // B's own coordinates: the pointer is at 120,120 and B is at 64,64.
    for (const W::Message& message : b)
    {
        if (message.opcode == W::Opcode::PointerEnter)
        {
            CHECK(message.body.pointer_enter.x == 56);
            CHECK(message.body.pointer_enter.y == 56);
        }
    }
    // Moving on is fine, and nothing is addressed to the client that went.
    SeatMove(seat, 130, 130, 20);
    rig.policy.Settle(&seat);
    CHECK(Count(rig.New(B), W::Opcode::PointerMotion) == 1);
    CHECK(rig.fake.disconnects.empty());
}

TEST_CASE("server a client that goes with a frame asked for and one committed leaves no frame owed",
          "[server][robust]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 100, 100);
    rig.Window(B, 1, 1, 100, 100);
    rig.Bare(A, W::Opcode::RequestFrame, 1);
    rig.Commit(A, 1);
    rig.Bare(B, W::Opcode::RequestFrame, 1);
    rig.Commit(B, 1);
    // A second request of A is still pending, not yet committed.
    rig.Bare(A, W::Opcode::RequestFrame, 1);
    REQUIRE(rig.server.FramePending(rig.Id(A, 1)));
    REQUIRE(rig.server.NeedsFrame());
    rig.New(A);
    rig.New(B);

    rig.server.ClientGone(A);
    CHECK(rig.server.NeedsFrame());
    rig.server.Presented(33);
    const Msgs b = rig.New(B);
    CHECK(Count(b, W::Opcode::Frame, 1) == 1);
    CHECK(!rig.server.NeedsFrame());
    rig.server.Presented(34);
    CHECK(Count(rig.New(B), W::Opcode::Frame) == 0);
    rig.server.ClientGone(B);
    CHECK(!rig.server.NeedsFrame());
    ExpectNothingLeft(rig);
}

TEST_CASE("server clients that fail in the same pass all go once and the others are untouched",
          "[server][robust]")
{
    Rig rig;
    for (ClientId client : {1U, 2U, 3U, 4U})
    {
        rig.Connect(client);
        rig.Window(client, 1, 1, 60, 60);
    }
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    rig.policy.Settle(&seat);
    SeatMove(seat, 70, 70, 10);
    SeatButton(seat, true, 20);
    rig.policy.Settle(&seat);
    for (ClientId client : {1U, 2U, 3U, 4U})
    {
        rig.New(client);
    }
    const size_t mapped = rig.fake.LiveMappings();
    REQUIRE(mapped == 4);

    // Client 1 overflows its queue (disconnected at the next Flush) and client 2's socket fails in
    // that same Flush; clients 3 and 4 are fine.
    rig.fake.capacity[1] = 0;
    rig.fake.failing.insert(2);
    SeatHost* host = &rig.policy;
    for (int round = 0; round < 4000; ++round)
    {
        host->KeyEnter(rig.Id(1, 1), 0);
        host->KeyLeave(rig.Id(1, 1));
    }
    rig.CreateSurface(2, 2);
    rig.server.Flush();
    CHECK(!rig.server.HasClient(1));
    CHECK(!rig.server.HasClient(2));
    CHECK(rig.fake.Disconnects(1) == 1);
    CHECK(rig.fake.Disconnects(2) == 1);
    CHECK(rig.server.HasClient(3));
    CHECK(rig.server.HasClient(4));
    CHECK(rig.server.ClientsGone() == 2);
    CHECK(rig.fake.LiveMappings() == 2);
    rig.policy.Settle(&seat);

    rig.Send(3, Raw(999, 8, 0));
    rig.server.ClientGone(4);
    rig.policy.Settle(&seat);
    CHECK(rig.server.ClientsGone() == 4);
    CHECK(rig.fake.Disconnects(3) == 1);
    CHECK(rig.fake.Disconnects(4) == 0);
    ExpectNothingLeft(rig);
}

TEST_CASE("server counts the connections that are over, however they ended", "[server][robust]")
{
    Rig rig;
    CHECK(rig.server.ClientsGone() == 0);
    rig.Connect(1);
    rig.Connect(2);
    rig.Connect(3);
    CHECK(rig.server.ClientsGone() == 0);
    rig.server.ClientGone(1);
    CHECK(rig.server.ClientsGone() == 1);
    rig.server.ClientGone(1);
    CHECK(rig.server.ClientsGone() == 1);
    rig.Send(2, Raw(999, 8, 0));
    CHECK(rig.server.ClientsGone() == 2);
    // Refused for being the 33rd counts too: its place and descriptor were used and given back.
    for (ClientId client = 10; client < 41; ++client)
    {
        REQUIRE(rig.Accept(client));
    }
    REQUIRE(rig.server.ClientCount() == W::MaxClients);
    CHECK(!rig.Accept(99));
    CHECK(rig.server.ClientsGone() == 3);
    // The same id twice is not a connection of its own.
    CHECK(!rig.Accept(10));
    CHECK(rig.server.ClientsGone() == 3);
    rig.server.Shutdown();
    CHECK(rig.server.ClientsGone() == 3 + W::MaxClients);
}

TEST_CASE("server a window dragged far off the screen stays clipped and comes back", "[server][robust]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 100);
    const SurfaceId surface = rig.Id(A, 1);
    for (int round = 0; round < 40; ++round)
    {
        rig.policy.Move(surface, INT32_MAX, INT32_MAX);
        rig.policy.Move(surface, INT32_MAX, INT32_MAX);
    }
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(surface, &x, &y));
    CHECK(x == G::Region::Limit);
    CHECK(y == G::Region::Limit);
    CHECK(rig.server.SurfaceAt(320, 240) == 0);
    CHECK(CleanPicture(rig));
    for (int round = 0; round < 80; ++round)
    {
        rig.policy.Move(surface, INT32_MIN, INT32_MIN);
    }
    REQUIRE(rig.server.SurfaceOrigin(surface, &x, &y));
    CHECK(x == -G::Region::Limit);
    CHECK(rig.server.SurfaceAt(10, 10) == 0);
    CHECK(CleanPicture(rig));
    rig.policy.Move(surface, G::Region::Limit + 100, G::Region::Limit + 100);
    CHECK(rig.server.SurfaceAt(150, 150) == surface);
    CHECK(rig.server.IsMapped(surface));
    CHECK(rig.fake.LiveMappings() == 1);
}

TEST_CASE("server a hostile client cannot make anything of its own grow past its limits",
          "[server][robust]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 50, 50);
    rig.New(A);
    ClientId hostile = 10;
    rig.Connect(hostile);
    rig.fake.capacity[hostile] = 0;
    std::mt19937 random(1234);
    size_t most_queued = 0;
    size_t reconnects = 0;
    for (int round = 0; round < 20000; ++round)
    {
        if (!rig.server.HasClient(hostile))
        {
            // A protocol error ended it (a number in use, a buffer another surface holds); the
            // next connection goes on from there.
            ++hostile;
            ++reconnects;
            rig.Connect(hostile);
            rig.fake.capacity[hostile] = 0;
        }
        // Requests that cost the server memory: surfaces, buffers, damage, attach and commit
        // toggles, frames asked for, none ever answered.
        switch (random() % 8)
        {
        case 0:
            rig.CreateSurface(hostile, 1 + random() % 12);
            break;
        case 1:
            rig.CreateBuffer(hostile, 1 + random() % 24, 8 + random() % 40, 8 + random() % 40);
            break;
        case 2:
            rig.Damage(hostile, 1 + random() % 12, static_cast<int32_t>(random() % 50) - 10,
                       static_cast<int32_t>(random() % 50) - 10, 1 + random() % 30,
                       1 + random() % 30);
            break;
        case 3:
            rig.Attach(hostile, 1 + random() % 12, random() % 24);
            break;
        case 4:
            rig.Commit(hostile, 1 + random() % 12, 1);
            break;
        case 5:
            rig.Bare(hostile, W::Opcode::RequestFrame, 1 + random() % 12);
            break;
        case 6:
            rig.Bare(hostile, W::Opcode::DestroyBuffer, 1 + random() % 24);
            break;
        default:
            rig.Bare(hostile, W::Opcode::DestroySurface, 1 + random() % 12);
            break;
        }
        if (rig.server.HasClient(hostile))
        {
            REQUIRE(rig.server.SurfaceCount(hostile) <= W::MaxSurfacesPerClient);
            REQUIRE(rig.server.BufferCount(hostile) <= W::MaxBuffersPerClient);
            REQUIRE(rig.server.MappedBytes(hostile) <= W::MaxMappedBytesPerClient);
            most_queued = std::max(most_queued, rig.server.QueuedBytes(hostile));
        }
        if (round % 7 == 0)
        {
            rig.server.Presented(static_cast<uint32_t>(round));
        }
        REQUIRE(rig.server.TotalBuffers() <= W::MaxBuffersInAll);
    }
    // A client that never reads is cut off when its queue is full, not grown for.
    CHECK(most_queued <= W::MaxQueuedOutput + W::HeaderSize + sizeof(W::Error));
    CHECK(reconnects > 0);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.IsMapped(rig.Id(A, 1)));
    CHECK(rig.server.ClientCount() <= 2);
    CHECK(CleanPicture(rig));
}

TEST_CASE("server a client's commits of single pixels leave the screen's damage bounded",
          "[server][robust]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 300, 300);
    rig.New(A);
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    std::mt19937 random(9);
    size_t most = 0;
    for (int round = 0; round < 5000; ++round)
    {
        rig.Damage(A, 1, static_cast<int32_t>(random() % 300), static_cast<int32_t>(random() % 300),
                   1, 1);
        rig.Commit(A, 1);
        most = std::max(most, rig.scene.Damaged().RectangleCount());
    }
    REQUIRE(rig.server.HasClient(A));
    CHECK(most <= Scene::MaxDamageRectangles + 1);
    CHECK(!rig.scene.Damaged().Empty());
    rig.scene.Paint(&target);
    CHECK(CleanPicture(rig));
}

namespace
{

void PlaceAt(Rig& rig, SurfaceId surface, int32_t x, int32_t y)
{
    int32_t now_x = 0;
    int32_t now_y = 0;
    REQUIRE(rig.server.SurfaceOrigin(surface, &now_x, &now_y));
    rig.policy.Move(surface, x - now_x, y - now_y);
}

} // namespace

TEST_CASE("server frames for many covered windows cost one pass over the scene, and none owed none",
          "[server][robust]")
{
    Rig rig;
    constexpr ClientId First = 100;
    constexpr int Hidden = 24;
    for (int index = 0; index < Hidden; ++index)
    {
        const ClientId client = First + static_cast<ClientId>(index);
        rig.Connect(client);
        for (uint32_t surface = 1; surface <= 4; ++surface)
        {
            rig.Window(client, surface, surface, 8, 8);
            PlaceAt(rig, rig.Id(client, surface), 60 + 10 * static_cast<int32_t>(surface),
                    60 + 10 * index);
        }
    }
    rig.Connect(B);
    rig.Window(B, 1, 1, 300, 300);
    PlaceAt(rig, rig.Id(B, 1), 50, 50);
    // Nothing asked for a frame: the scene is not looked at.
    const uint64_t start = rig.scene.VisibilityPasses();
    CHECK(!rig.server.NeedsFrame());
    rig.server.Presented(1);
    CHECK(rig.scene.VisibilityPasses() == start);

    for (int index = 0; index < Hidden; ++index)
    {
        const ClientId client = First + static_cast<ClientId>(index);
        for (uint32_t surface = 1; surface <= 4; ++surface)
        {
            rig.Bare(client, W::Opcode::RequestFrame, surface);
            rig.Commit(client, surface);
        }
    }
    const uint64_t before = rig.scene.VisibilityPasses();
    CHECK(!rig.server.NeedsFrame());
    CHECK(rig.scene.VisibilityPasses() - before == 1);
    // The answer is kept until a node changes: the frame that follows asks nothing more.
    rig.server.Presented(2);
    CHECK(rig.scene.VisibilityPasses() - before == 1);
    for (int index = 0; index < Hidden; ++index)
    {
        CHECK(Count(rig.New(First + static_cast<ClientId>(index)), W::Opcode::Frame) == 0);
    }

    // Uncovered, all 96 frames go in the one pass, which the frame that follows shares.
    rig.policy.Move(rig.Id(B, 1), 400, 0);
    const uint64_t uncovered = rig.scene.VisibilityPasses();
    CHECK(rig.server.NeedsFrame());
    rig.server.Presented(3);
    CHECK(rig.scene.VisibilityPasses() - uncovered == 1);
    for (int index = 0; index < Hidden; ++index)
    {
        CHECK(Count(rig.New(First + static_cast<ClientId>(index)), W::Opcode::Frame) == 4);
    }
}

TEST_CASE("server a covered window gets its frame once whatever uncovers it", "[server][robust]")
{
    enum Uncover
    {
        Moved,
        Unmapped,
        Destroyed,
        SmallerBuffer,
        TranslucentBuffer,
        Raised,
        OwnerGone,
    };
    for (const Uncover how : {Moved, Unmapped, Destroyed, SmallerBuffer, TranslucentBuffer, Raised,
                              OwnerGone})
    {
        INFO("uncovered by " << how);
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 40, 40);
        PlaceAt(rig, rig.Id(A, 1), 100, 100);
        rig.Window(B, 1, 1, 200, 200);
        PlaceAt(rig, rig.Id(B, 1), 50, 50);
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Commit(A, 1);
        rig.New(A);
        REQUIRE(!rig.server.NeedsFrame());
        switch (how)
        {
        case Moved:
            rig.policy.Move(rig.Id(B, 1), 300, 0);
            break;
        case Unmapped:
            rig.Attach(B, 1, 0);
            rig.Commit(B, 1);
            break;
        case Destroyed:
            rig.Bare(B, W::Opcode::DestroySurface, 1);
            break;
        case SmallerBuffer:
            rig.CreateBuffer(B, 2, 20, 20);
            rig.Attach(B, 1, 2);
            rig.Commit(B, 1);
            break;
        case TranslucentBuffer:
            rig.CreateBuffer(B, 2, 200, 200, W::FormatPremultipliedArgb);
            rig.Attach(B, 1, 2);
            rig.Commit(B, 1);
            break;
        case Raised:
            rig.policy.Raise(rig.Id(A, 1));
            break;
        case OwnerGone:
            rig.server.ClientGone(B);
            break;
        }
        CHECK(rig.server.NeedsFrame());
        rig.server.Presented(10);
        CHECK(Count(rig.New(A), W::Opcode::Frame) == 1);
        CHECK(!rig.server.NeedsFrame());
        rig.server.Presented(11);
        CHECK(Count(rig.New(A), W::Opcode::Frame) == 0);
    }
}

// ----------------------------------------------------------------------------------------------
// T16: popups and tooltips (M41 1.8.1), with a seat as the compositor has one

namespace
{

constexpr uint32_t C = 3;
constexpr uint32_t RoleWindow = W::RoleWindow;
constexpr uint32_t RolePopup = W::RolePopup;
constexpr uint32_t RoleTooltip = W::RoleTooltip;

// A at (64, 64) 300x200 and B on top of it at (96, 96) 200x200. A alone shows at (330, 100), B alone
// at (200, 280), and (500, 400) is the desktop.
constexpr int32_t AOnly[2] = {330, 100};
constexpr int32_t BOnly[2] = {200, 280};
constexpr int32_t Desk[2] = {500, 400};

struct Place
{
    uint32_t parent = 1;
    int32_t x = 10;
    int32_t y = 20;
    int32_t width = 50;
    int32_t height = 24;
    uint32_t side = W::SideBelow;
    int32_t margin[4] = {0, 0, 0, 0};
};

struct PopupRig
{
    Rig rig;
    Seat seat;
    uint32_t time = 100;

    PopupRig() : seat(&rig.policy, false)
    {
        seat.SetOutput(OutputWidth, OutputHeight);
        Settle();
    }

    void Settle()
    {
        rig.policy.Settle(&seat);
    }

    void Windows()
    {
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 300, 200);
        rig.Window(B, 1, 1, 200, 200);
        Settle();
    }

    void FocusA()
    {
        seat.SetFocus(rig.Id(A, 1));
        Settle();
    }

    void Move(const int32_t at[2])
    {
        SeatMove(seat, at[0], at[1], ++time);
        Settle();
    }

    void Down()
    {
        SeatButton(seat, true, ++time);
        Settle();
    }

    void Up()
    {
        SeatButton(seat, false, ++time);
        Settle();
    }

    void Click(const int32_t at[2])
    {
        Move(at);
        Down();
        Up();
    }

    void Create(ClientId client, uint32_t number, uint32_t role)
    {
        rig.Req(client, number, W::CreateSurface{role});
    }

    void PlaceAt(ClientId client, uint32_t number, const Place& place)
    {
        rig.Req(client, number,
                W::PlacePopup{place.parent, place.x, place.y, place.width, place.height,
                              place.side, place.margin[0], place.margin[1], place.margin[2],
                              place.margin[3]});
    }

    // The commit that maps it, with a premultiplied buffer of its own.
    void Show(ClientId client, uint32_t number, uint32_t buffer, uint32_t width, uint32_t height)
    {
        rig.CreateBuffer(client, buffer, width, height, W::FormatPremultipliedArgb);
        rig.Attach(client, number, buffer);
        rig.Commit(client, number, 0);
        Settle();
    }

    void Popup(ClientId client, uint32_t number, uint32_t buffer, uint32_t width, uint32_t height,
               const Place& place = Place(), uint32_t role = RolePopup)
    {
        Create(client, number, role);
        PlaceAt(client, number, place);
        Show(client, number, buffer, width, height);
    }

    SurfaceId Id(ClientId client, uint32_t number)
    {
        return rig.Id(client, number);
    }

    bool Mapped(ClientId client, uint32_t number)
    {
        return rig.server.IsMapped(Id(client, number));
    }

    bool Ended(ClientId client, uint32_t number)
    {
        return rig.server.PopupEnded(Id(client, number));
    }
};

size_t Done(const Msgs& messages, uint32_t object)
{
    return Count(messages, W::Opcode::PopupDone, object);
}

} // namespace

TEST_CASE("popup maps in the overlay at the placed position, above every window", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.rig.New(A);
    Place place;
    place.margin[0] = 4;
    place.margin[1] = 4;
    place.margin[2] = 4;
    place.margin[3] = 8;
    p.Popup(A, 2, 2, 100, 60, place);
    const SurfaceId popup = p.Id(A, 2);
    // The box is 92x48 and starts 3 px under the anchor, which is at (74, 84) of the output.
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(p.rig.server.SurfaceOrigin(popup, &x, &y));
    CHECK(x == 74 - 4);
    CHECK(y == 84 + 24 + 3 - 4);
    CHECK(p.rig.server.IsMapped(popup));
    CHECK(p.rig.server.RoleOf(popup) == RolePopup);
    CHECK(p.rig.server.ParentOf(popup) == p.Id(A, 1));
    CHECK(p.rig.server.NodeOf(popup) != 0);
    CHECK(!p.rig.server.PopupEnded(popup));
    // B covers that corner of A, and the popup is above both.
    CHECK(p.rig.server.SurfaceAt(100, 120) == popup);
    CHECK(p.rig.server.SurfaceAt(x + 99, y + 59) == popup);
    CHECK(p.rig.server.SurfaceAt(x + 100, y + 60) != popup);
    // A popup is no window: not on top of the stack, not given a Configure, not focused.
    CHECK(p.rig.policy.Top() == p.Id(B, 1));
    CHECK(p.seat.Focus() == p.Id(A, 1));
    const Msgs events = p.rig.New(A);
    CHECK(Count(events, W::Opcode::Configure, 2) == 0);
    CHECK(Done(events, 2) == 0);
    CHECK(p.rig.server.CurrentBuffer(popup) == 2);
}

TEST_CASE("popup the old role still behaves: a window gets its Configure and a place", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.rig.CreateSurface(A, 5);
    const Msgs events = p.rig.New(A);
    CHECK(Count(events, W::Opcode::Configure, 5) == 1);
    CHECK(p.rig.server.RoleOf(p.Id(A, 5)) == RoleWindow);
    CHECK(p.rig.server.ConfigureSerial(p.Id(A, 5)) == 1);
    int32_t x = 0;
    int32_t y = 0;
    p.rig.Window(A, 6, 6, 20, 20);
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 6), &x, &y));
    CHECK(x == 64 + 32 * 2);
    // A popup's surface has no configure serial, so its commit takes 0 only.
    p.Create(A, 7, RolePopup);
    CHECK(p.rig.server.ConfigureSerial(p.Id(A, 7)) == 0);
}

TEST_CASE("popup bad requests: parents, roles, sides and what a window may not do",
          "[server][popup]")
{
    const auto fails = [](W::ErrorCode code, const std::function<void(PopupRig&)>& setup)
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        setup(p);
        ExpectDisconnected(p.rig, A, code);
        CHECK(p.rig.server.HasClient(B));
        CHECK(p.rig.server.IsMapped(p.Id(B, 1)));
    };
    SECTION("a parent that is another client's surface")
    {
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.rig.Window(B, 5, 5, 30, 30);
                  p.Create(A, 2, RolePopup);
                  Place place;
                  place.parent = 5;
                  p.PlaceAt(A, 2, place);
              });
    }
    SECTION("a parent that is not there, or number 0")
    {
        for (const uint32_t parent : {0U, 99U})
        {
            fails(W::ErrorCode::BadObject,
                  [parent](PopupRig& p)
                  {
                      p.Create(A, 2, RolePopup);
                      Place place;
                      place.parent = parent;
                      p.PlaceAt(A, 2, place);
                  });
        }
    }
    SECTION("a window that is not mapped")
    {
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.rig.CreateSurface(A, 3);
                  p.Create(A, 2, RolePopup);
                  Place place;
                  place.parent = 3;
                  p.PlaceAt(A, 2, place);
              });
    }
    SECTION("a popup for a popup, a tooltip for a tooltip, itself, and a window as a child")
    {
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.Popup(A, 2, 2, 40, 40);
                  p.Create(A, 3, RolePopup);
                  Place place;
                  place.parent = 2;
                  p.PlaceAt(A, 3, place);
              });
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.Popup(A, 2, 2, 40, 40, Place(), RoleTooltip);
                  p.Create(A, 3, RoleTooltip);
                  Place place;
                  place.parent = 2;
                  p.PlaceAt(A, 3, place);
              });
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RolePopup);
                  Place place;
                  place.parent = 2;
                  p.PlaceAt(A, 2, place);
              });
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RoleTooltip);
                  Place place;
                  place.parent = 2;
                  p.PlaceAt(A, 2, place);
              });
    }
    SECTION("a parent that was destroyed")
    {
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RolePopup);
                  p.rig.Bare(A, W::Opcode::DestroySurface, 1);
                  p.PlaceAt(A, 2, Place());
              });
    }
    SECTION("an ended popup as the parent of a popup")
    {
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.Popup(A, 2, 2, 40, 40);
                  p.Click(Desk);
                  p.Create(A, 3, RolePopup);
                  Place place;
                  place.parent = 2;
                  p.PlaceAt(A, 3, place);
              });
    }
    SECTION("a popup its own client unmapped as the parent of a tooltip")
    {
        fails(W::ErrorCode::BadObject,
              [](PopupRig& p)
              {
                  p.Popup(A, 2, 2, 40, 40);
                  p.rig.Attach(A, 2, 0);
                  p.rig.Commit(A, 2, 0);
                  p.Settle();
                  p.Create(A, 3, RoleTooltip);
                  Place place;
                  place.parent = 2;
                  p.PlaceAt(A, 3, place);
              });
    }
    SECTION("placed twice, also after it is shown")
    {
        fails(W::ErrorCode::BadMessage,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RolePopup);
                  p.PlaceAt(A, 2, Place());
                  p.PlaceAt(A, 2, Place());
              });
        fails(W::ErrorCode::BadMessage,
              [](PopupRig& p)
              {
                  p.Popup(A, 2, 2, 40, 40);
                  p.PlaceAt(A, 2, Place());
              });
    }
    SECTION("PlacePopup on a window")
    {
        fails(W::ErrorCode::BadMessage, [](PopupRig& p) { p.PlaceAt(A, 1, Place()); });
    }
    SECTION("a side that is not one")
    {
        for (const uint32_t side : {0U, 5U, 0xFFFFFFFFU})
        {
            fails(W::ErrorCode::BadMessage,
                  [side](PopupRig& p)
                  {
                      p.Create(A, 2, RolePopup);
                      Place place;
                      place.side = side;
                      p.PlaceAt(A, 2, place);
                  });
        }
    }
    SECTION("a role that is not one")
    {
        for (const uint32_t role : {0U, 4U, 0xFFFFFFFFU})
        {
            fails(W::ErrorCode::BadMessage,
                  [role](PopupRig& p) { p.Create(A, 2, role); });
        }
    }
    SECTION("a title or size limits on a popup")
    {
        fails(W::ErrorCode::BadMessage,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RolePopup);
                  W::SetTitle title = {};
                  W::CopyString(title.title, W::TitleLength, "x");
                  p.rig.Req(A, 2, title);
              });
        fails(W::ErrorCode::BadMessage,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RoleTooltip);
                  p.rig.Req(A, 2, W::SetSizeLimits{1, 1, 0, 0});
              });
    }
    SECTION("a buffer committed before PlacePopup, and a serial the popup never had")
    {
        fails(W::ErrorCode::BadMessage,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RolePopup);
                  p.rig.CreateBuffer(A, 2, 40, 40);
                  p.rig.Attach(A, 2, 2);
                  p.rig.Commit(A, 2, 0);
              });
        fails(W::ErrorCode::BadMessage,
              [](PopupRig& p)
              {
                  p.Create(A, 2, RolePopup);
                  p.PlaceAt(A, 2, Place());
                  p.rig.CreateBuffer(A, 2, 40, 40);
                  p.rig.Attach(A, 2, 2);
                  p.rig.Commit(A, 2, 1);
              });
    }
}

TEST_CASE("popup opens only while its parent has the focus, else PopupDone at once", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.rig.New(A);
    // Nobody has the focus.
    p.Popup(A, 2, 2, 100, 60);
    const SurfaceId popup = p.Id(A, 2);
    Msgs events = p.rig.New(A);
    CHECK(Done(events, 2) == 1);
    CHECK(p.rig.server.PopupEnded(popup));
    CHECK(!p.rig.server.IsMapped(popup));
    CHECK(p.rig.server.NodeOf(popup) == 0);
    CHECK(p.rig.server.CurrentBuffer(popup) == 0);
    CHECK(p.rig.scene.NodeAt(100, 120) != 0);
    CHECK(p.rig.server.SurfaceAt(100, 120) == p.Id(B, 1));
    // The buffer it had pending is given back, and nothing of it was kept.
    CHECK(Count(events, W::Opcode::Release, 2) == 1);
    CHECK(p.rig.server.PendingBuffer(popup) == 0);
    CHECK(!p.rig.server.HasPendingAttach(popup));
    CHECK(p.rig.server.HasClient(A));

    // B has the focus, which is not the parent's.
    p.seat.SetFocus(p.Id(B, 1));
    p.Settle();
    p.Popup(A, 3, 3, 100, 60);
    CHECK(Done(p.rig.New(A), 3) == 1);
    CHECK(!p.rig.server.IsMapped(p.Id(A, 3)));
    CHECK(p.rig.server.FocusedSurface() == p.Id(B, 1));
}

TEST_CASE("popup a refused first commit leaves no pending state, no frame and a reusable buffer",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.rig.Connect(C);
    p.rig.New(A);
    p.Create(A, 2, RolePopup);
    p.PlaceAt(A, 2, Place());
    p.rig.CreateBuffer(A, 2, 60, 40, W::FormatPremultipliedArgb);
    p.rig.Attach(A, 2, 2);
    p.rig.Damage(A, 2, 0, 0, 60, 40);
    p.rig.Req(A, 2, W::SetOpaque{0, 0, 30, 30});
    p.rig.Bare(A, W::Opcode::RequestFrame, 2);
    p.rig.Commit(A, 2, 0);
    Msgs events = p.rig.New(A);
    CHECK(Done(events, 2) == 1);
    CHECK(Count(events, W::Opcode::Release, 2) == 1);
    CHECK(!p.rig.server.NeedsFrame());
    p.rig.server.Presented(5);
    CHECK(Count(p.rig.New(A), W::Opcode::Frame) == 0);

    // The parent gets the focus, and the same buffer opens another popup.
    p.FocusA();
    p.Create(A, 3, RolePopup);
    p.PlaceAt(A, 3, Place());
    p.rig.Attach(A, 3, 2);
    p.rig.Commit(A, 3, 0);
    p.Settle();
    CHECK(p.rig.server.IsMapped(p.Id(A, 3)));
    CHECK(p.rig.server.CurrentBuffer(p.Id(A, 3)) == 2);
    CHECK(Done(p.rig.New(A), 3) == 0);
    CHECK(p.rig.server.HasClient(A));
}

TEST_CASE("popup a message on an ended popup is ignored, but its number is still the client's",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    p.Click(Desk);
    REQUIRE(p.Ended(A, 2));
    p.rig.New(A);
    // What the client sent before it read PopupDone crosses it on the wire: all of it is dropped,
    // even what would be an error on a live popup.
    p.rig.CreateBuffer(A, 3, 30, 30);
    p.rig.Attach(A, 2, 99);
    p.rig.Attach(A, 2, 3);
    p.rig.Damage(A, 2, -5, -5, 10, 10);
    p.rig.Req(A, 2, W::SetOpaque{0, 0, 5, 5});
    p.rig.Bare(A, W::Opcode::RequestFrame, 2);
    p.rig.Commit(A, 2, 77);
    p.rig.Req(A, 2, W::SetPointer{0});
    W::SetTitle title = {};
    W::CopyString(title.title, W::TitleLength, "late");
    p.rig.Req(A, 2, title);
    p.rig.Req(A, 2, W::SetSizeLimits{1, 1, 0, 0});
    p.PlaceAt(A, 2, Place());
    p.PlaceAt(A, 2, Place());
    CHECK(p.rig.server.HasClient(A));
    CHECK(p.Ended(A, 2));
    CHECK(!p.rig.server.IsMapped(p.Id(A, 2)));
    CHECK(p.rig.server.PendingBuffer(p.Id(A, 2)) == 0);
    CHECK(p.rig.server.CurrentBuffer(p.Id(A, 2)) == 0);
    CHECK(!p.rig.server.NeedsFrame());
    const Msgs events = p.rig.New(A);
    CHECK(events.empty());
    // The surface counts against the client's eight until it is destroyed, once.
    CHECK(p.rig.server.SurfaceCount(A) == 2);
    p.rig.Bare(A, W::Opcode::DestroySurface, 2);
    CHECK(p.rig.server.SurfaceCount(A) == 1);
    CHECK(p.rig.New(A).empty());
    // After that the number is nobody's.
    p.rig.Attach(A, 2, 3);
    ExpectDisconnected(p.rig, A, W::ErrorCode::BadObject);
}

TEST_CASE("popup a client has one popup and one tooltip: the next gets its predecessor PopupDone",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.rig.New(A);
    p.Popup(A, 2, 2, 100, 60);
    p.Popup(A, 4, 4, 40, 20, Place(), RoleTooltip);
    CHECK(p.Mapped(A, 2));
    CHECK(p.Mapped(A, 4));
    CHECK(p.rig.New(A).size() >= 0);
    // A second popup ends the first when it opens, not when it is created or placed.
    p.Create(A, 3, RolePopup);
    p.PlaceAt(A, 3, Place());
    CHECK(Done(p.rig.New(A), 2) == 0);
    p.Show(A, 3, 3, 90, 50);
    Msgs events = p.rig.New(A);
    CHECK(Done(events, 2) == 1);
    CHECK(Done(events, 3) == 0);
    CHECK(Done(events, 4) == 0);
    CHECK(p.Ended(A, 2));
    CHECK(p.Mapped(A, 3));
    CHECK(Count(events, W::Opcode::Release, 2) == 1);
    // A tooltip does the same to the tooltip, and not to the popup.
    p.Popup(A, 5, 5, 30, 20, Place(), RoleTooltip);
    events = p.rig.New(A);
    CHECK(Done(events, 4) == 1);
    CHECK(Done(events, 3) == 0);
    CHECK(p.Mapped(A, 3));
    CHECK(p.Mapped(A, 5));
    // Another client has its own.
    p.rig.Connect(C);
    p.rig.Window(C, 1, 1, 100, 100);
    p.Settle();
    CHECK(p.Mapped(A, 3));
}

TEST_CASE("popup a tooltip may have the open popup as its parent and ends with it", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    Place place;
    place.parent = 2;
    p.Popup(A, 3, 3, 40, 20, place, RoleTooltip);
    CHECK(p.Mapped(A, 3));
    CHECK(p.rig.server.ParentOf(p.Id(A, 3)) == p.Id(A, 2));
    p.rig.New(A);
    p.rig.Attach(A, 2, 0);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    const Msgs events = p.rig.New(A);
    // The popup was unmapped by its client, not ended; the tooltip under it is.
    CHECK(Done(events, 2) == 0);
    CHECK(Done(events, 3) == 1);
    CHECK(!p.Mapped(A, 3));
    CHECK(p.rig.server.HasClient(A));
}

TEST_CASE("popup a tooltip for a popup that ended while its request was in flight is ended at once, "
          "not an error",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    p.Click(Desk); // the press dismisses it; the client has not read PopupDone yet
    REQUIRE(p.Ended(A, 2));
    p.rig.New(A);
    // What the client sent before it read PopupDone: a tooltip on the popup, placed and drawn
    p.Create(A, 3, RoleTooltip);
    Place place;
    place.parent = 2;
    place.side = W::SideAbove;
    p.PlaceAt(A, 3, place);
    p.rig.CreateBuffer(A, 3, 40, 20, W::FormatPremultipliedArgb);
    p.rig.Attach(A, 3, 3);
    p.rig.Commit(A, 3, 0);
    p.Settle();
    CHECK(p.rig.server.HasClient(A));
    CHECK(p.Ended(A, 3));
    CHECK(!p.Mapped(A, 3));
    CHECK(p.rig.server.ParentOf(p.Id(A, 3)) == p.Id(A, 2));
    Msgs events = p.rig.New(A);
    CHECK(Done(events, 3) == 1);
    CHECK(Done(events, 2) == 0);
    // Later requests for it are ignored, as for any ended popup, and it is destroyed as usual
    p.rig.Attach(A, 3, 3);
    p.rig.Commit(A, 3, 0);
    p.rig.Bare(A, W::Opcode::RequestFrame, 3);
    p.Settle();
    CHECK(p.rig.server.HasClient(A));
    CHECK(!p.Mapped(A, 3));
    CHECK(Done(p.rig.New(A), 3) == 0);
    p.rig.Bare(A, W::Opcode::DestroySurface, 3);
    p.rig.Bare(A, W::Opcode::DestroySurface, 2);
    CHECK(p.rig.server.HasClient(A));
    CHECK(p.rig.server.IsMapped(p.Id(A, 1)));
}

TEST_CASE("popup a press that dismisses goes nowhere, and neither does its release", "[server][popup]")
{
    SECTION("on the desktop")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        p.rig.New(A);
        p.rig.New(B);
        p.Move(Desk);
        p.Down();
        CHECK(Done(p.rig.New(A), 2) == 1);
        CHECK(p.seat.Focus() == p.Id(A, 1));
        p.Up();
        CHECK(Count(p.rig.New(A), W::Opcode::PointerButton) == 0);
        CHECK(Count(p.rig.New(B), W::Opcode::PointerButton) == 0);
        CHECK(p.seat.ButtonsDown() == 0);
        CHECK(!p.Mapped(A, 2));
    }
    SECTION("on another client's window, which is not raised, focused or told")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        p.rig.Connect(C);
        p.rig.Window(C, 1, 1, 100, 100);
        p.Settle();
        p.seat.SetFocus(p.Id(A, 1));
        p.Settle();
        p.rig.New(A);
        p.rig.New(B);
        p.rig.New(C);
        int32_t at[2] = {0, 0};
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(C, 1), &x, &y));
        at[0] = x + 90;
        at[1] = y + 90;
        // A's popup, at (74, 111) and 100x60, does not reach it.
        REQUIRE(p.rig.server.SurfaceAt(at[0], at[1]) == p.Id(C, 1));
        const SurfaceId top = p.rig.policy.Top();
        p.Move(at);
        p.Down();
        CHECK(Done(p.rig.New(A), 2) == 1);
        CHECK(p.rig.policy.Top() == top);
        CHECK(p.seat.Focus() == p.Id(A, 1));
        p.Up();
        const Msgs c = p.rig.New(C);
        CHECK(Count(c, W::Opcode::PointerButton) == 0);
        CHECK(Count(c, W::Opcode::KeyEnter) == 0);
        // The next press is an ordinary one.
        p.Down();
        p.Up();
        CHECK(Count(p.rig.New(C), W::Opcode::PointerButton) == 2);
        CHECK(p.seat.Focus() == p.Id(C, 1));
    }
    SECTION("a second button and the wheel during the swallowed press")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        p.Move(BOnly);
        p.rig.New(A);
        p.rig.New(B);
        p.Down();
        p.seat.MouseRecord(EV_KEY, BTN_RIGHT, 1, ++p.time);
        p.seat.MouseRecord(EV_REL, REL_WHEEL, 1, p.time);
        p.seat.MouseRecord(EV_SYN, SYN_REPORT, 0, p.time);
        SeatMove(p.seat, BOnly[0] + 5, BOnly[1] + 2, ++p.time);
        p.seat.MouseRecord(EV_KEY, BTN_RIGHT, 0, ++p.time);
        p.seat.MouseRecord(EV_SYN, SYN_REPORT, 0, p.time);
        p.Up();
        p.Settle();
        const Msgs b = p.rig.New(B);
        CHECK(Count(b, W::Opcode::PointerButton) == 0);
        CHECK(Count(b, W::Opcode::PointerScroll) == 0);
        CHECK(Count(b, W::Opcode::PointerMotion) == 0);
        CHECK(p.seat.Focus() == p.Id(A, 1));
    }
    SECTION("the same press does not dismiss twice")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        p.Click(Desk);
        p.Click(Desk);
        CHECK(Done(p.rig.New(A), 2) == 1);
    }
}

TEST_CASE("popup a press on the parent or the popup is delivered and keeps it open", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    p.rig.New(A);
    SECTION("on the parent, so a menu can track")
    {
        p.Move(AOnly);
        p.Down();
        p.Up();
        const Msgs events = p.rig.New(A);
        CHECK(Count(events, W::Opcode::PointerButton, 1) == 2);
        CHECK(Done(events, 2) == 0);
        CHECK(p.Mapped(A, 2));
        CHECK(p.seat.Focus() == p.Id(A, 1));
    }
    SECTION("on the popup, which never takes the focus")
    {
        p.Move(AOnly);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        const int32_t inside[2] = {x + 20, y + 20};
        p.Move(inside);
        p.rig.New(A);
        const SurfaceId top = p.rig.policy.Top();
        p.Down();
        p.Up();
        const Msgs events = p.rig.New(A);
        CHECK(Count(events, W::Opcode::PointerButton, 2) == 2);
        CHECK(Count(events, W::Opcode::PointerButton, 1) == 0);
        CHECK(Count(events, W::Opcode::KeyLeave) == 0);
        CHECK(Count(events, W::Opcode::KeyEnter) == 0);
        CHECK(Done(events, 2) == 0);
        CHECK(p.Mapped(A, 2));
        CHECK(p.seat.Focus() == p.Id(A, 1));
        CHECK(p.rig.policy.Top() == top);
        // The popup got the pointer's enter and the parent its leave.
        p.Move(AOnly);
        const Msgs after = p.rig.New(A);
        CHECK(Count(after, W::Opcode::PointerLeave, 2) == 1);
        CHECK(Count(after, W::Opcode::PointerEnter, 1) == 1);
    }
    SECTION("on another window of the same client, which takes the focus and so ends the popup")
    {
        p.rig.Window(A, 3, 3, 60, 60);
        p.Settle();
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 3), &x, &y));
        const int32_t inside[2] = {x + 55, y + 55};
        // The popup is on A's window 1 at (74, 111) and 100x60; window 3 is at (128, 128), 60x60.
        REQUIRE(p.rig.server.SurfaceAt(inside[0], inside[1]) == p.Id(A, 3));
        p.rig.New(A);
        p.Move(inside);
        p.Down();
        p.Up();
        const Msgs events = p.rig.New(A);
        CHECK(Count(events, W::Opcode::PointerButton, 3) == 2);
        CHECK(Done(events, 2) == 1);
        CHECK(Count(events, W::Opcode::KeyLeave, 1) == 1);
        CHECK(p.seat.Focus() == p.Id(A, 3));
    }
}

TEST_CASE("popup keys go to the parent, and the popup never takes the keyboard", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    p.rig.New(A);
    p.seat.KeyEvent(30, KeyKind::Press, 0, ++p.time);
    p.seat.KeyEvent(30, KeyKind::Release, 0, ++p.time);
    const Msgs events = p.rig.New(A);
    CHECK(Count(events, W::Opcode::Key, 1) == 2);
    CHECK(Count(events, W::Opcode::Key, 2) == 0);
    CHECK(p.Mapped(A, 2));
    // What a host sends a popup by mistake goes nowhere.
    SeatHost* host = &p.rig.policy;
    host->KeyEnter(p.Id(A, 2), 0);
    host->Key(p.Id(A, 2), 30, KeyKind::Press, 0, 5);
    host->KeyLeave(p.Id(A, 2));
    CHECK(p.rig.New(A).empty());
    CHECK(p.rig.server.FocusedSurface() == p.Id(A, 1));
}

namespace
{

// A popup of A is open and the seat has seen the whole of it; what ends it ends it once.
struct Open : PopupRig
{
    Msgs all;

    Open()
    {
        Windows();
        FocusA();
        Popup(A, 2, 2, 100, 60);
        Place tip;
        tip.parent = 2;
        Popup(A, 3, 3, 40, 20, tip, RoleTooltip);
        rig.New(A);
    }

    // The messages since the last call; what the popup and its tooltip were told.
    void Gather()
    {
        const Msgs events = rig.New(A);
        all.insert(all.end(), events.begin(), events.end());
    }

    void ExpectEndedOnce()
    {
        Gather();
        CHECK(Done(all, 2) == 1);
        CHECK(Done(all, 3) == 1);
        CHECK(Ended(A, 2));
        CHECK(Ended(A, 3));
        CHECK(!Mapped(A, 2));
        CHECK(!Mapped(A, 3));
        CHECK(rig.server.NodeOf(Id(A, 2)) == 0);
        CHECK(rig.server.NodeOf(Id(A, 3)) == 0);
        CHECK(rig.server.SurfaceAt(100, 120) != Id(A, 2));
        CHECK(rig.server.HasClient(A));
        CHECK(CleanPicture(rig));
        // Whatever happens next is not told again.
        rig.server.EndPopups(0);
        rig.server.EndPopups(Id(A, 1));
        Click(Desk);
        Gather();
        CHECK(Done(all, 2) == 1);
        CHECK(Done(all, 3) == 1);
    }
};

} // namespace

TEST_CASE("popup ends with PopupDone, once, when the parent is unmapped", "[server][popup]")
{
    Open p;
    p.rig.Attach(A, 1, 0);
    p.rig.Commit(A, 1);
    p.Settle();
    p.ExpectEndedOnce();
}

TEST_CASE("popup ends with PopupDone, once, when the parent is destroyed", "[server][popup]")
{
    Open p;
    p.rig.Bare(A, W::Opcode::DestroySurface, 1);
    p.Settle();
    p.ExpectEndedOnce();
    // The surface is still the client's to destroy, and it has no parent now.
    CHECK(p.rig.server.SurfaceCount(A) == 2);
}

TEST_CASE("popup ends with PopupDone, once, when the parent is moved", "[server][popup]")
{
    SECTION("by the host")
    {
        Open p;
        p.rig.policy.Move(p.Id(A, 1), 0, 0);
        p.rig.server.EndPopups(0);
        Open q;
        q.rig.policy.Move(q.Id(A, 1), 7, 0);
        q.Settle();
        q.ExpectEndedOnce();
    }
    SECTION("by Super and the left button, where the popup does not move")
    {
        Open p;
        p.Move(AOnly);
        p.seat.KeyEvent(125, KeyKind::Press, ModSuper, ++p.time);
        p.Down();
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        const int32_t to[2] = {AOnly[0] + 10, AOnly[1] + 10};
        p.Move(to);
        p.Up();
        int32_t nx = 0;
        int32_t ny = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &nx, &ny));
        CHECK(nx == x);
        CHECK(ny == y);
        p.ExpectEndedOnce();
        // The client saw none of the press.
        CHECK(Count(p.all, W::Opcode::PointerButton) == 0);
    }
}

TEST_CASE("popup a move that moves nothing keeps it", "[server][popup]")
{
    Open p;
    p.rig.policy.Move(p.Id(A, 1), 0, 0);
    p.Settle();
    p.Gather();
    CHECK(Done(p.all, 2) == 0);
    CHECK(p.Mapped(A, 2));
}

TEST_CASE("popup ends with PopupDone, once, when the parent is resized, not when it is redrawn",
          "[server][popup]")
{
    Open p;
    p.rig.CreateBuffer(A, 7, 300, 200);
    p.rig.Attach(A, 1, 7);
    p.rig.Commit(A, 1);
    p.Settle();
    p.Gather();
    // Another buffer of the same size is a redraw.
    CHECK(Done(p.all, 2) == 0);
    CHECK(p.Mapped(A, 2));
    p.rig.CreateBuffer(A, 8, 301, 200);
    p.rig.Attach(A, 1, 8);
    p.rig.Commit(A, 1);
    p.Settle();
    p.ExpectEndedOnce();
}

TEST_CASE("popup ends with PopupDone, once, when the parent loses the focus", "[server][popup]")
{
    SECTION("to another window")
    {
        Open p;
        p.seat.SetFocus(p.Id(B, 1));
        p.Settle();
        p.ExpectEndedOnce();
    }
    SECTION("to nothing")
    {
        Open p;
        p.seat.SetFocus(0);
        p.Settle();
        p.ExpectEndedOnce();
    }
    SECTION("because the host says so")
    {
        Open p;
        p.rig.policy.KeyLeave(p.Id(A, 1));
        p.ExpectEndedOnce();
    }
    SECTION("the tooltip alone ends when its popup's parent is not the one that left")
    {
        Open p;
        p.rig.policy.KeyLeave(p.Id(B, 1));
        p.Gather();
        CHECK(Done(p.all, 2) == 0);
        CHECK(p.Mapped(A, 2));
    }
}

TEST_CASE("popup ends with PopupDone, once, when the output changes size, and not when it does not",
          "[server][popup]")
{
    Open p;
    p.rig.server.SetOutput(OutputWidth, OutputHeight);
    p.Gather();
    CHECK(Done(p.all, 2) == 0);
    p.rig.server.SetOutput(OutputWidth + 1, OutputHeight);
    p.Settle();
    p.ExpectEndedOnce();
}

TEST_CASE("popup ends with PopupDone, once, when the screen goes (Hidden)", "[server][popup]")
{
    Open p;
    p.rig.server.EndPopups(0);
    p.Settle();
    p.ExpectEndedOnce();
}

TEST_CASE("popup ending for one window leaves another window's popup alone", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.rig.Connect(C);
    p.rig.Window(C, 1, 1, 100, 100);
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    // C's popup would need C's focus: it ends at once and is not A's concern.
    Place place;
    p.Popup(C, 2, 2, 60, 40, place);
    p.rig.New(A);
    p.rig.New(C);
    p.rig.server.EndPopups(p.Id(C, 1));
    CHECK(Done(p.rig.New(A), 2) == 0);
    CHECK(p.Mapped(A, 2));
    p.rig.server.EndPopups(p.Id(A, 1));
    CHECK(Done(p.rig.New(A), 2) == 1);
}

TEST_CASE("popup a client that dies takes its popup with it and sends nothing", "[server][popup]")
{
    Open p;
    p.rig.Connect(C);
    p.rig.fake.sent[A].clear();
    p.rig.server.ClientGone(A);
    p.Settle();
    CHECK(p.rig.fake.sent[A].empty());
    CHECK(p.rig.server.SurfaceCount(A) == 0);
    CHECK(p.rig.scene.NodeAt(100, 120) != 0);
    CHECK(p.rig.server.SurfaceAt(100, 120) == p.Id(B, 1));
    CHECK(p.rig.fake.LiveMappings() == 1);
    CHECK(CleanPicture(p.rig));
    CHECK(p.rig.server.IsMapped(p.Id(B, 1)));
}

TEST_CASE("popup a protocol error ends the client, and the popup is gone with no PopupDone after "
          "the Error",
          "[server][popup]")
{
    Open p;
    p.rig.Send(A, Raw(999, 8, 0));
    ExpectDisconnected(p.rig, A, W::ErrorCode::BadMessage);
    CHECK(p.rig.scene.NodeAt(100, 120) != 0);
    CHECK(p.rig.server.SurfaceAt(100, 120) == p.Id(B, 1));
}

TEST_CASE("popup the server's shutdown ends popups, not asks them to close", "[server][popup]")
{
    Open p;
    p.rig.server.Shutdown();
    const Msgs events = p.rig.Decode(A);
    CHECK(Count(events, W::Opcode::Close, 1) == 1);
    CHECK(Count(events, W::Opcode::Close, 2) == 0);
    CHECK(Count(events, W::Opcode::Close, 3) == 0);
    CHECK(Done(events, 2) == 1);
    CHECK(Done(events, 3) == 1);
    ExpectNothingLeft(p.rig);
}

TEST_CASE("popup Attach 0 unmaps without ending it, and it opens again at the same place",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
    p.rig.New(A);
    p.rig.Attach(A, 2, 0);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    Msgs events = p.rig.New(A);
    CHECK(Done(events, 2) == 0);
    CHECK(Count(events, W::Opcode::Release, 2) == 1);
    CHECK(!p.Mapped(A, 2));
    CHECK(!p.Ended(A, 2));
    CHECK(p.rig.server.NodeOf(p.Id(A, 2)) == 0);
    CHECK(p.rig.server.SurfaceAt(x + 5, y + 5) != p.Id(A, 2));
    p.rig.Attach(A, 2, 2);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    CHECK(p.Mapped(A, 2));
    int32_t nx = 0;
    int32_t ny = 0;
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &nx, &ny));
    CHECK(nx == x);
    CHECK(ny == y);
    // Without the focus it would end instead.
    p.rig.Attach(A, 2, 0);
    p.rig.Commit(A, 2, 0);
    p.seat.SetFocus(0);
    p.Settle();
    p.rig.Attach(A, 2, 2);
    p.rig.Commit(A, 2, 0);
    CHECK(Done(p.rig.New(A), 2) == 1);
}

TEST_CASE("popup Frame, Release, opaque and damage work as for a window, and a new size is placed again",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.rig.New(A);
    p.rig.CreateBuffer(A, 2, 100, 60, W::FormatPremultipliedArgb);
    p.Create(A, 2, RolePopup);
    p.PlaceAt(A, 2, Place());
    p.rig.Attach(A, 2, 2);
    p.rig.Req(A, 2, W::SetOpaque{0, 0, 50, 50});
    p.rig.Bare(A, W::Opcode::RequestFrame, 2);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    CHECK(p.rig.server.FramePending(p.Id(A, 2)));
    CHECK(p.rig.server.NeedsFrame());
    p.rig.server.Presented(77);
    Msgs events = p.rig.New(A);
    REQUIRE(Count(events, W::Opcode::Frame, 2) == 1);
    CHECK(Count(events, W::Opcode::Frame, 1) == 0);
    CHECK(!p.rig.server.FramePending(p.Id(A, 2)));
    // A buffer that replaces it releases it; the same one drawn again does not.
    p.rig.Attach(A, 2, 2);
    p.rig.Damage(A, 2, 0, 0, 10, 10);
    p.rig.Commit(A, 2, 0);
    CHECK(Count(p.rig.New(A), W::Opcode::Release) == 0);
    p.rig.CreateBuffer(A, 3, 160, 90, W::FormatPremultipliedArgb);
    p.rig.Attach(A, 2, 3);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    events = p.rig.New(A);
    CHECK(Count(events, W::Opcode::Release, 2) == 1);
    CHECK(Done(events, 2) == 0);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
    CHECK(x == 74);
    CHECK(y == 84 + 24 + 3);
    CHECK(p.rig.server.SurfaceAt(x + 159, y + 89) == p.Id(A, 2));
    CHECK(p.rig.server.SurfaceAt(x + 160, y) != p.Id(A, 2));
    CHECK(CleanPicture(p.rig));
    // It is placed again against the clamp when the new size no longer fits: 6 px inside.
    p.rig.CreateBuffer(A, 4, 500, 400, W::FormatPremultipliedArgb);
    p.rig.Attach(A, 2, 4);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
    CHECK(x == 74);
    CHECK(y == 480 - 400 - 6);
}

TEST_CASE("popup a tooltip is never hit, never hovered and gone at any press or key", "[server][popup]")
{
    SECTION("never in the hit test")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60, Place(), RoleTooltip);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        CHECK(p.Mapped(A, 2));
        CHECK(p.rig.server.SurfaceAt(x + 10, y + 10) != p.Id(A, 2));
        CHECK(p.rig.scene.NodeAt(x + 10, y + 10) != p.rig.server.NodeOf(p.Id(A, 2)));
        CHECK(!p.rig.scene.Covered(p.rig.server.NodeOf(p.Id(A, 2))));
        // The pointer moves through it and gets the window below.
        p.rig.New(A);
        p.rig.New(B);
        const int32_t inside[2] = {x + 10, y + 10};
        p.Move(inside);
        CHECK(p.seat.Over() == p.rig.server.SurfaceAt(inside[0], inside[1]));
        CHECK(p.seat.Over() != p.Id(A, 2));
        CHECK(Count(p.rig.New(A), W::Opcode::PointerEnter, 2) == 0);
        // A host that sends it pointer events by mistake is not obeyed.
        SeatHost* host = &p.rig.policy;
        host->PointerEnter(p.Id(A, 2), 1, 1);
        host->PointerMotion(p.Id(A, 2), 2, 2, 5);
        host->PointerButton(p.Id(A, 2), BTN_LEFT, true, 5, 0);
        host->PointerScroll(p.Id(A, 2), 1, 1, 5);
        host->PointerLeave(p.Id(A, 2));
        // Motion is held until the next flush, which New does: nothing of it is there either.
        CHECK(p.rig.New(A).empty());
    }
    SECTION("a press anywhere ends it and is delivered as it would be")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60, Place(), RoleTooltip);
        p.rig.New(A);
        p.Move(AOnly);
        p.Down();
        p.Up();
        const Msgs events = p.rig.New(A);
        CHECK(Done(events, 2) == 1);
        CHECK(Count(events, W::Opcode::PointerButton, 1) == 2);
        CHECK(!p.Mapped(A, 2));
    }
    SECTION("a press on another client's window is not swallowed for a tooltip")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60, Place(), RoleTooltip);
        p.rig.New(A);
        p.rig.New(B);
        p.Move(BOnly);
        p.Down();
        p.Up();
        CHECK(Done(p.rig.New(A), 2) == 1);
        CHECK(Count(p.rig.New(B), W::Opcode::PointerButton) == 2);
    }
    SECTION("a key ends it, a release too")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60, Place(), RoleTooltip);
        p.rig.New(A);
        p.seat.KeyEvent(42, KeyKind::Release, 0, ++p.time);
        CHECK(Done(p.rig.New(A), 2) == 0);
        p.seat.KeyEvent(30, KeyKind::Press, 0, ++p.time);
        CHECK(Done(p.rig.New(A), 2) == 1);
        CHECK(p.rig.server.HasClient(A));
    }
}

TEST_CASE("popup the pointer, press and hover follow a popup that ends under them", "[server][popup]")
{
    SECTION("while hovered, the pointer enters what is below")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        const int32_t inside[2] = {x + 20, y + 20};
        p.Move(inside);
        REQUIRE(p.seat.Over() == p.Id(A, 2));
        p.rig.New(A);
        p.rig.New(B);
        const SurfaceId below = [&]
        {
            p.rig.Attach(A, 2, 0);
            p.rig.Commit(A, 2, 0);
            p.Settle();
            return p.seat.Over();
        }();
        CHECK(below == p.rig.server.SurfaceAt(inside[0], inside[1]));
        CHECK(below != 0);
        // The popup was told nothing more.
        const Msgs events = p.rig.New(A);
        const Msgs b = p.rig.New(B);
        CHECK(Count(events, W::Opcode::PointerLeave, 2) == 0);
        CHECK(Count(events, W::Opcode::PointerEnter) + Count(b, W::Opcode::PointerEnter) == 1);
    }
    SECTION("mid-press, by the loss of the parent's focus: no release, the pointer below")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        const int32_t inside[2] = {x + 20, y + 20};
        p.Move(inside);
        p.Down();
        p.rig.New(A);
        p.rig.New(B);
        p.seat.SetFocus(p.Id(B, 1));
        p.Settle();
        Msgs events = p.rig.New(A);
        CHECK(Done(events, 2) == 1);
        p.Up();
        events = p.rig.New(A);
        const Msgs b = p.rig.New(B);
        CHECK(Count(events, W::Opcode::PointerButton) == 0);
        CHECK(Count(b, W::Opcode::PointerButton) == 0);
        CHECK(p.seat.ButtonsDown() == 0);
        CHECK(p.seat.Over() == p.rig.server.SurfaceAt(inside[0], inside[1]));
    }
    SECTION("mid-press, when its client dies in the same pass")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        const int32_t inside[2] = {x + 20, y + 20};
        p.Move(inside);
        p.Down();
        p.rig.New(B);
        p.rig.server.ClientGone(A);
        // Before the loop tells the seat, a release arrives.
        p.seat.MouseRecord(EV_KEY, BTN_LEFT, 0, ++p.time);
        p.seat.MouseRecord(EV_SYN, SYN_REPORT, 0, p.time);
        p.Settle();
        CHECK(p.seat.Focus() == p.Id(B, 1));
        CHECK(p.seat.ButtonsDown() == 0);
        CHECK(Count(p.rig.New(B), W::Opcode::PointerButton) == 0);
        CHECK(p.rig.fake.LiveMappings() == 1);
        CHECK(CleanPicture(p.rig));
    }
    SECTION("mid-press, when its parent is unmapped")
    {
        PopupRig p;
        p.Windows();
        p.FocusA();
        p.Popup(A, 2, 2, 100, 60);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        const int32_t inside[2] = {x + 20, y + 20};
        p.Move(inside);
        p.Down();
        p.rig.New(A);
        p.rig.Attach(A, 1, 0);
        p.rig.Commit(A, 1, 1);
        p.Settle();
        p.Up();
        const Msgs events = p.rig.New(A);
        CHECK(Done(events, 2) == 1);
        CHECK(Count(events, W::Opcode::PointerButton) == 0);
        CHECK(Count(events, W::Opcode::PointerLeave, 2) == 0);
        CHECK(p.seat.ButtonsDown() == 0);
        CHECK(p.seat.Over() != p.Id(A, 2));
    }
}

TEST_CASE("popup an unmapped window gets no pointer or key events from a stale seat action",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.seat.SetFocus(p.Id(A, 1));
    p.Settle();
    p.Move(AOnly);
    p.rig.New(A);
    // Another request leaves a Refresh queued; A's window then goes. The seat must not tell A's
    // window that the pointer left it after A unmapped it.
    p.rig.Window(B, 2, 2, 20, 20);
    p.rig.Attach(A, 1, 0);
    p.rig.Commit(A, 1, 1);
    p.Settle();
    const Msgs events = p.rig.New(A);
    CHECK(Count(events, W::Opcode::PointerLeave) == 0);
    CHECK(Count(events, W::Opcode::KeyLeave) == 0);
}

TEST_CASE("popup the surface limits count popups and tooltips", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    for (uint32_t number = 2; number <= 8; ++number)
    {
        p.Create(A, number, number % 2 == 0 ? RolePopup : RoleTooltip);
    }
    CHECK(p.rig.server.SurfaceCount(A) == 8);
    p.Create(A, 9, RolePopup);
    ExpectDisconnected(p.rig, A, W::ErrorCode::LimitExceeded);
}

TEST_CASE("popup a hostile anchor, margin or size is placed inside the output and nothing breaks",
          "[server][popup]")
{
    const int32_t extremes[] = {INT32_MIN, INT32_MIN + 1, -1, 0, 1, INT32_MAX - 1, INT32_MAX};
    uint32_t side = 0;
    for (const int32_t anchor : extremes)
    {
        for (const int32_t size : extremes)
        {
            for (const int32_t margin : {INT32_MIN, 0, INT32_MAX})
            {
                PopupRig p;
                p.Windows();
                p.FocusA();
                Place place;
                place.x = anchor;
                place.y = anchor;
                place.width = size;
                place.height = size;
                place.side = 1 + side++ % 4;
                for (int32_t& edge : place.margin)
                {
                    edge = margin;
                }
                p.Popup(A, 2, 2, 100, 60, place);
                REQUIRE(p.rig.server.HasClient(A));
                REQUIRE(p.Mapped(A, 2));
                int32_t x = 0;
                int32_t y = 0;
                REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
                REQUIRE(x >= -G::Region::Limit);
                REQUIRE(y >= -G::Region::Limit);
                REQUIRE(x <= G::Region::Limit);
                REQUIRE(y <= G::Region::Limit);
                // Margins are the shadow's, 0 to 4096; the box is then inside the output by the
                // clamp whatever the anchor was.
                const int64_t m = margin == INT32_MAX ? 4096 : 0;
                const int64_t box_x = int64_t{x} + m;
                const int64_t box_y = int64_t{y} + m;
                REQUIRE(box_x >= 4);
                REQUIRE(box_y >= 4);
                REQUIRE(box_x <= OutputWidth);
                REQUIRE(box_y <= OutputHeight);
                REQUIRE(CleanPicture(p.rig));
            }
        }
    }
}

TEST_CASE("popup larger than the output keeps its top-left inside", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 1000, 900);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
    CHECK(x == 6);
    CHECK(y == 6);
    CHECK(p.rig.server.SurfaceAt(10, 10) == p.Id(A, 2));
}

// ----------------------------------------------------------------------------------------------
// T16: random popups from four clients, one of which also sends garbage (I12, I13)

namespace
{

class PopupSimulation
{
public:
    explicit PopupSimulation(uint32_t seed) : m_random(seed), m_seat(&rig.policy, false)
    {
        m_seat.SetOutput(OutputWidth, OutputHeight);
        rig.WatchUnmaps(16);
        for (size_t slot = 0; slot < m_clients.size(); ++slot)
        {
            Start(slot);
        }
    }

    ~PopupSimulation()
    {
        rig.fake.after_unmap = nullptr;
    }

    Rig rig;

    void Run(int steps)
    {
        for (m_step = 0; m_step < steps; ++m_step)
        {
            Step();
            Invariants();
            if (m_step % 5000 == 0)
            {
                REQUIRE(CleanPicture(rig));
                rig.fake.Trim();
            }
        }
        for (const Client& client : m_clients)
        {
            rig.server.ClientGone(client.id);
        }
        Settle();
        ExpectNothingLeft(rig);
    }

    size_t Opened() const
    {
        return m_opened;
    }
    size_t InFlight() const
    {
        return m_in_flight;
    }

    size_t Ended() const
    {
        return m_ended;
    }
    size_t Dismissals() const
    {
        return m_dismissals;
    }
    size_t Garbage() const
    {
        return m_garbage;
    }
    size_t LiveReleases() const
    {
        return m_live_releases;
    }
    // Times the current buffer was attached again and left pending.
    size_t PendingAgain() const
    {
        return m_pending_again;
    }

private:
    static constexpr uint32_t FirstPopup = 10;
    static constexpr uint32_t PopupCount = 6;

    struct Model
    {
        bool exists = false;
        uint32_t role = W::RoleWindow;
        bool placed = false;
        bool done = false;
        bool shown = false; // the client's idea: it committed a buffer and has not unmapped
        bool pointer_in = false;
    };

    struct Client
    {
        ClientId id = 0;
        std::map<uint32_t, Model> surfaces;
        uint32_t next_buffer = 1;
        std::set<uint32_t> keys_in;
        // A popup's own buffer, kept and attached again and again: it is released once for each
        // time it was attached while it was not (I8), which `in_use` follows.
        struct Live
        {
            uint32_t number = 0;
            uint32_t width = 0;
            uint32_t height = 0;
            bool in_use = false;
        };
        std::map<uint32_t, Live> live; // by the popup's number
    };

    static constexpr uint32_t LiveBase = 1000000;

    uint32_t Roll(uint32_t limit)
    {
        return m_random() % limit;
    }

    void Settle()
    {
        rig.policy.Settle(&m_seat);
    }

    void Start(size_t slot)
    {
        Client& client = m_clients[slot];
        client = Client();
        client.id = m_next_id++;
        rig.Connect(client.id);
        rig.fake.sent[client.id].clear();
    }

    Client* Owner(SurfaceId surface, uint32_t* number)
    {
        for (Client& client : m_clients)
        {
            for (const auto& entry : client.surfaces)
            {
                if (entry.second.exists && rig.server.FindSurface(client.id, entry.first) == surface)
                {
                    *number = entry.first;
                    return &client;
                }
            }
        }
        return nullptr;
    }

    // What a client is told: popups are told they ended once and are told nothing after; a popup
    // never hears of the keyboard and a tooltip never of the pointer.
    void Collect(Client& client)
    {
        rig.server.Flush();
        const Msgs events = rig.Decode(client.id);
        rig.fake.sent[client.id].clear();
        for (const W::Message& message : events)
        {
            REQUIRE(message.opcode != W::Opcode::Error);
            if (message.object == 0)
            {
                continue;
            }
            if (message.opcode == W::Opcode::Release)
            {
                // A buffer is released at most once for each attach (I8); only the kept ones
                // are counted, the others were destroyed and are never released.
                for (auto& entry : client.live)
                {
                    if (entry.second.number == message.object)
                    {
                        REQUIRE(entry.second.in_use);
                        entry.second.in_use = false;
                        ++m_live_releases;
                    }
                }
                continue;
            }
            const auto found = client.surfaces.find(message.object);
            if (found == client.surfaces.end() || !found->second.exists)
            {
                if (message.opcode == W::Opcode::Release || message.opcode == W::Opcode::Frame)
                {
                    continue;
                }
                FAIL("an event for a surface the client does not have at step " << m_step);
            }
            Model& model = found->second;
            const bool popup = model.role != W::RoleWindow;
            if (model.done && message.opcode != W::Opcode::Release)
            {
                FAIL("an event " << static_cast<int>(message.opcode) << " for popup "
                                 << message.object << " after PopupDone at step " << m_step);
            }
            switch (message.opcode)
            {
            case W::Opcode::PopupDone:
            {
                    REQUIRE(popup);
                    REQUIRE(model.placed);
                    model.done = true;
                    model.shown = false;
                    model.pointer_in = false;
                    ++m_ended;
                    // Whatever the popup held was released before, once.
                    const auto kept = client.live.find(message.object);
                    REQUIRE((kept == client.live.end() || !kept->second.in_use));
                    if (!m_can_end[&client - m_clients.data()])
                    {
                        std::string history;
                        for (size_t at = m_history.size() > 8 ? m_history.size() - 8 : 0; at < m_history.size(); ++at)
                        {
                            history += m_history[at] + "\n";
                        }
                        FAIL(history << "popup " << message.object << " of client " << (&client - m_clients.data())
                                      << " ended with no reason at step " << m_step << " after "
                                      << m_action << " role " << model.role << " parent "
                                      << rig.server.ParentOf(rig.server.FindSurface(client.id, message.object))
                                      << " focus " << m_seat.Focus() << " windows " << rig.server.FindSurface(m_clients[0].id, 1) << ","
                                      << rig.server.FindSurface(m_clients[1].id, 1) << ","
                                      << rig.server.FindSurface(m_clients[2].id, 1) << " " << rig.server.FindSurface(m_clients[2].id, 2));
                    }
                    break;
            }
            case W::Opcode::PointerEnter:
                REQUIRE(model.role != W::RoleTooltip);
                REQUIRE(!model.pointer_in);
                model.pointer_in = true;
                break;
            case W::Opcode::PointerLeave:
                REQUIRE(model.pointer_in);
                model.pointer_in = false;
                break;
            case W::Opcode::PointerMotion:
            case W::Opcode::PointerButton:
            case W::Opcode::PointerScroll:
                REQUIRE(model.role != W::RoleTooltip);
                REQUIRE(model.pointer_in);
                if (message.opcode == W::Opcode::PointerButton)
                {
                    ++m_buttons_seen;
                }
                break;
            case W::Opcode::KeyEnter:
            case W::Opcode::KeyLeave:
            case W::Opcode::Key:
                REQUIRE(!popup);
                break;
            case W::Opcode::Configure:
                REQUIRE(!popup);
                break;
            default:
                break;
            }
        }
    }

    void CollectAll()
    {
        for (Client& client : m_clients)
        {
            if (rig.server.HasClient(client.id))
            {
                Collect(client);
            }
        }
    }

    // What no request or input can break, after every step.
    void Invariants()
    {
        std::map<ClientId, int> shown_popups;
        std::map<ClientId, int> shown_tooltips;
        const SurfaceId focus = rig.server.FocusedSurface();
        REQUIRE(focus == m_seat.Focus());
        if (focus != 0)
        {
            REQUIRE(rig.server.RoleOf(focus) == W::RoleWindow);
            REQUIRE(rig.server.IsMapped(focus));
        }
        for (Client& client : m_clients)
        {
            if (!rig.server.HasClient(client.id))
            {
                continue;
            }
            REQUIRE(rig.server.SurfaceCount(client.id) <= W::MaxSurfacesPerClient);
            for (auto& entry : client.surfaces)
            {
                if (!entry.second.exists)
                {
                    continue;
                }
                const SurfaceId surface = rig.server.FindSurface(client.id, entry.first);
                REQUIRE(surface != 0);
                const uint32_t role = rig.server.RoleOf(surface);
                REQUIRE(role == entry.second.role);
                if (role == W::RoleWindow)
                {
                    continue;
                }
                const bool ended = rig.server.PopupEnded(surface);
                REQUIRE(ended == entry.second.done);
                if (ended)
                {
                    REQUIRE(!rig.server.IsMapped(surface));
                    REQUIRE(rig.server.NodeOf(surface) == 0);
                    REQUIRE(rig.server.CurrentBuffer(surface) == 0);
                    REQUIRE(rig.server.PendingBuffer(surface) == 0);
                    REQUIRE(!rig.server.FramePending(surface));
                    continue;
                }
                if (!rig.server.IsMapped(surface))
                {
                    REQUIRE(rig.server.NodeOf(surface) == 0);
                    continue;
                }
                // I12: a mapped popup has a mapped parent, and the focus is on that window.
                const SurfaceId parent = rig.server.ParentOf(surface);
                REQUIRE(parent != 0);
                REQUIRE(rig.server.IsMapped(parent));
                SurfaceId window = parent;
                if (rig.server.RoleOf(parent) != W::RoleWindow)
                {
                    REQUIRE(role == W::RoleTooltip);
                    REQUIRE(rig.server.RoleOf(parent) == W::RolePopup);
                    REQUIRE(!rig.server.PopupEnded(parent));
                    window = rig.server.ParentOf(parent);
                    REQUIRE(rig.server.IsMapped(window));
                }
                REQUIRE(window == focus);
                REQUIRE(rig.server.NodeOf(surface) != 0);
                ++(role == W::RolePopup ? shown_popups : shown_tooltips)[client.id];
                // A tooltip is never what the pointer is over, nor what a hit finds.
                if (role == W::RoleTooltip)
                {
                    int32_t x = 0;
                    int32_t y = 0;
                    REQUIRE(rig.server.SurfaceOrigin(surface, &x, &y));
                    REQUIRE(rig.server.SurfaceAt(x, y) != surface);
                    REQUIRE(m_seat.Over() != surface);
                }
            }
        }
        for (const auto& entry : shown_popups)
        {
            REQUIRE(entry.second <= 1);
        }
        for (const auto& entry : shown_tooltips)
        {
            REQUIRE(entry.second <= 1);
        }
        const SurfaceId over = m_seat.Over();
        if (over != 0)
        {
            REQUIRE(rig.server.IsMapped(over));
        }
        REQUIRE(rig.stale_reads == 0);
        REQUIRE(rig.fake.double_closes == 0);
        REQUIRE(rig.fake.bad_unmaps == 0);
        REQUIRE(rig.fake.LiveBytes() == [this]
                {
                    uint64_t total = 0;
                    for (const Client& client : m_clients)
                    {
                        total += rig.server.MappedBytes(client.id);
                    }
                    return total;
                }());
    }

    // A buffer made, attached, committed and destroyed, so the surface holds the only reference.
    void Draw(Client& client, uint32_t number, uint32_t width, uint32_t height)
    {
        const uint32_t buffer = client.next_buffer++;
        const bool popup = client.surfaces[number].role != W::RoleWindow;
        if (popup && Roll(8) == 0)
        {
            // Larger than the output.
            width = OutputWidth - 40 + Roll(200);
            height = OutputHeight - 30 + Roll(150);
        }
        rig.CreateBuffer(client.id, buffer, width, height,
                         Roll(2) == 0 ? W::FormatXrgb : W::FormatPremultipliedArgb);
        rig.Attach(client.id, number, buffer);
        if (Roll(3) == 0)
        {
            rig.Damage(client.id, number, 0, 0, static_cast<int32_t>(width),
                       static_cast<int32_t>(height));
        }
        if (Roll(4) == 0)
        {
            rig.Bare(client.id, W::Opcode::RequestFrame, number);
        }
        rig.Commit(client.id, number, popup ? 0 : 1);
        rig.Bare(client.id, W::Opcode::DestroyBuffer, buffer);
        client.surfaces[number].shown = true;
    }

    // The popup's own buffer: made once, then attached again whether or not it is still the
    // current one, and sometimes left pending.
    void DrawLive(Client& client, uint32_t number)
    {
        Client::Live& buffer = client.live[number];
        if (buffer.number == 0)
        {
            buffer.number = LiveBase + number;
            buffer.width = Roll(6) == 0 ? OutputWidth + Roll(100) : 20 + Roll(220);
            buffer.height = Roll(6) == 0 ? OutputHeight + Roll(60) : 12 + Roll(160);
            rig.CreateBuffer(client.id, buffer.number, buffer.width, buffer.height,
                             Roll(2) == 0 ? W::FormatXrgb : W::FormatPremultipliedArgb);
        }
        const bool again = buffer.in_use && client.surfaces[number].shown;
        rig.Attach(client.id, number, buffer.number);
        buffer.in_use = true;
        if (Roll(3) != 0)
        {
            rig.Commit(client.id, number, 0);
            client.surfaces[number].shown = true;
        }
        else if (again)
        {
            ++m_pending_again;
        }
    }

    void DrawPopup(Client& client, uint32_t number, uint32_t width, uint32_t height)
    {
        if (Roll(10) < 7)
        {
            DrawLive(client, number);
        }
        else
        {
            Draw(client, number, width, height);
        }
    }

    // A popup's surface goes from the client's list; what it held is not released.
    void Forget(Client& client, uint32_t number)
    {
        const auto kept = client.live.find(number);
        if (kept != client.live.end())
        {
            kept->second.in_use = false;
        }
        client.surfaces[number] = Model();
    }

    SurfaceId AnyWindow(bool mapped_only)
    {
        std::vector<SurfaceId> windows;
        for (const Client& client : m_clients)
        {
            for (const uint32_t number : {1U, 2U})
            {
                const auto found = client.surfaces.find(number);
                if (found != client.surfaces.end() && found->second.exists &&
                    rig.server.HasClient(client.id))
                {
                    const SurfaceId id = rig.server.FindSurface(client.id, number);
                    if (!mapped_only || rig.server.IsMapped(id))
                    {
                        windows.push_back(id);
                    }
                }
            }
        }
        return windows.empty() ? 0 : windows[Roll(static_cast<uint32_t>(windows.size()))];
    }

    // A client's own action. Which of them may end a popup of the client's own is `mine`.
    void ClientOp(size_t slot)
    {
        Client& client = m_clients[slot];
        const ClientId id = client.id;
        const uint32_t pick = Roll(100);
        m_last_pick = pick;
        if (pick < 20)
        {
            const uint32_t number = 1 + Roll(2);
            Model& window = client.surfaces[number];
            if (!window.exists)
            {
                window.exists = true;
                window.role = W::RoleWindow;
                rig.CreateSurface(id, number);
                Draw(client, number, 60 + Roll(300), 40 + Roll(200));
            }
            else if (!window.shown)
            {
                Draw(client, number, 60 + Roll(300), 40 + Roll(200));
            }
            else if (Roll(2) == 0)
            {
                // A redraw of the same size does not end popups, a new size does.
                Draw(client, number, 60 + Roll(300), 40 + Roll(200));
                m_can_end[slot] = true;
            }
            else
            {
                rig.Attach(id, number, 0);
                rig.Commit(id, number, 1);
                window.shown = false;
                window.pointer_in = false;
                m_can_end[slot] = true;
            }
        }
        else if (pick < 25)
        {
            const uint32_t number = 1 + Roll(2);
            if (client.surfaces[number].exists)
            {
                rig.Bare(id, W::Opcode::DestroySurface, number);
                client.surfaces[number] = Model();
                m_can_end[slot] = true;
            }
        }
        else if (pick < 80)
        {
            PopupOp(client, slot);
        }
        else if (pick < 88)
        {
            // Something a client does that cannot end a popup: it asks for a frame, damages, sets
            // the pointer, or answers a ping.
            const uint32_t number = Roll(2) == 0 ? 1 + Roll(2) : FirstPopup + Roll(PopupCount);
            const Model& model = client.surfaces[number];
            if (model.exists && !model.done)
            {
                rig.Bare(id, W::Opcode::RequestFrame, number);
                rig.Damage(id, number, 0, 0, 5, 5);
                rig.Req(id, number, W::SetPointer{1 + Roll(13)});
            }
            rig.server.Presented(static_cast<uint32_t>(m_step));
        }
        else if (pick < 94)
        {
            // What crosses PopupDone on the wire: requests for a popup that ended.
            for (const auto& entry : client.surfaces)
            {
                if (entry.second.exists && entry.second.done)
                {
                    rig.CreateBuffer(id, client.next_buffer, 20, 20);
                    rig.Attach(id, entry.first, client.next_buffer);
                    rig.Commit(id, entry.first, Roll(3));
                    rig.Req(id, entry.first, W::SetPointer{0});
                    rig.Bare(id, W::Opcode::DestroyBuffer, client.next_buffer++);
                    break;
                }
            }
        }
        else if (slot == m_clients.size() - 1)
        {
            Garbage(client);
        }
    }

    void PopupOp(Client& client, size_t slot)
    {
        const ClientId id = client.id;
        uint32_t number = FirstPopup + Roll(PopupCount);
        // Half the time the client goes on with a popup that is open.
        if (Roll(2) == 0)
        {
            for (const auto& entry : client.surfaces)
            {
                if (entry.second.exists && entry.second.shown && !entry.second.done &&
                    entry.second.role != W::RoleWindow)
                {
                    number = entry.first;
                    break;
                }
            }
        }
        Model& model = client.surfaces[number];
        if (!model.exists)
        {
            model.exists = true;
            model.role = Roll(3) == 0 ? W::RoleTooltip : W::RolePopup;
            rig.Req(id, number, W::CreateSurface{model.role});
            return;
        }
        if (model.done)
        {
            rig.Bare(id, W::Opcode::DestroySurface, number);
            Forget(client, number);
            m_can_end[slot] = true;
            return;
        }
        if (!model.placed)
        {
            // The parent: a mapped window of the client's own, or for a tooltip the open popup.
            std::vector<uint32_t> parents;
            for (const auto& entry : client.surfaces)
            {
                const SurfaceId surface = rig.server.FindSurface(id, entry.first);
                // A tooltip for a popup that has just ended: the client has not read PopupDone.
                const bool in_flight = entry.second.exists && surface != 0 &&
                                       entry.second.role == W::RolePopup &&
                                       model.role == W::RoleTooltip &&
                                       rig.server.PopupEnded(surface);
                if (!in_flight && (!entry.second.exists || entry.second.done || surface == 0 ||
                                   !rig.server.IsMapped(surface)))
                {
                    continue;
                }
                if (in_flight || entry.second.role == W::RoleWindow ||
                    (entry.second.role == W::RolePopup && model.role == W::RoleTooltip))
                {
                    parents.push_back(entry.first);
                }
            }
            if (parents.empty())
            {
                return;
            }
            Place place;
            place.parent = parents[Roll(static_cast<uint32_t>(parents.size()))];
            const int32_t span[] = {0, 1, 7, 40, 300, 100000, INT32_MAX, -1, -300, INT32_MIN};
            place.x = span[Roll(10)];
            place.y = span[Roll(10)];
            place.width = span[Roll(10)];
            place.height = span[Roll(10)];
            place.side = 1 + Roll(4);
            for (int32_t& edge : place.margin)
            {
                edge = Roll(3) == 0 ? span[Roll(10)] : static_cast<int32_t>(Roll(12));
            }
            const bool in_flight =
                rig.server.PopupEnded(rig.server.FindSurface(id, place.parent));
            PlaceNow(client, number, place);
            if (in_flight)
            {
                // Not a protocol error: the tooltip is placed and ended at once.
                REQUIRE(rig.server.HasClient(id));
                REQUIRE(rig.server.PopupEnded(rig.server.FindSurface(id, number)));
                ++m_in_flight;
                m_can_end[slot] = true;
            }
            return;
        }
        if (!model.shown)
        {
            // Most of the time the user has clicked the parent first, so it has the focus.
            const SurfaceId parent = rig.server.ParentOf(rig.server.FindSurface(id, number));
            SurfaceId window = parent;
            if (rig.server.RoleOf(parent) != W::RoleWindow)
            {
                window = rig.server.ParentOf(parent);
            }
            if (Roll(10) < 8 && window != 0 && rig.server.IsMapped(window) &&
                m_seat.Focus() != window)
            {
                m_seat.SetFocus(window);
                Settle();
                m_can_end = {true, true, true, true};
            }
            DrawPopup(client, number, 20 + Roll(220), 12 + Roll(160));
            Settle();
            m_opened += rig.server.IsMapped(rig.server.FindSurface(id, number)) ? 1 : 0;
            m_can_end[slot] = true;
            return;
        }
        const uint32_t what = Roll(12);
        if (what < 1)
        {
            rig.Attach(id, number, 0);
            rig.Commit(id, number, 0);
            model.shown = false;
            model.pointer_in = false;
            m_can_end[slot] = true;
        }
        else if (what < 8)
        {
            // Several draws between two inputs, so a buffer is attached again while it shows.
            for (uint32_t draws = 1 + Roll(4); draws > 0; --draws)
            {
                DrawPopup(client, number, 20 + Roll(300), 12 + Roll(200));
                // A client reuses a buffer only after it has read its Release.
                Settle();
                Collect(client);
            }
        }
        else if (what < 9)
        {
            rig.Bare(id, W::Opcode::DestroySurface, number);
            Forget(client, number);
            m_can_end[slot] = true;
        }
    }

    // CreateSurface carries the role, so the popup's own surface is created with it.
    void PlaceNow(Client& client, uint32_t number, const Place& place)
    {
        Model& model = client.surfaces[number];
        PlaceAt(client.id, number, place);
        model.placed = true;
    }

    void PlaceAt(ClientId id, uint32_t number, const Place& place)
    {
        rig.Req(id, number,
                W::PlacePopup{place.parent, place.x, place.y, place.width, place.height,
                              place.side, place.margin[0], place.margin[1], place.margin[2],
                              place.margin[3]});
    }

    // A request that is wrong in a way a popup client can be wrong; the server ends the client.
    void Garbage(Client& client)
    {
        const ClientId id = client.id;
        const uint32_t number = 1 + Roll(12);
        const uint32_t pick = Roll(8);
        ++m_garbage;
        switch (pick)
        {
        case 0:
            rig.Send(id, Loose(number, W::PlacePopup{1 + Roll(12), 0, 0, 5, 5, 1 + Roll(6), 0, 0, 0, 0}));
            break;
        case 1:
            rig.Send(id, Loose(number, W::PlacePopup{number, 0, 0, 5, 5, 1, 0, 0, 0, 0}));
            break;
        case 2:
            rig.Send(id, Loose(number, W::CreateSurface{Roll(6)}));
            break;
        case 3:
            rig.Send(id, Loose(number, W::Commit{Roll(3)}));
            break;
        case 4:
            rig.Req(id, number, W::SetSizeLimits{1, 1, 0, 0});
            break;
        case 5:
        {
            W::SetTitle title = {};
            W::CopyString(title.title, W::TitleLength, "x");
            rig.Req(id, number, title);
            break;
        }
        case 6:
            rig.Send(id, Raw(15, 8, number));
            break;
        default:
            rig.Send(id, Raw(118, 8, number));
            break;
        }
        rig.server.Flush();
        // Whatever it did, the client is started again, so its model is right.
        const size_t slot = static_cast<size_t>(&client - m_clients.data());
        if (rig.server.HasClient(id))
        {
            rig.server.ClientGone(id);
        }
        m_restart = slot;
    }

    void Move(int32_t x, int32_t y)
    {
        SeatMove(m_seat, x, y, ++m_time);
        Settle();
    }

    // Where the pointer is aimed: a window, a popup, or the desktop.
    void Aim()
    {
        const uint32_t kind = Roll(10);
        std::vector<SurfaceId> targets;
        for (Client& client : m_clients)
        {
            for (const auto& entry : client.surfaces)
            {
                const SurfaceId surface = rig.server.FindSurface(client.id, entry.first);
                if (entry.second.exists && surface != 0 && rig.server.IsMapped(surface) &&
                    (kind < 6 || entry.second.role != W::RoleWindow))
                {
                    targets.push_back(surface);
                }
            }
        }
        if (kind == 9 || targets.empty())
        {
            Move(static_cast<int32_t>(Roll(OutputWidth)), static_cast<int32_t>(Roll(OutputHeight)));
            return;
        }
        const SurfaceId target = targets[Roll(static_cast<uint32_t>(targets.size()))];
        int32_t x = 0;
        int32_t y = 0;
        rig.server.SurfaceOrigin(target, &x, &y);
        Move(std::clamp(x + static_cast<int32_t>(Roll(120)), 0, OutputWidth - 1),
             std::clamp(y + static_cast<int32_t>(Roll(90)), 0, OutputHeight - 1));
    }

    bool AnyShown()
    {
        for (Client& client : m_clients)
        {
            for (const auto& entry : client.surfaces)
            {
                const SurfaceId surface = rig.server.FindSurface(client.id, entry.first);
                if (entry.second.exists && entry.second.role == W::RolePopup && surface != 0 &&
                    rig.server.IsMapped(surface))
                {
                    return true;
                }
            }
        }
        return false;
    }

    // A press: whether it dismisses a popup is worked out here from the rules, not from the
    // server, and it must then reach nobody, nor its release.
    void Press()
    {
        Aim();
        CollectAll();
        std::vector<SurfaceId> shown;
        for (Client& client : m_clients)
        {
            for (const auto& entry : client.surfaces)
            {
                const SurfaceId surface = rig.server.FindSurface(client.id, entry.first);
                if (entry.second.exists && entry.second.role == W::RolePopup && surface != 0 &&
                    rig.server.IsMapped(surface) && !rig.server.PopupEnded(surface))
                {
                    shown.push_back(surface);
                }
            }
        }
        const SurfaceId hit = rig.server.SurfaceAt(m_seat.X(), m_seat.Y());
        uint32_t number = 0;
        const Client* hit_owner = hit == 0 ? nullptr : Owner(hit, &number);
        bool dismisses = false;
        for (const SurfaceId popup : shown)
        {
            uint32_t popup_number = 0;
            const Client* popup_owner = Owner(popup, &popup_number);
            dismisses = dismisses || popup_owner != hit_owner || hit_owner == nullptr;
        }
        const SurfaceId top = rig.policy.Top();
        const SurfaceId focus = m_seat.Focus();
        const size_t before = m_buttons_seen;
        m_can_end = {true, true, true, true};
        SeatButton(m_seat, true, ++m_time);
        Settle();
        CollectAll();
        if (dismisses)
        {
            ++m_dismissals;
            REQUIRE(m_buttons_seen == before);
            REQUIRE(m_seat.Focus() == focus);
            REQUIRE(rig.policy.Top() == top);
            for (const SurfaceId popup : shown)
            {
                REQUIRE(rig.server.PopupEnded(popup));
            }
        }
        if (Roll(3) == 0)
        {
            Aim();
            CollectAll();
        }
        SeatButton(m_seat, false, ++m_time);
        Settle();
        CollectAll();
        if (dismisses)
        {
            REQUIRE(m_buttons_seen == before);
        }
        REQUIRE(m_seat.ButtonsDown() == 0);
    }

    void Step()
    {
        m_can_end = {false, false, false, false};
        m_restart = SIZE_MAX;
        m_history.push_back(m_action);
        uint32_t pick = Roll(100);
        // With a popup open, presses are what end it, so they come more often.
        if (pick >= 70 && pick < 80 + 10 * AnyShown())
        {
            pick = 70 + Roll(10);
        }
        m_action = "step pick " + std::to_string(pick);
        if (pick < 58)
        {
            const size_t slot = Roll(static_cast<uint32_t>(m_clients.size()));
            if (rig.server.HasClient(m_clients[slot].id))
            {
                const SurfaceId focus_before = m_seat.Focus();
                ClientOp(slot);
                m_action = "a client's request, client " + std::to_string(slot) + ", pick " +
                           std::to_string(m_last_pick) + " focus before " + std::to_string(focus_before);
                Settle();
                CollectAll();
            }
        }
        else if (pick < 70)
        {
            Aim();
        }
        else if (pick < 80)
        {
            Press();
        }
        else if (pick < 88)
        {
            m_can_end = {true, true, true, true};
            const SurfaceId window = Roll(5) == 0 ? 0 : AnyWindow(true);
            m_seat.SetFocus(window);
            Settle();
        }
        else if (pick < 92)
        {
            // A key: it ends tooltips, and goes to the focus only.
            m_can_end = {true, true, true, true};
            const KeyKind kind = Roll(3) == 0 ? KeyKind::Release : KeyKind::Press;
            m_seat.KeyEvent(30 + static_cast<uint16_t>(Roll(3)), kind, 0, ++m_time);
        }
        else if (pick < 94)
        {
            // Super and a drag of whatever is under the pointer.
            Aim();
            CollectAll();
            m_can_end = {true, true, true, true};
            m_seat.KeyEvent(125, KeyKind::Press, ModSuper, ++m_time);
            SeatButton(m_seat, true, ++m_time);
            Settle();
            Move(m_seat.X() + static_cast<int32_t>(Roll(40)) - 20,
                 m_seat.Y() + static_cast<int32_t>(Roll(40)) - 20);
            SeatButton(m_seat, false, ++m_time);
            m_seat.KeyEvent(125, KeyKind::Release, 0, ++m_time);
            Settle();
        }
        else if (pick < 96)
        {
            m_can_end = {true, true, true, true};
            m_wide = !m_wide;
            const int32_t width = OutputWidth + (m_wide ? 1 : 0);
            rig.server.SetOutput(width, OutputHeight);
            rig.scene.SetOutput(width, OutputHeight);
            m_seat.SetOutput(width, OutputHeight);
            Settle();
            CollectAll();
            // The same size again is no change.
            m_can_end = {false, false, false, false};
            rig.server.SetOutput(width, OutputHeight);
        }
        else if (pick < 98)
        {
            m_can_end = {true, true, true, true};
            m_seat.Hidden(++m_time);
            rig.server.EndPopups(0);
            Settle();
            m_seat.Shown();
            Settle();
        }
        else
        {
            const size_t slot = Roll(static_cast<uint32_t>(m_clients.size()));
            m_can_end[slot] = true;
            rig.server.ClientGone(m_clients[slot].id);
            Settle();
            m_restart = slot;
        }
        CollectAll();
        if (m_restart != SIZE_MAX)
        {
            Start(m_restart);
            Settle();
        }
    }

    std::mt19937 m_random;
    Seat m_seat;
    std::array<Client, 4> m_clients;
    std::array<bool, 4> m_can_end = {};
    ClientId m_next_id = 1;
    int m_step = 0;
    uint32_t m_time = 100;
    bool m_wide = false;
    size_t m_restart = SIZE_MAX;
    size_t m_opened = 0;
    size_t m_ended = 0;
    size_t m_in_flight = 0;
    size_t m_dismissals = 0;
    size_t m_garbage = 0;
    size_t m_buttons_seen = 0;
    size_t m_live_releases = 0;
    size_t m_pending_again = 0;
    std::string m_action;
    std::vector<std::string> m_history;
    uint32_t m_last_pick = 0;
};

} // namespace

TEST_CASE("popup 100000 random popup requests and inputs from four clients keep the rules",
          "[server][popup][server-random]")
{
    PopupSimulation simulation(2027);
    simulation.Run(100000);
    // Not vacuous: popups opened, ended in every way, were dismissed by presses, and the client
    // that sent garbage was ended many times.
    CHECK(simulation.Opened() > 400);
    CHECK(simulation.Ended() > 1000);
    CHECK(simulation.InFlight() > 20);
    CHECK(simulation.Dismissals() > 100);
    CHECK(simulation.Garbage() > 100);
    CHECK(simulation.LiveReleases() > 300);
    CHECK(simulation.PendingAgain() > 5);
}

TEST_CASE("popup random popups with other seeds", "[server][popup][server-random]")
{
    for (const uint32_t seed : {1U, 2U, 3U})
    {
        PopupSimulation simulation(seed);
        simulation.Run(10000);
    }
}

TEST_CASE("popup a reused parent number names the new window, never the old one", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    const SurfaceId old_parent = p.Id(A, 1);
    p.rig.Bare(A, W::Opcode::DestroySurface, 1);
    p.Settle();
    CHECK(p.Ended(A, 2));
    p.rig.Window(A, 1, 5, 300, 200);
    p.FocusA();
    REQUIRE(p.Id(A, 1) != old_parent);
    p.Popup(A, 3, 3, 100, 60);
    CHECK(p.Mapped(A, 3));
    CHECK(p.rig.server.ParentOf(p.Id(A, 3)) == p.Id(A, 1));
    CHECK(p.rig.server.ParentOf(p.Id(A, 2)) == old_parent);
    CHECK(p.Ended(A, 2));
    const Msgs events = p.rig.New(A);
    CHECK(Done(events, 2) == 1);
    CHECK(Done(events, 3) == 0);
    // Ending the new window ends the new popup and not a second time the old one.
    p.rig.Bare(A, W::Opcode::DestroySurface, 1);
    const Msgs later = p.rig.New(A);
    CHECK(Done(later, 2) == 0);
    CHECK(Done(later, 3) == 1);
}

TEST_CASE("popup one the client destroyed is never told it ended", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    Place tip;
    tip.parent = 2;
    p.Popup(A, 3, 3, 40, 20, tip, RoleTooltip);
    p.rig.New(A);
    p.rig.Bare(A, W::Opcode::DestroySurface, 2);
    p.Settle();
    Msgs events = p.rig.New(A);
    // The tooltip's parent went away, so it ends; the destroyed popup is not told.
    CHECK(Done(events, 2) == 0);
    CHECK(Done(events, 3) == 1);
    p.Click(Desk);
    p.seat.SetFocus(p.Id(B, 1));
    p.Settle();
    p.rig.server.EndPopups(0);
    p.rig.server.SetOutput(OutputWidth + 3, OutputHeight);
    events = p.rig.New(A);
    CHECK(Done(events, 2) == 0);
    CHECK(Done(events, 3) == 0);
    CHECK(p.rig.server.SurfaceCount(A) == 2);
}

TEST_CASE("popup a surface that is not mapped hears no pointer or key event from the host",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    p.rig.CreateSurface(A, 5);
    p.rig.New(A);
    // An ended popup, a window never mapped, and one that was unmapped.
    p.Click(Desk);
    p.rig.Attach(A, 1, 0);
    p.rig.Commit(A, 1, 1);
    p.rig.server.EndPopups(0);
    p.rig.New(A);
    SeatHost* host = &p.rig.policy;
    for (const uint32_t number : {1U, 2U, 5U})
    {
        const SurfaceId surface = p.Id(A, number);
        REQUIRE(!p.rig.server.IsMapped(surface));
        host->PointerEnter(surface, 1, 1);
        host->PointerMotion(surface, 2, 2, 5);
        host->PointerButton(surface, BTN_LEFT, true, 5, 0);
        host->PointerButton(surface, BTN_LEFT, false, 6, 0);
        host->PointerScroll(surface, 1, 1, 5);
        host->PointerLeave(surface);
        host->KeyEnter(surface, 0);
        host->Key(surface, 30, KeyKind::Press, 0, 7);
        host->KeyLeave(surface);
    }
    CHECK(p.rig.New(A).empty());
    CHECK(p.rig.server.FocusedSurface() != p.Id(A, 1));
}

namespace
{

// A popup of A is dismissed by a press on the desktop; A then tries again.
struct Dismissed : PopupRig
{
    Dismissed()
    {
        Windows();
        FocusA();
        Popup(A, 2, 2, 100, 60);
        Click(Desk);
        REQUIRE(Ended(A, 2));
        rig.New(A);
        rig.New(B);
    }
};

} // namespace

TEST_CASE("popup after a press dismissed it a client cannot reopen one and swallow every click",
          "[server][popup]")
{
    Dismissed p;
    const SurfaceId top = p.rig.policy.Top();
    REQUIRE(top == p.Id(B, 1));
    // The next attempt ends at once, as without the focus.
    p.rig.Bare(A, W::Opcode::DestroySurface, 2);
    p.Popup(A, 3, 3, 100, 60);
    CHECK(Done(p.rig.New(A), 3) == 1);
    CHECK(!p.Mapped(A, 3));
    // So the click on the other window reaches it, raises it and focuses it.
    p.Move(AOnly);
    p.Down();
    p.Up();
    const Msgs a = p.rig.New(A);
    CHECK(Count(a, W::Opcode::PointerButton, 1) == 2);
    CHECK(p.seat.Focus() == p.Id(A, 1));
    // The click on A's own window delivered a press to the client: it may open one again.
    p.Popup(A, 4, 4, 100, 60);
    CHECK(Done(p.rig.New(A), 4) == 0);
    CHECK(p.Mapped(A, 4));
}

TEST_CASE("popup the click after a refused reopen reaches the other window and focuses it",
          "[server][popup]")
{
    Dismissed p;
    p.Popup(A, 3, 3, 100, 60);
    REQUIRE(Done(p.rig.New(A), 3) == 1);
    p.Move(BOnly);
    p.Down();
    p.Up();
    const Msgs b = p.rig.New(B);
    CHECK(Count(b, W::Opcode::PointerButton, 1) == 2);
    CHECK(Count(b, W::Opcode::KeyEnter, 1) == 1);
    CHECK(p.seat.Focus() == p.Id(B, 1));
    CHECK(p.rig.policy.Top() == p.Id(B, 1));
    CHECK(Done(p.rig.New(A), 3) == 0);
}

TEST_CASE("popup a menu can be reopened after a click on the client's own window", "[server][popup]")
{
    Dismissed p;
    p.Move(AOnly);
    p.Down();
    p.Up();
    p.Popup(A, 3, 3, 100, 60);
    CHECK(Done(p.rig.New(A), 3) == 0);
    CHECK(p.Mapped(A, 3));
}

TEST_CASE("popup a menu can be reopened after a key press, not after a key release or a tooltip",
          "[server][popup]")
{
    Dismissed p;
    p.seat.KeyEvent(30, KeyKind::Release, 0, ++p.time);
    p.Popup(A, 3, 3, 100, 60);
    CHECK(Done(p.rig.New(A), 3) == 1);
    // A tooltip is no popup and is not held back.
    p.Popup(A, 4, 4, 40, 20, Place(), RoleTooltip);
    CHECK(Done(p.rig.New(A), 4) == 0);
    CHECK(p.Mapped(A, 4));
    p.seat.KeyEvent(30, KeyKind::Press, 0, ++p.time);
    p.Popup(A, 5, 5, 100, 60);
    CHECK(Done(p.rig.New(A), 5) == 0);
    CHECK(p.Mapped(A, 5));
}

TEST_CASE("popup a menu replacing another, and popups that ended for other reasons, are not held back",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    p.Popup(A, 3, 3, 100, 60);
    CHECK(p.Mapped(A, 3));
    // Ended by the parent losing the focus, then regained: the client opens another.
    p.seat.SetFocus(p.Id(B, 1));
    p.Settle();
    p.FocusA();
    p.rig.New(A);
    p.Popup(A, 4, 4, 100, 60);
    CHECK(Done(p.rig.New(A), 4) == 0);
    // Dismissed for client A only: another client's popups are not held back.
    p.Click(Desk);
    p.seat.SetFocus(p.Id(B, 1));
    p.Settle();
    p.Popup(B, 2, 2, 100, 60, Place());
    CHECK(Done(p.rig.New(B), 2) == 0);
}

TEST_CASE("popup an old buffer attached again and the popup ended is released once", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Create(A, 2, RolePopup);
    p.PlaceAt(A, 2, Place());
    p.rig.CreateBuffer(A, 2, 80, 40, W::FormatPremultipliedArgb);
    p.rig.Attach(A, 2, 2);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    REQUIRE(p.Mapped(A, 2));
    p.rig.New(A);
    SECTION("the current buffer attached again, not yet committed")
    {
        p.rig.Attach(A, 2, 2);
        p.Click(Desk);
        const Msgs events = p.rig.New(A);
        CHECK(Count(events, W::Opcode::Release, 2) == 1);
        CHECK(Done(events, 2) == 1);
    }
    SECTION("the same, and a buffer destroyed meanwhile")
    {
        p.rig.Attach(A, 2, 2);
        p.rig.Bare(A, W::Opcode::DestroyBuffer, 2);
        p.Click(Desk);
        const Msgs events = p.rig.New(A);
        CHECK(Count(events, W::Opcode::Release, 2) == 0);
        CHECK(Done(events, 2) == 1);
        CHECK(p.rig.fake.LiveMappings() == 2);
    }
    SECTION("a new buffer pending: both are released")
    {
        p.rig.CreateBuffer(A, 3, 80, 40, W::FormatPremultipliedArgb);
        p.rig.Attach(A, 2, 3);
        p.Click(Desk);
        const Msgs events = p.rig.New(A);
        CHECK(Count(events, W::Opcode::Release, 2) == 1);
        CHECK(Count(events, W::Opcode::Release, 3) == 1);
    }
}

// ----------------------------------------------------------------------------------------------
// T16, A5b: PopupMapped, and a client found unresponsive

namespace
{

class PopupLog final : public WindowObserver
{
public:
    struct Entry
    {
        SurfaceId surface;
        int32_t x;
        int32_t y;
        uint32_t width;
        uint32_t height;
    };

    std::vector<Entry> popups;
    int windows = 0;
    // The policy the windows are placed by, which hears everything too.
    WindowObserver* policy = nullptr;

    void WindowMapped(SurfaceId surface, uint32_t width, uint32_t height) override
    {
        ++windows;
        policy->WindowMapped(surface, width, height);
    }
    void WindowCommitted(SurfaceId surface, uint32_t serial, uint32_t width,
                         uint32_t height) override
    {
        policy->WindowCommitted(surface, serial, width, height);
    }
    void WindowChanged(SurfaceId surface) override
    {
        policy->WindowChanged(surface);
    }
    void WindowUnmapping(SurfaceId surface) override
    {
        policy->WindowUnmapping(surface);
    }
    void WindowUnmapped(SurfaceId surface) override
    {
        policy->WindowUnmapped(surface);
    }
    void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                     uint32_t height) override
    {
        popups.push_back(Entry{surface, x, y, width, height});
    }
};

} // namespace

TEST_CASE("popup PopupMapped at each opening and re-placement, with the node's place",
          "[server][popup]")
{
    PopupRig p;
    PopupLog log;
    log.policy = &p.rig.policy;
    p.rig.server.SetObserver(&log);
    p.Windows();
    p.FocusA();
    CHECK(log.windows == 2);
    CHECK(log.popups.empty());

    Place place;
    place.margin[0] = 4;
    place.margin[1] = 4;
    place.margin[2] = 4;
    place.margin[3] = 8;
    int32_t x = 0;
    int32_t y = 0;
    p.Popup(A, 2, 2, 100, 60, place);
    REQUIRE(log.popups.size() == 1);
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
    CHECK(log.popups[0].surface == p.Id(A, 2));
    CHECK(log.popups[0].x == x);
    CHECK(log.popups[0].y == y);
    CHECK(log.popups[0].x == 74 - 4);
    CHECK(log.popups[0].y == 84 + 24 + 3 - 4);
    CHECK(log.popups[0].width == 100);
    CHECK(log.popups[0].height == 60);
    CHECK(log.windows == 2);

    // The same buffer drawn again, or another of the same size, places nothing anew
    p.rig.Attach(A, 2, 2);
    p.rig.Commit(A, 2, 0);
    p.rig.CreateBuffer(A, 3, 100, 60, W::FormatPremultipliedArgb);
    p.rig.Attach(A, 2, 3);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    CHECK(log.popups.size() == 1);

    // A buffer of another size does, with the new size and the new place
    p.rig.CreateBuffer(A, 4, 500, 400, W::FormatPremultipliedArgb);
    p.rig.Attach(A, 2, 4);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    REQUIRE(log.popups.size() == 2);
    REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
    CHECK(log.popups[1].x == x);
    CHECK(log.popups[1].y == y);
    CHECK(log.popups[1].width == 500);
    CHECK(log.popups[1].height == 400);

    // Unmapped by Attach 0 and mapped again: an opening
    p.rig.Attach(A, 2, 0);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    CHECK(log.popups.size() == 2);
    p.rig.Attach(A, 2, 4);
    p.rig.Commit(A, 2, 0);
    p.Settle();
    CHECK(log.popups.size() == 3);

    // A tooltip too; a popup that never opened (no focus), none
    Place tip;
    tip.side = W::SideAbove;
    p.Popup(A, 5, 6, 40, 20, tip, RoleTooltip);
    REQUIRE(log.popups.size() == 4);
    CHECK(log.popups[3].surface == p.Id(A, 5));
    CHECK(log.popups[3].width == 40);
    CHECK(log.popups[3].height == 20);
    p.seat.SetFocus(p.Id(B, 1));
    p.Settle();
    const size_t before = log.popups.size();
    Place on_b;
    on_b.parent = 1;
    p.Popup(A, 7, 8, 40, 20, on_b);
    CHECK(Done(p.rig.New(A), 7) == 1);
    CHECK(log.popups.size() == before);
    p.rig.server.SetObserver(nullptr);
}

TEST_CASE("popup a client found unresponsive loses its popup and tooltip once, and opens none "
          "until it answers",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    Place tip;
    tip.side = W::SideAbove;
    p.Popup(A, 3, 3, 40, 20, tip, RoleTooltip);
    // B has one too, but B is not the one that stops answering; A also has the window for a ping
    p.rig.server.Tick(2000);
    p.rig.New(A);
    p.rig.New(B);
    CHECK(Count(p.rig.New(A), W::Opcode::Ping) == 0);
    p.rig.server.Tick(6999);
    CHECK(!p.rig.server.Unresponsive(A));
    CHECK(p.Mapped(A, 2));
    CHECK(p.Mapped(A, 3));

    p.rig.Req(B, 0, W::Pong{1});
    p.rig.server.Tick(7000);
    p.Settle();
    CHECK(p.rig.server.Unresponsive(A));
    CHECK(!p.rig.server.Unresponsive(B));
    Msgs events = p.rig.New(A);
    CHECK(Done(events, 2) == 1);
    CHECK(Done(events, 3) == 1);
    CHECK(!p.Mapped(A, 2));
    CHECK(!p.Mapped(A, 3));
    CHECK(p.Ended(A, 2));
    CHECK(p.Ended(A, 3));
    CHECK(p.rig.server.IsMapped(p.Id(A, 1)));
    CHECK(CleanPicture(p.rig));

    // Once: later ticks and the same state tell it nothing more
    p.rig.server.Tick(9000);
    p.rig.server.Tick(60000);
    p.Settle();
    events = p.rig.New(A);
    CHECK(Done(events, 2) == 0);
    CHECK(Done(events, 3) == 0);

    // It opens none while unresponsive: a popup and a tooltip each get PopupDone at once
    p.Popup(A, 4, 4, 100, 60);
    p.Popup(A, 5, 5, 40, 20, tip, RoleTooltip);
    events = p.rig.New(A);
    CHECK(Done(events, 4) == 1);
    CHECK(Done(events, 5) == 1);
    CHECK(!p.Mapped(A, 4));
    CHECK(!p.Mapped(A, 5));

    // Its answer lets it open them again
    p.rig.Req(A, 0, W::Pong{1});
    CHECK(!p.rig.server.Unresponsive(A));
    p.rig.Bare(A, W::Opcode::DestroySurface, 4);
    p.rig.Bare(A, W::Opcode::DestroySurface, 5);
    p.Popup(A, 6, 6, 100, 60);
    p.Popup(A, 7, 7, 40, 20, tip, RoleTooltip);
    events = p.rig.New(A);
    CHECK(Done(events, 6) == 0);
    CHECK(Done(events, 7) == 0);
    CHECK(p.Mapped(A, 6));
    CHECK(p.Mapped(A, 7));
}

TEST_CASE("popup an unresponsive client's popup does not end another client's", "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.Popup(A, 2, 2, 100, 60);
    p.rig.server.Tick(2000);
    p.rig.New(A);
    p.rig.Req(B, 0, W::Pong{1});
    p.rig.server.Tick(7000);
    p.Settle();
    REQUIRE(p.rig.server.Unresponsive(A));
    REQUIRE(!p.rig.server.Unresponsive(B));
    CHECK(Done(p.rig.New(A), 2) == 1);
    // B's window takes the focus and B's popup opens, though A is silent
    p.seat.SetFocus(p.Id(B, 1));
    p.Settle();
    p.Popup(B, 2, 3, 80, 40);
    CHECK(Done(p.rig.New(B), 2) == 0);
    CHECK(p.Mapped(B, 2));
}

// ----------------------------------------------------------------------------------------------
// M40 A1d: the server has no window policy; it tells an observer and is placed from outside

namespace
{

// What a policy hears, with what the server still showed at that moment (I2 and the one event
// during which a snapshot may be drawn).
struct Recorder final : WindowObserver
{
    explicit Recorder(Rig* rig_) : rig(rig_) {}

    Rig* rig;
    std::vector<std::string> log;
    std::vector<bool> intact;

    void WindowMapped(SurfaceId surface, uint32_t width, uint32_t height) override
    {
        log.push_back("mapped " + std::to_string(width) + "x" + std::to_string(height));
        intact.push_back(rig->server.IsMapped(surface) && rig->server.CurrentBuffer(surface) != 0);
    }
    void WindowCommitted(SurfaceId surface, uint32_t serial, uint32_t width,
                         uint32_t height) override
    {
        log.push_back("committed " + std::to_string(serial) + " " + std::to_string(width) + "x" +
                      std::to_string(height));
        intact.push_back(rig->server.IsMapped(surface));
    }
    void WindowChanged(SurfaceId) override
    {
        log.push_back("changed");
        intact.push_back(true);
    }
    void WindowUnmapping(SurfaceId surface) override
    {
        log.push_back("unmapping");
        // The buffer is still current and mapped, and a paint reads it.
        intact.push_back(rig->server.IsMapped(surface) && rig->server.CurrentBuffer(surface) != 0 &&
                         rig->fake.LiveMappings() > 0 && CleanPicture(*rig));
    }
    void WindowUnmapped(SurfaceId surface) override
    {
        log.push_back("unmapped");
        intact.push_back(!rig->server.IsMapped(surface));
    }
    void PopupMapped(SurfaceId, int32_t, int32_t, uint32_t, uint32_t) override
    {
        log.push_back("popup");
        intact.push_back(true);
    }

    bool AllIntact() const
    {
        return std::all_of(intact.begin(), intact.end(), [](bool ok) { return ok; });
    }
};

} // namespace

TEST_CASE("server tells its observer of a mapping, each commit, a change and the unmapping", "[server]")
{
    Rig rig;
    Recorder recorder(&rig);
    rig.server.SetObserver(&recorder);
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    REQUIRE(recorder.log.size() == 2);
    CHECK(recorder.log[0] == "mapped 100x80");
    // The mapping's own commit is also a commit of a mapped window, with the serial it named.
    CHECK(recorder.log[1] == "committed 1 100x80");

    recorder.log.clear();
    W::SetTitle title = {};
    W::CopyString(title.title, W::TitleLength, "hello");
    rig.Req(A, 1, title);
    rig.Req(A, 1, W::SetSizeLimits{10, 20, 0, 0});
    rig.Commit(A, 1, 1);
    CHECK(recorder.log == std::vector<std::string>{"changed", "changed", "committed 1 100x80"});

    recorder.log.clear();
    rig.CreateBuffer(A, 2, 60, 40);
    rig.Attach(A, 1, 2);
    rig.Commit(A, 1, 1);
    CHECK(recorder.log == std::vector<std::string>{"committed 1 60x40"});

    recorder.log.clear();
    rig.Attach(A, 1, 0);
    rig.Commit(A, 1, 1);
    CHECK(recorder.log == std::vector<std::string>{"unmapping", "unmapped"});
    CHECK(recorder.AllIntact());
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(recorder.log.size() == 2);
}

TEST_CASE("server tells its observer of a surface destroyed while mapped, before its buffer goes",
          "[server]")
{
    Rig rig;
    Recorder recorder(&rig);
    rig.server.SetObserver(&recorder);
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Bare(A, W::Opcode::DestroyBuffer, 1);
    recorder.log.clear();
    recorder.intact.clear();
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(recorder.log == std::vector<std::string>{"unmapping", "unmapped"});
    CHECK(recorder.AllIntact());
    CHECK(rig.fake.LiveMappings() == 0);
}

TEST_CASE("server tells its observer of a client that dies with a mapped window", "[server]")
{
    Rig rig;
    Recorder recorder(&rig);
    rig.server.SetObserver(&recorder);
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(A, 2, 2, 50, 40);
    recorder.log.clear();
    recorder.intact.clear();
    rig.server.ClientGone(A);
    CHECK(std::count(recorder.log.begin(), recorder.log.end(), "unmapping") == 2);
    CHECK(std::count(recorder.log.begin(), recorder.log.end(), "unmapped") == 2);
    CHECK(recorder.AllIntact());
    ExpectNothingLeft(rig);
}

TEST_CASE("server places a window only when asked, and a move ends its popups", "[server]")
{
    Rig rig;
    Recorder recorder(&rig);
    rig.server.SetObserver(&recorder);
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(A, 1);
    int32_t x = -1;
    int32_t y = -1;
    // Nothing placed it: its origin is the scene's, and nothing is at 64, 64.
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    CHECK(x == 0);
    CHECK(y == 0);
    rig.server.PlaceSurface(window, 200, 120);
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    CHECK(x == 200);
    CHECK(y == 120);
    CHECK(rig.server.SurfaceAt(250, 150) == window);
    CHECK(rig.server.SurfaceAt(50, 50) == 0);
    rig.server.PlaceSurface(window, INT32_MAX, INT32_MIN);
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    CHECK(x == G::Region::Limit);
    CHECK(y == -G::Region::Limit);
    // Unknown surfaces and a surface that is not a window change nothing.
    rig.server.PlaceSurface(9999, 5, 5);
    rig.server.PlaceSurface(0, 5, 5);
}

TEST_CASE("server sends Close only to a mapped window", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.CreateSurface(A, 1);
    rig.New(A);
    rig.server.RequestClose(rig.Id(A, 1));
    CHECK(rig.New(A).empty());
    rig.CreateBuffer(A, 1, 100, 80);
    rig.Attach(A, 1, 1);
    rig.Commit(A, 1);
    rig.New(A);
    rig.server.RequestClose(rig.Id(A, 1));
    rig.server.RequestClose(0);
    rig.server.RequestClose(9999);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Close);
    CHECK(events[0].object == 1);
}

TEST_CASE("server keeps at most one Close per surface waiting", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(A, 2, 2, 100, 80);
    rig.New(A);
    const SurfaceId first = rig.Id(A, 1);
    // Three requests before a flush are one Close; another surface has its own.
    rig.server.RequestClose(first);
    rig.server.RequestClose(first);
    rig.server.RequestClose(rig.Id(A, 2));
    rig.server.RequestClose(first);
    Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::Close, 1) == 1);
    CHECK(Count(events, W::Opcode::Close, 2) == 1);
    // Once it was sent, a later request asks again: the client may have kept the window.
    rig.server.RequestClose(first);
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
}

TEST_CASE("server holds a Close back from a client that is not answering until it does",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);
    rig.server.Tick(2000);
    rig.New(A);
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(A));
    const SurfaceId window = rig.Id(A, 1);
    CHECK(rig.server.SurfaceUnresponsive(window));
    rig.server.RequestClose(window);
    rig.server.RequestClose(window);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    rig.server.Tick(30000);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.IsMapped(window));
    // The answer lets the one request through, once.
    rig.Req(A, 0, W::Pong{1});
    CHECK_FALSE(rig.server.SurfaceUnresponsive(window));
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
}

TEST_CASE("server does not put a Close behind output the client has not taken", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);
    rig.fake.capacity[A] = 0;
    // Output the socket does not take stays queued.
    rig.server.SendKeyEnter(rig.Id(A, 1), 0);
    rig.server.Flush();
    REQUIRE(rig.server.QueuedBytes(A) > 0);
    rig.server.RequestClose(rig.Id(A, 1));
    rig.server.Flush();
    const size_t waiting = rig.server.QueuedBytes(A);
    rig.server.RequestClose(rig.Id(A, 1));
    rig.server.Flush();
    CHECK(rig.server.QueuedBytes(A) == waiting);
    rig.fake.capacity.erase(A);
    rig.server.Flush();
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
}

TEST_CASE("server forgets a Close that was asked for before the window was unmapped", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);
    rig.server.RequestClose(rig.Id(A, 1));
    // The client unmaps and maps again before the flush: the new window is not asked.
    rig.Req(A, 1, W::Attach{0});
    rig.Req(A, 1, W::Commit{1});
    rig.Attach(A, 1, 1);
    rig.Commit(A, 1);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
}

TEST_CASE("server Force Quit ends the connection and asks the transport to kill its process",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(A, 2, 2, 100, 80);
    rig.Window(B, 1, 1, 100, 80);
    rig.New(A);
    rig.New(B);
    rig.server.Tick(2000);
    rig.New(B);
    rig.Req(B, 0, W::Pong{1});
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(A));
    REQUIRE_FALSE(rig.server.Unresponsive(B));
    const SurfaceId other = rig.Id(B, 1);
    // A client that is answering cannot be force quit, whichever surface is named.
    CHECK_FALSE(rig.server.ForceQuit(other));
    CHECK(rig.fake.kills.empty());
    CHECK(rig.server.HasClient(B));
    CHECK_FALSE(rig.server.ForceQuit(0));
    CHECK_FALSE(rig.server.ForceQuit(9999));
    CHECK(rig.fake.kills.empty());

    const SurfaceId second = rig.Id(A, 2);
    CHECK(rig.server.ForceQuit(second));
    CHECK(rig.fake.kills == std::vector<ClientId>{A});
    CHECK(rig.fake.Disconnects(A) == 1);
    CHECK_FALSE(rig.server.HasClient(A));
    CHECK(rig.server.SurfaceCount(A) == 0);
    CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
    CHECK_FALSE(rig.server.SurfaceExists(second));
    // The other client and its window are as they were.
    CHECK(rig.server.HasClient(B));
    CHECK(rig.server.IsMapped(other));
    // The connection ended with nothing sent, no Error.
    CHECK(Count(rig.New(A), W::Opcode::Error) == 0);
    // Nothing is killed twice.
    CHECK_FALSE(rig.server.ForceQuit(second));
    CHECK(rig.fake.kills.size() == 1);
}

TEST_CASE("server Force Quit names the process by the connection and by nothing a client sent",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    // The processes the kernel named at accept; the fake kills what the transport was asked for.
    rig.fake.process_of[A] = 4001;
    rig.fake.process_of[B] = 4002;
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(B, 1, 1, 100, 80);
    rig.New(A);
    rig.New(B);
    rig.server.Tick(2000);
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(A));
    REQUIRE(rig.server.Unresponsive(B));
    // What A can say that holds a number: another client's process as a title and as limits.
    W::SetTitle title = {};
    W::CopyString(title.title, W::TitleLength, "4002");
    rig.Req(A, 1, title);
    rig.Req(A, 1, W::SetSizeLimits{4002, 4002, 4002, 4002});
    CHECK(rig.server.ForceQuit(rig.Id(A, 1)));
    CHECK(rig.fake.kills == std::vector<ClientId>{A});
    CHECK(rig.fake.killed == std::vector<int64_t>{4001});
    // B is untouched, and its own request names B's process.
    CHECK(rig.server.HasClient(B));
    CHECK(rig.server.ForceQuit(rig.Id(B, 1)));
    CHECK(rig.fake.killed == (std::vector<int64_t>{4001, 4002}));
}

TEST_CASE("server Force Quit with a Close waiting, a client that goes and a flush", "[server]")
{
    for (const int order : {0, 1, 2})
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.fake.process_of[A] = 4001;
        rig.Window(A, 1, 1, 100, 80);
        rig.Window(A, 2, 2, 100, 80);
        rig.Window(B, 1, 1, 100, 80);
        rig.New(A);
        rig.New(B);
        rig.server.Tick(2000);
        rig.New(B);
        rig.Req(B, 0, W::Pong{1});
        rig.server.Tick(7000);
        REQUIRE(rig.server.Unresponsive(A));
        REQUIRE_FALSE(rig.server.Unresponsive(B));
        const SurfaceId first = rig.Id(A, 1);
        const SurfaceId second = rig.Id(A, 2);
        // Closes wait for a client that is not answering.
        rig.server.RequestClose(first);
        rig.server.RequestClose(second);
        INFO("order " << order);
        if (order == 0)
        {
            // The socket ends, then Force Quit finds nothing.
            rig.server.ClientGone(A);
            CHECK_FALSE(rig.server.ForceQuit(first));
        }
        else if (order == 1)
        {
            CHECK(rig.server.ForceQuit(first));
            CHECK_FALSE(rig.server.ForceQuit(second));
        }
        else
        {
            CHECK(rig.server.ForceQuit(first));
            rig.server.ClientGone(A);
        }
        rig.server.Flush();
        rig.server.Flush();
        CHECK(rig.fake.killed.size() == (order == 0 ? 0u : 1u));
        CHECK(Count(rig.Decode(A), W::Opcode::Close) == 0);
        CHECK_FALSE(rig.server.HasClient(A));
        CHECK(rig.server.HasClient(B));
        // B's windows and a later Close are not disturbed.
        rig.server.RequestClose(rig.Id(B, 1));
        CHECK(Count(rig.New(B), W::Opcode::Close, 1) == 1);
    }
}

TEST_CASE("server Close waits through a recovery while the socket is full, then goes once",
          "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(A, 2, 2, 100, 80);
    rig.New(A);
    rig.server.Tick(2000);
    rig.New(A);
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(A));
    rig.server.RequestClose(rig.Id(A, 1));
    rig.server.RequestClose(rig.Id(A, 2));
    rig.server.RequestClose(rig.Id(A, 1));
    // The client answers while its socket takes nothing.
    rig.fake.capacity[A] = 0;
    rig.Req(A, 0, W::Pong{1});
    REQUIRE_FALSE(rig.server.Unresponsive(A));
    rig.server.SendKeyEnter(rig.Id(A, 1), 0);
    rig.server.Flush();
    CHECK(Count(rig.Decode(A), W::Opcode::Close) == 0);
    rig.fake.capacity.erase(A);
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::Close, 1) == 1);
    CHECK(Count(events, W::Opcode::Close, 2) == 1);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
}

TEST_CASE("server answers the app id and the buffer format of a surface", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.CreateSurface(A, 1);
    CHECK(std::string(rig.server.AppIdOf(rig.Id(A, 1))) == "test");
    CHECK(std::string(rig.server.AppIdOf(9999)) == "");
    CHECK(!rig.server.ArgbOf(rig.Id(A, 1)));
    rig.CreateBuffer(A, 1, 20, 20, W::FormatPremultipliedArgb);
    rig.Attach(A, 1, 1);
    rig.Commit(A, 1);
    CHECK(rig.server.ArgbOf(rig.Id(A, 1)));
    CHECK(!rig.server.ArgbOf(9999));
}

TEST_CASE("server leaves the focus to the policy when a focused window goes", "[server]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(A, 2, 2, 100, 80);
    Seat seat(&rig.policy, false);
    seat.SetOutput(OutputWidth, OutputHeight);
    seat.SetFocus(rig.Id(A, 1));
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    // The server's actions only forget the surface; nothing but the policy picks the next focus.
    rig.server.ApplySeatActions(&seat);
    CHECK(seat.Focus() == 0);
    CHECK(rig.server.FocusedSurface() == 0);
}

// ----------------------------------------------------------------------------------------------
// M40 A2b: a Configure waits outside the queue (design 1.5 rule 10, I7)

namespace
{

std::vector<W::Configure> Configures(const Msgs& messages, uint32_t object)
{
    std::vector<W::Configure> found;
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::Configure && message.object == object)
        {
            found.push_back(message.body.configure);
        }
    }
    return found;
}

} // namespace

TEST_CASE("a Configure goes out at the Flush with the serial it was promised", "[server][configure]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);
    REQUIRE(rig.server.ConfigureSerial(surface) == 1);
    const uint32_t promised = rig.server.Configure(surface, 300, 200, W::StateFocused);
    CHECK(promised == 2);
    // Nothing is queued before the Flush, and the serial only counts once it is.
    CHECK(rig.server.QueuedBytes(A) == 0);
    CHECK(rig.server.ConfigureSerial(surface) == 1);
    const std::vector<W::Configure> sent = Configures(rig.New(A), 1);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].serial == promised);
    CHECK(sent[0].width == 300);
    CHECK(sent[0].height == 200);
    CHECK(sent[0].state == W::StateFocused);
    CHECK(rig.server.ConfigureSerial(surface) == 2);
    // The state bits of M40 D7.
    CHECK(W::StateSnapped == 4);
    rig.server.Configure(surface, 0, 0, W::StateSnapped | W::StateMaximized);
    const std::vector<W::Configure> next = Configures(rig.New(A), 1);
    REQUIRE(next.size() == 1);
    CHECK(next[0].serial == 3);
    CHECK(next[0].state == 6);
}

TEST_CASE("a newer Configure replaces the one that waits and keeps its serial", "[server][configure]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);
    for (uint32_t width = 100; width < 150; ++width)
    {
        CHECK(rig.server.Configure(surface, width, 90, 0) == 2);
    }
    const std::vector<W::Configure> sent = Configures(rig.New(A), 1);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].serial == 2);
    CHECK(sent[0].width == 149);
    CHECK(rig.server.ConfigureSerial(surface) == 2);
    CHECK(rig.server.Configure(surface, 1, 1, 0) == 3);
}

TEST_CASE("a Configure is never appended to a queue that is not empty (I7)", "[server][configure]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);
    // Something is queued and the socket takes nothing.
    rig.fake.capacity[A] = 0;
    rig.server.SendPointerEnter(surface, 1, 1);
    rig.server.Flush();
    const size_t base = rig.server.QueuedBytes(A);
    REQUIRE(base > 0);
    for (uint32_t round = 0; round < 1000; ++round)
    {
        rig.server.Configure(surface, 100 + round, 100, round % 2);
        rig.server.Flush();
        REQUIRE(rig.server.QueuedBytes(A) == base);
    }
    CHECK(rig.server.ConfigureSerial(surface) == 1);
    CHECK(rig.server.HasClient(A));
    // The socket opens: the queue goes first, then one Configure, the newest.
    rig.fake.capacity.erase(A);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 2);
    CHECK(events[0].opcode == W::Opcode::PointerEnter);
    REQUIRE(events[1].opcode == W::Opcode::Configure);
    CHECK(events[1].body.configure.serial == 2);
    CHECK(events[1].body.configure.width == 1099);
    CHECK(events[1].body.configure.state == 1);
}

TEST_CASE("a message half sent is never touched and the Configure comes after it whole",
          "[server][configure]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);
    rig.fake.capacity[A] = 5;
    rig.server.SendPointerEnter(surface, 1, 1);
    rig.server.Flush();
    REQUIRE(rig.server.QueuedBytes(A) > 0);
    rig.server.Configure(surface, 200, 100, 1);
    rig.server.Flush();
    // Seven bytes at a time: every message is whole when it is read.
    for (int round = 0; round < 100 && rig.server.QueuedBytes(A) > 0; ++round)
    {
        rig.fake.capacity[A] = 7;
        rig.server.Flush();
        rig.server.Configure(surface, 200, 100, 1);
    }
    rig.fake.capacity.erase(A);
    rig.server.Flush();
    const Msgs events = rig.Decode(A);
    REQUIRE(!events.empty());
    size_t enters = 0;
    for (const W::Message& message : events)
    {
        enters += message.opcode == W::Opcode::PointerEnter ? 1 : 0;
    }
    CHECK(enters == 1);
    const std::vector<W::Configure> sent = Configures(events, 1);
    REQUIRE(sent.size() >= 2);
    // Serials run on without a gap, and the one sent first is the creation's.
    for (size_t index = 1; index < sent.size(); ++index)
    {
        CHECK(sent[index].serial == sent[index - 1].serial + 1);
    }
    CHECK(sent.back().width == 200);
}

TEST_CASE("1000 sizes, state changes and closes against a full socket keep one Configure in the "
          "queue and whole messages",
          "[server][configure]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.Window(A, 2, 2, 40, 40);
    rig.New(A);
    const SurfaceId first = rig.Id(A, 1);
    const SurfaceId second = rig.Id(A, 2);
    std::mt19937 random(7);
    uint32_t last_first = 0;
    uint32_t last_second = 0;
    rig.fake.capacity[A] = 0;
    for (int round = 0; round < 1000; ++round)
    {
        switch (random() % 5)
        {
        case 0:
            last_first = 100 + static_cast<uint32_t>(random() % 500);
            rig.server.Configure(first, last_first, 90, random() % 8);
            break;
        case 1:
            last_second = 100 + static_cast<uint32_t>(random() % 500);
            rig.server.Configure(second, last_second, 90, random() % 8);
            break;
        case 2:
            rig.server.RequestClose(first);
            break;
        case 3:
            rig.server.RequestClose(second);
            break;
        default:
            rig.fake.capacity[A] = random() % 20;
            break;
        }
        rig.server.Flush();
        // Never more in the queue than the creation's messages and one Configure and Close each.
        REQUIRE(rig.server.QueuedBytes(A) <=
                2 * (W::HeaderSize + sizeof(W::Configure) + W::HeaderSize) + 20);
        REQUIRE(rig.server.HasClient(A));
    }
    rig.fake.capacity.erase(A);
    rig.server.Flush();
    rig.server.Flush();
    const Msgs events = rig.Decode(A);
    const std::vector<W::Configure> one = Configures(events, 1);
    const std::vector<W::Configure> two = Configures(events, 2);
    for (size_t index = 1; index < one.size(); ++index)
    {
        CHECK(one[index].serial == one[index - 1].serial + 1);
    }
    for (size_t index = 1; index < two.size(); ++index)
    {
        CHECK(two[index].serial == two[index - 1].serial + 1);
    }
    if (last_first != 0)
    {
        REQUIRE_FALSE(one.empty());
        CHECK(one.back().width == last_first);
    }
    if (last_second != 0)
    {
        REQUIRE_FALSE(two.empty());
        CHECK(two.back().width == last_second);
    }
}

TEST_CASE("a commit may name a serial that was appended, not one that only waits",
          "[server][configure]")
{
    SECTION("a serial that waits")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.New(A);
        const SurfaceId surface = rig.Id(A, 1);
        const uint32_t promised = rig.server.Configure(surface, 100, 100, 0);
        rig.Commit(A, 1, promised);
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
    SECTION("the same serial once it went out, and an older one")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.New(A);
        const SurfaceId surface = rig.Id(A, 1);
        const uint32_t promised = rig.server.Configure(surface, 100, 100, 0);
        rig.New(A);
        rig.Commit(A, 1, promised);
        rig.Commit(A, 1, 1);
        rig.Commit(A, 1, 0);
        CHECK(rig.server.HasClient(A));
        rig.Commit(A, 1, promised + 1);
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
}

TEST_CASE("a Configure for no window, a popup or a surface that unmapped is not kept",
          "[server][configure]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 40, 40);
    rig.Req(A, 2, W::CreateSurface{W::RolePopup});
    rig.New(A);
    CHECK(rig.server.Configure(99999, 10, 10, 0) == 0);
    CHECK(rig.server.Configure(rig.Id(A, 2), 10, 10, 0) == 0);
    const SurfaceId surface = rig.Id(A, 1);
    REQUIRE(rig.server.Configure(surface, 10, 10, 0) == 2);
    // The window goes before the Configure does: nothing of it is sent.
    rig.Req(A, 1, W::Attach{0});
    rig.Commit(A, 1, 1);
    CHECK_FALSE(rig.server.IsMapped(surface));
    CHECK(Configures(rig.New(A), 1).empty());
    // Once the client has gone, the surface is gone too.
    rig.server.ClientGone(A);
    CHECK(rig.server.Configure(surface, 10, 10, 0) == 0);
}

TEST_CASE("ConfigureWaiting is true while a Configure waits and its client's queue is empty",
          "[server][configure]")
{
    SECTION("until the Flush")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.New(A);
        const SurfaceId surface = rig.Id(A, 1);
        CHECK_FALSE(rig.server.ConfigureWaiting());
        rig.server.Configure(surface, 100, 100, 0);
        CHECK(rig.server.ConfigureWaiting());
        rig.server.Configure(surface, 120, 100, 0);
        CHECK(rig.server.ConfigureWaiting());
        rig.server.Flush();
        CHECK_FALSE(rig.server.ConfigureWaiting());
    }
    SECTION("not while the client's queue is not empty, so the loop wakes by POLLOUT")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.New(A);
        const SurfaceId surface = rig.Id(A, 1);
        rig.fake.capacity[A] = 0;
        rig.server.SendPointerEnter(surface, 1, 1);
        rig.server.Flush();
        REQUIRE(rig.server.QueuedBytes(A) > 0);
        rig.server.Configure(surface, 100, 100, 0);
        CHECK_FALSE(rig.server.ConfigureWaiting());
        rig.server.Flush();
        CHECK_FALSE(rig.server.ConfigureWaiting());
        // The socket takes the queue: the Configure can go.
        rig.fake.capacity.erase(A);
        rig.server.Flush();
        CHECK_FALSE(rig.server.ConfigureWaiting());
        CHECK(Configures(rig.Decode(A), 1).size() == 2);
    }
    SECTION("it is true for one client while another's queue is full")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 40, 40);
        rig.Window(B, 1, 1, 40, 40);
        rig.New(A);
        rig.New(B);
        rig.fake.capacity[A] = 0;
        rig.server.SendPointerEnter(rig.Id(A, 1), 1, 1);
        rig.server.Flush();
        rig.server.Configure(rig.Id(A, 1), 100, 100, 0);
        CHECK_FALSE(rig.server.ConfigureWaiting());
        rig.server.Configure(rig.Id(B, 1), 100, 100, 0);
        CHECK(rig.server.ConfigureWaiting());
    }
    SECTION("not for a doomed client, a popup or a window that unmapped")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 40, 40);
        rig.Req(A, 2, W::CreateSurface{W::RolePopup});
        rig.New(A);
        rig.server.Configure(rig.Id(A, 2), 10, 10, 0);
        CHECK_FALSE(rig.server.ConfigureWaiting());
        rig.server.Configure(rig.Id(A, 1), 100, 100, 0);
        CHECK(rig.server.ConfigureWaiting());
        rig.Req(A, 1, W::Attach{0});
        rig.Commit(A, 1, 1);
        CHECK_FALSE(rig.server.ConfigureWaiting());
        rig.Window(A, 3, 3, 40, 40);
        rig.New(A);
        rig.server.Configure(rig.Id(A, 3), 100, 100, 0);
        CHECK(rig.server.ConfigureWaiting());
        // The socket fails: the client is doomed and nothing is left to send.
        rig.fake.failing.insert(A);
        rig.server.Flush();
        CHECK_FALSE(rig.server.ConfigureWaiting());
        CHECK_FALSE(rig.server.HasClient(A));
    }
}

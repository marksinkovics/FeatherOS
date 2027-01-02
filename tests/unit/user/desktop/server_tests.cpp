#include <catch2/catch_test_macros.hpp>

#include "libc/include/featheros/input.h"
#include "fake_transport.h"
#include "user/desktop/compositor/curtain.h"
#include "user/desktop/compositor/mode_control.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/session/control.h"
#include "user/desktop/session/control_reader.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/desktop/wm/shortcuts.h"
#include "user/graphics/surface.h"
#include "user/ui/file_list.h"
#include "user/ui/semantic.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <thread>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Testing;
namespace UI = FeatherOS::UI;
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
    void WindowRaiseRequested(SurfaceId surface) override
    {
        raised.push_back(surface);
    }
    std::vector<SurfaceId> raised;
    void WindowUnmapping(SurfaceId) override {}
    void WindowUnmapped(SurfaceId surface) override
    {
        m_stack.erase(std::remove(m_stack.begin(), m_stack.end(), surface), m_stack.end());
    }
    void PopupMapped(SurfaceId, int32_t, int32_t, uint32_t, uint32_t) override {}
    void ShellLooked(const W::SetLook& look) override
    {
        looks.push_back(look);
    }
    // The looks the shell sent that differed from the one before, in order.
    std::vector<W::SetLook> looks;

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
    Curtain curtain;
    Server server;
    TestPolicy policy;
    std::map<ClientId, size_t> seen;
    int stale_reads = 0;
    int unmaps_seen = 0;
    int64_t now = 0;
    std::function<void(const G::Surface&)> on_picture;
    // Compositor time's Time messages are left out of what Decode returns unless a test asks.
    bool show_time = false;

    Rig() : curtain(&scene), server(&fake, &scene), policy(&server, &scene)
    {
        scene.SetOutput(OutputWidth, OutputHeight);
        curtain.SetOutput(OutputWidth, OutputHeight);
        server.SetCurtain(&curtain);
        server.SetOutput(OutputWidth, OutputHeight);
        server.SetTheme(3, 1, 0);
        // The older tests fill all 32 places with clients of no role; the limits of M42 A1c1 have
        // tests of their own (RealLimits).
        server.SetClientLimits(0, W::MaxClients);
    }

    void RealLimits()
    {
        server.SetClientLimits(W::ClientsKeptForRoles, W::MaxClientsPerProcess);
    }

    static int64_t ProcessOf(ClientId client)
    {
        return 1000 + client;
    }

    bool Accept(ClientId client)
    {
        const bool service = !without_service && plain.count(client) == 0;
        return server.Accept(client, ProcessOf(client), now, service, user_of(client),
                             real_user_of(client), set_id.count(client) != 0, true);
    }

    // The peer the lock surface is for: `_greeter`, with no Service (JudgeLockSurface). Before
    // Accept.
    void GreeterPeer(ClientId client)
    {
        users[client] = 21;
        plain.insert(client);
    }
    std::set<ClientId> set_id;

    // Force Quit refuses a peer that holds Service or runs as uid 0 or `_greeter` (S7-1): a test
    // that ends a client names it here, or all of them with `without_service`.
    bool without_service = false;
    std::set<ClientId> plain;
    std::map<ClientId, uint32_t> users;
    std::map<ClientId, uint32_t> real_users;
    uint32_t user_of(ClientId client) const
    {
        const auto found = users.find(client);
        return found == users.end() ? 1000 : found->second;
    }
    uint32_t real_user_of(ClientId client) const
    {
        const auto found = real_users.find(client);
        return found == real_users.end() ? user_of(client) : found->second;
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
                if (show_time || message.opcode != W::Opcode::Time)
                {
                    messages.push_back(message);
                }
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

TEST_CASE("server SetFullscreen: a window's request is kept once, a bad one is a protocol error "
          "(T29)",
          "[server][fullscreen]")
{
    SECTION("on, off and the latest wins")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 100, 80);
        const SurfaceId surface = rig.Id(A, 1);
        bool on = true;
        CHECK_FALSE(rig.server.TakeFullscreen(surface, &on));
        rig.Req(A, 1, W::SetFullscreen{1});
        REQUIRE(rig.server.TakeFullscreen(surface, &on));
        CHECK(on);
        CHECK_FALSE(rig.server.TakeFullscreen(surface, &on));
        rig.Req(A, 1, W::SetFullscreen{1});
        rig.Req(A, 1, W::SetFullscreen{0});
        REQUIRE(rig.server.TakeFullscreen(surface, &on));
        CHECK_FALSE(on);
        CHECK_FALSE(rig.server.TakeFullscreen(0, &on));
        CHECK(rig.server.HasClient(A));
    }
    SECTION("a value past 1 is a bad message")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.Req(A, 1, W::SetFullscreen{2});
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
    SECTION("an unknown object is a bad object")
    {
        Rig rig;
        rig.Connect(A);
        rig.CreateSurface(A, 1);
        rig.Req(A, 3, W::SetFullscreen{1});
        ExpectDisconnected(rig, A, W::ErrorCode::BadObject);
    }
    SECTION("a surface that is not a window cannot ask")
    {
        Rig rig;
        rig.Connect(A);
        rig.Req(A, 1, W::CreateSurface{W::RolePopup});
        rig.Req(A, 1, W::SetFullscreen{1});
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
}

TEST_CASE("server SetPointer accepts None, which has no drawing (T29)", "[server][fullscreen]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Req(A, 1, W::SetPointer{static_cast<uint32_t>(W::PointerShape::None)});
    CHECK(rig.server.PointerShapeOf(rig.Id(A, 1)) == static_cast<uint32_t>(W::PointerShape::None));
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
    SECTION("version 2, the last before the shell's messages")
    {
        Rig rig;
        REQUIRE(rig.Accept(A));
        rig.Send(A, HelloBytes(W::Magic, 2));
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

// M42 A1a, I1 and I13: no process holds a role yet, so each request that needs one ends the
// connection with NotPermitted and changes nothing.
TEST_CASE("server: a request that needs a role is NotPermitted", "[server]")
{
    const auto privileged = [](W::Opcode opcode, uint32_t object, const Bytes& body)
    {
        return Raw(static_cast<uint16_t>(opcode), static_cast<uint16_t>(8 + body.size()), object,
                   body);
    };
    const std::vector<std::pair<const char*, Bytes>> cases = {
        {"ShellAttach", Make(0, W::ShellAttach{0})},
        {"ShellAction", Make(0, W::ShellAction{W::ActionActivate, 1, 1, 0})},
        {"SetIconRect", Make(0, W::SetIconRect{1, 0, 0, 10, 10})},
        {"SetLook", Make(0, W::SetLook{0, 0, 0, 4, 24, 0, 0})},
        {"RegisterShortcut", Make(0, W::RegisterShortcut{1, 57, 0, 0})},
        {"AppMenuChoose", Make(0, W::AppMenuChoose{1, 1, 1})},
        {"SetLayer on a surface of the client", Make(1, W::SetLayer{})},
        {"SetLayer on a number it has none of", Make(77, W::SetLayer{})},
        {"ShellFocus", Make(1, W::ShellFocus{1})},
        {"SettingSet", privileged(W::Opcode::SettingSet, 0, Bytes(516, 0))},
        {"SettingValue", privileged(W::Opcode::SettingValue, 0, Bytes(516, 0))},
        {"AccessAttach", Make(0, W::AccessAttach{W::AccessAttachTree})},
        {"AccessQuery", Make(0, W::AccessQuery{})},
        {"AccessAction", privileged(W::Opcode::AccessAction, 0, Bytes(280, 0))},
        {"AccessHighlight", Make(0, W::AccessHighlight{})},
    };
    // What the client calls itself decides nothing (D10, I1).
    for (const char* name : {"test", "shell", "settings", "uitest", "desktop", "compositor"})
    {
        for (const auto& entry : cases)
        {
            INFO(entry.first << " as " << name);
            Rig fresh;
            REQUIRE(fresh.Accept(A));
            W::Hello hello = {};
            hello.magic = W::Magic;
            hello.version = W::Version;
            W::CopyString(hello.app_id, W::AppIdLength, name);
            fresh.Req(A, 0, hello);
            fresh.New(A);
            fresh.CreateSurface(A, 1);
            fresh.Send(A, entry.second);
            ExpectDisconnected(fresh, A, W::ErrorCode::NotPermitted);
            ExpectNothingLeft(fresh);
        }
    }
    SECTION("before the hello it is still the hello that is missing")
    {
        Rig rig;
        REQUIRE(rig.Accept(A));
        rig.Send(A, Make(0, W::ShellAttach{0}));
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
    SECTION("an app's notification with no text is a bad message, not a missing role")
    {
        Rig fresh;
        fresh.Connect(A);
        fresh.Send(A, Make(0, W::Notify{}));
        ExpectDisconnected(fresh, A, W::ErrorCode::BadMessage);
    }
    SECTION("a request that is not privileged is checked first by the decoder")
    {
        Rig rig;
        rig.Connect(A);
        rig.Send(A, Raw(static_cast<uint16_t>(W::Opcode::ShellAttach), 8, 0));
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
}

// Every request M42 and Y2 added, with an empty body, as a client with no role sends it: the
// ones that need a role are NotPermitted (the reader's four of 56 to 66), the rest are served (an
// app's replies, events and announcements need none) or a bad message. Nothing is left behind.
TEST_CASE("server: every request of M42 and Y2 is NotPermitted or BadMessage", "[server]")
{
    const std::vector<W::Opcode> privileged = {
        W::Opcode::SetLayer,         W::Opcode::ShellFocus,    W::Opcode::RegisterShortcut,
        W::Opcode::ShellAttach,      W::Opcode::ShellAction,   W::Opcode::SetIconRect,
        W::Opcode::SetLook,          W::Opcode::AppMenuChoose, W::Opcode::SettingSet,
        W::Opcode::SettingValue,     W::Opcode::AccessAttach,  W::Opcode::AccessQuery,
        W::Opcode::AccessAction,     W::Opcode::AccessHighlight,  W::Opcode::Advance,
        W::Opcode::Capture,          W::Opcode::InjectKey,     W::Opcode::InjectPointer,
        W::Opcode::TasksAttach,      W::Opcode::SetGuarded,       W::Opcode::ModesGet,
        W::Opcode::ModeSet,          W::Opcode::ModeAnswer,
    };
    size_t covered = 0;
    for (uint32_t number = 0; number < 0x10000; ++number)
    {
        const W::Layout* layout = W::FindLayout(static_cast<uint16_t>(number));
        if (layout == nullptr || layout->direction != W::Direction::Requests || number < 16)
        {
            continue;
        }
        INFO(number);
        ++covered;
        // Served: an empty body is "no flags" (A1e1), a list of no items begun, a state of an item
        // no list has (A1e2), a clipboard chunk of no bytes or a get with no keyboard (S2), a request to leave full
        // screen (F1a); each from any client.
        if (layout->opcode == W::Opcode::SetAppFlags || layout->opcode == W::Opcode::MenuBegin ||
            layout->opcode == W::Opcode::MenuState || layout->opcode == W::Opcode::ClipboardSet ||
            layout->opcode == W::Opcode::ClipboardGet || layout->opcode == W::Opcode::AccessNode ||
            layout->opcode == W::Opcode::AccessChildren ||
            layout->opcode == W::Opcode::AccessString || layout->opcode == W::Opcode::AccessRange ||
            layout->opcode == W::Opcode::AccessDone || layout->opcode == W::Opcode::AccessEvent ||
            layout->opcode == W::Opcode::AccessAnnounce || layout->opcode == W::Opcode::Wait ||
            layout->opcode == W::Opcode::SetFullscreen || layout->opcode == W::Opcode::DragCancel)
        {
            continue;
        }
        const bool needs_role =
            std::find(privileged.begin(), privileged.end(), layout->opcode) != privileged.end();
        for (const uint32_t object : {0U, 1U, 99U})
        {
            // A drag accept of zeros on a surface refuses a drag that is not there, and drag types
            // of zeros declare none.
            if ((layout->object == W::ObjectRule::None) != (object == 0) ||
                ((layout->opcode == W::Opcode::DragAccept ||
                  layout->opcode == W::Opcode::DragTypes) &&
                 object == 1))
            {
                continue;
            }
            Rig rig;
            rig.Connect(A);
            rig.CreateSurface(A, 1);
            rig.Send(A, Raw(static_cast<uint16_t>(number),
                            static_cast<uint16_t>(8 + layout->body_size), object,
                            Bytes(layout->body_size, 0)));
            const bool stranger =
                layout->opcode == W::Opcode::DragAccept || layout->opcode == W::Opcode::DragTypes ||
                layout->opcode == W::Opcode::RaiseWindow;
            ExpectDisconnected(rig, A,
                               needs_role ? W::ErrorCode::NotPermitted
                               : stranger ? W::ErrorCode::BadObject
                                          : W::ErrorCode::BadMessage);
            ExpectNothingLeft(rig);
        }
    }
    // 16 to 20, 21 to 32, 33, 34, 35, 36, 37 to 39, 42, 43, 44, 45 to 47 and 56 to 66, 67 to 69, 70.
    CHECK(covered == 5 + 9 + 3 + 2 + 1 + 3 + 2 + 3 + 11 + 2 + 1 + 1 + 3 + 1);
    CHECK(privileged.size() == 23);

    SECTION("a descriptor with a privileged request is a bad descriptor, and is closed once")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(4096);
        rig.Send(A, Make(0, W::ShellAttach{0}), {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
        CHECK(rig.fake.double_closes == 0);
    }
    SECTION("the same with a descriptor beside a request that is not served")
    {
        Rig rig;
        rig.Connect(A);
        const int descriptor = rig.fake.Open(4096);
        rig.Send(A, Make(0, W::SetAppFlags{1}), {descriptor});
        ExpectDisconnected(rig, A, W::ErrorCode::BadDescriptor);
        ExpectNothingLeft(rig);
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
        rig.Req(A, 1, W::CreateSurface{5});
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
        Rig other;
        other.Connect(A);
        other.CreateSurface(A, 1);
        other.Req(A, 1, W::SetPointer{0});
        ExpectDisconnected(other, A, W::ErrorCode::BadMessage);
        Rig third;
        third.Connect(A);
        third.CreateSurface(A, 1);
        third.Req(A, 1, W::SetPointer{15});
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
    SECTION("160 buffers in all, 32 of them kept for the shell (1.3)")
    {
        Rig rig;
        for (ClientId client = 1; client <= 8; ++client)
        {
            rig.Connect(client);
            for (uint32_t number = 1; number <= 16; ++number)
            {
                rig.CreateBuffer(client, number, 1, 1);
            }
        }
        CHECK(rig.server.TotalBuffers() == 128);
        rig.Connect(9);
        rig.CreateBuffer(9, 1, 1, 1);
        ExpectDisconnected(rig, 9, W::ErrorCode::LimitExceeded);
        CHECK(rig.server.TotalBuffers() == 128);
        CHECK(rig.server.ClientCount() == 8);
        // A client's end gives its share back.
        rig.server.ClientGone(1);
        CHECK(rig.server.TotalBuffers() == 112);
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
    CHECK(p.rig.server.SurfaceAt(x + 95, y + 51) == popup);
    CHECK(p.rig.server.SurfaceAt(x + 96, y + 51) != popup);
    CHECK(p.rig.server.SurfaceAt(x + 95, y + 52) != popup);
    CHECK(p.rig.server.SurfaceAt(x + 3, y + 4) != popup);
    CHECK(p.rig.server.SurfaceAt(x + 4, y + 3) != popup);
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
    SECTION("a tooltip for a tooltip, and itself")
    {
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
        for (const uint32_t side : {0U, 7U, 0xFFFFFFFFU})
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
        for (const uint32_t role : {0U, 5U, 16U, 0xFFFFFFFFU})
        {
            fails(W::ErrorCode::BadMessage,
                  [role](PopupRig& p) { p.Create(A, 2, role); });
        }
    }
    SECTION("a layer without the shell role")
    {
        fails(W::ErrorCode::NotPermitted, [](PopupRig& p) { p.Create(A, 2, W::RoleLayer); });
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

TEST_CASE("popup chains: a child of a popup opens, spares its ancestors and ends with them",
          "[server][popup]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.rig.New(A);
    Place child;
    child.parent = 2;
    child.side = W::SideRight;
    p.Popup(A, 2, 2, 40, 40);

    SECTION("it is placed from its parent, above it, and a sibling replaces it alone")
    {
        p.Popup(A, 3, 3, 40, 40, child);
        REQUIRE(p.Mapped(A, 2));
        REQUIRE(p.Mapped(A, 3));
        int32_t x = 0;
        int32_t y = 0;
        int32_t child_x = 0;
        int32_t child_y = 0;
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 2), &x, &y));
        REQUIRE(p.rig.server.SurfaceOrigin(p.Id(A, 3), &child_x, &child_y));
        CHECK(child_x == x + 10 + 50 + 3);
        CHECK(child_y == y + 20);
        CHECK(p.rig.server.SurfaceAt(child_x, child_y) == p.Id(A, 3));
        CHECK(p.rig.server.PopupOwnerOf(p.Id(A, 3)) == p.Id(A, 1));
        p.Popup(A, 4, 4, 40, 40, child);
        CHECK(p.Mapped(A, 2));
        CHECK(p.Ended(A, 3));
        CHECK(p.Mapped(A, 4));
        // A new popup of the window ends the whole chain.
        p.Popup(A, 5, 5, 40, 40);
        CHECK(p.Ended(A, 2));
        CHECK(p.Ended(A, 4));
        CHECK(p.Mapped(A, 5));
    }
    SECTION("a press outside ends every level, children first")
    {
        p.Popup(A, 3, 3, 40, 40, child);
        p.rig.New(A);
        p.Click(Desk);
        const Msgs events = p.rig.New(A);
        std::vector<uint32_t> ended;
        for (const W::Message& message : events)
        {
            if (message.opcode == W::Opcode::PopupDone)
            {
                ended.push_back(message.object);
            }
        }
        CHECK(ended == std::vector<uint32_t>{3, 2});
        CHECK(!p.Mapped(A, 2));
        CHECK(!p.Mapped(A, 3));
    }
    SECTION("destroying the parent ends the child")
    {
        p.Popup(A, 3, 3, 40, 40, child);
        p.rig.Bare(A, W::Opcode::DestroySurface, 2);
        p.Settle();
        CHECK(p.Ended(A, 3));
        CHECK(!p.Mapped(A, 3));
    }
    SECTION("an ended popup as parent ends the child at once")
    {
        p.Click(Desk);
        p.rig.New(A);
        p.Popup(A, 3, 3, 40, 40, child);
        CHECK(p.Ended(A, 3));
        CHECK(!p.Mapped(A, 3));
        CHECK(Done(p.rig.New(A), 3) == 1);
    }
    SECTION("the depth is bounded")
    {
        static_assert(W::MaxPopupDepth == 4);
        for (uint32_t number = 3; number <= 6; ++number)
        {
            child.parent = number - 1;
            p.Popup(A, number, number, 40, 40, child);
        }
        CHECK(p.Mapped(A, 5));
        CHECK(p.Ended(A, 6));
        CHECK(!p.Mapped(A, 6));
        CHECK(p.rig.server.HasClient(A));
    }
    SECTION("another client's popup is no parent")
    {
        p.Create(B, 2, RolePopup);
        p.PlaceAt(B, 2, child);
        ExpectDisconnected(p.rig, B, W::ErrorCode::BadObject);
        CHECK(p.Mapped(A, 2));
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

TEST_CASE("server RaiseWindow: only a client that has the focus raises its own mapped window",
          "[server][raise]")
{
    PopupRig p;
    p.rig.Connect(A);
    p.rig.Connect(B);
    p.rig.Window(A, 1, 1, 300, 200);
    p.rig.Window(A, 2, 2, 300, 200);
    p.rig.Window(B, 1, 1, 200, 200);
    p.Settle();
    const auto raise = [&](ClientId client, uint32_t window, uint32_t reserved = 0)
    { p.rig.Req(client, 0, W::RaiseWindow{window, reserved}); };

    SECTION("a client without the focus is ignored")
    {
        p.seat.SetFocus(p.rig.Id(B, 1));
        p.Settle();
        raise(A, 2);
        CHECK(p.rig.policy.raised.empty());
        CHECK(p.rig.server.HasClient(A));
    }
    SECTION("the focused client raises its other window")
    {
        p.FocusA();
        raise(A, 2);
        REQUIRE(p.rig.policy.raised.size() == 1);
        CHECK(p.rig.policy.raised[0] == p.rig.Id(A, 2));
    }
    SECTION("another client's window number is a bad object, not a window of the asker")
    {
        p.FocusA();
        raise(A, 7);
        ExpectDisconnected(p.rig, A, W::ErrorCode::BadObject);
        CHECK(p.rig.policy.raised.empty());
    }
    SECTION("a reserved word that is not 0 is a bad message")
    {
        p.FocusA();
        raise(A, 2, 1);
        ExpectDisconnected(p.rig, A, W::ErrorCode::BadMessage);
    }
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
    rig.without_service = true;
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
    CHECK_FALSE(rig.server.ForceQuitWindow(other));
    CHECK(rig.fake.kills.empty());
    CHECK(rig.server.HasClient(B));
    CHECK_FALSE(rig.server.ForceQuitWindow(0));
    CHECK_FALSE(rig.server.ForceQuitWindow(9999));
    CHECK(rig.fake.kills.empty());

    const SurfaceId second = rig.Id(A, 2);
    CHECK(rig.server.ForceQuitWindow(second));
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
    CHECK_FALSE(rig.server.ForceQuitWindow(second));
    CHECK(rig.fake.kills.size() == 1);
}

TEST_CASE("server Force Quit names the process by the connection and by nothing a client sent",
          "[server]")
{
    Rig rig;
    rig.without_service = true;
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
    CHECK(rig.server.ForceQuitWindow(rig.Id(A, 1)));
    CHECK(rig.fake.kills == std::vector<ClientId>{A});
    CHECK(rig.fake.killed == std::vector<int64_t>{4001});
    // B is untouched, and its own request names B's process.
    CHECK(rig.server.HasClient(B));
    CHECK(rig.server.ForceQuitWindow(rig.Id(B, 1)));
    CHECK(rig.fake.killed == (std::vector<int64_t>{4001, 4002}));
}

TEST_CASE("server Force Quit with a Close waiting, a client that goes and a flush", "[server]")
{
    for (const int order : {0, 1, 2})
    {
        Rig rig;
        rig.without_service = true;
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
            CHECK_FALSE(rig.server.ForceQuitWindow(first));
        }
        else if (order == 1)
        {
            CHECK(rig.server.ForceQuitWindow(first));
            CHECK_FALSE(rig.server.ForceQuitWindow(second));
        }
        else
        {
            CHECK(rig.server.ForceQuitWindow(first));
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
// T5, M42 A1c1: roles come from `desktop`'s grant by the connection's process, asked at each
// request (I1, I13); connections are kept for role holders and capped per process (I24); Force
// Quit never reaches a process with a role (I5); EndClients reaches every client.

namespace
{

namespace S = FeatherOS::Desktop::Session;

S::Grant GrantFor(uint64_t process, uint32_t roles, const char* app = "granted")
{
    S::Grant grant = {};
    grant.process_low = static_cast<uint32_t>(process);
    grant.process_high = static_cast<uint32_t>(process >> 32);
    grant.roles = roles;
    std::strncpy(grant.app_id, app, sizeof(grant.app_id) - 1);
    return grant;
}

// A connection of `process` that greeted as `name`.
void ConnectAs(Rig& rig, ClientId client, int64_t process, const char* name = "test",
               bool service = true, uint32_t user = 1000, uint32_t real_user = 1000,
               bool set_id = false, bool credentials = true)
{
    REQUIRE(
        rig.server.Accept(client, process, rig.now, service, user, real_user, set_id, credentials));
    W::Hello hello = {};
    hello.magic = W::Magic;
    hello.version = W::Version;
    W::CopyString(hello.app_id, W::AppIdLength, name);
    rig.Req(client, 0, hello);
    rig.New(client);
}

// The error code the client was ended with, 0 when it is still there.
uint32_t EndedWith(Rig& rig, ClientId client)
{
    const Msgs events = rig.New(client);
    if (rig.server.HasClient(client))
    {
        return 0;
    }
    REQUIRE(!events.empty());
    REQUIRE(events.back().opcode == W::Opcode::Error);
    return events.back().body.error.code;
}

constexpr uint32_t NotPermitted = static_cast<uint32_t>(W::ErrorCode::NotPermitted);
constexpr uint32_t BadMessage = static_cast<uint32_t>(W::ErrorCode::BadMessage);

} // namespace

TEST_CASE("server T5: a role is the grant of the connection's process and nothing a client says",
          "[server][roles]")
{
    const Bytes attach = Make(0, W::ShellAttach{0});
    const Bytes access = Make(0, W::AccessAttach{W::AccessAttachTree});

    SECTION("no grant, whatever the Hello says")
    {
        for (const char* name : {"shell", "desktop", "settings", "assistive", "uitest"})
        {
            Rig rig;
            ConnectAs(rig, A, 4001, name);
            rig.Send(A, attach);
            CHECK(EndedWith(rig, A) == NotPermitted);
        }
    }
    SECTION("the grant of the process, not of the name it greeted with")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell, "shell")));
        // Another process that says it is the shell.
        ConnectAs(rig, B, 4002, "shell");
        rig.Send(B, attach);
        CHECK(EndedWith(rig, B) == NotPermitted);
        // The granted process, under any name, holds the role: its attach is served.
        ConnectAs(rig, A, 4001, "something else");
        CHECK(rig.server.RolesOf(A) == S::RoleShell);
        rig.Send(A, attach);
        CHECK(EndedWith(rig, A) == 0);
        CHECK(rig.server.ShellClient() == A);
    }
    SECTION("the shell and the reader need the peer's Service right as well as the grant")
    {
        const struct
        {
            uint32_t role;
            Bytes request;
        } roles[] = {{S::RoleShell, attach}, {S::RoleAssistive, access}};
        for (const auto& entry : roles)
        {
            Rig granted_only;
            REQUIRE(granted_only.server.GrantRole(GrantFor(4001, entry.role)));
            ConnectAs(granted_only, A, 4001, "test", false);
            CHECK(granted_only.server.RolesOf(A) == 0);
            granted_only.Send(A, entry.request);
            CHECK(EndedWith(granted_only, A) == NotPermitted);

            Rig service_only;
            ConnectAs(service_only, A, 4002, "test", true);
            CHECK(service_only.server.RolesOf(A) == 0);
            service_only.Send(A, entry.request);
            CHECK(EndedWith(service_only, A) == NotPermitted);

            Rig both;
            REQUIRE(both.server.GrantRole(GrantFor(4001, entry.role)));
            ConnectAs(both, A, 4001, "test", true);
            CHECK(both.server.RolesOf(A) == entry.role);
        }
    }
    SECTION("a layer surface of a granted shell without Service is refused")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        ConnectAs(rig, A, 4001, "test", false);
        rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the roles of an app need no Service: settings and the lock stay by the grant")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleSettings)));
        ConnectAs(rig, A, 4003, "test", false);
        CHECK(rig.server.RolesOf(A) == S::RoleSettings);
    }
    SECTION("each role opens its own requests")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        REQUIRE(rig.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
        REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleSettings)));
        const std::vector<std::pair<uint32_t, Bytes>> cases = {
            {S::RoleShell, attach}, {S::RoleAssistive, access}};
        for (const auto& entry : cases)
        {
            for (const int64_t process : {4001, 4002, 4003, 4004})
            {
                Rig fresh;
                REQUIRE(fresh.server.GrantRole(GrantFor(4001, S::RoleShell)));
                REQUIRE(fresh.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
                REQUIRE(fresh.server.GrantRole(GrantFor(4003, S::RoleSettings)));
                ConnectAs(fresh, A, process);
                const bool holds = fresh.server.RolesOf(A) == entry.first;
                fresh.Send(A, entry.second);
                CHECK(EndedWith(fresh, A) == (holds ? 0 : NotPermitted));
            }
        }
    }
    SECTION("the settings relay: SettingSet is the Settings role's, SettingValue the Shell's")
    {
        const Bytes ask = Make(0, W::SettingSet{1, {'m', 'o', 't', 'i', 'o', 'n'}});
        const Bytes value = Make(0, W::SettingValue{0, {'m', 'o', 't', 'i', 'o', 'n', '=', 'o', 'n'}});
        const std::vector<std::pair<int64_t, uint32_t>> held = {
            {4001, S::RoleShell},
            {4002, S::RoleSettings},
            {4003, S::RoleAssistive},
            {4004, 0},
        };
        for (const auto& [process, roles] : held)
        {
            for (const bool is_ask : {true, false})
            {
                INFO(process << (is_ask ? " asks" : " answers"));
                Rig fresh;
                for (const auto& [granted, role] : held)
                {
                    if (role != 0)
                    {
                        REQUIRE(fresh.server.GrantRole(GrantFor(granted, role)));
                    }
                }
                ConnectAs(fresh, A, process);
                fresh.Send(A, is_ask ? ask : value);
                const uint32_t needed = is_ask ? S::RoleSettings : S::RoleShell;
                CHECK(EndedWith(fresh, A) == ((roles & needed) != 0 ? 0 : NotPermitted));
                CHECK(fresh.server.SettingsPending() == ((roles & needed) != 0 && is_ask ? 1U : 0U));
            }
        }
    }
    SECTION("the display's modes are the Settings role's, and a trial is undone at its time")
    {
        class Display final : public FeatherOS::Desktop::ModeControl
        {
        public:
            size_t Modes(W::ModeEntry* out, size_t capacity) override
            {
                out[0] = {1024, 768};
                out[1] = {800, 600};
                return capacity < 2 ? capacity : 2;
            }
            bool Changeable() override
            {
                return true;
            }
            W::ModeEntry Current() override
            {
                return m_current;
            }
            bool Apply(uint32_t width, uint32_t height) override
            {
                m_current = {width, height};
                return true;
            }
            W::ModeEntry m_current = {1024, 768};
        };
        Display display;
        for (const int64_t process : {4001, 4003})
        {
            Rig rig;
            REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
            REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleSettings)));
            rig.server.SetModeControl(&display);
            ConnectAs(rig, A, process);
            rig.Send(A, Make(0, W::ModeSet{800, 600}));
            CHECK(EndedWith(rig, A) == (process == 4003 ? 0 : NotPermitted));
        }
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleSettings)));
        rig.server.SetModeControl(&display);
        display.m_current = {1024, 768};
        ConnectAs(rig, A, 4003);
        rig.New(A);
        const auto status = [&]
        {
            for (const W::Message& message : rig.New(A))
            {
                if (message.opcode == W::Opcode::ModeResult)
                {
                    return message.body.mode_result.status;
                }
            }
            return uint32_t{0};
        };
        rig.server.Tick(1000);
        rig.Send(A, Make(0, W::ModeSet{1, 1}));
        CHECK(status() == W::ModeRefused);
        rig.Send(A, Make(0, W::ModeSet{800, 600}));
        CHECK(status() == W::ModeTrial);
        CHECK(display.m_current.width == 800);
        CHECK(rig.server.NextDeadline() >= 0);
        rig.server.Tick(1000 + W::ModeConfirmMs - 1);
        CHECK(status() == 0);
        rig.server.Tick(1000 + W::ModeConfirmMs);
        CHECK(status() == W::ModeReverted);
        CHECK(display.m_current.width == 1024);
        rig.Send(A, Make(0, W::ModeSet{800, 600}));
        CHECK(status() == W::ModeTrial);
        rig.Send(A, Make(0, W::ModeAnswer{1}));
        CHECK(status() == W::ModeKept);
        rig.Send(A, Raw(static_cast<uint16_t>(W::Opcode::ModesGet), 8, 0, Bytes{}));
        bool listed = false;
        for (const W::Message& message : rig.New(A))
        {
            if (message.opcode == W::Opcode::Modes)
            {
                listed = true;
                CHECK(message.body.modes.count == 2);
                CHECK(message.body.modes.width == 800);
                CHECK((message.body.modes.flags & W::ModesChangeable) != 0);
            }
        }
        CHECK(listed);
    }
    SECTION("requests 56 to 59 are the reader's, 60 to 66 need no role")
    {
        size_t covered = 0;
        for (uint32_t number = 56; number <= 66; ++number)
        {
            const W::Layout* layout = W::FindLayout(static_cast<uint16_t>(number));
            REQUIRE(layout != nullptr);
            ++covered;
            for (const int64_t process : {4001, 4002, 4003, 4004})
            {
                INFO(number << " from " << process);
                Rig fresh;
                REQUIRE(fresh.server.GrantRole(GrantFor(4001, S::RoleShell)));
                REQUIRE(fresh.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
                REQUIRE(fresh.server.GrantRole(GrantFor(4003, S::RoleSettings)));
                ConnectAs(fresh, A, process);
                fresh.Send(A, Raw(static_cast<uint16_t>(number),
                                  static_cast<uint16_t>(8 + layout->body_size),
                                  layout->object == W::ObjectRule::None ? 0 : 1,
                                  Bytes(layout->body_size, 0)));
                // A string of kind 0 is no string.
                uint32_t expected = number == 62 ? BadMessage : 0;
                if (number <= 59)
                {
                    // A reader that has not attached may attach, and nothing else.
                    expected = process != 4002 ? NotPermitted
                               : number == 56  ? 0
                               : number == 57  ? BadMessage
                                               : NotPermitted;
                }
                CHECK(EndedWith(fresh, A) == expected);
            }
        }
        CHECK(covered == 11);
    }
    SECTION("a layer surface needs the shell role")
    {
        for (const int64_t process : {4001, 4002, 4003})
        {
            Rig rig;
            REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
            REQUIRE(rig.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
            ConnectAs(rig, A, process);
            rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
            CHECK(EndedWith(rig, A) == (process == 4001 ? 0 : NotPermitted));
        }
    }
}

TEST_CASE("server T5: the role is asked at each request, never kept from the accept",
          "[server][roles]")
{
    const Bytes attach = Make(0, W::ShellAttach{0});

    SECTION("a grant that comes after the connection counts")
    {
        Rig rig;
        ConnectAs(rig, A, 4001);
        CHECK(rig.server.RolesOf(A) == 0);
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        CHECK(rig.server.RolesOf(A) == S::RoleShell);
        rig.Send(A, attach);
        CHECK(EndedWith(rig, A) == 0);
    }
    SECTION("a revoked role is gone on the open connection")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        ConnectAs(rig, A, 4001);
        rig.Window(A, 1, 1, 40, 40);
        CHECK(rig.server.RolesOf(A) == S::RoleShell);
        rig.server.RevokeRole(4001);
        CHECK(rig.server.RolesOf(A) == 0);
        // The connection and its window stay: only the privilege goes.
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.IsMapped(rig.Id(A, 1)));
        rig.Send(A, attach);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("a revoke of another process changes nothing")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        ConnectAs(rig, A, 4001);
        rig.server.RevokeRole(4002);
        rig.server.RevokeRole(0);
        CHECK(rig.server.RolesOf(A) == S::RoleShell);
    }
    SECTION("two shells: the second grant is refused and its process has no role")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        CHECK(!rig.server.GrantRole(GrantFor(4002, S::RoleShell)));
        CHECK(!rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        ConnectAs(rig, B, 4002);
        CHECK(rig.server.RolesOf(B) == 0);
        rig.Send(B, attach);
        CHECK(EndedWith(rig, B) == NotPermitted);
        // A new shell can be granted once the old one is revoked.
        rig.server.RevokeRole(4001);
        CHECK(rig.server.GrantRole(GrantFor(4002, S::RoleShell)));
    }
    SECTION("a grant that is not valid changes nothing")
    {
        Rig rig;
        S::Grant grant = GrantFor(4001, S::RoleShell | S::RoleLock);
        CHECK(!rig.server.GrantRole(grant));
        grant = GrantFor(0, S::RoleShell);
        CHECK(!rig.server.GrantRole(grant));
        ConnectAs(rig, A, 4001);
        CHECK(rig.server.RolesOf(A) == 0);
    }
    SECTION("a connection the kernel named no process for has no role")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        ConnectAs(rig, A, 0);
        CHECK(rig.server.RolesOf(A) == 0);
        ConnectAs(rig, B, -1);
        CHECK(rig.server.RolesOf(B) == 0);
    }
}

TEST_CASE("server T5: the Shell and Reader roles need the peer's Service right beside the grant",
          "[server][roles]")
{
    const Bytes attach = Make(0, W::ShellAttach{0});
    const Bytes access = Make(0, W::AccessAttach{W::AccessAttachTree});

    SECTION("a grant without Service gives no role")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        REQUIRE(rig.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
        ConnectAs(rig, A, 4001, "shell", false);
        ConnectAs(rig, B, 4002, "reader", false);
        CHECK(rig.server.RolesOf(A) == 0);
        CHECK(rig.server.RolesOf(B) == 0);
        rig.Send(A, attach);
        CHECK(EndedWith(rig, A) == NotPermitted);
        CHECK(rig.server.ShellClient() == 0);
    }
    SECTION("Service without a grant gives no role")
    {
        Rig rig;
        ConnectAs(rig, A, 4001, "shell", true);
        CHECK(rig.server.RolesOf(A) == 0);
        rig.Send(A, attach);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the grant and Service together give the role")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        REQUIRE(rig.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
        ConnectAs(rig, A, 4001, "shell", true);
        ConnectAs(rig, B, 4002, "reader", true);
        CHECK(rig.server.RolesOf(A) == S::RoleShell);
        CHECK(rig.server.RolesOf(B) == S::RoleAssistive);
        rig.Send(A, attach);
        CHECK(EndedWith(rig, A) == 0);
        CHECK(rig.server.ShellClient() == A);
    }
    SECTION("a process's connections are each judged by their own peer credentials")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        ConnectAs(rig, A, 4001, "shell", false);
        ConnectAs(rig, B, 4001, "shell", true);
        CHECK(rig.server.RolesOf(A) == 0);
        CHECK(rig.server.RolesOf(B) == S::RoleShell);
    }
    SECTION("an app's role is not the Service test's: apps have no Service")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleSettings)));
        ConnectAs(rig, A, 4003, "settings", false);
        CHECK(rig.server.RolesOf(A) == S::RoleSettings);
    }
    SECTION("the room kept for roles is for holders with Service")
    {
        Rig rig;
        rig.server.SetClientLimits(2, 8);
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        REQUIRE(rig.server.Accept(1, 5001, rig.now, false));
        const size_t room = W::MaxClients - 2;
        for (size_t index = 1; index < room; ++index)
        {
            REQUIRE(rig.server.Accept(static_cast<ClientId>(100 + index),
                                      static_cast<int64_t>(6000 + index), rig.now, false));
        }
        CHECK(!rig.server.Accept(90, 4001, rig.now, false));
        CHECK(rig.server.Accept(91, 4001, rig.now, true));
    }
}

TEST_CASE("server T5: EndClients asks every client that greeted to quit, windows or not",
          "[server][roles]")
{
    Rig rig;
    ConnectAs(rig, A, 4001);
    ConnectAs(rig, B, 4002);
    rig.Window(B, 1, 1, 40, 40);
    // One that has not said Hello yet gets nothing.
    REQUIRE(rig.server.Accept(3, 4003, rig.now, true));
    rig.New(A);
    rig.New(B);
    rig.server.EndClients();
    rig.server.Flush();
    for (const ClientId client : {A, B})
    {
        const Msgs events = rig.New(client);
        REQUIRE(Count(events, W::Opcode::QuitRequested) == 1);
        for (const W::Message& event : events)
        {
            if (event.opcode == W::Opcode::QuitRequested)
            {
                CHECK(event.object == 0);
            }
        }
        CHECK(rig.server.HasClient(client));
    }
    CHECK(rig.New(3).empty());
    CHECK(rig.server.HasClient(3));
}

TEST_CASE("server T8: QuitRefuse is taken once for each request, in time", "[server][roles]")
{
    Rig rig;
    ConnectAs(rig, A, 4001);
    ConnectAs(rig, B, 4002);
    rig.server.EndClients();
    std::vector<uint64_t> refused;
    rig.Bare(A, W::Opcode::QuitRefuse, 0);
    rig.server.TakeQuitRefusals(&refused);
    CHECK(refused == std::vector<uint64_t>{4001});
    CHECK(rig.server.HasClient(A));
    // Twice.
    rig.Bare(A, W::Opcode::QuitRefuse, 0);
    CHECK_FALSE(rig.server.HasClient(A));
    // Late: nothing happens, and the connection stays.
    rig.now += QuitRefuseMs + 1;
    rig.server.Tick(rig.now);
    rig.Bare(B, W::Opcode::QuitRefuse, 0);
    rig.server.TakeQuitRefusals(&refused);
    CHECK(refused.empty());
    CHECK(rig.server.HasClient(B));
    // Unasked.
    rig.server.EndCancelled(4002);
    ConnectAs(rig, 3, 4003);
    rig.Bare(3, W::Opcode::QuitRefuse, 0);
    CHECK_FALSE(rig.server.HasClient(3));
}

TEST_CASE("server T5: a client that greets after EndClients is asked to quit when it does",
          "[server][roles]")
{
    Rig rig;
    ConnectAs(rig, A, 4001);
    // Accepted, at its gate or not yet greeted when the end began; and one that comes later.
    REQUIRE(rig.server.Accept(3, 4003, rig.now, true));
    rig.server.EndClients();
    rig.server.Flush();
    CHECK(rig.New(3).empty());
    W::Hello hello = {};
    hello.magic = W::Magic;
    hello.version = W::Version;
    W::CopyString(hello.app_id, W::AppIdLength, "late");
    rig.Req(3, 0, hello);
    rig.server.Flush();
    const Msgs greeted = rig.New(3);
    CHECK(Count(greeted, W::Opcode::Welcome) == 1);
    CHECK(Count(greeted, W::Opcode::QuitRequested) == 1);
    REQUIRE(rig.server.Accept(4, 4004, rig.now, true));
    rig.Req(4, 0, hello);
    rig.server.Flush();
    CHECK(Count(rig.New(4), W::Opcode::QuitRequested) == 1);
    // Once each.
    rig.server.Flush();
    CHECK(Count(rig.New(3), W::Opcode::QuitRequested) == 0);
}

TEST_CASE("server T5: a Shell or Reader with no greeted connection 10 s after its grant is reported once",
          "[server][roles]")
{
    SECTION("never connected, or connected and silent")
    {
        Rig rig;
        rig.server.GrantRole(GrantFor(4001, S::RoleShell, "shell"), 1000);
        rig.server.GrantRole(GrantFor(4002, S::RoleAssistive, "reader"), 1000);
        // Neither of these is watched: a settings app, and an app of no role.
        rig.server.GrantRole(GrantFor(4003, S::RoleSettings, "settings"), 1000);
        rig.server.GrantRole(GrantFor(4004, 0, "files"), 1000);
        CHECK(rig.server.NextDeadline() == 1000 + RoleGreetingMs);
        // Connected and silent: its connection is cut after 5 s, the role holder is reported at 10.
        REQUIRE(rig.server.Accept(7, 4002, 1000, true));
        std::vector<uint64_t> processes;
        rig.server.Tick(1000 + RoleGreetingMs - 1);
        rig.server.TakeUngreetedRoleHolders(&processes);
        CHECK(processes.empty());
        rig.server.Tick(1000 + RoleGreetingMs);
        rig.server.TakeUngreetedRoleHolders(&processes);
        REQUIRE(processes.size() == 2);
        CHECK(std::find(processes.begin(), processes.end(), 4001) != processes.end());
        CHECK(std::find(processes.begin(), processes.end(), 4002) != processes.end());
        rig.server.Tick(1000 + 2 * RoleGreetingMs);
        rig.server.TakeUngreetedRoleHolders(&processes);
        CHECK(processes.empty());
        CHECK(rig.server.NextDeadline() == -1);
    }
    SECTION("a greeted connection, a revoked role, and a grant that is not written until later")
    {
        Rig rig;
        rig.server.GrantRole(GrantFor(4001, S::RoleShell, "shell"), 1000);
        rig.server.GrantRole(GrantFor(4002, S::RoleShell, "shell"), 1000);
        ConnectAs(rig, A, 4001, "shell");
        rig.server.RevokeRole(4002);
        // Written after a long wait of the loop: the time is the caller's.
        rig.server.GrantRole(GrantFor(4005, S::RoleAssistive, "reader"), 20000);
        std::vector<uint64_t> processes;
        rig.server.Tick(1000 + RoleGreetingMs);
        rig.server.TakeUngreetedRoleHolders(&processes);
        CHECK(processes.empty());
        rig.server.Tick(20000 + RoleGreetingMs - 1);
        rig.server.TakeUngreetedRoleHolders(&processes);
        CHECK(processes.empty());
        rig.server.Tick(20000 + RoleGreetingMs);
        rig.server.TakeUngreetedRoleHolders(&processes);
        CHECK(processes == std::vector<uint64_t>{4005});
    }
    SECTION("a refused grant is not watched")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell, "shell"), 0));
        CHECK(!rig.server.GrantRole(GrantFor(4002, S::RoleShell, "shell"), 0));
        std::vector<uint64_t> processes;
        rig.server.Tick(RoleGreetingMs);
        rig.server.TakeUngreetedRoleHolders(&processes);
        CHECK(processes == std::vector<uint64_t>{4001});
    }
}

TEST_CASE("server T5: Force Quit never reaches a process with a role", "[server][roles]")
{
    Rig rig;
    REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
    ConnectAs(rig, A, 4001, "test", false);
    ConnectAs(rig, B, 4002, "test", false);
    rig.fake.process_of[A] = 4001;
    rig.fake.process_of[B] = 4002;
    rig.Window(A, 1, 1, 100, 80);
    rig.Window(B, 1, 1, 100, 80);
    rig.New(A);
    rig.New(B);
    // The loop wakes every second while the role holder's ping is out (a longer gap is a late loop).
    for (int64_t now = 2000; now <= 7000; now += 1000)
    {
        rig.server.Tick(now);
    }
    REQUIRE(rig.server.Unresponsive(A));
    REQUIRE(rig.server.Unresponsive(B));
    CHECK_FALSE(rig.server.ForceQuitWindow(rig.Id(A, 1)));
    CHECK(rig.fake.kills.empty());
    CHECK(rig.server.HasClient(A));
    // Without the role it is an ordinary program again.
    rig.server.RevokeRole(4001);
    CHECK(rig.server.ForceQuitWindow(rig.Id(A, 1)));
    CHECK(rig.fake.killed == std::vector<int64_t>{4001});
    CHECK(rig.server.ForceQuitWindow(rig.Id(B, 1)));
    CHECK(rig.fake.killed == (std::vector<int64_t>{4001, 4002}));
}

TEST_CASE("server T31: Force Quit never reaches a uid 0, _greeter or Service peer, by the "
          "credentials of the connection",
          "[server][roles]")
{
    struct Peer
    {
        ClientId client;
        bool service;
        uint32_t user;
        uint32_t real_user;
        bool refused;
        bool set_id = false;
    };
    const Peer peers[] = {
        {A, false, 1000, 1000, false},      // a plain app
        {B, false, 0, 0, true},             // uid 0
        {3, false, 0, 1000, true},          // a setuid-root child
        {4, false, 1000, 0, true},          // dropped, may come back
        {5, false, S::GreeterUser, S::GreeterUser, true},
        {6, true, 1000, 1000, true},        // holds Service
        {7, false, 1000, 1000, true, true}, // started by a set-id program (CredentialSetId)
    };
    for (const Peer& peer : peers)
    {
        Rig rig;
        ConnectAs(rig, peer.client, Rig::ProcessOf(peer.client), "test", peer.service, peer.user,
                  peer.real_user, peer.set_id);
        rig.fake.process_of[peer.client] = Rig::ProcessOf(peer.client);
        rig.Window(peer.client, 1, 1, 100, 80);
        rig.New(peer.client);
        rig.server.Tick(2000);
        rig.server.Tick(7000);
        REQUIRE(rig.server.Unresponsive(peer.client));
        CHECK(rig.server.ForceQuitWindow(rig.Id(peer.client, 1)) == !peer.refused);
        CHECK(rig.fake.kills.size() == (peer.refused ? 0U : 1U));
        CHECK(rig.server.HasClient(peer.client) == peer.refused);
    }
    // Credentials the kernel did not give arrive as process 0 and uid 0: nothing to end.
    Rig rig;
    REQUIRE(rig.server.Accept(A, 0, rig.now, false, 0, 0));
    rig.Hello(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);
    rig.server.Tick(2000);
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(A));
    CHECK_FALSE(rig.server.ForceQuitWindow(rig.Id(A, 1)));
    CHECK(rig.fake.kills.empty());
}

TEST_CASE("server T31: an Accept given no uids is a uid 0 peer and Force Quit refuses it",
          "[server][roles]")
{
    Rig rig;
    REQUIRE(rig.server.Accept(A, Rig::ProcessOf(A), rig.now, false));
    rig.fake.process_of[A] = Rig::ProcessOf(A);
    rig.Hello(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);
    rig.server.Tick(2000);
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(A));
    CHECK_FALSE(rig.server.ForceQuitWindow(rig.Id(A, 1)));
    CHECK(rig.fake.kills.empty());
    CHECK(rig.fake.refused.size() == 1);
}

TEST_CASE("server T31: the credentials read again at the kill decide, not the copy from Connect",
          "[server][roles]")
{
    Rig rig;
    ConnectAs(rig, A, Rig::ProcessOf(A), "test", false);
    rig.fake.process_of[A] = Rig::ProcessOf(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);
    rig.server.Tick(2000);
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(A));
    // The process executed a set-id program after it connected: uid 0 now.
    rig.fake.changed.insert(A);
    CHECK_FALSE(rig.server.ForceQuitWindow(rig.Id(A, 1)));
    CHECK(rig.fake.killed.empty());
    CHECK(rig.server.HasClient(A));
}

TEST_CASE("server T5: three places of 32 are kept for processes with a role, one process has 8",
          "[server][roles]")
{
    const auto refused = [](Rig& rig, ClientId client, int64_t process)
    {
        const bool taken = rig.server.Accept(client, process, rig.now, true);
        const Msgs events = rig.Decode(client);
        if (taken)
        {
            return false;
        }
        REQUIRE(events.size() == 1);
        CHECK(events[0].opcode == W::Opcode::Error);
        CHECK(events[0].body.error.code == static_cast<uint32_t>(W::ErrorCode::TooManyClients));
        CHECK(rig.fake.Disconnects(client) == 1);
        return true;
    };

    SECTION("hostile programs fill 29 places and the shell still connects")
    {
        Rig rig;
        rig.RealLimits();
        ClientId next = 100;
        size_t taken = 0;
        // Four programs of eight connections each, then more.
        for (const int64_t process : {5001, 5002, 5003, 5004})
        {
            for (int index = 0; index < 8; ++index)
            {
                if (rig.server.Accept(next, process, rig.now, true))
                {
                    ++taken;
                }
                else
                {
                    rig.Decode(next);
                }
                ++next;
            }
        }
        CHECK(taken == 29);
        CHECK(rig.server.ClientCount() == 29);
        // The shell, the reader and the lock, all granted before or after the crowd.
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        REQUIRE(rig.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
        REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleLock)));
        CHECK(rig.server.Accept(1, 4001, rig.now, true));
        CHECK(rig.server.Accept(2, 4002, rig.now, true));
        CHECK(rig.server.Accept(5, 4003, rig.now, false));
        CHECK(rig.server.ClientCount() == 32);
        // Nothing past 32, not even for a role.
        CHECK(refused(rig, 3, 4001));
        CHECK(refused(rig, 4, 5005));
    }
    SECTION("a program with no role cannot take the last three places")
    {
        Rig rig;
        rig.RealLimits();
        for (ClientId client = 1; client <= 29; ++client)
        {
            REQUIRE(rig.server.Accept(client, 6000 + client, rig.now, true));
        }
        CHECK(refused(rig, 31, 7001));
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        CHECK(rig.server.Accept(32, 4001, rig.now, true));
        CHECK(rig.server.ClientCount() == 30);
        // A place that frees up is not for the hostile ones either while 29 are in.
        rig.server.ClientGone(5);
        CHECK(refused(rig, 33, 7002));
        rig.server.ClientGone(6);
        CHECK(rig.server.Accept(34, 7003, rig.now, true));
    }
    SECTION("no process has more than 8, a role holder too")
    {
        Rig rig;
        rig.RealLimits();
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
        for (ClientId client = 1; client <= 8; ++client)
        {
            REQUIRE(rig.server.Accept(client, 4001, rig.now, true));
            REQUIRE(rig.server.Accept(client + 10, 5001, rig.now, true));
        }
        CHECK(refused(rig, 9, 4001));
        CHECK(refused(rig, 19, 5001));
        // The count is of live connections: one that ends makes room.
        rig.server.ClientGone(3);
        CHECK(rig.server.Accept(9, 4001, rig.now, true));
        CHECK(rig.server.Accept(30, 5002, rig.now, true));
    }
    SECTION("a connection of no known process has no per-process limit, only the 29")
    {
        Rig rig;
        rig.RealLimits();
        for (ClientId client = 1; client <= 29; ++client)
        {
            REQUIRE(rig.server.Accept(client, 0, rig.now, true));
        }
        CHECK(refused(rig, 31, 0));
    }
}

TEST_CASE("server T5: a server as the compositor builds it keeps three places for roles and caps a process at 8",
          "[server][roles]")
{
    FakeTransport fake;
    Scene scene;
    Server server(&fake, &scene);
    for (ClientId client = 1; client <= 8; ++client)
    {
        CHECK(server.Accept(client, 7000, 0, true));
    }
    CHECK(!server.Accept(9, 7000, 0, true));
    for (ClientId client = 10; client < 10 + 21; ++client)
    {
        CHECK(server.Accept(client, 7000 + client, 0, true));
    }
    CHECK(server.ClientCount() == 29);
    CHECK(!server.Accept(50, 7999, 0, true));
    REQUIRE(server.GrantRole(GrantFor(4001, S::RoleShell)));
    CHECK(server.Accept(51, 4001, 0, true));
    CHECK(server.Accept(52, 4001, 0, true));
    CHECK(server.Accept(53, 4001, 0, true));
    CHECK(!server.Accept(54, 4001, 0, true));
    CHECK(server.ClientCount() == 32);
}

TEST_CASE("server T5: settings apps cannot take the places kept for the shell and a reader",
          "[server][roles]")
{
    Rig rig;
    rig.RealLimits();
    for (int64_t process = 5000; process < 5040; ++process)
    {
        REQUIRE(rig.server.GrantRole(GrantFor(static_cast<uint64_t>(process), S::RoleSettings)));
    }
    ClientId next = 1;
    size_t taken = 0;
    for (int64_t process = 5000; process < 5040; ++process)
    {
        taken += rig.server.Accept(next++, process, rig.now, true) ? 1 : 0;
    }
    CHECK(taken == 29);
    CHECK(rig.server.ClientCount() == 29);
    REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell)));
    REQUIRE(rig.server.GrantRole(GrantFor(4002, S::RoleAssistive)));
    REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleLock)));
    CHECK(rig.server.Accept(next++, 4001, rig.now, true));
    CHECK(rig.server.Accept(next++, 4002, rig.now, true));
    CHECK(rig.server.Accept(next++, 4003, rig.now, false, 21, 21, false, true));
    CHECK(rig.server.ClientCount() == 32);
    // A 33rd, whatever it holds.
    CHECK(!rig.server.Accept(next++, 4001, rig.now, true));
}

namespace
{

namespace S2 = FeatherOS::Desktop::Session;

class BytesSource final : public S2::ControlSource
{
public:
    Bytes bytes;
    size_t at = 0;
    bool end_after = false;
    size_t reads = 0;

    int64_t Read(uint8_t* buffer, size_t capacity) override
    {
        ++reads;
        if (at >= bytes.size())
        {
            return end_after ? -1 : 0;
        }
        const size_t count = std::min(capacity, bytes.size() - at);
        std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                  bytes.begin() + static_cast<std::ptrdiff_t>(at + count), buffer);
        at += count;
        return static_cast<int64_t>(count);
    }
};

class ServerSink final : public S2::ControlSink
{
public:
    explicit ServerSink(Server* server) : m_server(server) {}
    void OnGrant(const S2::Grant& grant) override
    {
        m_server->GrantRole(grant);
        ++grants;
    }
    void OnRevoke(uint64_t process) override
    {
        m_server->RevokeRole(process);
        ++revokes;
    }
    void OnAppEnded(uint64_t, uint32_t) override
    {
        ++ended;
    }
    void OnEndClients() override
    {
        m_server->EndClients();
    }
    void OnQuit() override
    {
        quit = true;
    }
    size_t grants = 0;
    size_t revokes = 0;
    size_t ended = 0;
    bool quit = false;

private:
    Server* m_server;
};

void Append(Bytes* out, S2::ControlOp op, const void* body, size_t size)
{
    uint8_t frame[S2::MaxFrameSize];
    const size_t length = S2::EncodeControl(op, body, size, frame, sizeof(frame));
    REQUIRE(length != 0);
    out->insert(out->end(), frame, frame + length);
}

} // namespace

TEST_CASE("server T5: the control channel is read to its end, and a grant behind a long queue counts",
          "[server][roles]")
{
    Rig rig;
    BytesSource source;
    // More than 4 KiB of other messages first: AppEnded and Revoke of other processes.
    for (uint32_t process = 100; process < 400; ++process)
    {
        S2::AppEnded ended = {process, 0, 1};
        Append(&source.bytes, S2::ControlOp::AppEnded, &ended, sizeof(ended));
        S2::Revoke revoke = {process, 0};
        Append(&source.bytes, S2::ControlOp::Revoke, &revoke, sizeof(revoke));
    }
    REQUIRE(source.bytes.size() > 4096 * 2);
    const S2::Grant grant = GrantFor(4001, S2::RoleShell, "shell");
    Append(&source.bytes, S2::ControlOp::Grant, &grant, sizeof(grant));

    ServerSink sink(&rig.server);
    S2::ControlReader reader;
    // The connection exists and its first request comes in the same round.
    ConnectAs(rig, A, 4001);
    CHECK(reader.Drain(source, sink) == S2::DrainResult::Idle);
    CHECK(sink.ended == 300);
    CHECK(sink.revokes == 300);
    CHECK(sink.grants == 1);
    CHECK(source.at == source.bytes.size());
    rig.Send(A, Make(0, W::ShellAttach{0}));
    CHECK(EndedWith(rig, A) == 0);

    SECTION("an end after the data is told after the data was handled")
    {
        Rig again;
        BytesSource closing;
        closing.bytes = source.bytes;
        closing.end_after = true;
        ServerSink other(&again.server);
        S2::ControlReader second;
        CHECK(second.Drain(closing, other) == S2::DrainResult::Lost);
        CHECK(other.grants == 1);
    }
    SECTION("EndClients and Quit")
    {
        BytesSource more;
        Append(&more.bytes, S2::ControlOp::EndClients, nullptr, 0);
        Append(&more.bytes, S2::ControlOp::Quit, nullptr, 0);
        CHECK(reader.Drain(more, sink) == S2::DrainResult::Idle);
        CHECK(sink.quit);
    }
    SECTION("a message that is not valid ends the reading")
    {
        BytesSource bad;
        bad.bytes.assign(24, 0xFF);
        S2::ControlReader third;
        CHECK(third.Drain(bad, sink) == S2::DrainResult::Bad);
    }
    SECTION("a flood stops at the limit of a round")
    {
        BytesSource flood;
        for (int index = 0; index < 100; ++index)
        {
            Append(&flood.bytes, S2::ControlOp::EndClients, nullptr, 0);
        }
        S2::ControlReader fourth;
        CHECK(fourth.Drain(flood, sink, 256) == S2::DrainResult::Idle);
        CHECK(flood.at < flood.bytes.size());
    }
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

// ----------------------------------------------------------------------------------------------
// T6 and T7, M42 A1d1: layer surfaces (1.3), their placement, input rectangles, zones and grace,
// the scrim, and the buffers of a layer whose client goes (I6, I9).

namespace
{

W::SetLayer LayerOf(uint32_t kind, uint32_t edges, std::array<int32_t, 4> margin = {0, 0, 0, 0},
                    std::array<int32_t, 4> inset = {0, 0, 0, 0}, uint32_t exclusive = 0,
                    uint32_t flags = 0, uint32_t scrim = 0, uint32_t keyboard = 0)
{
    W::SetLayer layer = {};
    layer.layer = kind;
    layer.edges = edges;
    for (size_t side = 0; side < 4; ++side)
    {
        layer.margin[side] = margin[side];
        layer.inset[side] = inset[side];
    }
    layer.exclusive = exclusive;
    layer.keyboard = keyboard;
    layer.flags = flags;
    layer.scrim = scrim;
    return layer;
}

// The client is granted the Shell role, by the process the Rig gives it.
void MakeShell(Rig& rig, ClientId client = A)
{
    REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(client), S::RoleShell, "shell")));
    rig.Connect(client);
}

// A layer surface with its placement and a first buffer of width x height, committed. The serial
// is 0: the server has sent a layer no Configure yet.
int OpenLayer(Rig& rig, ClientId client, uint32_t number, uint32_t buffer, uint32_t width,
              uint32_t height, const W::SetLayer& placement)
{
    rig.Req(client, number, W::CreateSurface{W::RoleLayer});
    rig.Req(client, number, placement);
    const int descriptor =
        rig.CreateBuffer(client, buffer, width, height, W::FormatPremultipliedArgb);
    rig.Attach(client, number, buffer);
    rig.Commit(client, number, 0);
    return descriptor;
}

W::Message ConfigureOf(const Msgs& messages, uint32_t object)
{
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::Configure && message.object == object)
        {
            return message;
        }
    }
    return W::Message{};
}

constexpr uint32_t Left = W::EdgeLeft;
constexpr uint32_t Top = W::EdgeTop;
constexpr uint32_t Right = W::EdgeRight;
constexpr uint32_t Bottom = W::EdgeBottom;

} // namespace

TEST_CASE("server T6: a layer needs the shell role, and the shell has larger limits",
          "[server][layers]")
{
    SECTION("the welcome carries the limits of the role")
    {
        Rig rig;
        MakeShell(rig, A);
        rig.Connect(B);
        const Msgs shell = rig.Decode(A);
        const Msgs other = rig.Decode(B);
        REQUIRE(!shell.empty());
        REQUIRE(!other.empty());
        REQUIRE(shell[0].opcode == W::Opcode::Welcome);
        CHECK(shell[0].body.welcome.max_surfaces == W::MaxShellSurfaces);
        CHECK(shell[0].body.welcome.max_buffers == W::MaxShellBuffers);
        CHECK(shell[0].body.welcome.max_mapped_bytes == W::MaxShellMappedBytes);
        CHECK(other[0].body.welcome.max_surfaces == W::MaxSurfacesPerClient);
        CHECK(other[0].body.welcome.max_buffers == W::MaxBuffersPerClient);
    }
    SECTION("16 surfaces for the shell, 8 for the others")
    {
        Rig shell;
        MakeShell(shell);
        for (uint32_t number = 1; number <= W::MaxShellSurfaces; ++number)
        {
            shell.Req(A, number, W::CreateSurface{W::RoleLayer});
        }
        CHECK(shell.server.HasClient(A));
        CHECK(shell.server.SurfaceCount(A) == W::MaxShellSurfaces);
        shell.Req(A, 99, W::CreateSurface{W::RoleLayer});
        ExpectDisconnected(shell, A, W::ErrorCode::LimitExceeded);

        Rig other;
        other.Connect(A);
        for (uint32_t number = 1; number <= W::MaxSurfacesPerClient; ++number)
        {
            other.CreateSurface(A, number);
        }
        other.CreateSurface(A, 99);
        ExpectDisconnected(other, A, W::ErrorCode::LimitExceeded);
    }
    SECTION("32 buffers for the shell, and of the 160 it keeps 32")
    {
        Rig rig;
        MakeShell(rig);
        // Eight other clients take what the others may have, which is not the shell's 32.
        for (ClientId client = 2; client <= 9; ++client)
        {
            rig.Connect(client);
            for (uint32_t number = 1; number <= W::MaxBuffersPerClient; ++number)
            {
                rig.CreateBuffer(client, number, 4, 4);
            }
            CHECK(rig.server.HasClient(client));
        }
        CHECK(rig.server.TotalBuffers() == W::MaxBuffersInAll - W::MaxShellBuffers);
        rig.Connect(10);
        rig.CreateBuffer(10, 1, 4, 4);
        ExpectDisconnected(rig, 10, W::ErrorCode::LimitExceeded);
        for (uint32_t number = 1; number <= W::MaxShellBuffers; ++number)
        {
            rig.CreateBuffer(A, number, 4, 4);
        }
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.TotalBuffers() == W::MaxBuffersInAll);
        rig.CreateBuffer(A, 99, 4, 4);
        ExpectDisconnected(rig, A, W::ErrorCode::LimitExceeded);
    }
    SECTION("the others cannot make a layer, whatever they say")
    {
        Rig rig;
        rig.Connect(A);
        rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
        ExpectDisconnected(rig, A, W::ErrorCode::NotPermitted);
        ExpectNothingLeft(rig);
    }
}

TEST_CASE("server T6: what is wrong with a layer's request ends the connection", "[server][layers]")
{
    const auto fails = [](const char* what, W::ErrorCode code, const std::function<void(Rig&)>& act)
    {
        INFO(what);
        Rig rig;
        MakeShell(rig);
        act(rig);
        ExpectDisconnected(rig, A, code);
        ExpectNothingLeft(rig);
    };
    fails("a SetLayer on a window", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.CreateSurface(A, 1);
              rig.Req(A, 1, LayerOf(W::LayerBar, Top | Left | Right));
          });
    fails("a SetLayer with a layer that is none", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              rig.Req(A, 1, LayerOf(0, 0));
          });
    fails("the lock's layer, which the shell may not use", W::ErrorCode::NotPermitted,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              rig.Req(A, 1, LayerOf(W::LayerLock, 0));
          });
    fails("a scrim on a layer that is not modal", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              rig.Req(A, 1, LayerOf(W::LayerDock, Bottom, {}, {}, 0, W::LayerScrim, 0x80000000U));
          });
    fails("an exclusive zone on two edges", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              rig.Req(A, 1, LayerOf(W::LayerBar, Top | Left, {}, {}, 28));
          });
    fails("a SetLayer on a surface it has none of", W::ErrorCode::BadObject,
          [](Rig& rig) { rig.Req(A, 7, LayerOf(W::LayerBar, Top | Left | Right)); });
    fails("a buffer committed before any SetLayer", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              rig.CreateBuffer(A, 1, 40, 20, W::FormatPremultipliedArgb);
              rig.Attach(A, 1, 1);
              rig.Commit(A, 1, 0);
          });
    fails("a title on a layer", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              rig.Req(A, 1, W::SetTitle{});
          });
    fails("size limits on a layer", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              rig.Req(A, 1, W::SetSizeLimits{10, 10, 20, 20});
          });
    fails("a popup placement on a layer", W::ErrorCode::BadMessage,
          [](Rig& rig)
          {
              rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
              W::PlacePopup place = {};
              place.parent = 2;
              place.side = W::SideBelow;
              rig.Req(A, 1, place);
          });
    SECTION("a second SetLayer replaces the first, and a layer with no buffer maps nothing")
    {
        Rig rig;
        MakeShell(rig);
        rig.Req(A, 1, W::CreateSurface{W::RoleLayer});
        rig.Req(A, 1, LayerOf(W::LayerBar, Top | Left | Right));
        rig.Req(A, 1, LayerOf(W::LayerDock, Bottom));
        rig.Commit(A, 1, 0);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.LayerKindOf(rig.Id(A, 1)) == W::LayerDock);
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
    }
}

TEST_CASE("server T6: a layer is placed where its edges and margins say, and only its box takes "
          "input",
          "[server][layers]")
{
    Rig rig;
    MakeShell(rig);
    // A dock: a 400x64 box at the bottom with 8 px under it, in a buffer with a 12 px shadow.
    const std::array<int32_t, 4> shadow = {12, 12, 12, 12};
    OpenLayer(rig, A, 1, 1, 424, 88, LayerOf(W::LayerDock, Bottom, {0, 0, 0, 8}, shadow));
    const SurfaceId dock = rig.Id(A, 1);
    REQUIRE(rig.server.IsMapped(dock));
    // The 640x480 output: the box is at (120, 408), the buffer 12 px up and left of that.
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(dock, &x, &y));
    CHECK(x == 108);
    CHECK(y == 396);
    CHECK(rig.server.LayerKindOf(dock) == W::LayerDock);
    CHECK(rig.server.RoleOf(dock) == W::RoleLayer);

    CHECK(rig.server.SurfaceAt(300, 440) == dock);
    CHECK(rig.server.LayerAt(300, 440) == dock);
    // The shadow is drawn and takes nothing.
    CHECK(rig.server.SurfaceAt(110, 440) == 0);
    CHECK(rig.server.SurfaceAt(300, 398) == 0);
    CHECK(rig.server.SurfaceAt(300, 472) == 0);
    CHECK(rig.server.LayerAt(300, 398) == 0);
    CHECK(rig.server.SurfaceAt(119, 440) == 0);
    CHECK(rig.server.SurfaceAt(120, 440) == dock);
    CHECK(rig.server.SurfaceAt(519, 440) == dock);
    CHECK(rig.server.SurfaceAt(520, 440) == 0);

    std::vector<Server::LayerInfo> layers;
    rig.server.LayersOf(&layers);
    REQUIRE(layers.size() == 1);
    CHECK(layers[0].surface == dock);
    CHECK(layers[0].layer == W::LayerDock);
    CHECK(layers[0].buffer.x == 108);
    CHECK(layers[0].buffer.width == 424);
    CHECK(layers[0].box.x == 120);
    CHECK(layers[0].box.y == 408);
    CHECK(layers[0].box.width == 400);
    CHECK(layers[0].box.height == 64);

    // A window under the dock's shadow is hit there; over the box the dock wins.
    rig.Connect(B);
    rig.Window(B, 1, 1, 640, 480);
    CHECK(rig.server.SurfaceAt(300, 398) == rig.Id(B, 1));
    CHECK(rig.server.SurfaceAt(300, 440) == dock);
    // A layer of no input is drawn and never hit.
    rig.Req(A, 1, LayerOf(W::LayerDock, Bottom, {0, 0, 0, 8}, shadow, 0, W::LayerNoInput));
    rig.Commit(A, 1, 0);
    CHECK(rig.server.SurfaceAt(300, 440) == rig.Id(B, 1));
}

TEST_CASE("server T6: a layer that spans an axis is told the size the output leaves it",
          "[server][layers]")
{
    Rig rig;
    MakeShell(rig);
    OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
    const Msgs events = rig.New(A);
    const W::Message configure = ConfigureOf(events, 1);
    REQUIRE(configure.opcode == W::Opcode::Configure);
    CHECK(configure.body.configure.serial == 1);
    CHECK(configure.body.configure.width == 640);
    CHECK(configure.body.configure.height == 0);
    CHECK(configure.body.configure.state == 0);
    CHECK(rig.server.ConfigureSerial(rig.Id(A, 1)) == 1);
    // Acknowledged, the next commit is good.
    rig.Commit(A, 1, 1);
    CHECK(rig.server.HasClient(A));

    SECTION("an output change places it again and sends the new size")
    {
        rig.server.SetOutput(800, 600);
        const Msgs after = rig.New(A);
        const W::Message again = ConfigureOf(after, 1);
        REQUIRE(again.opcode == W::Opcode::Configure);
        CHECK(again.body.configure.width == 800);
        CHECK(again.body.configure.serial == 2);
        // The old buffer is the layer's still: the box is 800 wide, the picture 640.
        CHECK(rig.server.SurfaceAt(10, 5) == rig.Id(A, 1));
        CHECK(rig.server.SurfaceAt(700, 5) == 0);
        rig.CreateBuffer(A, 2, 800, 28, W::FormatPremultipliedArgb);
        rig.Attach(A, 1, 2);
        rig.Commit(A, 1, 2);
        CHECK(rig.server.SurfaceAt(700, 5) == rig.Id(A, 1));
    }
    SECTION("a commit that names a serial never sent is a protocol error")
    {
        rig.Commit(A, 1, 2);
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    }
    SECTION("a layer on one axis is sent no Configure")
    {
        Rig plain;
        MakeShell(plain);
        OpenLayer(plain, A, 1, 1, 100, 100, LayerOf(W::LayerNotice, Top | Right, {0, 10, 10, 0}));
        const Msgs none = plain.New(A);
        CHECK(Count(none, W::Opcode::Configure) == 0);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(plain.server.SurfaceOrigin(plain.Id(A, 1), &x, &y));
        CHECK(x == 640 - 10 - 100);
        CHECK(y == 10);
    }
}

TEST_CASE("server T6: a SetLayer waits for the commit, and one with no buffer moves the node only",
          "[server][layers]")
{
    Rig rig;
    MakeShell(rig);
    OpenLayer(rig, A, 1, 1, 400, 64, LayerOf(W::LayerDock, Bottom, {0, 0, 0, 8}));
    rig.New(A);
    const SurfaceId dock = rig.Id(A, 1);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(dock, &x, &y));
    CHECK(y == 480 - 8 - 64);

    // The slide: nothing changes until the commit, and the buffer is the same one.
    rig.Req(A, 1, LayerOf(W::LayerDock, Bottom, {0, 0, 0, -64}));
    REQUIRE(rig.server.SurfaceOrigin(dock, &x, &y));
    CHECK(y == 480 - 8 - 64);
    CHECK(rig.server.SurfaceAt(300, 450) == dock);
    rig.Commit(A, 1, 0);
    REQUIRE(rig.server.SurfaceOrigin(dock, &x, &y));
    CHECK(y == 480);
    CHECK(rig.server.CurrentBuffer(dock) == 1);
    CHECK(rig.server.SurfaceAt(300, 450) == 0);
    const Msgs moved = rig.New(A);
    CHECK(Count(moved, W::Opcode::Release) == 0);
    CHECK(Count(moved, W::Opcode::PopupDone) == 0);
    rig.Req(A, 1, LayerOf(W::LayerDock, Bottom, {0, 0, 0, 8}));
    rig.Commit(A, 1, 0);
    CHECK(rig.server.SurfaceAt(300, 450) == dock);

    SECTION("a new kind of layer moves the node to its scene layer")
    {
        rig.Connect(B);
        rig.Window(B, 1, 1, 640, 480);
        // The dock is above a window; the desktop's icons are below.
        CHECK(rig.server.SurfaceAt(300, 450) == dock);
        rig.Req(A, 1, LayerOf(W::LayerDesktop, Bottom, {0, 0, 0, 8}));
        rig.Commit(A, 1, 0);
        CHECK(rig.server.LayerKindOf(dock) == W::LayerDesktop);
        CHECK(rig.server.SurfaceAt(300, 450) == rig.Id(B, 1));
        rig.Req(A, 1, LayerOf(W::LayerBar, Bottom, {0, 0, 0, 8}));
        rig.Commit(A, 1, 0);
        CHECK(rig.server.SurfaceAt(300, 450) == dock);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("a SetLayer on a layer that has no buffer yet maps nothing")
    {
        rig.Req(A, 2, W::CreateSurface{W::RoleLayer});
        rig.Req(A, 2, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
        rig.Commit(A, 2, 0);
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 2)));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{});
    }
}

TEST_CASE("server T6: the layers stack as the prototype's z-index does", "[server][layers]")
{
    Rig rig;
    MakeShell(rig);
    rig.Connect(B);
    rig.Window(B, 1, 1, 640, 480);
    // Each layer is a 100x100 box at the middle, mapped in an order that is not the stack's.
    std::map<uint32_t, uint32_t> number;
    uint32_t next = 1;
    for (const uint32_t kind : {W::LayerBar, W::LayerDesktop, W::LayerModal, W::LayerDock,
                                W::LayerPopover, W::LayerNotice})
    {
        OpenLayer(rig, A, next, next, 100, 100, LayerOf(kind, 0));
        number[kind] = next++;
    }
    const std::vector<uint32_t> top_down = {W::LayerModal, W::LayerNotice, W::LayerPopover,
                                            W::LayerBar, W::LayerDock};
    for (const uint32_t kind : top_down)
    {
        INFO(kind);
        const SurfaceId layer = rig.Id(A, number[kind]);
        CHECK(rig.server.SurfaceAt(320, 240) == layer);
        CHECK(rig.server.LayerAt(320, 240) == layer);
        rig.Bare(A, W::Opcode::DestroySurface, number[kind]);
    }
    // The window is over the desktop's layer.
    CHECK(rig.server.SurfaceAt(320, 240) == rig.Id(B, 1));
    CHECK(rig.server.LayerAt(320, 240) == 0);
}

TEST_CASE("server T6: a scrim is one painted node under a modal layer and takes no input",
          "[server][layers]")
{
    Rig rig;
    MakeShell(rig);
    rig.Connect(B);
    rig.Window(B, 1, 1, 640, 480);
    const G::Surface bare = [&rig]
    {
        G::Surface target(OutputWidth, OutputHeight);
        rig.scene.SetOutput(OutputWidth, OutputHeight);
        rig.scene.Paint(&target);
        return target;
    }();
    const uint32_t tint = 0x80000000U;
    OpenLayer(rig, A, 1, 1, 100, 60,
              LayerOf(W::LayerModal, 0, {}, {}, 0, W::LayerScrim | W::LayerDismissable, tint, 2));
    const SurfaceId modal = rig.Id(A, 1);
    // The picture: the scrim darkens the window's pixel by half, the modal layer is over it.
    G::Surface after(OutputWidth, OutputHeight);
    rig.scene.Paint(&after);
    const uint32_t window_pixel = bare.PixelAt(100, 100) & 0x00FFFFFFU;
    const uint32_t shown = after.PixelAt(100, 100) & 0x00FFFFFFU;
    CHECK(shown != window_pixel);
    // Half of each channel, within a rounding step.
    for (const int shift : {0, 8, 16})
    {
        const int want = static_cast<int>((window_pixel >> shift) & 0xFFU) / 2;
        const int got = static_cast<int>((shown >> shift) & 0xFFU);
        CHECK(std::abs(got - want) <= 1);
    }
    // The scrim takes no input: the point is the window's, and the modal layer's own box is its.
    CHECK(rig.server.SurfaceAt(100, 100) == rig.Id(B, 1));
    CHECK(rig.server.SurfaceAt(320, 240) == modal);

    SECTION("a new colour repaints, and no scrim gives the picture back")
    {
        rig.Req(A, 1, LayerOf(W::LayerModal, 0, {}, {}, 0, W::LayerScrim, 0xFF000000U, 2));
        rig.Commit(A, 1, 0);
        G::Surface black(OutputWidth, OutputHeight);
        rig.scene.Paint(&black);
        CHECK((black.PixelAt(100, 100) & 0x00FFFFFFU) == 0);
        rig.Req(A, 1, LayerOf(W::LayerModal, 0, {}, {}, 0, 0, 0, 2));
        rig.Commit(A, 1, 0);
        G::Surface plain(OutputWidth, OutputHeight);
        rig.scene.Paint(&plain);
        CHECK((plain.PixelAt(100, 100) & 0x00FFFFFFU) == window_pixel);
    }
    SECTION("the scrim follows an output change")
    {
        rig.server.SetOutput(800, 600);
        rig.scene.SetOutput(800, 600);
        G::Surface wide(800, 600);
        rig.scene.Paint(&wide);
        const uint32_t black_part = wide.PixelAt(780, 580) & 0x00FFFFFFU;
        // Beyond the window, the output is black and the tint over it stays black.
        CHECK(black_part == 0);
        CHECK((wide.PixelAt(100, 100) & 0x00FFFFFFU) == shown);
    }
    SECTION("unmapped, the scrim goes with the layer")
    {
        rig.Req(A, 1, W::Attach{0});
        rig.Commit(A, 1, 0);
        G::Surface gone(OutputWidth, OutputHeight);
        rig.scene.Paint(&gone);
        CHECK((gone.PixelAt(100, 100) & 0x00FFFFFFU) == window_pixel);
        CHECK(rig.server.SurfaceAt(320, 240) == rig.Id(B, 1));
    }
}

TEST_CASE("server T7: the layers reserve zones, and a shell that ended leaves them for 5 s (I9)",
          "[server][layers]")
{
    Rig rig;
    rig.now = 1000;
    MakeShell(rig);
    CHECK(rig.server.LayerReserved() == Wm::Reserved{});
    OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
    OpenLayer(rig, A, 2, 2, 400, 70, LayerOf(W::LayerDock, Bottom, {}, {}, 70));
    CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 0});
    // A side zone, and a layer with no zone, add as they are.
    OpenLayer(rig, A, 3, 3, 82, 300, LayerOf(W::LayerDesktop, Left, {}, {}, 82));
    OpenLayer(rig, A, 4, 4, 100, 100, LayerOf(W::LayerNotice, Top | Right, {0, 40, 10, 0}));
    CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 82});

    SECTION("only a mapped layer reserves")
    {
        rig.Req(A, 1, W::Attach{0});
        rig.Commit(A, 1, 0);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{0, 0, 70, 82});
        rig.Req(A, 5, W::CreateSurface{W::RoleLayer});
        rig.Req(A, 5, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 56));
        rig.Commit(A, 5, 0);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{0, 0, 70, 82});
        rig.Bare(A, W::Opcode::DestroySurface, 2);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{0, 0, 0, 82});
        // Taken away by the shell itself, no zone stays after the shell's end either.
        rig.Bare(A, W::Opcode::DestroySurface, 3);
        rig.server.ClientGone(A);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{});
        rig.server.Tick(RoleGreetingMs);
        CHECK(rig.server.NextDeadline() == -1);
    }
    SECTION("the shell's end keeps the zones for 5 s, and then they go")
    {
        rig.server.ClientGone(A);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 82});
        CHECK(rig.server.NextDeadline() == 1000 + LayerGraceMs);
        rig.server.Tick(1000 + LayerGraceMs - 1);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 82});
        rig.server.Tick(1000 + LayerGraceMs);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{});
        // What is left is the wait for the grant's connection to greet, which this one did.
        rig.server.Tick(RoleGreetingMs);
        CHECK(rig.server.NextDeadline() == -1);
    }
    SECTION("an error that ends the shell does the same")
    {
        rig.Send(A, Raw(999, 8, 0));
        CHECK_FALSE(rig.server.HasClient(A));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 82});
        rig.server.Tick(1000 + LayerGraceMs);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{});
    }
    SECTION("a new shell's first layer ends the grace, and its own zones count")
    {
        rig.server.ClientGone(A);
        // Another connection of the same process: connected, no layer yet.
        REQUIRE(rig.server.Accept(B, Rig::ProcessOf(A), rig.now, true, 1000, 1000));
        rig.Hello(B);
        rig.New(B);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 82});
        OpenLayer(rig, B, 1, 1, 640, 20, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 20));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{20, 0, 0, 0});
        rig.server.Tick(1000 + LayerGraceMs);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{20, 0, 0, 0});
    }
    SECTION("a shell that held no zone leaves none, and a server that shuts down keeps none")
    {
        Rig plain;
        plain.now = 1000;
        MakeShell(plain);
        OpenLayer(plain, A, 1, 1, 100, 100, LayerOf(W::LayerNotice, Top | Right, {0, 40, 10, 0}));
        plain.server.ClientGone(A);
        CHECK(plain.server.LayerReserved() == Wm::Reserved{});
        plain.server.Tick(RoleGreetingMs);
        CHECK(plain.server.NextDeadline() == -1);

        rig.server.Shutdown();
        CHECK(rig.server.LayerReserved() == Wm::Reserved{});
    }
    SECTION("two ends in a row keep the larger of the sides")
    {
        rig.server.ClientGone(A);
        rig.now = 2000;
        REQUIRE(rig.server.Accept(B, Rig::ProcessOf(A), rig.now, true, 1000, 1000));
        rig.Hello(B);
        rig.New(B);
        // It maps nothing, so the grace goes on, and its end does not shorten it.
        rig.server.ClientGone(B);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 82});
        rig.server.Tick(1000 + LayerGraceMs - 1);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 70, 82});
        rig.server.Tick(1000 + LayerGraceMs);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{});
    }
}

TEST_CASE("server I6: the buffers of a layer go as any other's, at every way out", "[server][layers]")
{
    SECTION("the client's end")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
        OpenLayer(rig, A, 2, 2, 100, 60,
                  LayerOf(W::LayerModal, 0, {}, {}, 0, W::LayerScrim, 0x66000000U));
        rig.CreateBuffer(A, 3, 50, 50, W::FormatPremultipliedArgb);
        rig.Attach(A, 2, 3);
        rig.server.ClientGone(A);
        ExpectNothingLeft(rig);
    }
    SECTION("an error ends it with a layer and a pending buffer")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 100, 60, LayerOf(W::LayerDock, Bottom));
        rig.CreateBuffer(A, 2, 100, 60, W::FormatPremultipliedArgb);
        rig.Attach(A, 1, 2);
        rig.Send(A, Raw(999, 8, 0));
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
        ExpectNothingLeft(rig);
    }
    SECTION("Attach 0 unmaps it, releases the buffer once and leaves the client its numbers")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 100, 60, LayerOf(W::LayerDock, Bottom, {}, {}, 60));
        rig.New(A);
        rig.Req(A, 1, W::Attach{0});
        rig.Commit(A, 1, 0);
        const Msgs events = rig.New(A);
        CHECK(Count(events, W::Opcode::Release, 1) == 1);
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{});
        CHECK(rig.server.SurfaceAt(50, 450) == 0);
        CHECK(rig.server.LayerKindOf(rig.Id(A, 1)) == W::LayerDock);
        // It maps again with the same buffer, and the memory is still the client's.
        rig.Attach(A, 1, 1);
        rig.Commit(A, 1, 0);
        CHECK(rig.server.IsMapped(rig.Id(A, 1)));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{0, 0, 60, 0});
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        CHECK(rig.server.BufferCount(A) == 0);
        CHECK(rig.fake.LiveMappings() == 0);
        CHECK(rig.stale_reads == 0);
        CHECK(CleanPicture(rig));
    }
    SECTION("a buffer replaced at the commit is released then, and a destroyed one stays mapped "
            "while the layer shows it")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 100, 60, LayerOf(W::LayerDock, Bottom));
        rig.New(A);
        rig.CreateBuffer(A, 2, 120, 60, W::FormatPremultipliedArgb);
        rig.Attach(A, 1, 2);
        CHECK(Count(rig.New(A), W::Opcode::Release) == 0);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        CHECK(rig.fake.LiveMappings() == 2);
        rig.Commit(A, 1, 0);
        CHECK(Count(rig.New(A), W::Opcode::Release, 1) == 0);
        CHECK(rig.fake.LiveMappings() == 1);
        CHECK(rig.server.CurrentBuffer(rig.Id(A, 1)) == 2);
        // The new size is the layer's, and its box with it.
        std::vector<Server::LayerInfo> layers;
        rig.server.LayersOf(&layers);
        REQUIRE(layers.size() == 1);
        CHECK(layers[0].box.width == 120);
        CHECK(rig.stale_reads == 0);
        CHECK(CleanPicture(rig));
    }
    SECTION("a layer destroyed with a pending attach frees both buffers once they are destroyed")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 100, 60, LayerOf(W::LayerDock, Bottom));
        rig.CreateBuffer(A, 2, 100, 60, W::FormatPremultipliedArgb);
        rig.Attach(A, 1, 2);
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Bare(A, W::Opcode::DestroyBuffer, 2);
        CHECK(rig.server.BufferCount(A) == 0);
        CHECK(rig.fake.LiveMappings() == 0);
        CHECK(rig.stale_reads == 0);
        CHECK(CleanPicture(rig));
    }
    SECTION("a kind that changes under a mapped layer never shows memory that is gone")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 100, 60,
                  LayerOf(W::LayerModal, 0, {}, {}, 0, W::LayerScrim, 0x66000000U));
        for (const uint32_t kind : {W::LayerBar, W::LayerDock, W::LayerModal, W::LayerPopover})
        {
            rig.Req(A, 1, LayerOf(kind, 0, {}, {}, 0, kind == W::LayerModal ? W::LayerScrim : 0,
                                  kind == W::LayerModal ? 0x40000000U : 0));
            rig.Commit(A, 1, 0);
            CHECK(rig.server.LayerKindOf(rig.Id(A, 1)) == kind);
            CHECK(rig.server.SurfaceAt(320, 240) == rig.Id(A, 1));
        }
        rig.server.ClientGone(A);
        ExpectNothingLeft(rig);
    }
}

TEST_CASE("server T6: IsPopup is false for a layer, in every place a popup is handled",
          "[server][layers]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    MakeShell(rig);
    OpenLayer(rig, A, 1, 1, 100, 60, LayerOf(W::LayerDock, Bottom, {}, {}, 60));
    // A window with a popup and a tooltip beside it, of another client.
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId layer = rig.Id(A, 1);
    rig.New(A);
    // The window has the keyboard in the policy of these tests only once it is pressed.
    rig.server.SendKeyEnter(rig.Id(B, 1), 0);

    const auto pristine = [&]
    {
        CHECK(rig.server.IsMapped(layer));
        CHECK_FALSE(rig.server.PopupEnded(layer));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{0, 0, 60, 0});
        const Msgs events = rig.New(A);
        CHECK(Count(events, W::Opcode::PopupDone) == 0);
        CHECK(Count(events, W::Opcode::Release) == 0);
        CHECK(rig.server.HasClient(A));
    };
    SECTION("the places that end popups leave a layer")
    {
        rig.server.EndPopups(0);
        pristine();
        rig.server.EndPopups(rig.Id(B, 1));
        pristine();
        rig.server.EndTooltips();
        pristine();
        CHECK_FALSE(rig.server.DismissPopups(rig.Id(B, 1)));
        CHECK_FALSE(rig.server.DismissPopups(layer));
        CHECK_FALSE(rig.server.DismissPopups(0));
        pristine();
        rig.server.SetOutput(800, 600);
        pristine();
        rig.server.SendKeyLeave(rig.Id(B, 1));
        pristine();
    }
    SECTION("a popup of a window opens, ends, and nothing of it touches the layer")
    {
        rig.Req(B, 2, W::CreateSurface{W::RolePopup});
        W::PlacePopup place = {};
        place.parent = 1;
        place.side = W::SideBelow;
        rig.Req(B, 2, place);
        rig.CreateBuffer(B, 5, 50, 30, W::FormatPremultipliedArgb);
        rig.Attach(B, 2, 5);
        rig.Commit(B, 2, 0);
        CHECK(rig.server.IsMapped(rig.Id(B, 2)));
        rig.server.EndPopups(0);
        CHECK(rig.server.PopupEnded(rig.Id(B, 2)));
        pristine();
    }
    SECTION("a tooltip's parent may not be a layer's surface of another role either")
    {
        // A layer's parent is not a popup: the placement of one that belongs to the layer is the
        // server's to refuse or end, and the layer stays whichever it does.
        rig.Req(A, 2, W::CreateSurface{W::RoleTooltip});
        W::PlacePopup place = {};
        place.parent = 1;
        place.side = W::SideAbove;
        rig.Req(A, 2, place);
        rig.CreateBuffer(A, 5, 30, 20, W::FormatPremultipliedArgb);
        rig.Attach(A, 2, 5);
        rig.Commit(A, 2, 0);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.IsMapped(layer));
        rig.server.EndTooltips();
        CHECK(rig.server.IsMapped(layer));
    }
    SECTION("the shell's shutdown closes windows and ends popups, and a layer is just torn down")
    {
        rig.server.Shutdown();
        CHECK(rig.server.ClientCount() == 0);
        CHECK(rig.stale_reads == 0);
    }
}

TEST_CASE("server I6: random layer requests leave no buffer, node or zone behind", "[server][layers]")
{
    Rig rig;
    rig.WatchUnmaps(7);
    MakeShell(rig);
    rig.Connect(B);
    rig.Window(B, 1, 1, 300, 200);
    std::mt19937 random(0x1A4E5);
    const std::vector<W::SetLayer> placements = {
        LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28),
        LayerOf(W::LayerDock, Bottom, {0, 0, 0, 8}, {4, 4, 4, 4}, 0),
        LayerOf(W::LayerDesktop, Left | Top | Right | Bottom),
        LayerOf(W::LayerModal, 0, {}, {}, 0, W::LayerScrim | W::LayerDismissable, 0x66000000U, 2),
        LayerOf(W::LayerNotice, Top | Right, {0, 40, 10, 0}),
        LayerOf(W::LayerPopover, 0, {}, {}, 0, W::LayerDismissable, 0, 1),
        LayerOf(W::LayerDock, Left, {}, {}, 82),
        LayerOf(W::LayerDock, Left | Top | Bottom, {}, {}, 60),
    };
    std::set<uint32_t> surfaces;
    std::set<uint32_t> buffers;
    const auto pick = [&random](uint32_t count) { return static_cast<uint32_t>(random() % count); };
    for (int step = 0; step < 4000; ++step)
    {
        const uint32_t number = 1 + pick(8);
        switch (pick(9))
        {
        case 0:
            if (surfaces.count(number) == 0)
            {
                rig.Req(A, number, W::CreateSurface{W::RoleLayer});
                rig.Req(A, number, placements[pick(placements.size())]);
                surfaces.insert(number);
            }
            break;
        case 1:
            if (buffers.count(number) == 0)
            {
                rig.CreateBuffer(A, number, 8 + pick(120), 8 + pick(80),
                                 W::FormatPremultipliedArgb);
                buffers.insert(number);
            }
            break;
        case 2:
            if (surfaces.count(number) != 0 && buffers.count(number) != 0)
            {
                rig.Attach(A, number, number);
            }
            break;
        case 3:
            if (surfaces.count(number) != 0)
            {
                rig.Req(A, number, W::Attach{0});
            }
            break;
        case 4:
        case 5:
            if (surfaces.count(number) != 0)
            {
                rig.Commit(A, number, 0);
            }
            break;
        case 6:
            if (surfaces.count(number) != 0)
            {
                rig.Req(A, number, placements[pick(placements.size())]);
            }
            break;
        case 7:
            if (surfaces.count(number) != 0)
            {
                rig.Bare(A, W::Opcode::DestroySurface, number);
                surfaces.erase(number);
            }
            break;
        default:
            if (buffers.count(number) != 0)
            {
                rig.Bare(A, W::Opcode::DestroyBuffer, number);
                buffers.erase(number);
            }
            break;
        }
        REQUIRE(rig.server.HasClient(A));
        if (step % 500 == 0)
        {
            rig.New(A);
            rig.server.SetOutput(step % 1000 == 0 ? 800 : 640, step % 1000 == 0 ? 600 : 480);
            REQUIRE(CleanPicture(rig));
        }
    }
    CHECK(rig.stale_reads == 0);
    rig.server.ClientGone(A);
    rig.server.Tick(rig.now + LayerGraceMs);
    CHECK(rig.server.LayerReserved() == Wm::Reserved{});
    rig.server.ClientGone(B);
    ExpectNothingLeft(rig);
}

TEST_CASE("server T7: a connection that loses the shell role loses its layers, buffers after nodes",
          "[server][layers]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.now = 1000;
    MakeShell(rig);
    OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
    OpenLayer(rig, A, 2, 2, 100, 60,
              LayerOf(W::LayerModal, 0, {}, {}, 0, W::LayerScrim, 0x66000000U));
    rig.CreateBuffer(A, 3, 50, 50, W::FormatPremultipliedArgb);
    rig.Attach(A, 2, 3);
    rig.New(A);
    REQUIRE(rig.server.LayerReserved() == Wm::Reserved{28, 0, 0, 0});

    rig.server.RevokeRole(Rig::ProcessOf(A));
    CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
    CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 2)));
    CHECK(rig.server.SurfaceAt(320, 5) == 0);
    CHECK(rig.server.SurfaceAt(320, 240) == 0);
    const Msgs ended = rig.New(A);
    // The shown buffers and the pending one are released, once each.
    CHECK(Count(ended, W::Opcode::Release, 1) == 1);
    CHECK(Count(ended, W::Opcode::Release, 2) == 1);
    CHECK(Count(ended, W::Opcode::Release, 3) == 1);
    CHECK(rig.server.CurrentBuffer(rig.Id(A, 1)) == 0);
    CHECK(rig.server.PendingBuffer(rig.Id(A, 2)) == 0);
    CHECK(rig.stale_reads == 0);
    CHECK(CleanPicture(rig));
    // The zones are kept for the grace of the end, and then go.
    CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 0, 0});
    rig.server.Tick(1000 + LayerGraceMs);
    CHECK(rig.server.LayerReserved() == Wm::Reserved{});

    SECTION("its next commit of a layer is NotPermitted, its other requests are its own")
    {
        rig.Bare(A, W::Opcode::DestroyBuffer, 3);
        CHECK(rig.server.HasClient(A));
        rig.Attach(A, 1, 1);
        rig.Commit(A, 1, 0);
        ExpectDisconnected(rig, A, W::ErrorCode::NotPermitted);
        ExpectNothingLeft(rig);
    }
    SECTION("a SetLayer or a new layer is NotPermitted as well")
    {
        rig.Req(A, 1, LayerOf(W::LayerBar, Top | Left | Right));
        ExpectDisconnected(rig, A, W::ErrorCode::NotPermitted);
    }
    SECTION("the client may take its layers down, and its end leaves nothing")
    {
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        rig.Bare(A, W::Opcode::DestroySurface, 2);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Bare(A, W::Opcode::DestroyBuffer, 2);
        rig.Bare(A, W::Opcode::DestroyBuffer, 3);
        CHECK(rig.server.BufferCount(A) == 0);
        rig.server.ClientGone(A);
        ExpectNothingLeft(rig);
    }
}

TEST_CASE("server T7: the shell's other connection and a new holder take the layers, and zones "
          "never add up",
          "[server][layers]")
{
    SECTION("the process's new connection takes them, and the old one is NotPermitted")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
        REQUIRE(rig.server.Accept(B, Rig::ProcessOf(A), rig.now, true, 1000, 1000));
        rig.Hello(B);
        rig.New(B);
        rig.New(A);
        // Nothing changes until the new one maps a layer.
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 0, 0});
        OpenLayer(rig, B, 1, 1, 640, 20, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 20));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{20, 0, 0, 0});
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
        CHECK(Count(rig.New(A), W::Opcode::Release, 1) == 1);
        CHECK(rig.stale_reads == 0);
        CHECK(CleanPicture(rig));
        // No grace is kept for the old one's zones.
        rig.server.Tick(rig.now + LayerGraceMs);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{20, 0, 0, 0});
        // The old connection cannot take them back.
        rig.Attach(A, 1, 1);
        rig.Commit(A, 1, 0);
        ExpectDisconnected(rig, A, W::ErrorCode::NotPermitted);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{20, 0, 0, 0});
        CHECK(rig.server.IsMapped(rig.Id(B, 1)));
    }
    SECTION("another process granted the role after a revoke: its zones alone, the old kept until "
            "its first layer")
    {
        Rig rig;
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
        rig.server.RevokeRole(Rig::ProcessOf(A));
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(B), S::RoleShell, "shell")));
        rig.Connect(B);
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 0, 0});
        OpenLayer(rig, B, 1, 1, 640, 20, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 20));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{20, 0, 0, 0});
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
    }
    SECTION("a grant of another role leaves the shell's layers alone")
    {
        Rig rig;
        MakeShell(rig);
        OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
        rig.Connect(B);
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(B), S::RoleAssistive)));
        CHECK(rig.server.IsMapped(rig.Id(A, 1)));
        CHECK(rig.server.LayerReserved() == Wm::Reserved{28, 0, 0, 0});
    }
}

// ----------------------------------------------------------------------------------------------
// T7, M42 A1d2: the keyboard's layers, LayerDone, popups of layers and the watchdog (1.3, 1.4)

namespace
{

constexpr uint32_t KeyboardOnDemand = W::KeyboardOnDemand;
constexpr uint32_t KeyboardWhileMapped = W::KeyboardWhileMapped;
constexpr uint32_t Dismissable = W::LayerDismissable;

// A 100x40 layer of the kind; a modal one is centred.
void OpenKind(Rig& rig, uint32_t number, uint32_t kind, uint32_t keyboard, uint32_t flags = 0,
              ClientId client = A)
{
    const uint32_t edges = kind == W::LayerModal ? 0 : Top | Left;
    OpenLayer(rig, client, number, number, 100, 40,
              LayerOf(kind, edges, {}, {}, 0, flags, 0, keyboard));
}

// A popup or tooltip of `parent`, committed with a 20x20 buffer.
void OpenPopupOf(Rig& rig, ClientId client, uint32_t number, uint32_t parent,
                 uint32_t role = W::RolePopup)
{
    rig.Req(client, number, W::CreateSurface{role});
    W::PlacePopup place = {};
    place.parent = parent;
    place.anchor_width = 10;
    place.anchor_height = 10;
    place.side = W::SideBelow;
    rig.Req(client, number, place);
    rig.CreateBuffer(client, 100 + number, 20, 20, W::FormatPremultipliedArgb);
    rig.Attach(client, number, 100 + number);
    rig.Commit(client, number, 0);
}

void Pong(Rig& rig, ClientId client, uint32_t serial)
{
    rig.Req(client, 0, W::Pong{serial});
}

// Ticks once a second, as the loop does while a role holder's ping is out.
void TickSeconds(Rig& rig, int64_t from, int64_t to)
{
    for (int64_t at = from; at <= to; at += 1000)
    {
        rig.now = at;
        rig.server.Tick(at);
    }
}

} // namespace

TEST_CASE("server T7: ShellFocus gives a layer with keyboard 1 the keyboard and takes it back",
          "[server][layers][keyboard]")
{
    Rig rig;
    MakeShell(rig);
    OpenKind(rig, 1, W::LayerBar, KeyboardOnDemand);
    OpenKind(rig, 2, W::LayerDock, W::KeyboardNever);
    OpenKind(rig, 3, W::LayerPopover, KeyboardWhileMapped);
    const SurfaceId bar = rig.Id(A, 1);
    CHECK(rig.server.ShellFocusLayer() == 0);
    rig.Req(A, 1, W::ShellFocus{1});
    CHECK(rig.server.ShellFocusLayer() == bar);
    rig.Req(A, 1, W::ShellFocus{0});
    CHECK(rig.server.ShellFocusLayer() == 0);

    SECTION("a press elsewhere, a view and Hidden return it")
    {
        rig.Req(A, 1, W::ShellFocus{1});
        rig.server.ReturnShellFocus();
        CHECK(rig.server.ShellFocusLayer() == 0);
    }
    SECTION("the layer unmapped, destroyed or ended gives it back")
    {
        rig.Req(A, 1, W::ShellFocus{1});
        rig.Req(A, 1, W::Attach{0});
        rig.Commit(A, 1, 0);
        CHECK(rig.server.ShellFocusLayer() == 0);
        // A layer that is not mapped is not given it.
        rig.Req(A, 1, W::ShellFocus{1});
        CHECK(rig.server.ShellFocusLayer() == 0);

        Rig second;
        MakeShell(second);
        OpenKind(second, 1, W::LayerBar, KeyboardOnDemand, Dismissable);
        second.Req(A, 1, W::ShellFocus{1});
        second.server.EndLayers(LayerEnd::Dismissable);
        CHECK(second.server.ShellFocusLayer() == 0);

        Rig third;
        MakeShell(third);
        OpenKind(third, 1, W::LayerBar, KeyboardOnDemand);
        third.Req(A, 1, W::ShellFocus{1});
        third.Bare(A, W::Opcode::DestroySurface, 1);
        CHECK(third.server.ShellFocusLayer() == 0);
    }
    SECTION("the others cannot ask for it")
    {
        rig.Connect(B);
        rig.Window(B, 1, 50, 40, 40);
        rig.Req(B, 1, W::ShellFocus{1});
        CHECK(EndedWith(rig, B) == NotPermitted);
        CHECK(rig.server.ShellFocusLayer() == 0);
    }
}

TEST_CASE("server T7: a bad ShellFocus ends the shell's connection", "[server][layers][keyboard]")
{
    const auto fails = [](const std::function<void(Rig&)>& act)
    {
        Rig rig;
        MakeShell(rig);
        OpenKind(rig, 1, W::LayerBar, KeyboardOnDemand);
        OpenKind(rig, 2, W::LayerDock, W::KeyboardNever);
        rig.Connect(B);
        act(rig);
        CHECK(EndedWith(rig, A) == BadMessage);
        CHECK(rig.server.ShellFocusLayer() == 0);
    };
    fails([](Rig& rig) { rig.Req(A, 2, W::ShellFocus{1}); });
    fails(
        [](Rig& rig)
        {
            rig.CreateSurface(A, 3);
            rig.Req(A, 3, W::ShellFocus{1});
        });
    fails([](Rig& rig) { rig.Send(A, Loose(1, W::ShellFocus{2})); });
}

TEST_CASE("server T7: EndLayers sends LayerDone to what the kind names and nothing else",
          "[server][layers][keyboard]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    MakeShell(rig);
    OpenKind(rig, 1, W::LayerBar, W::KeyboardNever);
    OpenKind(rig, 2, W::LayerPopover, W::KeyboardNever, Dismissable);
    OpenKind(rig, 3, W::LayerPopover, W::KeyboardNever);
    OpenKind(rig, 4, W::LayerModal, KeyboardWhileMapped, Dismissable);
    OpenKind(rig, 5, W::LayerModal, KeyboardWhileMapped);
    rig.New(A);

    SECTION("Modals ends the dismissable modal layers only")
    {
        rig.server.EndLayers(LayerEnd::Modals);
        const Msgs events = rig.New(A);
        CHECK(Objects(events, W::Opcode::LayerDone) == std::vector<uint32_t>{4});
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 4)));
        CHECK(rig.server.IsMapped(rig.Id(A, 2)));
        CHECK(rig.server.IsMapped(rig.Id(A, 5)));
    }
    SECTION("Dismissable ends every dismissable layer, once")
    {
        rig.server.EndLayers(LayerEnd::Dismissable);
        rig.server.EndLayers(LayerEnd::Dismissable);
        const Msgs events = rig.New(A);
        CHECK(Objects(events, W::Opcode::LayerDone) == (std::vector<uint32_t>{2, 4}));
        CHECK(rig.server.IsMapped(rig.Id(A, 1)));
        CHECK(rig.server.IsMapped(rig.Id(A, 3)));
        CHECK(rig.server.IsMapped(rig.Id(A, 5)));
        CHECK(rig.server.PopupEnded(rig.Id(A, 2)));
        CHECK(rig.server.NodeOf(rig.Id(A, 2)) == 0);
        // The buffer is released, and the surface answers to nothing but DestroySurface.
        CHECK(Count(events, W::Opcode::Release, 2) == 1);
        CHECK(rig.server.CurrentBuffer(rig.Id(A, 2)) == 0);
        rig.Attach(A, 2, 2);
        rig.Commit(A, 2, 0);
        rig.Req(A, 2, LayerOf(W::LayerBar, Top | Left));
        CHECK(rig.server.HasClient(A));
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 2)));
        rig.Bare(A, W::Opcode::DestroySurface, 2);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.SurfaceCount(A) == 4);
        CHECK(rig.stale_reads == 0);
        CHECK(CleanPicture(rig));
    }
    SECTION("the zones of an ended layer are not kept")
    {
        Rig zones;
        MakeShell(zones);
        OpenLayer(zones, A, 1, 1, 100, 40,
                  LayerOf(W::LayerPopover, Top | Left | Right, {}, {}, 40, Dismissable, 0, 0));
        CHECK(zones.server.LayerReserved() == Wm::Reserved{40, 0, 0, 0});
        zones.server.EndLayers(LayerEnd::Dismissable);
        CHECK(zones.server.LayerReserved() == Wm::Reserved{});
    }
}

TEST_CASE("server T7: the topmost modal layer and popover with the keyboard", "[server][layers][keyboard]")
{
    Rig rig;
    MakeShell(rig);
    CHECK(rig.server.ModalLayer() == 0);
    CHECK(rig.server.PopoverWithKeyboard() == 0);
    // Keyboard 1 and 0 never take it by being mapped.
    OpenKind(rig, 1, W::LayerModal, KeyboardOnDemand);
    OpenKind(rig, 2, W::LayerPopover, W::KeyboardNever);
    CHECK(rig.server.ModalLayer() == 0);
    CHECK(rig.server.PopoverWithKeyboard() == 0);
    OpenKind(rig, 3, W::LayerModal, KeyboardWhileMapped);
    OpenKind(rig, 4, W::LayerModal, KeyboardWhileMapped);
    OpenKind(rig, 5, W::LayerPopover, KeyboardWhileMapped);
    CHECK(rig.server.ModalLayer() == rig.Id(A, 4));
    CHECK(rig.server.PopoverWithKeyboard() == rig.Id(A, 5));
    // The one mapped last is the topmost, not the one made last.
    rig.Req(A, 3, W::Attach{0});
    rig.Commit(A, 3, 0);
    rig.Attach(A, 3, 3);
    rig.Commit(A, 3, 0);
    CHECK(rig.server.ModalLayer() == rig.Id(A, 3));
    CHECK(rig.server.LayerFlagsOf(rig.Id(A, 3)) == 0);
    CHECK(rig.server.LayerFlagsOf(rig.Id(A, 3) + 1000) == 0);
    rig.server.EndLayers(LayerEnd::Dismissable);
    CHECK(rig.server.ModalLayer() == rig.Id(A, 3));
}

TEST_CASE("server T7: a press on no surface of the shell ends the dismissable popovers",
          "[server][layers][keyboard]")
{
    Rig rig;
    MakeShell(rig);
    rig.Connect(B);
    rig.Window(B, 1, 50, 40, 40);
    OpenKind(rig, 1, W::LayerBar, W::KeyboardNever);
    OpenKind(rig, 2, W::LayerPopover, W::KeyboardNever, Dismissable);
    OpenKind(rig, 3, W::LayerPopover, W::KeyboardNever);
    rig.New(A);

    SECTION("on a surface of the shell it is delivered and nothing ends")
    {
        CHECK_FALSE(rig.server.DismissPopups(rig.Id(A, 1)));
        CHECK(rig.server.IsMapped(rig.Id(A, 2)));
        CHECK(Count(rig.New(A), W::Opcode::LayerDone) == 0);
    }
    SECTION("on another client's surface, or on none, the dismissable one ends and the press "
            "goes nowhere")
    {
        CHECK(rig.server.DismissPopups(rig.Id(B, 1)));
        const Msgs events = rig.New(A);
        CHECK(Objects(events, W::Opcode::LayerDone) == std::vector<uint32_t>{2});
        CHECK(rig.server.IsMapped(rig.Id(A, 3)));
        CHECK_FALSE(rig.server.DismissPopups(0));
        CHECK(rig.server.IsMapped(rig.Id(A, 3)));
    }
    SECTION("on no surface at all")
    {
        CHECK(rig.server.DismissPopups(0));
        CHECK(Objects(rig.New(A), W::Opcode::LayerDone) == std::vector<uint32_t>{2});
    }
}

TEST_CASE("server T7: popups of a layer open without focus, where the layer takes the keyboard",
          "[server][layers][keyboard][popup]")
{
    Rig rig;
    MakeShell(rig);
    OpenKind(rig, 1, W::LayerBar, KeyboardOnDemand);
    OpenKind(rig, 2, W::LayerDock, W::KeyboardNever);
    rig.New(A);
    CHECK(rig.server.PopupLayerParent() == 0);

    SECTION("a popup of a layer with keyboard 1 maps, and its layer is the parent")
    {
        OpenPopupOf(rig, A, 3, 1);
        CHECK(rig.server.IsMapped(rig.Id(A, 3)));
        CHECK(rig.server.ParentOf(rig.Id(A, 3)) == rig.Id(A, 1));
        CHECK(rig.server.PopupLayerParent() == rig.Id(A, 1));
        CHECK(Count(rig.New(A), W::Opcode::PopupDone) == 0);
        // The popup ends: the keyboard goes back.
        rig.server.EndPopups(0);
        CHECK(rig.server.PopupLayerParent() == 0);
    }
    SECTION("a popup of a layer with keyboard 0 ends instead of opening; a tooltip maps")
    {
        OpenPopupOf(rig, A, 3, 2);
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 3)));
        CHECK(rig.server.PopupEnded(rig.Id(A, 3)));
        CHECK(Count(rig.New(A), W::Opcode::PopupDone, 3) == 1);
        OpenPopupOf(rig, A, 4, 2, W::RoleTooltip);
        CHECK(rig.server.IsMapped(rig.Id(A, 4)));
        // A tooltip never holds the keyboard.
        OpenPopupOf(rig, A, 5, 1, W::RoleTooltip);
        CHECK(rig.server.IsMapped(rig.Id(A, 5)));
        CHECK(rig.server.PopupLayerParent() == 0);
    }
    SECTION("during a grab or a view none opens")
    {
        rig.server.SetLayerPopupsBlocked(true);
        OpenPopupOf(rig, A, 3, 1);
        CHECK(rig.server.PopupEnded(rig.Id(A, 3)));
        OpenPopupOf(rig, A, 4, 1, W::RoleTooltip);
        CHECK(rig.server.PopupEnded(rig.Id(A, 4)));
        rig.server.SetLayerPopupsBlocked(false);
        OpenPopupOf(rig, A, 5, 1);
        CHECK(rig.server.IsMapped(rig.Id(A, 5)));
    }
    SECTION("under a modal layer of the shell's, only that layer's popups open")
    {
        OpenKind(rig, 6, W::LayerModal, KeyboardWhileMapped);
        OpenPopupOf(rig, A, 3, 1);
        CHECK(rig.server.PopupEnded(rig.Id(A, 3)));
        OpenPopupOf(rig, A, 4, 6);
        CHECK(rig.server.IsMapped(rig.Id(A, 4)));
        CHECK(rig.server.PopupLayerParent() == rig.Id(A, 6));
    }
    SECTION("a modal layer that maps ends the popups of the other layers")
    {
        OpenPopupOf(rig, A, 3, 1);
        OpenPopupOf(rig, A, 4, 2, W::RoleTooltip);
        REQUIRE(rig.server.IsMapped(rig.Id(A, 3)));
        OpenKind(rig, 6, W::LayerModal, KeyboardWhileMapped);
        CHECK(rig.server.PopupEnded(rig.Id(A, 3)));
        CHECK(rig.server.PopupEnded(rig.Id(A, 4)));
        CHECK(rig.server.PopupLayerParent() == 0);
    }
    SECTION("a window's popup still needs the window's focus, and a layer's popup ends with the layer")
    {
        OpenPopupOf(rig, A, 3, 1);
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        CHECK(rig.server.PopupLayerParent() == 0);
        CHECK(rig.server.PopupEnded(rig.Id(A, 3)));
    }
    SECTION("a layer's popups end when its client stops answering")
    {
        OpenPopupOf(rig, A, 3, 1);
        TickSeconds(rig, 2000, 8000);
        CHECK(rig.server.Unresponsive(A));
        CHECK(rig.server.PopupEnded(rig.Id(A, 3)));
        CHECK(rig.server.PopupLayerParent() == 0);
    }
}

TEST_CASE("server T7: keys and key focus go to a layer as to a window", "[server][layers][keyboard]")
{
    Rig rig;
    MakeShell(rig);
    OpenKind(rig, 1, W::LayerBar, KeyboardOnDemand);
    OpenKind(rig, 2, W::LayerDock, W::KeyboardNever);
    rig.New(A);
    rig.server.SendKeyEnter(rig.Id(A, 1), 0);
    rig.server.SendKey(rig.Id(A, 1), 30, KeyKind::Press, 0, 5);
    rig.server.SendKeyLeave(rig.Id(A, 1));
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::KeyEnter, 1) == 1);
    CHECK(Count(events, W::Opcode::Key, 1) == 1);
    CHECK(Count(events, W::Opcode::KeyLeave, 1) == 1);
    CHECK(rig.server.FocusedSurface() == 0);
    // An unmapped layer hears nothing.
    rig.Req(A, 2, W::Attach{0});
    rig.Commit(A, 2, 0);
    rig.server.SendKeyEnter(rig.Id(A, 2), 0);
    CHECK(Count(rig.New(A), W::Opcode::KeyEnter) == 0);
}

TEST_CASE("server T7: a shell that does not answer loses its modal layers, popovers and popups "
          "(I7)",
          "[server][layers][watchdog]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    MakeShell(rig);
    OpenKind(rig, 1, W::LayerBar, KeyboardOnDemand);
    OpenKind(rig, 2, W::LayerModal, KeyboardWhileMapped);
    OpenKind(rig, 3, W::LayerPopover, W::KeyboardNever, Dismissable);
    OpenKind(rig, 4, W::LayerNotice, W::KeyboardNever);
    OpenKind(rig, 5, W::LayerModal, KeyboardWhileMapped, Dismissable);
    OpenPopupOf(rig, A, 6, 1);
    // The popup of the bar went when the modal layer mapped; open one again to see the watchdog.
    rig.Req(A, 1, W::ShellFocus{1});
    rig.New(A);
    REQUIRE(rig.server.ModalLayer() != 0);

    rig.now = 2000;
    rig.server.Tick(2000);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 1);
    TickSeconds(rig, 3000, 6000);
    // Not yet: 5 s of silence are needed.
    CHECK_FALSE(rig.server.Unresponsive(A));
    CHECK(rig.server.ModalLayer() != 0);
    TickSeconds(rig, 7000, 7000);
    REQUIRE(rig.server.Unresponsive(A));
    const Msgs events = rig.New(A);
    CHECK(Objects(events, W::Opcode::LayerDone) == (std::vector<uint32_t>{2, 3, 5}));
    CHECK(rig.server.ModalLayer() == 0);
    CHECK(rig.server.PopoverWithKeyboard() == 0);
    CHECK(rig.server.ShellFocusLayer() == 0);
    // The bar and the notice are not covering anything the user must get past.
    CHECK(rig.server.IsMapped(rig.Id(A, 1)));
    CHECK(rig.server.IsMapped(rig.Id(A, 4)));
    CHECK(rig.stale_reads == 0);

    SECTION("an answer makes it a shell again, with the layers it has")
    {
        Pong(rig, A, 2);
        CHECK_FALSE(rig.server.Unresponsive(A));
        CHECK(rig.server.IsMapped(rig.Id(A, 1)));
        OpenKind(rig, 7, W::LayerModal, KeyboardWhileMapped);
        CHECK(rig.server.ModalLayer() == rig.Id(A, 7));
    }
    SECTION("a layer of an unresponsive shell that is still mapped is not the keyboard's")
    {
        Rig second;
        MakeShell(second);
        OpenKind(second, 1, W::LayerModal, KeyboardWhileMapped);
        // Marked unresponsive between two ticks.
        TickSeconds(second, 2000, 7000);
        CHECK(second.server.ModalLayer() == 0);
    }
}

TEST_CASE("server T7: a shell is pinged with or without a surface, an ordinary client is not",
          "[server][watchdog]")
{
    Rig rig;
    MakeShell(rig);
    rig.Connect(B);
    rig.server.Tick(1999);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    rig.server.Tick(2000);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 1);
    CHECK(Count(rig.New(B), W::Opcode::Ping) == 0);
    CHECK(rig.server.NextDeadline() > 0);

    SECTION("a reader too")
    {
        Rig other;
        REQUIRE(other.server.GrantRole(GrantFor(Rig::ProcessOf(A), S::RoleAssistive)));
        other.Connect(A);
        other.server.Tick(2000);
        CHECK(Count(other.New(A), W::Opcode::Ping) == 1);
    }
    SECTION("a settings app has no window and no ping")
    {
        Rig other;
        REQUIRE(other.server.GrantRole(GrantFor(Rig::ProcessOf(A), 0)));
        other.Connect(A);
        other.server.Tick(2000);
        CHECK(Count(other.New(A), W::Opcode::Ping) == 0);
    }
    SECTION("the deadline is there for a shell with no layer")
    {
        Rig other;
        MakeShell(other);
        CHECK(other.server.NextDeadline() == 2000);
    }
}

TEST_CASE("server T7: two unanswered pings and 10 s make a role holder stuck, once", "[server][watchdog]")
{
    Rig rig;
    MakeShell(rig);
    rig.now = 2000;
    rig.server.Tick(2000);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 1);
    TickSeconds(rig, 3000, 6000);
    CHECK(Count(rig.New(A), W::Opcode::Ping) == 0);
    TickSeconds(rig, 7000, 7000);
    // The second ping goes when the first one has been unanswered for 5 s.
    const Msgs second = rig.New(A);
    REQUIRE(Count(second, W::Opcode::Ping) == 1);
    std::vector<uint64_t> stuck;
    TickSeconds(rig, 8000, 11000);
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.empty());
    TickSeconds(rig, 12000, 12000);
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck == std::vector<uint64_t>{static_cast<uint64_t>(Rig::ProcessOf(A))});
    TickSeconds(rig, 13000, 30000);
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.empty());
    // No wake is asked for any more.
    CHECK(rig.server.NextDeadline() < 0);

    SECTION("an answer to either ping clears both")
    {
        Rig other;
        MakeShell(other);
        other.now = 2000;
        other.server.Tick(2000);
        TickSeconds(other, 3000, 7000);
        REQUIRE(other.server.Unresponsive(A));
        Pong(other, A, 1);
        CHECK_FALSE(other.server.Unresponsive(A));
        TickSeconds(other, 8000, 8000);
        std::vector<uint64_t> none;
        other.server.TakeStuckRoleHolders(&none);
        CHECK(none.empty());
        CHECK(other.server.HasClient(A));
    }
    SECTION("a ping never sent is still an error")
    {
        Rig other;
        MakeShell(other);
        Pong(other, A, 5);
        CHECK(EndedWith(other, A) == BadMessage);
    }
}

TEST_CASE("server T7: a late loop ends nobody and restarts the count (I7)", "[server][watchdog]")
{
    Rig rig;
    MakeShell(rig);
    OpenKind(rig, 1, W::LayerModal, KeyboardWhileMapped);
    rig.now = 2000;
    rig.server.Tick(2000);
    TickSeconds(rig, 3000, 4000);
    // The guest was paused for a minute.
    rig.now = 64000;
    rig.server.Tick(64000);
    CHECK_FALSE(rig.server.Unresponsive(A));
    CHECK(rig.server.IsMapped(rig.Id(A, 1)));
    std::vector<uint64_t> stuck;
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.empty());
    // The count starts at the late wake: 5 s to unresponsive, 10 s to stuck.
    TickSeconds(rig, 65000, 68000);
    CHECK_FALSE(rig.server.Unresponsive(A));
    TickSeconds(rig, 69000, 69000);
    CHECK(rig.server.Unresponsive(A));
    CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
    TickSeconds(rig, 70000, 73000);
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.empty());
    TickSeconds(rig, 74000, 74000);
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.size() == 1);

    SECTION("a wake a second late is not late")
    {
        Rig other;
        MakeShell(other);
        other.now = 2000;
        other.server.Tick(2000);
        // Due at 3000: 4000 is exactly one second late.
        other.now = 4000;
        other.server.Tick(4000);
        TickSeconds(other, 5000, 7000);
        CHECK(other.server.Unresponsive(A));
    }
    SECTION("an ordinary client is counted by its own clock as before")
    {
        Rig other;
        other.Connect(A);
        other.Window(A, 1, 1, 40, 40);
        other.now = 2000;
        other.server.Tick(2000);
        other.now = 64000;
        other.server.Tick(64000);
        CHECK(other.server.Unresponsive(A));
    }
}

TEST_CASE("server T7: Super+Shift+Alt+Esc reports the shell once until it answers",
          "[server][watchdog]")
{
    Rig rig;
    std::vector<uint64_t> stuck;
    rig.server.ReportShellStuck();
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.empty());
    MakeShell(rig);
    rig.Connect(B);
    rig.server.ReportShellStuck();
    rig.server.ReportShellStuck();
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck == std::vector<uint64_t>{static_cast<uint64_t>(Rig::ProcessOf(A))});
    // The process is already named: more presses, and the watchdog's silence, queue nothing.
    rig.server.ReportShellStuck();
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.empty());
    rig.now = 2000;
    rig.server.Tick(2000);
    TickSeconds(rig, 3000, 20000);
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck.empty());

    SECTION("an answer makes it reportable again")
    {
        Rig other;
        MakeShell(other);
        other.server.ReportShellStuck();
        other.server.TakeStuckRoleHolders(&stuck);
        other.now = 2000;
        other.server.Tick(2000);
        Pong(other, A, 1);
        other.server.ReportShellStuck();
        other.server.TakeStuckRoleHolders(&stuck);
        CHECK(stuck.size() == 1);
    }
    SECTION("two presses and then silence name the process once")
    {
        Rig other;
        MakeShell(other);
        other.now = 2000;
        other.server.Tick(2000);
        other.server.ReportShellStuck();
        other.server.ReportShellStuck();
        TickSeconds(other, 3000, 14000);
        other.server.TakeStuckRoleHolders(&stuck);
        CHECK(stuck == std::vector<uint64_t>{static_cast<uint64_t>(Rig::ProcessOf(A))});
        other.server.ReportShellStuck();
        other.server.TakeStuckRoleHolders(&stuck);
        CHECK(stuck.empty());
    }
}

// M42 A1e1: who may ask Force Quit and which process it ends (design 1.5, I5, I13, T9).

namespace
{

constexpr uint32_t Shell = 40;
constexpr uint32_t Daemon = 41;
constexpr uint32_t Bystander = 42;

// A shell that has attached, and the processes the kernel named for the other connections.
struct ForceRig
{
    Rig rig;

    ForceRig()
    {
        rig.plain = {A, B, Daemon, Bystander};
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
        rig.Connect(Shell);
        rig.Req(Shell, 0, W::ShellAttach{0});
        REQUIRE(rig.server.ShellClient() == Shell);
        for (const ClientId client : {A, B, Daemon, Bystander})
        {
            rig.fake.process_of[client] = Rig::ProcessOf(client);
        }
    }

    // `client` has a window and has not answered for long enough to be unresponsive.
    void Hang(ClientId client)
    {
        rig.Connect(client);
        rig.Window(client, 1, 1, 100, 80);
        rig.New(client);
    }

    void Hangs()
    {
        rig.server.Tick(2000);
        rig.server.Tick(7000);
    }

    void ForceQuit(uint32_t app, uint32_t window = 0)
    {
        rig.Req(Shell, 0, W::ShellAction{W::ActionForceQuit, window, app, 0});
    }
};

} // namespace

TEST_CASE("server T9: Force Quit needs an attached shell and ends only an app that does not answer",
          "[server][shell]")
{
    SECTION("a client with no role is ended for asking")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(B, 1, 1, 100, 80);
        rig.server.Tick(2000);
        rig.server.Tick(7000);
        REQUIRE(rig.server.Unresponsive(B));
        rig.Req(A, 0, W::ShellAction{W::ActionForceQuit, 0, B, 0});
        CHECK(EndedWith(rig, A) == NotPermitted);
        CHECK(rig.fake.kills.empty());
        CHECK(rig.server.HasClient(B));
    }
    SECTION("a client with another role is ended for asking")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(A), S::RoleSettings)));
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(B, 1, 1, 100, 80);
        rig.server.Tick(2000);
        rig.server.Tick(7000);
        rig.Req(A, 0, W::ShellAction{W::ActionForceQuit, 0, B, 0});
        CHECK(EndedWith(rig, A) == NotPermitted);
        CHECK(rig.fake.kills.empty());
    }
    SECTION("a shell that has not attached is ended for asking")
    {
        Rig rig;
        MakeShell(rig, A);
        rig.Connect(B);
        rig.Window(B, 1, 1, 100, 80);
        rig.server.Tick(2000);
        rig.server.Tick(7000);
        rig.Req(A, 0, W::ShellAction{W::ActionForceQuit, 0, B, 0});
        CHECK(EndedWith(rig, A) == BadMessage);
        CHECK(rig.fake.kills.empty());
        CHECK(rig.server.HasClient(B));
    }
    SECTION("an app that answers is not ended")
    {
        ForceRig f;
        f.Hang(A);
        f.rig.server.Tick(2000);
        f.rig.Req(A, 0, W::Pong{1});
        f.rig.server.Tick(7000);
        REQUIRE_FALSE(f.rig.server.Unresponsive(A));
        f.ForceQuit(A);
        CHECK(f.rig.fake.kills.empty());
        CHECK(f.rig.server.HasClient(A));
        CHECK(f.rig.server.HasClient(Shell));
    }
}

TEST_CASE("server T9: Force Quit asks again at the moment it acts (the second check)",
          "[server][shell]")
{
    ForceRig f;
    f.Hang(A);
    f.Hangs();
    REQUIRE(f.rig.server.Unresponsive(A));
    // The shell saw the flag, then the app answered: the shell's list is a step behind.
    f.rig.Req(A, 0, W::Pong{1});
    REQUIRE_FALSE(f.rig.server.Unresponsive(A));
    f.ForceQuit(A);
    CHECK(f.rig.fake.kills.empty());
    CHECK(f.rig.server.HasClient(A));
    // Hung again: now it is ended.
    f.rig.server.Tick(20000);
    f.rig.server.Tick(26000);
    REQUIRE(f.rig.server.Unresponsive(A));
    f.ForceQuit(A);
    CHECK(f.rig.fake.kills == std::vector<ClientId>{A});
    CHECK_FALSE(f.rig.server.HasClient(A));
}

TEST_CASE("server T9: Force Quit ends the process the connection was accepted from and no other",
          "[server][shell]")
{
    ForceRig f;
    f.Hang(A);
    f.Hang(B);
    f.Hangs();
    REQUIRE(f.rig.server.Unresponsive(A));
    REQUIRE(f.rig.server.Unresponsive(B));
    // What the shell can put in a request besides the app: another app's window and a value that
    // looks like another process.
    f.ForceQuit(A, f.rig.Id(B, 1));
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionForceQuit, f.rig.Id(B, 1), A, 0});
    CHECK(f.rig.fake.kills == std::vector<ClientId>{A});
    CHECK(f.rig.fake.killed == std::vector<int64_t>{Rig::ProcessOf(A)});
    CHECK(f.rig.server.HasClient(B));
    CHECK(f.rig.server.IsMapped(f.rig.Id(B, 1)));
    // A title that names B's process changes nothing either.
    W::SetTitle title = {};
    W::CopyString(title.title, W::TitleLength, std::to_string(Rig::ProcessOf(A)).c_str());
    f.rig.Req(B, 1, title);
    f.ForceQuit(B);
    CHECK(f.rig.fake.killed == (std::vector<int64_t>{Rig::ProcessOf(A), Rig::ProcessOf(B)}));
    // Nothing is ended twice.
    f.ForceQuit(A);
    CHECK(f.rig.fake.kills.size() == 2);
}

TEST_CASE("server T9: Force Quit never reaches a process that holds a role (I5)", "[server][shell]")
{
    ForceRig f;
    // A settings process that stopped answering.
    REQUIRE(f.rig.server.GrantRole(GrantFor(Rig::ProcessOf(Daemon), S::RoleSettings, "settings")));
    f.Hang(Daemon);
    f.Hangs();
    REQUIRE(f.rig.server.Unresponsive(Daemon));
    f.ForceQuit(Daemon);
    CHECK(f.rig.fake.kills.empty());
    CHECK(f.rig.server.HasClient(Daemon));
    // The shell itself, named as an app and as a window's app.
    f.ForceQuit(Shell);
    CHECK(f.rig.fake.kills.empty());
    CHECK(f.rig.server.HasClient(Shell));
    // The role is asked now: once revoked the process is an app like any other.
    f.rig.server.RevokeRole(Rig::ProcessOf(Daemon));
    f.ForceQuit(Daemon);
    CHECK(f.rig.fake.kills == std::vector<ClientId>{Daemon});
}

TEST_CASE("server T9: an Assistive grant without Service is found as an app, and its "
          "Force Quit is refused",
          "[server][shell]")
{
    ForceRig f;
    REQUIRE(f.rig.server.GrantRole(GrantFor(Rig::ProcessOf(Daemon), S::RoleAssistive, "granted")));
    f.Hang(Daemon);
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionQuit, 0, Daemon, 0});
    CHECK(Count(f.rig.New(Daemon), W::Opcode::QuitRequested) == 1);
    f.Hangs();
    REQUIRE(f.rig.server.Unresponsive(Daemon));
    f.ForceQuit(Daemon);
    CHECK(f.rig.fake.kills.empty());
    CHECK(f.rig.server.HasClient(Daemon));
}

TEST_CASE("server T9: Force Quit names an app that has no window by its flags, and no other number",
          "[server][shell]")
{
    ForceRig f;
    f.rig.Connect(Daemon);
    f.rig.Req(Daemon, 0, W::SetAppFlags{W::AppOpensWindows});
    f.rig.Connect(Bystander);
    f.rig.New(Daemon);
    f.Hangs();
    REQUIRE(f.rig.server.Unresponsive(Daemon));
    // A connection that told nothing is nobody's to end, however it is named.
    f.ForceQuit(Bystander);
    CHECK(f.rig.fake.kills.empty());
    for (const uint32_t number : {0U, 9999U, 0xFFFFFFFFU})
    {
        f.ForceQuit(number);
    }
    CHECK(f.rig.fake.kills.empty());
    f.ForceQuit(Daemon);
    CHECK(f.rig.fake.kills == std::vector<ClientId>{Daemon});
    CHECK(f.rig.server.HasClient(Bystander));
}

TEST_CASE("server T9: the shell's actions on numbers it was never given end nothing",
          "[server][shell]")
{
    ForceRig f;
    f.rig.Connect(A);
    f.rig.Window(A, 1, 1, 100, 80);
    f.rig.New(A);
    const uint32_t numbers[] = {0, 1, 2, Shell, 77, 0x80000000U, 0xFFFFFFFFU};
    for (const uint32_t number : numbers)
    {
        for (const uint32_t action :
             {W::ActionActivate, W::ActionMinimize, W::ActionRestore, W::ActionClose,
              W::ActionShowDesktop, W::ActionWindowMenu, W::ActionOpenWindow, W::ActionQuit,
              W::ActionForceQuit, W::ActionHideApp})
        {
            INFO(number << " " << action);
            f.rig.Req(Shell, 0, W::ShellAction{action, number, number, 0});
            CHECK(f.rig.server.HasClient(Shell));
        }
    }
    CHECK(f.rig.fake.kills.empty());
    CHECK(f.rig.server.HasClient(A));
    // An invalid action ends the shell's connection and nothing else.
    f.rig.Req(Shell, 0, W::ShellAction{99, 0, 0, 0});
    CHECK(EndedWith(f.rig, Shell) == BadMessage);
    CHECK(f.rig.server.HasClient(A));
}

TEST_CASE("server T9: Quit and OpenWindow reach the app, and only a living app that answers",
          "[server][shell]")
{
    ForceRig f;
    f.rig.Connect(A);
    f.rig.Window(A, 1, 1, 100, 80);
    f.rig.New(A);
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionQuit, 0, A, 0});
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionOpenWindow, 0, A, 0});
    const Msgs events = f.rig.New(A);
    CHECK(Count(events, W::Opcode::QuitRequested) == 1);
    CHECK(Count(events, W::Opcode::OpenWindow) == 1);
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionQuit, 0, Shell, 0});
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionQuit, 0, 5000, 0});
    CHECK(f.rig.server.HasClient(Shell));
    CHECK(Count(f.rig.New(Shell), W::Opcode::QuitRequested) == 0);
    f.Hangs();
    f.rig.New(A);
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionQuit, 0, A, 0});
    CHECK(Count(f.rig.New(A), W::Opcode::QuitRequested) == 0);
}

TEST_CASE("server T9: a second shell attach by the same process takes the place", "[server][shell]")
{
    ForceRig f;
    constexpr ClientId Next = 43;
    REQUIRE(f.rig.server.Accept(Next, Rig::ProcessOf(Shell), f.rig.now, true));
    W::Hello hello = {};
    hello.magic = W::Magic;
    hello.version = W::Version;
    W::CopyString(hello.app_id, W::AppIdLength, "shell");
    f.rig.Req(Next, 0, hello);
    f.rig.Req(Next, 0, W::ShellAttach{0});
    CHECK(f.rig.server.ShellClient() == Next);
    // The old connection is no longer the shell's: its actions end it.
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionActivate, 0, 0, 0});
    CHECK(EndedWith(f.rig, Shell) == NotPermitted);
}

TEST_CASE("server T9: the shell's own requests are checked, and a bad one ends only the shell",
          "[server][shell]")
{
    SECTION("attach: flags, twice, and before it")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
        rig.Connect(Shell);
        rig.Req(Shell, 0, W::ShellAttach{1});
        CHECK(EndedWith(rig, Shell) == BadMessage);
        rig.Connect(Shell);
        rig.Req(Shell, 0, W::SetIconRect{1, 0, 0, 10, 10});
        CHECK(EndedWith(rig, Shell) == BadMessage);
        rig.Connect(Shell);
        rig.Req(Shell, 0, W::ShellAttach{0});
        rig.Req(Shell, 0, W::ShellAttach{0});
        CHECK(EndedWith(rig, Shell) == BadMessage);
        CHECK(rig.server.ShellClient() == 0);
    }
    SECTION("values the action does not take")
    {
        const std::vector<W::ShellAction> bad = {
            {W::ActionSnap, 1, 0, 8},          {W::ActionSetWorkspace, 0, 0, 0},
            {W::ActionSetWorkspace, 0, 0, 10}, {W::ActionMoveToWorkspace, 1, 0, 0},
            {W::ActionClose, 1, 0, 1},         {W::ActionForceQuit, 0, 1, 1},
            {0, 0, 0, 0},                      {99, 0, 0, 0},
        };
        for (const W::ShellAction& action : bad)
        {
            INFO(action.action << " " << action.value);
            ForceRig f;
            f.rig.Connect(A);
            f.rig.Req(Shell, 0, action);
            CHECK(EndedWith(f.rig, Shell) == BadMessage);
            CHECK(f.rig.server.HasClient(A));
            CHECK(f.rig.fake.kills.empty());
        }
    }
    SECTION("icon rectangles: only for apps that are there, at most 32, and not kept across a shell")
    {
        ForceRig f;
        f.rig.Connect(A);
        f.rig.Window(A, 1, 1, 100, 80);
        G::Rectangle rect;
        f.rig.Req(Shell, 0, W::SetIconRect{A, 10, 20, 30, 40});
        REQUIRE(f.rig.server.IconRectOf(A, &rect));
        CHECK(rect.x == 10);
        CHECK(rect.height == 40);
        f.rig.Req(Shell, 0, W::SetIconRect{A, 0, 0, 0, 0});
        CHECK_FALSE(f.rig.server.IconRectOf(A, &rect));
        // An app that is not there, and the shell itself, which is no app.
        f.rig.Req(Shell, 0, W::SetIconRect{77, 1, 1, 10, 10});
        f.rig.Req(Shell, 0, W::SetIconRect{Shell, 1, 1, 10, 10});
        CHECK_FALSE(f.rig.server.IconRectOf(77, &rect));
        CHECK_FALSE(f.rig.server.IconRectOf(Shell, &rect));
        CHECK(f.rig.server.HasClient(Shell));
        f.rig.Req(Shell, 0, W::SetIconRect{A, 1, 1, 10, 10});
        REQUIRE(f.rig.server.IconRectOf(A, &rect));
        // A new shell connection of the process starts with none.
        REQUIRE(f.rig.server.Accept(43, Rig::ProcessOf(Shell), f.rig.now, true));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, "shell");
        f.rig.Req(43, 0, hello);
        f.rig.Req(43, 0, W::ShellAttach{0});
        CHECK_FALSE(f.rig.server.IconRectOf(A, &rect));
        // Out of range values end the shell.
        f.rig.Req(43, 0, W::SetIconRect{A, 0, 0, 100000, 10});
        CHECK(EndedWith(f.rig, 43) == BadMessage);
    }
}

// ----------------------------------------------------------------------------------------------
// M42 A1e2: the menus an app exports and the choices the shell sends back (design 1.6, D8, I10,
// I12, T8)

namespace
{

W::MenuItem MenuEntry(uint32_t serial, uint32_t index, uint32_t menu, uint32_t id,
                      const char* text, uint32_t kind = W::MenuKindItem,
                      uint32_t flags = W::MenuEnabled)
{
    W::MenuItem item = {};
    item.serial = serial;
    item.index = index;
    item.menu = menu;
    item.kind = kind;
    item.flags = flags;
    item.id = id;
    W::CopyString(item.text, W::MenuTextLength, text);
    return item;
}

// One title, then `count - 1` items of it; ids are the index.
std::vector<W::MenuItem> MenuList(uint32_t serial, uint32_t count)
{
    std::vector<W::MenuItem> items;
    for (uint32_t index = 0; index < count; ++index)
    {
        items.push_back(index == 0 ? MenuEntry(serial, 0, 0, 0, "File")
                                   : MenuEntry(serial, index, 1, index, "Item"));
    }
    return items;
}

void SendMenu(Rig& rig, ClientId client, uint32_t serial, const std::vector<W::MenuItem>& items)
{
    rig.Req(client, 0, W::MenuBegin{serial, static_cast<uint32_t>(items.size())});
    for (const W::MenuItem& item : items)
    {
        rig.Req(client, 0, item);
    }
    rig.Req(client, 0, W::MenuEnd{serial});
}

constexpr size_t MenuBound = size_t{2} * W::MaxMenuItems * sizeof(W::MenuItem);

struct MenuRig
{
    Rig rig;

    MenuRig()
    {
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
        rig.Connect(Shell);
        rig.Req(Shell, 0, W::ShellAttach{0});
        REQUIRE(rig.server.ShellClient() == Shell);
    }

    Server::MenuInfo Info(ClientId client)
    {
        Server::MenuInfo info = {};
        REQUIRE(rig.server.MenuOf(client, &info));
        return info;
    }

    std::vector<W::MenuChosen> Chosen(ClientId client)
    {
        std::vector<W::MenuChosen> found;
        for (const W::Message& message : rig.New(client))
        {
            if (message.opcode == W::Opcode::MenuChosen)
            {
                CHECK(message.object == 0);
                found.push_back(message.body.menu_chosen);
            }
        }
        return found;
    }
};

} // namespace

TEST_CASE("server T8: a complete menu list is kept, and only a complete one replaces it",
          "[server][menus]")
{
    MenuRig f;
    f.rig.Connect(A);
    Server::MenuInfo none = {};
    CHECK_FALSE(f.rig.server.MenuOf(A, &none));
    SendMenu(f.rig, A, 7, MenuList(7, 5));
    REQUIRE(f.rig.server.HasClient(A));
    const Server::MenuInfo first = f.Info(A);
    CHECK(first.serial == 7);
    CHECK(first.count == 5);
    for (uint32_t index = 0; index < 5; ++index)
    {
        const W::MenuItem* item = f.rig.server.MenuItemOf(A, index);
        REQUIRE(item != nullptr);
        CHECK(item->index == index);
        CHECK(item->id == index);
    }
    CHECK(f.rig.server.MenuItemOf(A, 5) == nullptr);
    CHECK(f.rig.server.MenuItemOf(77, 0) == nullptr);

    SECTION("a list that is begun and not ended leaves the old one")
    {
        f.rig.Req(A, 0, W::MenuBegin{8, 3});
        f.rig.Req(A, 0, MenuEntry(8, 0, 0, 0, "Edit"));
        CHECK(f.Info(A).serial == 7);
        CHECK(f.Info(A).generation == first.generation);
        // A third begin throws the partial list away, and so does a list begun and ended again.
        SendMenu(f.rig, A, 9, MenuList(9, 2));
        CHECK(f.Info(A).serial == 9);
        CHECK(f.Info(A).count == 2);
        CHECK(f.Info(A).generation > first.generation);
    }
    SECTION("a list with the same serial is another list")
    {
        SendMenu(f.rig, A, 7, MenuList(7, 3));
        CHECK(f.Info(A).generation > first.generation);
        CHECK(f.Info(A).count == 3);
    }
    SECTION("an empty list is a list")
    {
        SendMenu(f.rig, A, 8, {});
        CHECK(f.Info(A).count == 0);
        CHECK(f.Info(A).generation > first.generation);
    }
    SECTION("the biggest list")
    {
        SendMenu(f.rig, A, 9, MenuList(9, W::MaxMenuItems));
        REQUIRE(f.rig.server.HasClient(A));
        CHECK(f.Info(A).count == W::MaxMenuItems);
        CHECK(f.rig.server.MenuBytesOf(A) <= MenuBound);
    }
    SECTION("lists are the client's own")
    {
        f.rig.Connect(B);
        CHECK_FALSE(f.rig.server.MenuOf(B, &none));
        SendMenu(f.rig, B, 1, MenuList(1, 2));
        CHECK(f.Info(A).serial == 7);
        CHECK(f.Info(B).serial == 1);
        CHECK(f.Info(B).generation != f.Info(A).generation);
    }
    SECTION("the app is marked as having menus while its list has items")
    {
        f.rig.Req(A, 0, W::SetAppFlags{W::AppOpensWindows});
        std::vector<Server::AppInfo> apps;
        f.rig.server.AppsOf(&apps);
        REQUIRE(apps.size() == 1);
        CHECK((apps[0].flags & W::ShellAppHasMenus) != 0);
        SendMenu(f.rig, A, 8, {});
        f.rig.server.AppsOf(&apps);
        CHECK((apps[0].flags & W::ShellAppHasMenus) == 0);
    }
    SECTION("the client's end takes its lists")
    {
        f.rig.server.ClientGone(A);
        CHECK_FALSE(f.rig.server.MenuOf(A, &none));
        CHECK(f.rig.server.MenuBytesOf(A) == 0);
    }
}

TEST_CASE("server T8: a list that is not a list ends the client, and the old list stays",
          "[server][menus]")
{
    struct Case
    {
        const char* name;
        std::vector<Bytes> messages;
    };
    const auto begin = [](uint32_t serial, uint32_t count) { return Make(0, W::MenuBegin{serial, count}); };
    const auto item = [](const W::MenuItem& entry) { return Make(0, entry); };
    const auto end = [](uint32_t serial) { return Make(0, W::MenuEnd{serial}); };
    W::MenuItem control = MenuEntry(2, 1, 1, 1, "Item");
    control.text[1] = '\x01';
    W::MenuItem checked = MenuEntry(2, 1, 1, 1, "Item", W::MenuKindItem, W::MenuChecked);
    W::MenuItem glyph = MenuEntry(2, 1, 1, 1, "Item");
    glyph.glyph = 0xFFFF;
    W::MenuItem separator_text = MenuEntry(2, 1, 1, 1, "x", W::MenuKindSeparator);
    W::MenuItem title_header = MenuEntry(2, 0, 0, 0, "File", W::MenuKindHeader);
    W::MenuItem tab_first = MenuEntry(2, 1, 1, 1, "\tOpen");
    W::MenuItem empty = MenuEntry(2, 1, 1, 1, "");
    W::MenuItem menu_13 = MenuEntry(2, 1, 13, 1, "Item");
    W::MenuItem index_256 = MenuEntry(2, 256, 1, 1, "Item");
    W::MenuItem unknown_kind = MenuEntry(2, 1, 1, 1, "Item", 3);
    const std::vector<Case> cases = {
        {"count 257", {begin(2, 257)}},
        {"count of a million", {begin(2, 1000000)}},
        {"an item before any begin", {item(MenuEntry(2, 0, 0, 0, "File"))}},
        {"an end before any begin", {end(2)}},
        {"an item of another serial", {begin(2, 2), item(MenuEntry(3, 0, 0, 0, "File"))}},
        {"an item past the count", {begin(2, 1), item(MenuEntry(2, 0, 0, 0, "File")),
                                    item(MenuEntry(2, 1, 1, 1, "Item"))}},
        {"an item out of order", {begin(2, 2), item(MenuEntry(2, 1, 1, 1, "Item"))}},
        {"an item twice", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")),
                           item(MenuEntry(2, 0, 0, 0, "File"))}},
        {"an end with a missing item", {begin(2, 3), item(MenuEntry(2, 0, 0, 0, "File")),
                                        item(MenuEntry(2, 1, 1, 1, "Item")), end(2)}},
        {"an end of another serial", {begin(2, 1), item(MenuEntry(2, 0, 0, 0, "File")), end(3)}},
        {"an end twice", {begin(2, 1), item(MenuEntry(2, 0, 0, 0, "File")), end(2), end(2)}},
        {"an item after the end", {begin(2, 1), item(MenuEntry(2, 0, 0, 0, "File")), end(2),
                                   item(MenuEntry(2, 1, 1, 1, "Item"))}},
        {"an item of a menu with no title", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")),
                                             item(menu_13), end(2)}},
        {"a control character", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")), item(control)}},
        {"checked without check", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")),
                                   item(checked)}},
        {"an unknown glyph", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")), item(glyph)}},
        {"a separator with text", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")),
                                   item(separator_text)}},
        {"a header as a title", {begin(2, 1), item(title_header)}},
        {"a label that starts with a tab", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")),
                                            item(tab_first)}},
        {"an empty label", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")), item(empty)}},
        {"index 256", {begin(2, 256), item(index_256)}},
        {"an unknown kind", {begin(2, 2), item(MenuEntry(2, 0, 0, 0, "File")), item(unknown_kind)}},
        {"flags that are not menu flags", {Make(0, W::MenuState{1, 1, 8})}},
    };
    for (const Case& entry : cases)
    {
        INFO(entry.name);
        MenuRig f;
        f.rig.Connect(A);
        SendMenu(f.rig, A, 1, MenuList(1, 3));
        const Server::MenuInfo before = f.Info(A);
        for (const Bytes& message : entry.messages)
        {
            if (f.rig.server.HasClient(A))
            {
                f.rig.Send(A, message);
            }
        }
        CHECK(EndedWith(f.rig, A) == BadMessage);
        CHECK(f.rig.server.MenuBytesOf(A) == 0);
        // Nobody else is touched.
        CHECK(f.rig.server.HasClient(Shell));
    }

    SECTION("a client that only wrote half a list keeps the list it had")
    {
        MenuRig f;
        f.rig.Connect(A);
        SendMenu(f.rig, A, 1, MenuList(1, 3));
        f.rig.Req(A, 0, W::MenuBegin{2, 10});
        f.rig.Req(A, 0, MenuEntry(2, 0, 0, 0, "File"));
        CHECK(f.Info(A).serial == 1);
        CHECK(f.Info(A).count == 3);
    }
    SECTION("twelve titles and a thirteenth")
    {
        MenuRig f;
        f.rig.Connect(A);
        std::vector<W::MenuItem> twelve;
        for (uint32_t index = 0; index < 12; ++index)
        {
            twelve.push_back(MenuEntry(1, index, 0, 0, "Menu"));
        }
        SendMenu(f.rig, A, 1, twelve);
        REQUIRE(f.rig.server.HasClient(A));
        CHECK(f.Info(A).count == 12);
        twelve.push_back(MenuEntry(2, 12, 0, 0, "Menu"));
        for (W::MenuItem& entry : twelve)
        {
            entry.serial = 2;
        }
        SendMenu(f.rig, A, 2, twelve);
        CHECK(EndedWith(f.rig, A) == BadMessage);
    }
}

TEST_CASE("server T8: a client's lists stay within their bound, whatever it sends",
          "[server][menus]")
{
    // A new list at every step, some of them cut short or wrong, from all 32 clients.
    MenuRig f;
    std::mt19937 random(2026);
    size_t worst = 0;
    for (ClientId client = 1; client <= 30; ++client)
    {
        f.rig.Connect(client);
    }
    for (int step = 0; step < 3000; ++step)
    {
        const ClientId client = 1 + random() % 30;
        if (!f.rig.server.HasClient(client))
        {
            f.rig.Connect(client);
        }
        const uint32_t serial = 1 + random() % 6;
        const uint32_t count = random() % 10 == 0 ? W::MaxMenuItems : random() % 20;
        switch (random() % 4)
        {
        case 0:
            SendMenu(f.rig, client, serial, MenuList(serial, count));
            break;
        case 1:
            f.rig.Req(client, 0, W::MenuBegin{serial, count});
            for (uint32_t index = 0; index < count && index < 5; ++index)
            {
                f.rig.Req(client, 0, MenuList(serial, count)[index]);
            }
            break;
        case 2:
            f.rig.Req(client, 0, W::MenuState{serial, random() % 6, random() % 8});
            break;
        default:
            f.rig.Req(client, 0, W::MenuBegin{serial, count});
            f.rig.Req(client, 0, W::MenuEnd{serial});
            break;
        }
        size_t total = 0;
        for (ClientId each = 1; each <= 30; ++each)
        {
            const size_t bytes = f.rig.server.MenuBytesOf(each);
            CHECK(bytes <= MenuBound);
            total += bytes;
        }
        worst = std::max(worst, total);
    }
    CHECK(worst <= size_t{32} * MenuBound);
    CHECK(worst > 0);
}

TEST_CASE("server T8: a state changes the first item with its id, on the list it names",
          "[server][menus]")
{
    MenuRig f;
    f.rig.Connect(A);
    SendMenu(f.rig, A, 3, MenuList(3, 4));
    const Server::MenuInfo before = f.Info(A);
    f.rig.Req(A, 0, W::MenuState{3, 2, W::MenuCheck | W::MenuChecked | W::MenuEnabled});
    CHECK(f.rig.server.MenuItemOf(A, 2)->flags == (W::MenuCheck | W::MenuChecked | W::MenuEnabled));
    CHECK(f.Info(A).states == before.states + 1);
    CHECK(f.Info(A).generation == before.generation);
    // The same flags again change nothing.
    f.rig.Req(A, 0, W::MenuState{3, 2, W::MenuCheck | W::MenuChecked | W::MenuEnabled});
    CHECK(f.Info(A).states == before.states + 1);
    // An old serial and an id that is not there are not errors and change nothing.
    f.rig.Req(A, 0, W::MenuState{2, 1, 0});
    f.rig.Req(A, 0, W::MenuState{3, 99, 0});
    REQUIRE(f.rig.server.HasClient(A));
    CHECK(f.rig.server.MenuItemOf(A, 1)->flags == W::MenuEnabled);
    CHECK(f.Info(A).states == before.states + 1);
    // A state for the list being sent applies to it, and the complete list is left as it is.
    f.rig.Req(A, 0, W::MenuBegin{4, 2});
    f.rig.Req(A, 0, MenuEntry(4, 0, 0, 0, "File"));
    f.rig.Req(A, 0, MenuEntry(4, 1, 1, 1, "Item"));
    f.rig.Req(A, 0, W::MenuState{4, 1, 0});
    CHECK(f.rig.server.MenuItemOf(A, 1)->flags == W::MenuEnabled);
    f.rig.Req(A, 0, W::MenuEnd{4});
    CHECK(f.rig.server.MenuItemOf(A, 1)->flags == 0);
    CHECK(f.Info(A).states == 0);
    // The next list with the same serial: a state between its begin and end is not lost.
    f.rig.Req(A, 0, W::MenuBegin{4, 4});
    for (const W::MenuItem& item : MenuList(4, 4))
    {
        f.rig.Req(A, 0, item);
    }
    f.rig.Req(A, 0, W::MenuState{4, 1, 0});
    CHECK(f.rig.server.MenuItemOf(A, 1)->flags == 0);
    f.rig.Req(A, 0, W::MenuEnd{4});
    CHECK(f.rig.server.MenuItemOf(A, 1)->flags == 0);
    CHECK(f.rig.server.MenuItemOf(A, 2)->flags == W::MenuEnabled);
}

TEST_CASE("server T8: a choice reaches the app that owns the list it names, and no other",
          "[server][menus]")
{
    MenuRig f;
    f.rig.Connect(A);
    f.rig.Connect(B);
    SendMenu(f.rig, A, 5, MenuList(5, 4));
    SendMenu(f.rig, B, 5, MenuList(5, 4));
    f.rig.New(A);
    f.rig.New(B);

    f.rig.Req(Shell, 0, W::AppMenuChoose{A, 5, 2});
    const std::vector<W::MenuChosen> chosen = f.Chosen(A);
    REQUIRE(chosen.size() == 1);
    CHECK(chosen[0].serial == 5);
    CHECK(chosen[0].id == 2);
    CHECK(f.Chosen(B).empty());

    SECTION("an old serial, a newer one and one that was never used are dropped")
    {
        SendMenu(f.rig, A, 6, MenuList(6, 4));
        f.rig.New(A);
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 5, 2});
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 7, 2});
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 0, 2});
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 0xFFFFFFFFU, 2});
        CHECK(f.Chosen(A).empty());
        CHECK(f.rig.server.HasClient(Shell));
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 6, 3});
        REQUIRE(f.Chosen(A).size() == 1);
    }
    SECTION("an id that is no enabled item of the list is dropped")
    {
        std::vector<W::MenuItem> items = MenuList(6, 3);
        items.push_back(MenuEntry(6, 3, 1, 3, "Off", W::MenuKindItem, 0));
        items.push_back(MenuEntry(6, 4, 1, 4, "", W::MenuKindSeparator, 0));
        items.push_back(MenuEntry(6, 5, 1, 5, "Head", W::MenuKindHeader));
        SendMenu(f.rig, A, 6, items);
        f.rig.New(A);
        // The title (id 0), a disabled item, a separator, a header and ids never listed.
        for (const uint32_t id : {0U, 3U, 4U, 5U, 6U, 99U, 0xFFFFFFFFU})
        {
            f.rig.Req(Shell, 0, W::AppMenuChoose{A, 6, id});
        }
        CHECK(f.Chosen(A).empty());
        CHECK(f.rig.server.HasClient(Shell));
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 6, 2});
        REQUIRE(f.Chosen(A).size() == 1);
        // Enabled meanwhile by a state: now it is one.
        f.rig.Req(A, 0, W::MenuState{6, 3, W::MenuEnabled});
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 6, 3});
        CHECK(f.Chosen(A).size() == 1);
    }
    SECTION("a reused serial does not let an id of the old list through")
    {
        SendMenu(f.rig, A, 5, MenuList(5, 2));
        f.rig.New(A);
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 5, 3});
        CHECK(f.Chosen(A).empty());
    }
    SECTION("a list that is being sent does not change what a serial names")
    {
        f.rig.Req(A, 0, W::MenuBegin{9, 2});
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 9, 1});
        CHECK(f.Chosen(A).empty());
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 5, 1});
        CHECK(f.Chosen(A).size() == 1);
    }
    SECTION("an app, a shell and a number that are not what the choice needs")
    {
        f.rig.Req(Shell, 0, W::AppMenuChoose{77, 5, 1});
        f.rig.Req(Shell, 0, W::AppMenuChoose{Shell, 5, 1});
        f.rig.Req(Shell, 0, W::AppMenuChoose{0, 5, 1});
        f.rig.Connect(C);
        f.rig.Req(Shell, 0, W::AppMenuChoose{C, 0, 1});
        CHECK(f.Chosen(C).empty());
        CHECK(f.rig.server.HasClient(Shell));
        CHECK(f.rig.New(Shell).size() < 4);
    }
    SECTION("an app that does not answer is sent nothing")
    {
        f.rig.Window(A, 1, 1, 100, 80);
        f.rig.New(A);
        f.rig.server.Tick(2000);
        f.rig.server.Tick(7000);
        REQUIRE(f.rig.server.Unresponsive(A));
        f.rig.Req(Shell, 0, W::AppMenuChoose{A, 5, 1});
        CHECK(f.rig.server.QueuedBytes(A) <= 64);
        f.rig.server.Flush();
        CHECK(f.Chosen(A).empty());
    }
    SECTION("an app that reads nothing is never ended by choices")
    {
        f.rig.fake.capacity[A] = 0;
        for (int index = 0; index < 20000; ++index)
        {
            f.rig.Req(Shell, 0, W::AppMenuChoose{A, 5, 1});
        }
        CHECK(f.rig.server.HasClient(A));
        CHECK(f.rig.server.HasClient(Shell));
        CHECK(f.rig.server.QueuedBytes(A) <= W::MaxQueuedOutput / 2 + 16);
        CHECK(f.rig.server.QueuedBytes(A) > 0);
    }
    SECTION("only the shell may choose, and only after it attached")
    {
        f.rig.Req(B, 0, W::AppMenuChoose{A, 5, 1});
        CHECK(EndedWith(f.rig, B) == NotPermitted);
        CHECK(f.Chosen(A).empty());

        Rig other;
        other.Connect(A);
        SendMenu(other, A, 5, MenuList(5, 2));
        REQUIRE(other.server.GrantRole(GrantFor(Rig::ProcessOf(43), S::RoleShell, "shell")));
        other.Connect(43);
        other.Req(43, 0, W::AppMenuChoose{A, 5, 1});
        CHECK(EndedWith(other, 43) == BadMessage);
    }
}

// M42 A1e3: notifications, shortcuts and the look (design 1.9, 1.4, 1.12; T8, T9).

namespace
{

W::Notify MakeNotify(uint32_t id, const char* text, uint32_t flags = 0, uint32_t glyph = 0)
{
    W::Notify notify = {};
    notify.id = id;
    notify.glyph = glyph;
    notify.flags = flags;
    W::CopyString(notify.text, W::NoticeTextLength, text);
    return notify;
}

// The bytes as they are: the encoder refuses a text the wire would, which is what these send.
void SendNotifyAsIs(Rig& rig, ClientId client, const W::Notify& notify)
{
    Bytes body(sizeof(notify));
    std::memcpy(body.data(), &notify, sizeof(notify));
    rig.Send(client, Raw(static_cast<uint16_t>(W::Opcode::Notify),
                         static_cast<uint16_t>(8 + sizeof(notify)), 0, body));
}

// The shell has attached; clients numbered from `First` are plain apps with a process each.
struct NoticeRig
{
    Rig rig;
    static constexpr ClientId First = 60;

    NoticeRig()
    {
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
        rig.Connect(Shell);
        rig.Req(Shell, 0, W::ShellAttach{0});
        REQUIRE(rig.server.ShellClient() == Shell);
    }

    std::vector<uint32_t> Activated(ClientId client)
    {
        std::vector<uint32_t> found;
        for (const W::Message& message : rig.New(client))
        {
            if (message.opcode == W::Opcode::NotifyActivated)
            {
                CHECK(message.object == 0);
                found.push_back(message.body.notify_activated.id);
            }
        }
        return found;
    }
};

} // namespace

TEST_CASE("server T24: only a capture or tester client's notice keeps the Show flag",
          "[server][notices]")
{
    const struct
    {
        uint32_t role;
        bool kept;
    } senders[] = {{0, false},
                   {S::RoleSettings, false},
                   {S::RoleCapture, true},
                   {S::RoleTester, true}};
    for (const auto& sender : senders)
    {
        CAPTURE(sender.role);
        NoticeRig f;
        if (sender.role != 0)
        {
            REQUIRE(f.rig.server.GrantRole(GrantFor(Rig::ProcessOf(A), sender.role)));
        }
        f.rig.Connect(A);
        const uint32_t show = W::NoticeShowFolder | W::NoticeShowFile;
        f.rig.Req(A, 0, MakeNotify(1, "saved", show));
        REQUIRE(f.rig.server.NoticeFront() != nullptr);
        CHECK(f.rig.server.NoticeFront()->body.flags == (sender.kept ? show : 0U));

        f.rig.Req(A, 0, MakeNotify(1, "again", W::NoticeReplaces | show));
        CHECK(f.rig.server.NoticeCount() == 1);
        CHECK(f.rig.server.NoticeFront()->body.flags ==
              (W::NoticeReplaces | (sender.kept ? show : 0U)));

        f.rig.Req(A, 0, MakeNotify(1, "file only", W::NoticeReplaces | W::NoticeShowFile));
        CHECK(f.rig.server.NoticeFront()->body.flags ==
              (W::NoticeReplaces | (sender.kept ? W::NoticeShowFile : 0U)));

        // The sender has left by the time the user presses its notice.
        f.rig.server.ClientGone(A);
        f.rig.Req(Shell, 0, W::ShellAction{W::ActionNotifyActivated, 0, A, 1});
        CHECK(f.rig.server.ShellClient() == Shell);
    }
}

TEST_CASE("server T8: a client's notifications pass its burst of 8 and then 4 a second",
          "[server][notices]")
{
    NoticeRig f;
    f.rig.Connect(A);
    f.rig.Connect(B);
    for (uint32_t id = 1; id <= 20; ++id)
    {
        f.rig.Req(A, 0, MakeNotify(id, "Title\nBody"));
    }
    // The ninth and the rest are dropped without a word: the client is still there.
    CHECK(f.rig.server.HasClient(A));
    CHECK(f.rig.server.NoticeCount() == W::NoticeBurst);
    CHECK(f.rig.server.NoticesDropped() == 12);
    CHECK(f.rig.New(A).empty());

    SECTION("another client has a burst of its own")
    {
        f.rig.Req(B, 0, MakeNotify(100, "Other"));
        CHECK(f.rig.server.NoticeCount() == W::NoticeBurst + 1);
    }
    SECTION("a second gives it four more, and no more than four")
    {
        f.rig.now = 1000;
        for (uint32_t id = 21; id <= 30; ++id)
        {
            f.rig.Req(A, 0, MakeNotify(id, "again"));
        }
        CHECK(f.rig.server.NoticeCount() == W::NoticeBurst + 4);
    }
    SECTION("a long wait refills no more than the burst")
    {
        f.rig.now = 3600 * 1000;
        for (uint32_t id = 21; id <= 40; ++id)
        {
            f.rig.Req(A, 0, MakeNotify(id, "again"));
        }
        CHECK(f.rig.server.NoticeCount() == 2 * W::NoticeBurst);
    }
    SECTION("a quarter of a second gives it none")
    {
        f.rig.now = 249;
        f.rig.Req(A, 0, MakeNotify(21, "again"));
        CHECK(f.rig.server.NoticeCount() == W::NoticeBurst);
        f.rig.now = 250;
        f.rig.Req(A, 0, MakeNotify(21, "again"));
        CHECK(f.rig.server.NoticeCount() == W::NoticeBurst + 1);
    }
}

TEST_CASE("server T8: the ring holds 32, the oldest go, and nothing is sent to the shell here",
          "[server][notices]")
{
    NoticeRig f;
    // Five clients of 8 each, 40 in all: the first eight are lost.
    for (ClientId client = NoticeRig::First; client < NoticeRig::First + 5; ++client)
    {
        f.rig.Connect(client);
        for (uint32_t id = 1; id <= W::NoticeBurst; ++id)
        {
            f.rig.Req(client, 0, MakeNotify(client * 100 + id, "x"));
        }
    }
    CHECK(f.rig.server.NoticeCount() == W::MaxPendingNotices);
    CHECK(f.rig.server.NoticesDropped() == 8);
    const Server::Notice* front = f.rig.server.NoticeFront();
    REQUIRE(front != nullptr);
    CHECK(front->app == NoticeRig::First + 1);
    CHECK(front->body.id == (NoticeRig::First + 1) * 100 + 1);
    // The shell's queue got nothing from the server itself: the link sends them.
    CHECK(f.rig.server.QueuedBytes(Shell) < 64);
    f.rig.server.PopNotice();
    CHECK(f.rig.server.NoticeCount() == W::MaxPendingNotices - 1);
}

TEST_CASE("server T8: a notification that replaces takes the place of the app's one of that id",
          "[server][notices]")
{
    NoticeRig f;
    f.rig.Connect(A);
    f.rig.Connect(B);
    f.rig.Req(A, 0, MakeNotify(1, "first"));
    f.rig.Req(B, 0, MakeNotify(1, "other app"));
    f.rig.Req(A, 0, MakeNotify(2, "second"));
    f.rig.Req(A, 0, MakeNotify(1, "newer", W::NoticeReplaces));
    REQUIRE(f.rig.server.NoticeCount() == 3);
    const Server::Notice* front = f.rig.server.NoticeFront();
    REQUIRE(front != nullptr);
    CHECK(front->app == A);
    CHECK(std::string(front->body.text) == "newer");
    f.rig.server.PopNotice();
    CHECK(f.rig.server.NoticeFront()->app == B);
    CHECK(std::string(f.rig.server.NoticeFront()->body.text) == "other app");

    SECTION("without the flag a second of the same id is a second notification")
    {
        f.rig.Req(A, 0, MakeNotify(2, "plain"));
        CHECK(f.rig.server.NoticeCount() == 3);
    }
    SECTION("a replacement that finds nothing is added")
    {
        f.rig.Req(A, 0, MakeNotify(77, "none", W::NoticeReplaces));
        CHECK(f.rig.server.NoticeCount() == 3);
    }
}

TEST_CASE("server T8: a notification the wire refuses ends its client and keeps nothing",
          "[server][notices]")
{
    std::vector<std::pair<const char*, W::Notify>> bad;
    bad.emplace_back("no text", MakeNotify(1, ""));
    bad.emplace_back("a body but no title", MakeNotify(1, "\nbody"));
    bad.emplace_back("a control character", MakeNotify(1, "a\x01"));
    bad.emplace_back("a tab", MakeNotify(1, "a\tb"));
    W::Notify truncated = MakeNotify(1, "ab");
    truncated.text[1] = static_cast<char>(0xC3);
    bad.emplace_back("bad UTF-8", truncated);
    bad.emplace_back("an unknown flag", MakeNotify(1, "a", 8));
    bad.emplace_back("an unknown glyph", MakeNotify(1, "a", 0, 0xFFFFFFFFU));
    W::Notify dirty = MakeNotify(1, "a");
    dirty.text[10] = 'z';
    bad.emplace_back("bytes after the end", dirty);
    for (const auto& entry : bad)
    {
        INFO(entry.first);
        NoticeRig f;
        f.rig.Connect(A);
        SendNotifyAsIs(f.rig, A, entry.second);
        CHECK(EndedWith(f.rig, A) == BadMessage);
        CHECK(f.rig.server.NoticeCount() == 0);
        CHECK(f.rig.server.HasClient(Shell));
    }
    SECTION("a text that does not end")
    {
        NoticeRig f;
        f.rig.Connect(A);
        W::Notify unterminated = MakeNotify(1, "a");
        std::memset(unterminated.text, 'a', W::NoticeTextLength);
        SendNotifyAsIs(f.rig, A, unterminated);
        CHECK(EndedWith(f.rig, A) == BadMessage);
        CHECK(f.rig.server.NoticeCount() == 0);
    }
    SECTION("the longest text is kept whole")
    {
        NoticeRig f;
        f.rig.Connect(A);
        W::Notify longest = MakeNotify(7, "");
        std::memset(longest.text, 'a', W::NoticeTextLength - 1);
        f.rig.Req(A, 0, longest);
        REQUIRE(f.rig.server.NoticeCount() == 1);
        CHECK(std::strlen(f.rig.server.NoticeFront()->body.text) == W::NoticeTextLength - 1);
    }
}

TEST_CASE("server T8: a notification waits for a shell that is away and is not lost with its app",
          "[server][notices]")
{
    Rig rig;
    rig.Connect(A);
    rig.Req(A, 0, MakeNotify(1, "done"));
    rig.server.ClientGone(A);
    REQUIRE(rig.server.NoticeCount() == 1);
    CHECK(rig.server.NoticeFront()->app == A);
}

TEST_CASE("server T9: a click on a toast reaches the app that sent it, and only a living one",
          "[server][notices]")
{
    NoticeRig f;
    f.rig.Connect(A);
    f.rig.Connect(B);
    f.rig.Req(Shell, 0, W::ShellAction{W::ActionNotifyActivated, 0, A, 42});
    CHECK(f.Activated(A) == std::vector<uint32_t>{42});
    CHECK(f.Activated(B).empty());
    CHECK(f.rig.server.HasClient(Shell));

    SECTION("numbers that are no app, the shell itself and a dead one")
    {
        for (const uint32_t app : {0U, 77U, Shell, 0xFFFFFFFFU})
        {
            f.rig.Req(Shell, 0, W::ShellAction{W::ActionNotifyActivated, 0, app, 1});
        }
        f.rig.server.ClientGone(B);
        f.rig.Req(Shell, 0, W::ShellAction{W::ActionNotifyActivated, 0, B, 1});
        CHECK(f.Activated(A).empty());
        CHECK(f.rig.server.HasClient(Shell));
    }
    SECTION("an app that does not answer is sent nothing")
    {
        f.rig.Window(A, 1, 1, 100, 80);
        f.rig.New(A);
        f.rig.server.Tick(2000);
        f.rig.server.Tick(7000);
        REQUIRE(f.rig.server.Unresponsive(A));
        f.rig.Req(Shell, 0, W::ShellAction{W::ActionNotifyActivated, 0, A, 1});
        CHECK(f.rig.server.QueuedBytes(A) <= 64);
    }
    SECTION("an app that reads nothing is never ended by clicks")
    {
        f.rig.fake.capacity[A] = 0;
        for (int index = 0; index < 20000; ++index)
        {
            f.rig.Req(Shell, 0, W::ShellAction{W::ActionNotifyActivated, 0, A, 1});
        }
        CHECK(f.rig.server.HasClient(A));
        CHECK(f.rig.server.QueuedBytes(A) <= W::MaxQueuedOutput);
    }
    SECTION("an ordinary client cannot click for the user")
    {
        f.rig.Req(B, 0, W::ShellAction{W::ActionNotifyActivated, 0, A, 1});
        CHECK(EndedWith(f.rig, B) == NotPermitted);
    }
}

namespace
{

constexpr uint32_t KeySpace = 57;
constexpr uint32_t KeyQ = 16;
constexpr uint32_t KeyH = 35;
constexpr uint32_t KeyEsc = 1;
constexpr uint32_t KeyL = 38;

} // namespace

TEST_CASE("server T9: a shortcut is registered by the attached shell, and matched exactly",
          "[server][shortcuts]")
{
    NoticeRig f;
    uint32_t id = 0;
    uint32_t flags = 0;
    CHECK(f.rig.server.ShortcutCount() == 0);
    CHECK_FALSE(f.rig.server.MatchShortcut(KeyQ, 0, &id, &flags));

    f.rig.Req(Shell, 0, W::RegisterShortcut{7, KeyQ, 0, 0});
    f.rig.Req(Shell, 0, W::RegisterShortcut{8, KeyH, W::ModShift, W::ShortcutInDialog});
    f.rig.Req(Shell, 0, W::RegisterShortcut{9, KeyQ, W::ModControl | W::ModAlt, 0});
    CHECK(f.rig.server.ShortcutCount() == 3);
    CHECK(f.rig.server.ShortcutsRefused() == 0);
    REQUIRE(f.rig.server.MatchShortcut(KeyQ, 0, &id, &flags));
    CHECK(id == 7);
    CHECK(flags == 0);
    REQUIRE(f.rig.server.MatchShortcut(KeyH, W::ModShift, &id, &flags));
    CHECK(id == 8);
    CHECK(flags == W::ShortcutInDialog);
    REQUIRE(f.rig.server.MatchShortcut(KeyQ, W::ModControl | W::ModAlt, &id, &flags));
    CHECK(id == 9);
    // Exactly: a modifier more or less, or another key, is none.
    CHECK_FALSE(f.rig.server.MatchShortcut(KeyQ, W::ModShift, &id, &flags));
    CHECK_FALSE(f.rig.server.MatchShortcut(KeyQ, W::ModControl, &id, &flags));
    CHECK_FALSE(f.rig.server.MatchShortcut(KeyH, 0, &id, &flags));
    CHECK_FALSE(f.rig.server.MatchShortcut(KeyH, W::ModShift | W::ModAlt, &id, &flags));
    CHECK_FALSE(f.rig.server.MatchShortcut(KeyL + 100, 0, &id, &flags));

    SECTION("the same number again replaces its key")
    {
        f.rig.Req(Shell, 0, W::RegisterShortcut{7, KeyH, 0, 0});
        CHECK(f.rig.server.ShortcutCount() == 3);
        CHECK_FALSE(f.rig.server.MatchShortcut(KeyQ, 0, &id, &flags));
        CHECK(f.rig.server.MatchShortcut(KeyH, 0, &id, &flags));
    }
    SECTION("a key held under another number is not given away")
    {
        f.rig.Req(Shell, 0, W::RegisterShortcut{20, KeyQ, 0, 0});
        CHECK(f.rig.server.ShortcutCount() == 3);
        CHECK(f.rig.server.ShortcutsRefused() == 1);
        REQUIRE(f.rig.server.MatchShortcut(KeyQ, 0, &id, &flags));
        CHECK(id == 7);
        CHECK(f.rig.server.HasClient(Shell));
    }
    SECTION("the shell that attached again starts with none, and the old one's are not matched")
    {
        constexpr ClientId Next = 43;
        REQUIRE(f.rig.server.Accept(Next, Rig::ProcessOf(Shell), f.rig.now, true));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, "shell");
        f.rig.Req(Next, 0, hello);
        f.rig.Req(Next, 0, W::ShellAttach{0});
        CHECK(f.rig.server.ShortcutCount() == 0);
        CHECK_FALSE(f.rig.server.MatchShortcut(KeyQ, 0, &id, &flags));
    }
    SECTION("the connection's end takes them")
    {
        f.rig.server.ClientGone(Shell);
        CHECK(f.rig.server.ShortcutCount() == 0);
        CHECK_FALSE(f.rig.server.MatchShortcut(KeyQ, 0, &id, &flags));
    }
    SECTION("a revoked role takes them")
    {
        f.rig.server.RevokeRole(Rig::ProcessOf(Shell));
        CHECK_FALSE(f.rig.server.MatchShortcut(KeyQ, 0, &id, &flags));
        CHECK(f.rig.server.ShortcutCount() == 0);
    }
}

TEST_CASE("server T9: a key of the window table is ignored, the three it reserves are not",
          "[server][shortcuts]")
{
    NoticeRig f;
    size_t table = 0;
    size_t refused = 0;
    uint32_t number = 0;
    for (uint32_t code = 1; code <= W::MaxKeyCode; ++code)
    {
        for (uint32_t modifiers = 0; modifiers < 8; ++modifiers)
        {
            const bool taken =
                Wm::IsTableKey(static_cast<uint16_t>(code), modifiers);
            ++number;
            if (taken)
            {
                ++table;
            }
            // Each in a shell of its own, so that the 32 of the limit never gets in the way.
            Rig rig;
            REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
            rig.Connect(Shell);
            rig.Req(Shell, 0, W::ShellAttach{0});
            rig.Req(Shell, 0, W::RegisterShortcut{number, code, modifiers, 0});
            CHECK(rig.server.HasClient(Shell));
            CHECK(rig.server.ShortcutCount() == (taken ? 0U : 1U));
            refused += rig.server.ShortcutsRefused();
            uint32_t id = 0;
            uint32_t flags = 0;
            CHECK(rig.server.MatchShortcut(static_cast<uint16_t>(code), modifiers, &id, &flags) ==
                  !taken);
        }
    }
    CHECK(refused == table);
    // Super with W, M, the arrows, F5, Tab, O, L and Escape, Control with Left and Right, and no
    // digit.
    CHECK(table == 17);

    SECTION("by name")
    {
        // Table: Super+W, Super+Tab, Super+Shift+Alt+Esc, Super+L, Ctrl+Super+Q.
        // Reserved: Super+Space, Super+Shift+Space. Neither: Super+3, Super+Shift+3, Super+Q,
        // Super+H, Super+Alt+Esc.
        const std::vector<std::tuple<uint32_t, uint32_t, bool>> keys = {
            {17, 0, true},
            {15, 0, true},
            {KeyEsc, W::ModShift | W::ModAlt, true},
            {4, 0, false},
            {4, W::ModShift, false},
            {KeySpace, 0, false},
            {KeySpace, W::ModShift, false},
            {KeyL, 0, true},
            {KeyQ, 0, false},
            {KeyH, 0, false},
            {KeyEsc, W::ModAlt, false},
            {KeyQ, W::ModControl, true},
        };
        uint32_t next = 1;
        for (const auto& key : keys)
        {
            Rig rig;
            REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
            rig.Connect(Shell);
            rig.Req(Shell, 0, W::ShellAttach{0});
            rig.Req(Shell, 0, W::RegisterShortcut{next++, std::get<0>(key), std::get<1>(key), 0});
            CHECK(rig.server.ShortcutCount() == (std::get<2>(key) ? 0U : 1U));
        }
    }
}

TEST_CASE("server T9: at most 32 shortcuts, and what is refused ends nothing", "[server][shortcuts]")
{
    NoticeRig f;
    // Keys no table has: the F keys and the letters beside Control.
    uint32_t registered = 0;
    for (uint32_t code = 59; code < 59 + 40; ++code)
    {
        f.rig.Req(Shell, 0, W::RegisterShortcut{code, code, 0, 0});
        ++registered;
    }
    CHECK(f.rig.server.HasClient(Shell));
    CHECK(f.rig.server.ShortcutCount() == W::MaxShortcuts);
    CHECK(f.rig.server.ShortcutsRefused() == registered - W::MaxShortcuts);
    // A number it has replaces its key even when the table is full.
    f.rig.Req(Shell, 0, W::RegisterShortcut{59, 200, W::ModShift, 0});
    CHECK(f.rig.server.ShortcutCount() == W::MaxShortcuts);
    uint32_t id = 0;
    uint32_t flags = 0;
    CHECK(f.rig.server.MatchShortcut(200, W::ModShift, &id, &flags));
    CHECK_FALSE(f.rig.server.MatchShortcut(59, 0, &id, &flags));
}

TEST_CASE("server T9: a registration is checked, and needs the shell role and an attach",
          "[server][shortcuts]")
{
    const std::vector<std::pair<const char*, W::RegisterShortcut>> bad = {
        {"code 0", {1, 0, 0, 0}},
        {"code past the table", {1, W::MaxKeyCode + 1, 0, 0}},
        {"code far past it", {1, 0xFFFFFFFFU, 0, 0}},
        {"a modifier that is not one", {1, 60, 8, 0}},
        {"Super as a modifier", {1, 60, 16, 0}},
        {"a flag that is not one", {1, 60, 0, 2}},
    };
    for (const auto& entry : bad)
    {
        INFO(entry.first);
        NoticeRig f;
        f.rig.Req(Shell, 0, entry.second);
        CHECK(EndedWith(f.rig, Shell) == BadMessage);
        CHECK(f.rig.server.ShortcutCount() == 0);
    }
    SECTION("before the attach")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
        rig.Connect(Shell);
        rig.Req(Shell, 0, W::RegisterShortcut{1, 60, 0, 0});
        CHECK(EndedWith(rig, Shell) == BadMessage);
    }
    SECTION("from a client with no role, whatever it is called")
    {
        for (const char* name : {"shell", "desktop", "compositor"})
        {
            NoticeRig f;
            ConnectAs(f.rig, A, 4001, name);
            f.rig.Req(A, 0, W::RegisterShortcut{1, 60, 0, 0});
            CHECK(EndedWith(f.rig, A) == NotPermitted);
            CHECK(f.rig.server.ShortcutCount() == 0);
        }
    }
}

TEST_CASE("server T9: a shortcut goes to the shell once, and never dooms it", "[server][shortcuts]")
{
    NoticeRig f;
    f.rig.New(Shell);
    REQUIRE(f.rig.server.SendShortcut(5, 1234));
    const Msgs heard = f.rig.New(Shell);
    REQUIRE(Count(heard, W::Opcode::Shortcut) == 1);
    for (const W::Message& message : heard)
    {
        if (message.opcode == W::Opcode::Shortcut)
        {
            CHECK(message.object == 0);
            CHECK(message.body.shortcut.id == 5);
            CHECK(message.body.shortcut.time == 1234);
        }
    }

    SECTION("a shell that reads nothing is sent no more than half its queue")
    {
        f.rig.fake.capacity[Shell] = 0;
        size_t sent = 0;
        for (int index = 0; index < 20000; ++index)
        {
            sent += f.rig.server.SendShortcut(1, 1) ? 1 : 0;
        }
        CHECK(sent > 0);
        CHECK(sent < 20000);
        CHECK(f.rig.server.HasClient(Shell));
        CHECK(f.rig.server.QueuedBytes(Shell) <= W::MaxQueuedOutput / 2 + 16);
    }
    SECTION("a shell that does not answer is sent none")
    {
        // In steps: a role holder's ping that sees a late loop restarts its clock.
        for (int64_t time = 1000; time <= 9000; time += 500)
        {
            f.rig.server.Tick(time);
        }
        REQUIRE(f.rig.server.Unresponsive(Shell));
        CHECK_FALSE(f.rig.server.SendShortcut(1, 1));
    }
    SECTION("without a shell there is nobody to send to")
    {
        f.rig.server.ClientGone(Shell);
        CHECK_FALSE(f.rig.server.SendShortcut(1, 1));
    }
}

TEST_CASE("server T19: a background press goes to the shell, and only to it", "[server][shortcuts]")
{
    NoticeRig f;
    f.rig.New(Shell);
    REQUIRE(f.rig.server.SendBackgroundPress(-5, 300, 273, 4));
    const Msgs heard = f.rig.New(Shell);
    REQUIRE(Count(heard, W::Opcode::BackgroundPress) == 1);
    for (const W::Message& message : heard)
    {
        if (message.opcode == W::Opcode::BackgroundPress)
        {
            CHECK(message.object == 0);
            CHECK(message.body.background_press.x == -5);
            CHECK(message.body.background_press.y == 300);
            CHECK(message.body.background_press.button == 273);
            CHECK(message.body.background_press.modifiers == 4);
        }
    }
    f.rig.server.ClientGone(Shell);
    CHECK_FALSE(f.rig.server.SendBackgroundPress(1, 1, 272, 0));
}

namespace
{

W::SetLook Look(uint32_t theme = 0, uint32_t accent = 0, uint32_t flags = 0, uint32_t count = 4,
                uint32_t pointer = 24)
{
    return W::SetLook{theme, accent, flags, count, pointer, 0, 0};
}

std::vector<W::Theme> ThemesOf(const Msgs& messages)
{
    std::vector<W::Theme> found;
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::Theme)
        {
            found.push_back(message.body.theme);
        }
    }
    return found;
}

} // namespace

TEST_CASE("server T9: a look reaches every client as Theme and the policy as one change",
          "[server][look]")
{
    NoticeRig f;
    f.rig.Connect(A);
    f.rig.Connect(B);
    f.rig.New(Shell);

    f.rig.Req(Shell, 0, Look(3, 5, W::LookReduceMotion | W::LookPlainWallpaper, 6, 32));
    REQUIRE(f.rig.policy.looks.size() == 1);
    CHECK(f.rig.policy.looks[0].workspace_count == 6);
    CHECK(f.rig.policy.looks[0].pointer_size == 32);
    for (const ClientId client : {A, B, Shell})
    {
        const std::vector<W::Theme> themes = ThemesOf(f.rig.New(client));
        REQUIRE(themes.size() == 1);
        CHECK(themes[0].theme == 3);
        CHECK(themes[0].accent == 5);
        CHECK(themes[0].flags == W::ThemeFlagReduceMotion);
    }

    SECTION("the same look again does nothing")
    {
        f.rig.Req(Shell, 0, Look(3, 5, W::LookReduceMotion | W::LookPlainWallpaper, 6, 32));
        CHECK(f.rig.policy.looks.size() == 1);
        CHECK(ThemesOf(f.rig.New(A)).empty());
    }
    SECTION("a change the clients do not see goes to the policy only")
    {
        f.rig.Req(Shell, 0, Look(3, 5, W::LookReduceMotion | W::LookButtonsRight, 7, 32));
        CHECK(f.rig.policy.looks.size() == 2);
        CHECK(ThemesOf(f.rig.New(A)).empty());
        f.rig.Req(Shell, 0, Look(3, 5, W::LookReduceMotion, 7, 40));
        CHECK(f.rig.policy.looks.size() == 3);
        CHECK(ThemesOf(f.rig.New(A)).empty());
    }
    SECTION("a client that connects later is told the new look in its Theme")
    {
        Rig& rig = f.rig;
        REQUIRE(rig.server.Accept(70, Rig::ProcessOf(70), rig.now, true));
        rig.Hello(70);
        const std::vector<W::Theme> themes = ThemesOf(rig.New(70));
        REQUIRE(!themes.empty());
        CHECK(themes.back().theme == 3);
        CHECK(themes.back().accent == 5);
    }
}

TEST_CASE("server T9: a look the wire refuses, from a shell that attached, ends only the shell",
          "[server][look]")
{
    const std::vector<std::pair<const char*, W::SetLook>> bad = {
        {"theme 8", Look(8)},
        {"accent 8", Look(0, 8)},
        {"flags 2^29", Look(0, 0, 1U << 29)},
        {"layout 3", Look(0, 0, 3U << 4)},
        {"no workspaces", Look(0, 0, 0, 0)},
        {"ten workspaces", Look(0, 0, 0, 10)},
        {"pointer 0", Look(0, 0, 0, 4, 0)},
        {"pointer 129", Look(0, 0, 0, 4, 129)},
        {"pointer speed", W::SetLook{0, 0, 0, 4, 24, 1, 0}},
        {"everything", Look(0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU)},
    };
    for (const auto& entry : bad)
    {
        INFO(entry.first);
        NoticeRig f;
        f.rig.Connect(A);
        f.rig.New(A);
        f.rig.Req(Shell, 0, entry.second);
        CHECK(EndedWith(f.rig, Shell) == BadMessage);
        CHECK(f.rig.policy.looks.empty());
        CHECK(ThemesOf(f.rig.New(A)).empty());
        CHECK(f.rig.server.HasClient(A));
    }
    SECTION("before the attach")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Shell), S::RoleShell, "shell")));
        rig.Connect(Shell);
        rig.Req(Shell, 0, Look());
        CHECK(EndedWith(rig, Shell) == BadMessage);
    }
    SECTION("the extremes that are valid")
    {
        NoticeRig f;
        f.rig.Req(Shell, 0, Look(7, 7, 7, 9, 128));
        f.rig.Req(Shell, 0, Look(0, 0, 0, 1, 1));
        CHECK(f.rig.policy.looks.size() == 2);
        CHECK(f.rig.server.HasClient(Shell));
    }
}

TEST_CASE("the output the server reports carries the compositor's scale and nothing else changes",
          "[server]")
{
    Rig rig;
    rig.server.SetScale(2000);
    REQUIRE(rig.Accept(A));
    rig.Hello(A);
    const Msgs events = rig.New(A);
    REQUIRE(events.size() == 3);
    CHECK(events[1].opcode == W::Opcode::Output);
    CHECK(events[1].body.output.width == 640);
    CHECK(events[1].body.output.height == 480);
    CHECK(events[1].body.output.scale == 2000);
    rig.server.SetOutput(800, 600);
    const Msgs again = rig.New(A);
    REQUIRE_FALSE(again.empty());
    CHECK(again[0].body.output.scale == 2000);
    CHECK(again[0].body.output.width == 800);
}

// ----------------------------------------------------------------------------------------------
// T7 and T8, M43 B4: the compositor born closed, SetSession, the curtain, the lock's layer (1.2,
// D2 to D4; I3, I4, I14, I18).

namespace
{

constexpr uint32_t CurtainDark = 0xFF10151FU;
constexpr uint32_t WindowColour = 0xFF336699U;
constexpr uint32_t LockColour = 0xFF99CC33U;

S::SetSession PhaseOf(S::SessionPhase phase, uint32_t session = 1,
                      S::SessionLook look = S::SessionLook::Wallpaper)
{
    S::SetSession message = {};
    message.phase = static_cast<uint32_t>(phase);
    message.session = session;
    message.look = static_cast<uint32_t>(look);
    return message;
}

S::Grant GrantIn(uint64_t process, uint32_t roles, uint32_t session)
{
    S::Grant grant = GrantFor(process, roles);
    grant.flags = session << S::GrantSessionShift;
    return grant;
}

uint32_t PixelAt(Rig& rig, int32_t x, int32_t y)
{
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.SetOutput(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    return target.Pixels()[size_t(y) * OutputWidth + x] | 0xFF000000U;
}

uint32_t WindowPixel(Rig& rig, ClientId client)
{
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(client, 1), &x, &y));
    return PixelAt(rig, x + 10, y + 10);
}

// A window of the client, filled with WindowColour.
void ShowWindow(Rig& rig, ClientId client)
{
    rig.Connect(client);
    rig.Window(client, 1, 1, 100, 100);
    std::fill(rig.fake.mappings.back()->storage.begin(), rig.fake.mappings.back()->storage.end(),
              WindowColour);
}

// A lock layer of the process of `client`, 100 x 100 and filled with LockColour; returns its origin.
void ShowLockLayer(Rig& rig, ClientId client, uint32_t number, int32_t* x, int32_t* y)
{
    OpenLayer(rig, client, number, number, 100, 100, LayerOf(W::LayerLock, 0));
    std::fill(rig.fake.mappings.back()->storage.begin(), rig.fake.mappings.back()->storage.end(),
              LockColour);
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(client, number), x, y));
}

} // namespace

TEST_CASE("server T8: born closed, a compositor shows no window before SetSession(Active)",
          "[server][session]")
{
    SECTION("with no session channel it is Active, as the tests of the compositor are")
    {
        Rig rig;
        CHECK(rig.server.Phase() == S::SessionPhase::Active);
        CHECK_FALSE(rig.server.Closed());
        ShowWindow(rig, A);
        CHECK(WindowPixel(rig, A) == WindowColour);
    }
    SECTION("with a session descriptor it is Greeting, and the windows are under the curtain")
    {
        Rig rig;
        rig.server.SetSessionChannel(true);
        CHECK(rig.server.Phase() == S::SessionPhase::Greeting);
        CHECK(rig.server.Closed());
        CHECK(rig.curtain.Shown());
        ShowWindow(rig, A);
        CHECK(WindowPixel(rig, A) == CurtainDark);
        CHECK(PixelAt(rig, 30, 30) == CurtainDark);
        CHECK(PixelAt(rig, OutputWidth - 30, OutputHeight - 30) == CurtainDark);
        CHECK(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
        CHECK_FALSE(rig.curtain.Shown());
        CHECK(WindowPixel(rig, A) == WindowColour);
    }
    SECTION("every phase but Active closes it, at once and again")
    {
        Rig rig;
        rig.server.SetSessionChannel(true);
        ShowWindow(rig, A);
        for (const S::SessionPhase phase : {S::SessionPhase::Locked, S::SessionPhase::Ending,
                                            S::SessionPhase::Greeting})
        {
            REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
            CHECK(WindowPixel(rig, A) == WindowColour);
            REQUIRE(rig.server.SetSession(PhaseOf(phase)));
            CHECK(rig.server.Phase() == phase);
            CHECK(WindowPixel(rig, A) == CurtainDark);
        }
    }
    SECTION("a message that is not valid changes nothing")
    {
        Rig rig;
        rig.server.SetSessionChannel(true);
        S::SetSession bad = PhaseOf(S::SessionPhase::Active);
        bad.phase = 0;
        CHECK_FALSE(rig.server.SetSession(bad));
        bad = PhaseOf(S::SessionPhase::Active);
        bad.session = 256;
        CHECK_FALSE(rig.server.SetSession(bad));
        bad = PhaseOf(S::SessionPhase::Active);
        bad.look = 3;
        CHECK_FALSE(rig.server.SetSession(bad));
        CHECK(rig.server.Phase() == S::SessionPhase::Greeting);
        CHECK(rig.curtain.Shown());
    }
}

TEST_CASE("server T8: the curtain has two looks", "[server][session]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 1, S::SessionLook::Dark)));
    CHECK(rig.curtain.GetLook() == Curtain::Look::Dark);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 1, S::SessionLook::Wallpaper)));
    CHECK(rig.curtain.GetLook() == Curtain::Look::Wallpaper);
    // No wallpaper has been drawn yet: the wallpaper look is the dark colour.
    CHECK(PixelAt(rig, 100, 100) == CurtainDark);
    G::Surface wallpaper(OutputWidth, OutputHeight);
    std::fill(wallpaper.Pixels(), wallpaper.Pixels() + size_t{OutputWidth} * OutputHeight,
              0xFF778899U);
    rig.curtain.SetWallpaper(&wallpaper);
    CHECK(PixelAt(rig, 100, 100) == 0xFF778899U);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 1, S::SessionLook::Dark)));
    CHECK(PixelAt(rig, 100, 100) == CurtainDark);
}

TEST_CASE("server T8: the lock's layer is for the process granted the lock role alone",
          "[server][session][roles]")
{
    const auto layer_of = [](Rig& rig, ClientId client, uint32_t kind)
    {
        rig.Req(client, 1, W::CreateSurface{W::RoleLayer});
        rig.Req(client, 1, LayerOf(kind, kind == W::LayerBar ? Top | Left | Right : 0));
    };

    SECTION("a process with no grant is refused")
    {
        Rig rig;
        ConnectAs(rig, A, 4001, "test", false);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the shell, with its service, is refused")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleShell, "shell")));
        ConnectAs(rig, A, 4001, "shell", true);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the lock, with no service, has it")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4001, "lock", false, 21, 21);
        layer_of(rig, A, W::LayerLock);
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.SurfaceCount(A) == 1);
    }
    SECTION("the lock role without the greeter's uid is not the lock surface (I21)")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4001, "lock", false, 1000, 1000);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the greeter's uid with a real uid of another is refused too")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4001, "lock", false, 21, 0);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("credentials the kernel did not give refuse the lock, whatever uid they claim")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4001, "lock", false, 21, 21, false, false);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the lock role with the Service right is refused")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4001, "lock", true, 21, 21);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("a set-id start granted the lock is disconnected at once")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        CHECK_FALSE(rig.server.Accept(A, 4001, rig.now, false, 21, 21, true, true));
        CHECK_FALSE(rig.server.HasClient(A));
    }
    SECTION("a set-id start with no grant is an ordinary peer")
    {
        Rig rig;
        CHECK(rig.server.Accept(A, 4009, rig.now, false, 21, 21, true, true));
    }
    SECTION("the lock has no window and no other layer")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4001, "lock", false, 21, 21);
        rig.Req(A, 1, W::CreateSurface{W::RoleWindow});
        CHECK(EndedWith(rig, A) == NotPermitted);

        ConnectAs(rig, B, 4001, "lock", false, 21, 21);
        layer_of(rig, B, W::LayerBar);
        CHECK(EndedWith(rig, B) == NotPermitted);
    }
    SECTION("the lock, moved to another layer, is refused")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4001, "lock", false, 21, 21);
        layer_of(rig, A, W::LayerLock);
        rig.Req(A, 1, LayerOf(W::LayerModal, 0));
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("a settings app and a granted app with no role are refused")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleSettings, "settings")));
        REQUIRE(rig.server.GrantRole(GrantFor(4002, 0, "files")));
        ConnectAs(rig, A, 4001, "settings", true);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
        ConnectAs(rig, B, 4002, "files", true);
        layer_of(rig, B, W::LayerLock);
        CHECK(EndedWith(rig, B) == NotPermitted);
    }
    SECTION("a second process is granted no second lock")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
        CHECK_FALSE(rig.server.GrantRole(GrantFor(4002, S::RoleLock, "lock")));
        ConnectAs(rig, A, 4002, "lock", false, 21, 21);
        layer_of(rig, A, W::LayerLock);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
}

TEST_CASE("server T8: the lock layer is above the curtain while closed and hidden while open",
          "[server][session]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.GrantRole(GrantIn(4001, S::RoleLock, 1)));
    ShowWindow(rig, B);
    ConnectAs(rig, A, 4001, "lock", false, 21, 21);
    int32_t x = 0;
    int32_t y = 0;
    ShowLockLayer(rig, A, 1, &x, &y);
    const int32_t at_x = x + 50;
    const int32_t at_y = y + 50;
    CHECK(PixelAt(rig, at_x, at_y) == LockColour);
    CHECK(PixelAt(rig, 30, 30) == CurtainDark);

    // Open: the lock layer that outlives its unlock does not draw over the desk.
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
    CHECK(PixelAt(rig, at_x, at_y) != LockColour);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked)));
    CHECK(PixelAt(rig, at_x, at_y) == LockColour);
    CHECK(WindowPixel(rig, B) == CurtainDark);
}

TEST_CASE("server T8: a client of another session is ended when the session changes",
          "[server][session]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 1)));
    REQUIRE(rig.server.GrantRole(GrantIn(4001, 0, 1)));
    REQUIRE(rig.server.GrantRole(GrantIn(4002, 0, 2)));
    REQUIRE(rig.server.GrantRole(GrantIn(4003, S::RoleLock, 0)));
    ConnectAs(rig, A, 4001, "one");
    ConnectAs(rig, B, 4002, "two");
    ConnectAs(rig, 3, 4003, "lock", false, 21, 21);

    // Same session, another phase: nobody goes.
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 1)));
    CHECK(rig.server.HasClient(A));
    CHECK(rig.server.HasClient(B));
    CHECK(rig.server.HasClient(3));

    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 2)));
    CHECK(EndedWith(rig, A) == NotPermitted);
    CHECK(rig.server.HasClient(B));
    // Session 0 is the greeter's and the compositor's own time: it ends with the first session.
    CHECK(EndedWith(rig, 3) == NotPermitted);
}

TEST_CASE("server T8: a popup of a lock layer that outlives the unlock holds no keyboard",
          "[server][session][keyboard][popup]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.GrantRole(GrantIn(4001, S::RoleLock, 1)));
    ConnectAs(rig, A, 4001, "lock", false, 21, 21);
    OpenLayer(rig, A, 1, 1, 100, 100,
              LayerOf(W::LayerLock, 0, {}, {}, 0, 0, 0, W::KeyboardWhileMapped));
    rig.New(A);
    OpenPopupOf(rig, A, 2, 1);
    REQUIRE(rig.server.IsMapped(rig.Id(A, 2)));
    CHECK(rig.server.PopupLayerParent() == rig.Id(A, 1));

    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
    CHECK(rig.server.PopupLayerParent() == 0);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked)));
    CHECK(rig.server.PopupLayerParent() == rig.Id(A, 1));
}

TEST_CASE("server T8: a lock layer loses its place with the lock grant",
          "[server][session][layers]")
{
    SECTION("revoked: the layer ends and a later commit is NotPermitted")
    {
        Rig rig;
        rig.server.SetSessionChannel(true);
        REQUIRE(rig.server.GrantRole(GrantIn(4001, S::RoleLock, 1)));
        ConnectAs(rig, A, 4001, "lock", false, 21, 21);
        OpenLayer(rig, A, 1, 1, 100, 100, LayerOf(W::LayerLock, 0));
        REQUIRE(rig.server.IsMapped(rig.Id(A, 1)));
        rig.server.RevokeRole(4001);
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
        rig.Attach(A, 1, 1);
        rig.Commit(A, 1, 0);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the lock's process granted the shell's role later still may not have kind 7")
    {
        Rig rig;
        rig.server.SetSessionChannel(true);
        REQUIRE(rig.server.GrantRole(GrantIn(4001, S::RoleLock, 1)));
        ConnectAs(rig, A, 4001, "lock", false, 21, 21);
        OpenLayer(rig, A, 1, 1, 100, 100, LayerOf(W::LayerLock, 0));
        rig.server.RevokeRole(4001);
        REQUIRE(rig.server.GrantRole(GrantIn(4001, S::RoleShell, 1)));
        CHECK(rig.server.HasClient(A));
        CHECK_FALSE(rig.server.IsMapped(rig.Id(A, 1)));
        rig.Attach(A, 1, 1);
        rig.Commit(A, 1, 0);
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
}

TEST_CASE("server T8: a lock layer's scrim is hidden while the session is open",
          "[server][session][layers]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.GrantRole(GrantIn(4001, S::RoleLock, 1)));
    ShowWindow(rig, B);
    ConnectAs(rig, A, 4001, "lock", false, 21, 21);
    OpenLayer(rig, A, 1, 1, 100, 100,
              LayerOf(W::LayerLock, 0, {}, {}, 0, W::LayerScrim, 0xFF000000U));
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
    CHECK(WindowPixel(rig, B) == WindowColour);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked)));
    CHECK(PixelAt(rig, 400, 300) == 0xFF000000U);
}

TEST_CASE("server T9: the lock key closes only an open screen with a channel, once", "[server][lock]")
{
    SECTION("with no channel it does nothing")
    {
        Rig rig;
        CHECK_FALSE(rig.server.CloseForLock());
        CHECK_FALSE(rig.server.TakeLockAsked());
        CHECK_FALSE(rig.server.Closed());
    }
    SECTION("with a channel the phase is Locked at once and the lock is asked for once")
    {
        Rig rig;
        rig.server.SetSessionChannel(true);
        CHECK_FALSE(rig.server.CloseForLock());
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
        CHECK(rig.server.CloseForLock());
        CHECK(rig.server.Phase() == S::SessionPhase::Locked);
        CHECK(rig.server.TakeLockAsked());
        CHECK_FALSE(rig.server.TakeLockAsked());
        CHECK_FALSE(rig.server.CloseForLock());
        CHECK_FALSE(rig.server.TakeLockAsked());
    }
}

TEST_CASE("server T9: closed, only the lock's layer is under the pointer and has the keyboard",
          "[server][lock]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.GrantRole(GrantIn(4001, S::RoleLock, 1)));
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
    ShowWindow(rig, B);
    ConnectAs(rig, A, 4001, "lock", false, 21, 21);
    int32_t x = 0;
    int32_t y = 0;
    ShowLockLayer(rig, A, 1, &x, &y);
    int32_t wx = 0;
    int32_t wy = 0;
    REQUIRE(rig.server.SurfaceOrigin(rig.Id(B, 1), &wx, &wy));
    const SurfaceId window = rig.Id(B, 1);
    const SurfaceId lock = rig.Id(A, 1);
    CHECK(rig.server.SurfaceAt(wx + 10, wy + 10) == window);
    CHECK(rig.server.LockKeyboardOwner() == 0);

    REQUIRE(rig.server.CloseForLock());
    CHECK(rig.server.SurfaceAt(wx + 10, wy + 10) != window);
    CHECK(rig.server.IsLockSurface(lock));
    CHECK_FALSE(rig.server.IsLockSurface(window));
    CHECK(rig.server.SurfaceAt(x + 50, y + 50) == lock);
}

TEST_CASE("server T9: closed, the stuck key reports the lock's process and not the shell's",
          "[server][lock]")
{
    Rig rig;
    MakeShell(rig);
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
    REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
    ConnectAs(rig, B, 4001, "lock", false, 21, 21);
    const uint64_t shell = static_cast<uint64_t>(Rig::ProcessOf(A));
    std::vector<uint64_t> stuck;

    REQUIRE(rig.server.CloseForLock());
    rig.server.ReportShellStuck();
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck == std::vector<uint64_t>{4001});

    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
    rig.server.ReportShellStuck();
    rig.server.TakeStuckRoleHolders(&stuck);
    CHECK(stuck == std::vector<uint64_t>{shell});
}

TEST_CASE("server T9: closing takes the popups of windows from view", "[server][lock]")
{
    PopupRig p;
    p.Windows();
    p.FocusA();
    p.rig.server.SetSessionChannel(true);
    REQUIRE(p.rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
    p.Popup(A, 2, 2, 100, 60);
    p.rig.New(A);
    REQUIRE(p.rig.server.CloseForLock());
    CHECK(p.Mapped(A, 2));
    p.rig.server.EndPopupsOutsideLock();
    CHECK(p.Ended(A, 2));
    CHECK(Done(p.rig.New(A), 2) == 1);
}

TEST_CASE("server: an end spares the greeter and is over when the screen closes", "[server][roles]")
{
    Rig rig;
    REQUIRE(rig.server.GrantRole(GrantFor(4003, S::RoleLock, "lock")));
    ConnectAs(rig, A, 4001);
    ConnectAs(rig, 3, 4003, "greeter", false, 21, 21);
    rig.New(A);
    rig.New(3);
    rig.server.EndClients();
    rig.server.Flush();
    CHECK(Count(rig.New(A), W::Opcode::QuitRequested) == 1);
    CHECK(Count(rig.New(3), W::Opcode::QuitRequested) == 0);

    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Greeting, 0)));
    REQUIRE(rig.server.Accept(B, 4002, rig.now, true));
    W::Hello hello = {};
    hello.magic = W::Magic;
    hello.version = W::Version;
    W::CopyString(hello.app_id, W::AppIdLength, "next");
    rig.Req(B, 0, hello);
    rig.server.Flush();
    const Msgs greeted = rig.New(B);
    CHECK(Count(greeted, W::Opcode::Welcome) == 1);
    CHECK(Count(greeted, W::Opcode::QuitRequested) == 0);
}

namespace
{

struct ClipboardRig
{
    Rig rig;
    uint32_t serial = 0;

    ClipboardRig()
    {
        for (const ClientId client : {A, B})
        {
            rig.Connect(client);
            rig.Window(client, 1, 1, 100, 80);
            rig.New(client);
        }
        rig.server.SendKeyEnter(rig.Id(A, 1), 0);
        rig.New(A);
    }

    void Focus(ClientId client)
    {
        rig.server.SendKeyEnter(rig.Id(client, 1), 0);
    }

    static W::ClipboardSet Chunk(uint32_t serial, uint32_t flags, std::string_view text)
    {
        W::ClipboardSet chunk = {};
        chunk.serial = serial;
        chunk.flags = flags;
        chunk.length = static_cast<uint32_t>(text.size());
        std::memcpy(chunk.text, text.data(), text.size());
        return chunk;
    }

    static constexpr uint32_t FilesBits = static_cast<uint32_t>(W::ClipboardKind::Files)
                                          << W::ClipboardKindShift;
    W::ClipboardKind answered_kind = W::ClipboardKind::Text;

    // Sends `text` as chunks of `size` bytes, with serial `serial` unless 0.
    void Set(ClientId client, std::string_view text, size_t size = W::ClipboardChunkLength,
             uint32_t kind_bits = 0)
    {
        ++serial;
        size_t offset = 0;
        do
        {
            const size_t take = std::min(size, text.size() - offset);
            const bool last = offset + take == text.size();
            rig.Req(client, 0,
                    Chunk(serial,
                          (offset == 0 ? W::ClipboardFirst : 0U) | (last ? W::ClipboardLast : 0U) |
                              kind_bits,
                          text.substr(offset, take)));
            offset += take;
        } while (offset < text.size());
    }

    // The answer to a get: nothing seen at all is nullopt.
    std::optional<std::string> Get(ClientId client, uint32_t asked = 7)
    {
        rig.Req(client, 0, W::ClipboardGet{asked});
        return Answer(client, asked);
    }

    std::optional<std::string> Answer(ClientId client, uint32_t asked, bool only_asked = true)
    {
        std::string text;
        bool first = false;
        bool last = false;
        for (const W::Message& message : rig.New(client))
        {
            if (message.opcode != W::Opcode::ClipboardData)
            {
                continue;
            }
            const W::ClipboardSet& chunk = message.body.clipboard_set;
            CHECK(message.object == 0);
            CHECK(W::ValidClipboardChunk(chunk));
            if (!only_asked && chunk.serial != asked)
            {
                continue;
            }
            CHECK(chunk.serial == asked);
            if ((chunk.flags & W::ClipboardFirst) != 0)
            {
                text.clear();
                first = true;
                answered_kind = W::KindOf(chunk);
            }
            CHECK(W::KindOf(chunk) == answered_kind);
            text.append(chunk.text, chunk.length);
            last = (chunk.flags & W::ClipboardLast) != 0;
        }
        if (!first)
        {
            return std::nullopt;
        }
        CHECK(last);
        return text;
    }
};

} // namespace

TEST_CASE("server T2: a text set by the keyboard's owner is read back by it, in chunks", "[server][clipboard]")
{
    ClipboardRig f;
    SECTION("empty before any set")
    {
        CHECK(f.Get(A) == std::string());
    }
    SECTION("one chunk")
    {
        f.Set(A, "hello");
        CHECK(f.Get(A) == "hello");
    }
    SECTION("chunks and a text longer than one")
    {
        std::string text;
        for (int index = 0; index < 1300; ++index)
        {
            text += static_cast<char>('a' + index % 26);
        }
        f.Set(A, text, 100);
        CHECK(f.Get(A) == text);
    }
    SECTION("any client with the keyboard reads it, the one without does not")
    {
        f.Set(A, "from a");
        f.Focus(B);
        CHECK(f.Get(B) == "from a");
        CHECK(f.Get(A) == std::nullopt);
        CHECK(f.rig.server.HasClient(A));
    }
    SECTION("a character split between chunks is whole in the end")
    {
        f.Set(A, "a\xC3\xA9z", 2);
        CHECK(f.Get(A) == "a\xC3\xA9z");
    }
    SECTION("an empty set empties it")
    {
        f.Set(A, "x");
        f.Set(A, "");
        CHECK(f.Get(A) == std::string());
    }
}

TEST_CASE("server T2: a set or a get without the keyboard is ignored, not an error",
          "[server][clipboard]")
{
    ClipboardRig f;
    f.Set(A, "kept");
    f.Focus(B);
    f.Set(A, "stolen");
    CHECK(f.rig.server.HasClient(A));
    CHECK(f.Get(A) == std::nullopt);
    CHECK(f.Get(B) == "kept");
    SECTION("nor does one that lost the keyboard mid-set finish it")
    {
        f.Focus(A);
        f.rig.Req(A, 0, ClipboardRig::Chunk(50, W::ClipboardFirst, "half"));
        f.Focus(B);
        f.rig.Req(A, 0, ClipboardRig::Chunk(50, W::ClipboardLast, "done"));
        f.Focus(A);
        f.rig.Req(A, 0, ClipboardRig::Chunk(50, W::ClipboardLast, "done"));
        CHECK(f.Get(A) == "kept");
    }
    SECTION("no keyboard at all")
    {
        f.rig.server.SendKeyLeave(f.rig.Id(B, 1));
        CHECK(f.Get(B) == std::nullopt);
        f.Set(B, "none");
        f.Focus(B);
        CHECK(f.Get(B) == "kept");
    }
}

TEST_CASE("server T2: chunks out of order, a wrong serial or never finished drop the whole text",
          "[server][clipboard]")
{
    ClipboardRig f;
    f.Set(A, "kept");
    SECTION("no first chunk")
    {
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardLast, "late"));
    }
    SECTION("a middle chunk of another serial")
    {
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardFirst, "a"));
        f.rig.Req(A, 0, ClipboardRig::Chunk(10, 0, "b"));
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardLast, "c"));
    }
    SECTION("the last chunk before the first")
    {
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardLast, "c"));
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardFirst, "a"));
    }
    SECTION("a client that does not finish within 2 s")
    {
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardFirst, "a"));
        f.rig.now = 1999;
        f.rig.server.Tick(f.rig.now);
        CHECK(f.rig.server.NextDeadline() >= 0);
        f.rig.now = 2000;
        f.rig.server.Tick(f.rig.now);
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardLast, "c"));
    }
    SECTION("the last chunk after 2 s even if no tick ran")
    {
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardFirst, "a"));
        f.rig.now = 2000;
        f.rig.Req(A, 0, ClipboardRig::Chunk(9, W::ClipboardLast, "c"));
    }
    CHECK(f.rig.server.HasClient(A));
    CHECK(f.Get(A) == "kept");
}

TEST_CASE("server T2: 64 KiB is kept, one byte more drops the text", "[server][clipboard]")
{
    ClipboardRig f;
    const std::string full(W::MaxClipboardBytes, 'x');
    f.Set(A, full);
    REQUIRE(f.rig.server.HasClient(A));
    CHECK(f.Get(A) == full);
    f.Set(A, std::string(W::MaxClipboardBytes + 1, 'y'));
    CHECK(f.rig.server.HasClient(A));
    CHECK(f.Get(A) == full);
}

TEST_CASE("server T2: the longest text goes out into room and a slow reader is not ended",
          "[server][clipboard]")
{
    ClipboardRig f;
    const std::string full(W::MaxClipboardBytes, 'z');
    f.Set(A, full);
    f.rig.fake.capacity[A] = 0;
    f.rig.Req(A, 0, W::ClipboardGet{3});
    f.rig.server.Flush();
    CHECK(f.rig.server.HasClient(A));
    CHECK(f.rig.server.QueuedBytes(A) <= W::MaxQueuedOutput / 2);
    f.rig.fake.capacity.erase(A);
    CHECK(f.Answer(A, 3) == full);
    CHECK(f.rig.server.HasClient(A));
    CHECK(f.rig.server.QueuedBytes(A) == 0);
}

TEST_CASE("server T2: an answer to a client that does not answer pings waits, and Flush ends",
          "[server][clipboard]")
{
    // A Flush that never ends would hang the run; the watchdog turns it into a failure.
    std::mutex lock;
    std::condition_variable done;
    bool finished = false;
    std::thread watchdog(
        [&]
        {
            std::unique_lock<std::mutex> guard(lock);
            if (!done.wait_for(guard, std::chrono::seconds(30), [&] { return finished; }))
            {
                std::fputs("Flush did not end for a client that is not answering\n", stderr);
                std::abort();
            }
        });
    {
        ClipboardRig f;
        f.Set(A, "hello");
        f.rig.server.Tick(2000);
        f.rig.New(A);
        f.rig.server.Tick(7000);
        REQUIRE(f.rig.server.Unresponsive(A));
        f.rig.Req(A, 0, W::ClipboardGet{7});
        for (int round = 0; round < 3; ++round)
        {
            f.rig.server.Flush();
        }
        CHECK(Count(f.rig.New(A), W::Opcode::ClipboardData) == 0);
        CHECK(f.rig.server.HasClient(A));
        f.rig.Req(A, 0, W::Pong{1});
        CHECK(!f.rig.server.Unresponsive(A));
        CHECK(f.Answer(A, 7) == "hello");
    }
    {
        std::lock_guard<std::mutex> guard(lock);
        finished = true;
    }
    done.notify_all();
    watchdog.join();
}

TEST_CASE("server T2: text that is not UTF-8 or holds a NUL drops the set", "[server][clipboard]")
{
    ClipboardRig f;
    f.Set(A, "kept");
    const std::string bad[] = {"a\xFF", "\xC0\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80",
                               std::string("a\0b", 3), "\xE2\x82"};
    for (const std::string& text : bad)
    {
        f.Set(A, text);
        CHECK(f.rig.server.HasClient(A));
        CHECK(f.Get(A) == "kept");
    }
}

TEST_CASE("server T2: a chunk with a bad field ends the connection", "[server][clipboard]")
{
    ClipboardRig f;
    W::ClipboardSet chunk = ClipboardRig::Chunk(1, W::ClipboardFirst | W::ClipboardLast, "x");
    SECTION("an unknown flag")
    {
        chunk.flags |= 4;
    }
    SECTION("a drag chunk with an unknown flag")
    {
        chunk.flags |= W::ClipboardDrag | 4;
    }
    SECTION("an unknown kind")
    {
        for (const uint32_t kind : {1U, 3U, 255U})
        {
            ClipboardRig again;
            W::ClipboardSet bad = chunk;
            bad.flags |= kind << W::ClipboardKindShift;
            again.rig.Req(A, 0, bad);
            CHECK(!again.rig.server.HasClient(A));
        }
        chunk.flags |= 1U << 16;
    }
    SECTION("a length past the chunk")
    {
        chunk.length = W::ClipboardChunkLength + 1;
    }
    SECTION("bytes after the length")
    {
        chunk.text[5] = 'y';
    }
    f.rig.Req(A, 0, chunk);
    CHECK(!f.rig.server.HasClient(A));
}

TEST_CASE("server T2: a session's end empties the clipboard", "[server][clipboard]")
{
    ClipboardRig f;
    f.Set(A, "secret");
    f.rig.server.EndClients();
    CHECK(f.Get(A) == std::string());
}

TEST_CASE("server T2: a set while a get is being answered restarts it with the new text",
          "[server][clipboard]")
{
    ClipboardRig f;
    f.Set(A, std::string(5000, 'o'));
    f.rig.fake.capacity[A] = 0;
    f.rig.Req(A, 0, W::ClipboardGet{4});
    f.rig.server.Flush();
    f.Set(A, "new");
    f.rig.Req(A, 0, W::ClipboardGet{5});
    f.rig.fake.capacity.erase(A);
    CHECK(f.Answer(A, 5, false) == "new");
}

TEST_CASE("server T2: random requests keep the clipboard a bounded valid text",
          "[server][clipboard]")
{
    ClipboardRig f;
    std::mt19937 random(77);
    static const std::string_view Pieces[] = {"a",
                                              "b",
                                              "\xC3\xA9",
                                              "\xE2\x82\xAC",
                                              "\xF0\x9F\x98\x80",
                                              "\xFF",
                                              "\xC3",
                                              std::string_view("\0", 1)};
    for (int round = 0; round < 3000; ++round)
    {
        f.Focus(random() % 3 == 0 ? B : A);
        const ClientId from = random() % 2 == 0 ? A : B;
        if (!f.rig.server.HasClient(from))
        {
            break;
        }
        switch (random() % 3)
        {
        case 0:
        {
            std::string text;
            const size_t count = random() % 700;
            for (size_t index = 0; index < count; ++index)
            {
                text += Pieces[random() % 8];
            }
            if (random() % 3 == 0)
            {
                text.clear();
                const size_t lines = random() % 4;
                for (size_t line = 0; line < lines; ++line)
                {
                    text += random() % 5 == 0 ? "1:2 bad\n" : "1:2 /x\n";
                }
            }
            f.Set(from, text, 1 + random() % 480, random() % 3 == 0 ? ClipboardRig::FilesBits : 0U);
            break;
        }
        case 1:
            f.rig.Req(from, 0,
                      ClipboardRig::Chunk(random() % 4,
                                          random() % 4 | (random() % 2 != 0 ? ClipboardRig::FilesBits : 0U),
                                          std::string(random() % 40, 'q')));
            break;
        default:
            if (const std::optional<std::string> text = f.Get(from, 100 + round))
            {
                CHECK(text->size() <= W::MaxClipboardBytes);
                CHECK(text->find('\0') == std::string::npos);
                if (f.answered_kind == W::ClipboardKind::Files)
                {
                    std::vector<UI::FileListEntry> entries;
                    CHECK(UI::DecodeFileList(*text, &entries));
                }
                else
                {
                    CHECK(W::ValidUtf8(text->data(), text->size()));
                }
            }
            break;
        }
    }
}

TEST_CASE("server T5: a Files set is kept whole with its kind in every chunk of the answer",
          "[server][clipboard]")
{
    ClipboardRig f;
    std::string list;
    for (int line = 0; line < 40; ++line)
    {
        list += "3:" + std::to_string(line + 1) + " /media/disk/folder/name" + std::to_string(line) + "\n";
    }
    REQUIRE(list.size() > 2 * W::ClipboardChunkLength);
    REQUIRE(list.size() <= 3 * W::ClipboardChunkLength);
    f.Set(A, "kept text");
    f.Set(A, list, W::ClipboardChunkLength, ClipboardRig::FilesBits);
    CHECK(f.Get(A) == list);
    CHECK(f.answered_kind == W::ClipboardKind::Files);

    SECTION("a text set after it brings the kind back")
    {
        f.Set(A, "text");
        CHECK(f.Get(A) == "text");
        CHECK(f.answered_kind == W::ClipboardKind::Text);
    }
    SECTION("a list that does not decode leaves the old list")
    {
        for (const std::string_view bad : {std::string_view("not a list\n"), std::string_view(""),
                                           std::string_view("1:2 /x"),
                                           std::string_view("1:2 /x\0y\n", 10),
                                           std::string_view("1:2 /a/../b\n")})
        {
            f.Set(A, bad, W::ClipboardChunkLength, ClipboardRig::FilesBits);
            CHECK(f.rig.server.HasClient(A));
            CHECK(f.Get(A) == list);
            CHECK(f.answered_kind == W::ClipboardKind::Files);
        }
    }
    SECTION("a list past 16 KiB leaves the old list")
    {
        f.Set(A, std::string(UI::MaxFileListBytes, 'x') + "\n", W::ClipboardChunkLength,
              ClipboardRig::FilesBits);
        CHECK(f.Get(A) == list);
    }
    SECTION("a kind that changes in the middle of a set drops it")
    {
        f.rig.Req(A, 0, ClipboardRig::Chunk(90, W::ClipboardFirst | ClipboardRig::FilesBits, "1:2 /x"));
        f.rig.Req(A, 0, ClipboardRig::Chunk(90, W::ClipboardLast, "\n"));
        CHECK(f.Get(A) == list);
        CHECK(f.rig.server.HasClient(A));
    }
}

TEST_CASE("server T5: set and get of a file list need the keyboard and an open screen",
          "[server][clipboard]")
{
    ClipboardRig f;
    const std::string list = "1:2 /x\n";
    f.Set(A, list, W::ClipboardChunkLength, ClipboardRig::FilesBits);
    f.Focus(B);
    f.Set(A, "3:4 /y\n", W::ClipboardChunkLength, ClipboardRig::FilesBits);
    CHECK(f.Get(A) == std::nullopt);
    CHECK(f.Get(B) == list);

    REQUIRE(f.rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 0)));
    f.Focus(B);
    f.rig.New(B);
    f.Set(B, "5:6 /z\n", W::ClipboardChunkLength, ClipboardRig::FilesBits);
    CHECK(f.Get(B) == std::nullopt);
    REQUIRE(f.rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
    f.Focus(B);
    f.rig.New(B);
    CHECK(f.Get(B) == list);
}

TEST_CASE("server T7: a file list copied with the keyboard reaches the one that has it",
          "[server][clipboard]")
{
    ClipboardRig f;
    const std::string list = "1:2 /media/usb/a\n9:9 /home/b\n";
    f.Set(A, list, W::ClipboardChunkLength, ClipboardRig::FilesBits);
    f.Focus(B);
    CHECK(f.Get(B) == list);
    CHECK(f.answered_kind == W::ClipboardKind::Files);
    CHECK(f.Get(A) == std::nullopt);
}

TEST_CASE("server: the clipboard is shut while the screen is closed and does not outlive its session",
          "[server][session][clipboard]")
{
    ClipboardRig clip;
    clip.Set(A, "secret");
    REQUIRE(clip.Get(A) == std::string("secret"));

    REQUIRE(clip.rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 0)));
    clip.Focus(A);
    clip.rig.New(A);
    CHECK(clip.Get(A) == std::nullopt);
    clip.Set(A, "other");

    REQUIRE(clip.rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
    clip.Focus(A);
    clip.rig.New(A);
    CHECK(clip.Get(A) == std::string("secret"));

    REQUIRE(clip.rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 1)));
    clip.Focus(A);
    clip.rig.New(A);
    CHECK(clip.Get(A) == std::string());
}

// The accessibility protocol (design M42 1.15, ui-text-accessibility.md 2.3).
namespace
{

constexpr ClientId Reader = 9;

void MakeReader(Rig& rig, uint32_t flags = W::AccessAttachTree)
{
    REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Reader), S::RoleAssistive, "uitest")));
    rig.Connect(Reader);
    rig.Req(Reader, 0, W::AccessAttach{flags});
    rig.New(Reader);
}

std::shared_ptr<const W::Message> First(const Msgs& messages, W::Opcode opcode)
{
    for (const W::Message& message : messages)
    {
        if (message.opcode == opcode)
        {
            return std::make_shared<const W::Message>(message);
        }
    }
    return nullptr;
}

W::AccessNode OkNode(uint32_t serial, uint32_t widget)
{
    W::AccessNode node = {};
    node.serial = serial;
    node.widget = widget;
    node.caret = W::AccessNone;
    node.anchor = W::AccessNone;
    return node;
}

void Ask(Rig& rig, uint32_t serial, uint32_t window, uint32_t widget, uint32_t sub, uint32_t kind,
         uint32_t a = 0, uint32_t b = 0)
{
    rig.Req(Reader, 0, W::AccessQuery{serial, window, widget, sub, kind, a, b, 0});
}

// The serial of the query the server forwarded to `client`.
uint32_t Forwarded(Rig& rig, ClientId client, W::Opcode opcode = W::Opcode::RelayAccessQuery)
{
    const Msgs events = rig.New(client);
    const auto found = First(events, opcode);
    REQUIRE(found != nullptr);
    return found->body.access_query.serial;
}

constexpr uint32_t ZeroRootWidget = 1;
constexpr uint32_t ZeroWindowWidget = 2;
constexpr uint32_t ZeroContentWidget = 6;
constexpr uint32_t ZeroLayerWidget = 7;

} // namespace

TEST_CASE("server access: a reader needs the role, one at a time, and the apps are told",
          "[server][access]")
{
    SECTION("a client with no role is ended with NotPermitted, whatever it says")
    {
        for (const W::Opcode opcode : {W::Opcode::AccessAttach, W::Opcode::AccessQuery,
                                       W::Opcode::AccessAction, W::Opcode::AccessHighlight})
        {
            Rig rig;
            rig.Connect(A);
            const size_t size = W::FindLayout(static_cast<uint16_t>(opcode))->body_size;
            rig.Send(A, Raw(static_cast<uint16_t>(opcode), static_cast<uint16_t>(8 + size), 0,
                            Bytes(size, 0)));
            CHECK(EndedWith(rig, A) == NotPermitted);
        }
    }
    SECTION("attach tells every app, a late app in its greeting, and the end tells them again")
    {
        Rig rig;
        rig.Connect(A);
        CHECK_FALSE(rig.server.ReaderAttached());
        MakeReader(rig);
        CHECK(rig.server.ReaderAttached());
        const Msgs told = rig.New(A);
        const auto state = First(told, W::Opcode::AccessState);
        REQUIRE(state != nullptr);
        CHECK(state->body.access_state.flags == (W::AccessQueriesMayCome | W::AccessSendFocusEvents));
        REQUIRE(rig.Accept(B));
        rig.Hello(B);
        const Msgs greeting = rig.New(B);
        REQUIRE(First(greeting, W::Opcode::AccessState) != nullptr);
        rig.server.ClientGone(Reader);
        CHECK_FALSE(rig.server.ReaderAttached());
        const Msgs ended = rig.New(A);
        const auto off = First(ended, W::Opcode::AccessState);
        REQUIRE(off != nullptr);
        CHECK(off->body.access_state.flags == 0);
    }
    SECTION("the same reader attaching again with other flags tells the apps again")
    {
        Rig rig;
        rig.Connect(A);
        MakeReader(rig);
        rig.New(A);
        rig.Req(Reader, 0, W::AccessAttach{W::AccessAttachHighlight});
        const auto told = First(rig.New(A), W::Opcode::AccessState);
        REQUIRE(told != nullptr);
        CHECK(told->body.access_state.flags == W::AccessQueriesMayCome);
        rig.Req(Reader, 0, W::AccessAttach{W::AccessAttachHighlight});
        CHECK(First(rig.New(A), W::Opcode::AccessState) == nullptr);
    }
    SECTION("a second reader is NotPermitted and the first stays")
    {
        Rig rig;
        MakeReader(rig);
        ConnectAs(rig, B, Rig::ProcessOf(Reader), "second");
        rig.Req(B, 0, W::AccessAttach{W::AccessAttachTree});
        CHECK(EndedWith(rig, B) == NotPermitted);
        CHECK(rig.server.ReaderAttached());
    }
    SECTION("the keys of the reader are refused until Y5, and a bad query ends the reader")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Reader), S::RoleAssistive)));
        rig.Connect(Reader);
        rig.Req(Reader, 0, W::AccessAttach{W::AccessAttachKeys});
        CHECK(EndedWith(rig, Reader) == BadMessage);
        CHECK_FALSE(rig.server.ReaderAttached());
    }
    SECTION("a holder of the role that did not attach for the tree cannot ask")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(Rig::ProcessOf(Reader), S::RoleAssistive)));
        rig.Connect(Reader);
        Ask(rig, 1, 0, 1, 0, W::QueryNode);
        CHECK(EndedWith(rig, Reader) == NotPermitted);
    }
}

TEST_CASE("server access: window 0 lists the windows and the layers of the shell",
          "[server][access]")
{
    Rig rig;
    MakeShell(rig, A);
    OpenLayer(rig, A, 1, 1, 640, 28, LayerOf(W::LayerBar, Top | Left | Right, {}, {}, 28));
    rig.Connect(B);
    rig.Window(B, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(B, 1);
    const SurfaceId layer = rig.Id(A, 1);
    REQUIRE(rig.server.IsMapped(window));
    REQUIRE(rig.server.IsMapped(layer));
    MakeReader(rig);

    Ask(rig, 1, 0, ZeroRootWidget, 0, W::QueryNode);
    const Msgs root = rig.New(Reader);
    const auto node = First(root, W::Opcode::RelayAccessNode);
    REQUIRE(node != nullptr);
    CHECK(node->body.access_node.serial == 1);
    CHECK(node->body.access_node.status == W::AccessOk);
    CHECK(node->body.access_node.child_count == 2);
    CHECK(node->body.access_node.parent_widget == 0);

    Ask(rig, 2, 0, ZeroRootWidget, 0, W::QueryChildren);
    const Msgs listed = rig.New(Reader);
    const auto children = First(listed, W::Opcode::RelayAccessChildren);
    REQUIRE(children != nullptr);
    CHECK(children->body.access_children.total == 2);
    REQUIRE(children->body.access_children.count == 2);
    CHECK(children->body.access_children.children[0].widget == ZeroWindowWidget);
    CHECK(children->body.access_children.children[0].sub == window);
    CHECK(children->body.access_children.children[1].widget == ZeroLayerWidget);
    CHECK(children->body.access_children.children[1].sub == layer);

    Ask(rig, 3, 0, ZeroLayerWidget, layer, W::QueryNode);
    const auto bar = First(rig.New(Reader), W::Opcode::RelayAccessNode);
    REQUIRE(bar != nullptr);
    CHECK(bar->body.access_node.role == static_cast<uint32_t>(UI::Role::MenuBar));
    CHECK(bar->body.access_node.parent_widget == ZeroRootWidget);

    Ask(rig, 4, 0, ZeroWindowWidget, window, W::QueryNode);
    const auto shown = First(rig.New(Reader), W::Opcode::RelayAccessNode);
    REQUIRE(shown != nullptr);
    CHECK(shown->body.access_node.role == static_cast<uint32_t>(UI::Role::Window));
    CHECK((shown->body.access_node.states & UI::Mask(UI::State::Focusable)) != 0);
    CHECK(shown->body.access_node.child_count == 1);
    CHECK(shown->body.access_node.width == 100);
    CHECK(shown->body.access_node.height == 80);

    Ask(rig, 5, 0, ZeroWindowWidget, window, W::QueryString, W::StringName);
    const auto name = First(rig.New(Reader), W::Opcode::RelayAccessString);
    REQUIRE(name != nullptr);
    CHECK(std::string(name->body.access_string.text) == "test");

    Ask(rig, 9, 0, ZeroWindowWidget, window, W::QueryString, W::StringDescription);
    const auto id = First(rig.New(Reader), W::Opcode::RelayAccessString);
    REQUIRE(id != nullptr);
    CHECK(std::string(id->body.access_string.text) == std::string(rig.server.AppIdOf(window)));
    Ask(rig, 10, 0, ZeroContentWidget, window, W::QueryString, W::StringDescription);
    const auto none_text = First(rig.New(Reader), W::Opcode::RelayAccessString);
    REQUIRE(none_text != nullptr);
    CHECK(std::string(none_text->body.access_string.text).empty());

    Ask(rig, 6, 0, ZeroContentWidget, window, W::QueryNode);
    const auto content = First(rig.New(Reader), W::Opcode::RelayAccessNode);
    REQUIRE(content != nullptr);
    CHECK(content->body.access_node.role == static_cast<uint32_t>(UI::Role::Canvas));

    SECTION("a node it has none of, and what only an app's own tree could answer")
    {
        Ask(rig, 7, 0, 99, 0, W::QueryNode);
        const auto none = First(rig.New(Reader), W::Opcode::RelayAccessNode);
        REQUIRE(none != nullptr);
        CHECK(none->body.access_node.status == W::AccessNoSuchNode);
        Ask(rig, 8, 0, ZeroWindowWidget, window, W::QueryRectangles, 0, 1);
        const auto range = First(rig.New(Reader), W::Opcode::RelayAccessRange);
        REQUIRE(range != nullptr);
        CHECK(range->body.access_range.status == W::AccessRefused);
    }
    SECTION("the node at a point is the topmost one there")
    {
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
        Ask(rig, 9, 0, 0, 0, W::QueryNodeAtPoint, static_cast<uint32_t>(x + 5),
            static_cast<uint32_t>(y + 5));
        const auto hit = First(rig.New(Reader), W::Opcode::RelayAccessNode);
        REQUIRE(hit != nullptr);
        CHECK(hit->body.access_node.widget == ZeroContentWidget);
        CHECK(hit->body.access_node.sub == window);
    }
    SECTION("a window that goes is no longer listed")
    {
        rig.server.ClientGone(B);
        Ask(rig, 10, 0, ZeroRootWidget, 0, W::QueryNode);
        const auto after = First(rig.New(Reader), W::Opcode::RelayAccessNode);
        REQUIRE(after != nullptr);
        CHECK(after->body.access_node.child_count == 1);
    }
}

TEST_CASE("server access: a query to an app's window is relayed, answered, clamped and timed out",
          "[server][access]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(A, 1);
    MakeReader(rig);

    SECTION("the app is asked with the server's serial and its own surface number")
    {
        Ask(rig, 77, window, 5, 0, W::QueryNode);
        const Msgs asked = rig.New(A);
        const auto query = First(asked, W::Opcode::RelayAccessQuery);
        REQUIRE(query != nullptr);
        CHECK(query->object == 1);
        CHECK(query->body.access_query.widget == 5);
        CHECK(query->body.access_query.window == 1);
        const uint32_t serial = query->body.access_query.serial;
        W::AccessNode node = OkNode(serial, 5);
        node.x = -5;
        node.y = -5;
        node.width = 1000;
        node.height = 1000;
        std::memcpy(node.identifier, "save", 5);
        rig.Req(A, 1, node);
        const auto reply = First(rig.New(Reader), W::Opcode::RelayAccessNode);
        REQUIRE(reply != nullptr);
        CHECK(reply->body.access_node.serial == 77);
        CHECK(reply->body.access_node.x == 0);
        CHECK(reply->body.access_node.y == 0);
        CHECK(reply->body.access_node.width == 100);
        CHECK(reply->body.access_node.height == 80);
        CHECK(std::string(reply->body.access_node.identifier) == "save");
        CHECK(rig.server.AccessPending() == 0);
    }
    SECTION("a reply for another serial, kind, surface or client is not passed on")
    {
        Ask(rig, 77, window, 5, 0, W::QueryNode);
        const uint32_t serial = Forwarded(rig, A);
        rig.Req(A, 1, OkNode(serial + 1, 5));
        rig.Req(A, 1, W::AccessDone{serial, 0});
        rig.Connect(B);
        rig.Req(B, 1, W::AccessDone{serial, 0});
        CHECK(First(rig.New(Reader), W::Opcode::RelayAccessNode) == nullptr);
        CHECK(rig.server.AccessPending() == 1);
        rig.Req(A, 1, OkNode(serial, 5));
        CHECK(First(rig.New(Reader), W::Opcode::RelayAccessNode) != nullptr);
    }
    SECTION("500 ms, then Timeout, and a late reply is dropped")
    {
        rig.now = 1000;
        rig.server.Tick(rig.now);
        Ask(rig, 78, window, 5, 0, W::QueryString, W::StringName);
        const uint32_t serial = Forwarded(rig, A);
        rig.server.Tick(1499);
        CHECK(First(rig.New(Reader), W::Opcode::RelayAccessString) == nullptr);
        CHECK(rig.server.NextDeadline() == 1500);
        rig.server.Tick(1500);
        const auto timeout = First(rig.New(Reader), W::Opcode::RelayAccessString);
        REQUIRE(timeout != nullptr);
        CHECK(timeout->body.access_string.serial == 78);
        CHECK(timeout->body.access_string.status == W::AccessTimeout);
        W::AccessString late = {};
        late.serial = serial;
        late.kind = W::StringName;
        rig.Req(A, 1, late);
        CHECK(First(rig.New(Reader), W::Opcode::RelayAccessString) == nullptr);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("late replies to timed out queries are not counted, a matched reply resets the count")
    {
        rig.now = 1000;
        rig.server.Tick(rig.now);
        for (uint32_t index = 0; index < 20; ++index)
        {
            Ask(rig, 300 + index, window, 5, 0, W::QueryNode);
            const uint32_t serial = Forwarded(rig, A);
            rig.now += 600;
            rig.server.Tick(rig.now);
            rig.Req(A, 1, OkNode(serial, 5));
        }
        CHECK(rig.server.HasClient(A));
        for (uint32_t index = 0; index < 16; ++index)
        {
            rig.Req(A, 1, W::AccessDone{index + 7000, 0});
        }
        Ask(rig, 400, window, 5, 0, W::QueryNode);
        rig.Req(A, 1, OkNode(Forwarded(rig, A), 5));
        for (uint32_t index = 0; index < 16; ++index)
        {
            rig.Req(A, 1, W::AccessDone{index + 8000, 0});
        }
        CHECK(rig.server.HasClient(A));
    }
    SECTION("the app going ends every query waiting for it with Gone")
    {
        Ask(rig, 79, window, 5, 0, W::QueryChildren);
        Ask(rig, 80, window, 5, 0, W::QueryNode);
        rig.server.ClientGone(A);
        const Msgs ended = rig.New(Reader);
        CHECK(Count(ended, W::Opcode::RelayAccessChildren) == 1);
        const auto gone = First(ended, W::Opcode::RelayAccessNode);
        REQUIRE(gone != nullptr);
        CHECK(gone->body.access_node.status == W::AccessGone);
        CHECK(rig.server.AccessPending() == 0);
    }
    SECTION("a ninth query for one app is Busy, and a window that is not there is NoSuchNode")
    {
        for (uint32_t index = 0; index < 8; ++index)
        {
            Ask(rig, 100 + index, window, 5, 0, W::QueryNode);
        }
        CHECK(rig.server.AccessPending() == 8);
        rig.New(Reader);
        Ask(rig, 200, window, 5, 0, W::QueryNode);
        const auto busy = First(rig.New(Reader), W::Opcode::RelayAccessNode);
        REQUIRE(busy != nullptr);
        CHECK(busy->body.access_node.status == W::AccessBusy);
        CHECK(rig.server.AccessPending() == 8);
        Ask(rig, 201, window + 1000, 5, 0, W::QueryNode);
        const auto none = First(rig.New(Reader), W::Opcode::RelayAccessNode);
        REQUIRE(none != nullptr);
        CHECK(none->body.access_node.status == W::AccessNoSuchNode);
    }
    SECTION("the 17th reply nobody waits for ends the app")
    {
        for (uint32_t index = 0; index < 16; ++index)
        {
            rig.Req(A, 1, W::AccessDone{index + 5000, 0});
        }
        CHECK(rig.server.HasClient(A));
        rig.Req(A, 1, W::AccessDone{9999, 0});
        CHECK(EndedWith(rig, A) == BadMessage);
    }
    SECTION("an action goes the same way and ends with Done")
    {
        W::AccessAction action = {};
        action.serial = 31;
        action.window = window;
        action.widget = 5;
        action.action = UI::Mask(UI::Action::Press);
        rig.Req(Reader, 0, action);
        const Msgs asked = rig.New(A);
        const auto forwarded = First(asked, W::Opcode::RelayAccessAction);
        REQUIRE(forwarded != nullptr);
        CHECK(forwarded->body.access_action.window == 1);
        rig.Req(A, 1, W::AccessDone{forwarded->body.access_action.serial, W::AccessRefused});
        const auto done = First(rig.New(Reader), W::Opcode::RelayAccessDone);
        REQUIRE(done != nullptr);
        CHECK(done->body.access_done.serial == 31);
        CHECK(done->body.access_done.status == W::AccessRefused);
    }
}

TEST_CASE("server access: events and announcements are limited and come from mapped surfaces",
          "[server][access]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.Connect(B);
    rig.Window(B, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(A, 1);
    MakeReader(rig);
    rig.now = 500;
    rig.server.Tick(rig.now);

    SECTION("32 events in 20 ms, then one Reset")
    {
        W::AccessEvent event = {};
        event.kind = static_cast<uint32_t>(UI::SemanticEvent::State);
        event.widget = 3;
        event.width = 5000;
        event.height = 5000;
        for (int index = 0; index < 40; ++index)
        {
            rig.Req(A, 1, event);
        }
        const Msgs passed = rig.New(Reader);
        REQUIRE(Count(passed, W::Opcode::RelayAccessEvent) == 33);
        const auto first = First(passed, W::Opcode::RelayAccessEvent);
        CHECK(first->body.access_event.window == window);
        CHECK(first->body.access_event.width == 100);
        CHECK(first->body.access_event.height == 80);
        W::Message last = {};
        for (const W::Message& message : passed)
        {
            last = message;
        }
        CHECK(last.body.access_event.kind == static_cast<uint32_t>(UI::SemanticEvent::Reset));
        rig.now = 520;
        rig.server.Tick(rig.now);
        rig.Req(A, 1, event);
        CHECK(Count(rig.New(Reader), W::Opcode::RelayAccessEvent) == 1);
    }
    SECTION("an event of a surface the app does not have goes nowhere")
    {
        rig.Req(A, 7, W::AccessEvent{});
        CHECK(Count(rig.New(Reader), W::Opcode::RelayAccessEvent) == 0);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("an announcement passes from the app with the keyboard only, 4 a second")
    {
        rig.server.SendKeyEnter(window, 0);
        W::AccessAnnounce announce = {};
        std::memcpy(announce.text, "Level 3", 8);
        for (int index = 0; index < 6; ++index)
        {
            rig.Req(A, 1, announce);
            rig.Req(B, 1, announce);
        }
        const Msgs passed = rig.New(Reader);
        REQUIRE(Count(passed, W::Opcode::RelayAccessAnnounce) == 4);
        CHECK(First(passed, W::Opcode::RelayAccessAnnounce)->body.access_announce.window == window);
    }
    SECTION("with no reader, replies, events and announcements go nowhere and cost nothing")
    {
        rig.server.ClientGone(Reader);
        rig.Req(A, 1, W::AccessEvent{});
        for (int index = 0; index < 40; ++index)
        {
            rig.Req(A, 1, W::AccessDone{1, 0});
        }
        CHECK(rig.server.HasClient(A));
    }
}

TEST_CASE("server access: the ring follows its window and goes with it or the reader",
          "[server][access]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(A, 1);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));

    SECTION("without the highlight flag the reader cannot draw")
    {
        MakeReader(rig);
        rig.Req(Reader, 0, W::AccessHighlight{window, 0, 0, 10, 10});
        CHECK(EndedWith(rig, Reader) == NotPermitted);
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("the ring is the rectangle cut to the window, moves with it, and is gone with it")
    {
        MakeReader(rig, W::AccessAttachTree | W::AccessAttachHighlight);
        rig.Req(Reader, 0, W::AccessHighlight{window, -10, 20, 500, 500});
        CHECK(rig.server.AccessRing().x == x);
        CHECK(rig.server.AccessRing().y == y + 20);
        CHECK(rig.server.AccessRing().width == 100);
        CHECK(rig.server.AccessRing().height == 60);
        rig.policy.Move(window, 7, 9);
        rig.server.Tick(++rig.now);
        CHECK(rig.server.AccessRing().x == x + 7);
        CHECK(rig.server.AccessRing().y == y + 29);
        rig.Req(Reader, 0, W::AccessHighlight{window, 0, 0, 0, 0});
        CHECK(rig.server.AccessRing().width == 0);
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        CHECK(rig.server.AccessRing().width == 5);
        rig.server.ClientGone(A);
        rig.server.Tick(++rig.now);
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("the reader going takes the ring")
    {
        MakeReader(rig, W::AccessAttachTree | W::AccessAttachHighlight);
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        REQUIRE(rig.server.AccessRing().width == 5);
        rig.server.ClientGone(Reader);
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("a rectangle outside the window draws nothing")
    {
        MakeReader(rig, W::AccessAttachTree | W::AccessAttachHighlight);
        rig.Req(Reader, 0, W::AccessHighlight{window, 300, 300, 50, 50});
        CHECK(rig.server.AccessRing().width == 0);
    }
}

namespace
{

class HiddenWindowObserver final : public WindowObserver
{
public:
    HiddenWindowObserver(Server* server, SurfaceId hidden) : m_server(server), m_hidden(hidden)
    {
        m_server->SetObserver(this);
    }
    ~HiddenWindowObserver() override
    {
        m_server->SetObserver(nullptr);
    }
    void WindowMapped(SurfaceId, uint32_t, uint32_t) override {}
    void WindowCommitted(SurfaceId, uint32_t, uint32_t, uint32_t) override {}
    void WindowChanged(SurfaceId) override {}
    void WindowUnmapping(SurfaceId) override {}
    void WindowUnmapped(SurfaceId) override {}
    void PopupMapped(SurfaceId, int32_t, int32_t, uint32_t, uint32_t) override {}
    bool AccessWindows(std::vector<AccessWindow>* windows) const override
    {
        windows->clear();
        AccessWindow window;
        window.surface = m_hidden;
        window.hidden = true;
        window.frame = {10, 10, 100, 80};
        windows->push_back(window);
        return true;
    }

private:
    Server* m_server;
    SurfaceId m_hidden;
};

} // namespace

TEST_CASE("server access: the node at a point is never one that is not shown", "[server][access]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(A, 1);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    MakeReader(rig);
    HiddenWindowObserver observer(&rig.server, window);
    Ask(rig, 1, 0, 0, 0, W::QueryNodeAtPoint, static_cast<uint32_t>(x + 5),
        static_cast<uint32_t>(y + 5));
    const auto hit = First(rig.New(Reader), W::Opcode::RelayAccessNode);
    REQUIRE(hit != nullptr);
    CHECK(hit->body.access_node.widget == ZeroRootWidget);
    Ask(rig, 2, 0, 0, 0, W::QueryNodeAtPoint, 20, 20);
    const auto frame = First(rig.New(Reader), W::Opcode::RelayAccessNode);
    REQUIRE(frame != nullptr);
    CHECK(frame->body.access_node.widget == ZeroRootWidget);
}

namespace
{

constexpr ClientId Greeter = 8;

SurfaceId OpenGreeterLayer(Rig& rig)
{
    REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleLock, "lock")));
    ConnectAs(rig, Greeter, 4001, "lock", false, 21, 21);
    OpenLayer(rig, Greeter, 1, 1, 100, 100, LayerOf(W::LayerLock, 0));
    return rig.Id(Greeter, 1);
}

std::vector<std::pair<uint32_t, uint32_t>> RootChildren(Rig& rig, uint32_t serial)
{
    Ask(rig, serial, 0, ZeroRootWidget, 0, W::QueryChildren);
    const auto listed = First(rig.New(Reader), W::Opcode::RelayAccessChildren);
    REQUIRE(listed != nullptr);
    std::vector<std::pair<uint32_t, uint32_t>> ids;
    for (uint32_t at = 0; at < listed->body.access_children.count; ++at)
    {
        ids.emplace_back(listed->body.access_children.children[at].widget,
                         listed->body.access_children.children[at].sub);
    }
    return ids;
}

uint32_t NodeStatus(Rig& rig)
{
    const auto node = First(rig.New(Reader), W::Opcode::RelayAccessNode);
    REQUIRE(node != nullptr);
    return node->body.access_node.status;
}

} // namespace

TEST_CASE("server access: while the screen is closed only the lock's surfaces are reachable",
          "[server][access]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(A, 1);
    MakeReader(rig);
    REQUIRE(RootChildren(rig, 1) ==
            std::vector<std::pair<uint32_t, uint32_t>>{{ZeroWindowWidget, window}});

    SECTION("window 0 lists the lock surface alone, queries and actions to a window are refused")
    {
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 0)));
        const SurfaceId lock = OpenGreeterLayer(rig);
        CHECK(RootChildren(rig, 2) ==
              std::vector<std::pair<uint32_t, uint32_t>>{{ZeroLayerWidget, lock}});

        Ask(rig, 3, 0, ZeroWindowWidget, window, W::QueryNode);
        CHECK(NodeStatus(rig) == W::AccessNoSuchNode);
        Ask(rig, 4, window, 5, 0, W::QueryNode);
        CHECK(NodeStatus(rig) == W::AccessNoSuchNode);
        Ask(rig, 5, window, 5, 0, W::QueryString, W::StringName);
        const auto text = First(rig.New(Reader), W::Opcode::RelayAccessString);
        REQUIRE(text != nullptr);
        CHECK(text->body.access_string.status == W::AccessNoSuchNode);
        CHECK(First(rig.New(A), W::Opcode::RelayAccessQuery) == nullptr);
        CHECK(rig.server.AccessPending() == 0);

        W::AccessAction action = {};
        action.serial = 6;
        action.window = window;
        action.widget = 5;
        action.action = UI::Mask(UI::Action::Press);
        rig.Req(Reader, 0, action);
        const auto done = First(rig.New(Reader), W::Opcode::RelayAccessDone);
        REQUIRE(done != nullptr);
        CHECK(done->body.access_done.status == W::AccessNoSuchNode);
        CHECK(First(rig.New(A), W::Opcode::RelayAccessAction) == nullptr);

        Ask(rig, 7, lock, 5, 0, W::QueryNode);
        const Msgs asked = rig.New(Greeter);
        CHECK(First(asked, W::Opcode::RelayAccessQuery) != nullptr);
        action.serial = 8;
        action.window = lock;
        rig.Req(Reader, 0, action);
        CHECK(First(rig.New(Greeter), W::Opcode::RelayAccessAction) != nullptr);

        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
        const auto restored = RootChildren(rig, 9);
        CHECK(std::count(restored.begin(), restored.end(),
                         std::pair<uint32_t, uint32_t>{ZeroWindowWidget, window}) == 1);
        Ask(rig, 10, window, 5, 0, W::QueryNode);
        CHECK(First(rig.New(A), W::Opcode::RelayAccessQuery) != nullptr);
    }
    SECTION("a reply that comes after the screen closed is not passed to the reader")
    {
        Ask(rig, 20, window, 5, 0, W::QueryNode);
        const uint32_t serial = Forwarded(rig, A);
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 0)));
        W::AccessNode node = OkNode(serial, 5);
        std::memcpy(node.identifier, "secret", 7);
        rig.Req(A, 1, node);
        const auto reply = First(rig.New(Reader), W::Opcode::RelayAccessNode);
        REQUIRE(reply != nullptr);
        CHECK(reply->body.access_node.serial == 20);
        CHECK(reply->body.access_node.status == W::AccessNoSuchNode);
        CHECK(std::string(reply->body.access_node.identifier).empty());
        CHECK(rig.server.AccessPending() == 0);
        CHECK(rig.server.HasClient(A));
    }
    SECTION("events and announcements from a window are not passed while it is closed")
    {
        rig.now = 500;
        rig.server.Tick(rig.now);
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 0)));
        W::AccessEvent event = {};
        event.kind = static_cast<uint32_t>(UI::SemanticEvent::State);
        event.widget = 3;
        rig.Req(A, 1, event);
        CHECK(First(rig.New(Reader), W::Opcode::RelayAccessEvent) == nullptr);
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
        rig.Req(A, 1, event);
        CHECK(First(rig.New(Reader), W::Opcode::RelayAccessEvent) != nullptr);
    }
}

TEST_CASE("server access: the ring is clamped, the reader's alone, and gone with its window or the lock",
          "[server][access]")
{
    Rig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    const SurfaceId window = rig.Id(A, 1);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    MakeReader(rig, W::AccessAttachTree | W::AccessAttachHighlight);

    SECTION("a rectangle at the edges of int32 is cut to the window or refused")
    {
        rig.Req(Reader, 0, W::AccessHighlight{window, INT32_MIN, INT32_MIN, 0, 0});
        CHECK(rig.server.AccessRing().width == 0);
        rig.Req(Reader, 0, W::AccessHighlight{window, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX});
        CHECK(rig.server.AccessRing().width == 0);
        rig.Req(Reader, 0, W::AccessHighlight{window, -50, -50, 100, 100});
        CHECK(rig.server.AccessRing().x == x);
        CHECK(rig.server.AccessRing().y == y);
        CHECK(rig.server.AccessRing().width == 50);
        CHECK(rig.server.AccessRing().height == 50);
        rig.Req(Reader, 0, W::AccessHighlight{window, INT32_MAX - 10, 0, 10, 10});
        CHECK(rig.server.AccessRing().width == 0);
        rig.Req(Reader, 0, W::AccessHighlight{window, 0, 0, INT32_MAX, INT32_MAX});
        CHECK(rig.server.AccessRing().x == x);
        CHECK(rig.server.AccessRing().width == 100);
        CHECK(rig.server.AccessRing().height == 80);
        CHECK(rig.server.HasClient(Reader));
    }
    SECTION("a rectangle that ends past int32 or has a negative side ends the reader")
    {
        rig.Req(Reader, 0, W::AccessHighlight{window, INT32_MAX, 0, 1, 1});
        CHECK(EndedWith(rig, Reader) == BadMessage);
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("an app, or a reader that did not attach for it, cannot draw")
    {
        rig.Req(A, 0, W::AccessHighlight{window, 0, 0, 10, 10});
        CHECK(EndedWith(rig, A) == NotPermitted);
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("a window that is gone or not mapped has no ring")
    {
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        REQUIRE(rig.server.AccessRing().width == 5);
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        rig.server.Tick(++rig.now);
        CHECK(rig.server.AccessRing().width == 0);
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        CHECK(rig.server.AccessRing().width == 0);
        rig.Req(Reader, 0, W::AccessHighlight{window + 1000, 1, 1, 5, 5});
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("an attach without the highlight flag takes the ring")
    {
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        REQUIRE(rig.server.AccessRing().width == 5);
        rig.Req(Reader, 0, W::AccessAttach{W::AccessAttachTree});
        CHECK(rig.server.AccessRing().width == 0);
        rig.server.Tick(++rig.now);
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("the ring is gone while the screen is closed, and the lock's surface may have one")
    {
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        REQUIRE(rig.server.AccessRing().width == 5);
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 0)));
        rig.server.Tick(++rig.now);
        CHECK(rig.server.AccessRing().width == 0);
        const SurfaceId lock = OpenGreeterLayer(rig);
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        CHECK(rig.server.AccessRing().width == 0);
        rig.Req(Reader, 0, W::AccessHighlight{lock, 1, 1, 5, 5});
        CHECK(rig.server.AccessRing().width == 5);
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        rig.server.Tick(++rig.now);
        CHECK(rig.server.AccessRing().width == 0);
    }
    SECTION("a ring asked for before the lock does not come back with the desk")
    {
        rig.Req(Reader, 0, W::AccessHighlight{window, 1, 1, 5, 5});
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked, 0)));
        rig.server.Tick(++rig.now);
        REQUIRE(rig.server.AccessRing().width == 0);
        REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active, 0)));
        rig.server.Tick(++rig.now);
        CHECK(rig.server.AccessRing().width == 0);
    }
}

namespace
{

void Wait(Rig& rig, ClientId client, uint32_t received, int64_t wake = -1)
{
    const uint64_t at = wake < 0 ? UINT64_MAX : static_cast<uint64_t>(wake);
    rig.Req(client, 0,
            W::Wait{received, static_cast<uint32_t>(at), static_cast<uint32_t>(at >> 32)});
}

// What the client has decoded so far, Time included: the `received` of a Wait that acks it all.
uint32_t Heard(Rig& rig, ClientId client)
{
    rig.server.Flush();
    return static_cast<uint32_t>(rig.Decode(client).size());
}

std::vector<uint32_t> TimesOf(const Msgs& messages)
{
    std::vector<uint32_t> times;
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::Time)
        {
            times.push_back(message.body.time.now_low);
        }
    }
    return times;
}

std::vector<W::Opcode> OpcodesOf(const Msgs& messages)
{
    std::vector<W::Opcode> opcodes;
    for (const W::Message& message : messages)
    {
        opcodes.push_back(message.opcode);
    }
    return opcodes;
}

} // namespace

TEST_CASE("server T2: Time comes before an event that ui moved past, and a coalesced motion adds none",
          "[server][time]")
{
    Rig rig;
    rig.show_time = true;
    rig.Connect(A);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);
    const SurfaceId surface = rig.Id(A, 1);

    SECTION("the stream is Time, event, Time, event, each Time the ui of the queueing")
    {
        rig.server.SetUiNow(100);
        rig.server.SetOutput(800, 600);
        rig.server.SetOutput(801, 600);
        rig.server.SetUiNow(250);
        rig.server.SetTheme(3, 2, 0);
        const Msgs messages = rig.New(A);
        CHECK(OpcodesOf(messages) == std::vector<W::Opcode>{W::Opcode::Time, W::Opcode::Output,
                                                            W::Opcode::Output, W::Opcode::Time,
                                                            W::Opcode::Theme});
        CHECK(TimesOf(messages) == std::vector<uint32_t>{100, 250});
    }
    SECTION("the first event of a client, Welcome, is preceded by Time too")
    {
        Rig fresh;
        fresh.show_time = true;
        fresh.server.SetUiNow(77);
        REQUIRE(fresh.Accept(B));
        fresh.Hello(B);
        const Msgs greeting = fresh.New(B);
        REQUIRE(greeting.size() >= 2);
        CHECK(greeting[0].opcode == W::Opcode::Time);
        CHECK(greeting[0].body.time.now_low == 77);
        CHECK(greeting[1].opcode == W::Opcode::Welcome);
    }
    SECTION("a motion rewritten in place is no new event: no Time, not counted")
    {
        rig.fake.capacity[A] = 0;
        rig.server.SetUiNow(100);
        rig.server.SendPointerEnter(surface, 5, 5);
        rig.server.SendPointerMotion(surface, 7, 7, 11);
        rig.server.Flush();
        rig.server.SendPointerMotion(surface, 8, 8, 12);
        rig.server.Flush();
        rig.fake.capacity[A] = 1U << 20;
        const Msgs messages = rig.New(A);
        CHECK(OpcodesOf(messages) ==
              std::vector<W::Opcode>{W::Opcode::Time, W::Opcode::PointerEnter,
                                     W::Opcode::PointerMotion});
        CHECK(TimesOf(messages) == std::vector<uint32_t>{100});
        REQUIRE(messages.size() == 3);
        CHECK(messages[2].body.pointer_motion.x == 8);
        // The client decoded exactly what was counted: a Wait that acks it leaves it quiet.
        Wait(rig, A, Heard(rig, A));
        CHECK(rig.server.AllQuiet());
    }
    SECTION("a motion queued before ui moved on is not rewritten: the newer one follows a Time")
    {
        rig.fake.capacity[A] = 0;
        rig.server.SetUiNow(100);
        rig.server.SendPointerEnter(surface, 5, 5);
        rig.server.SendPointerMotion(surface, 7, 7, 11);
        rig.server.Flush();
        rig.server.SetUiNow(180);
        rig.server.SendPointerMotion(surface, 8, 8, 12);
        rig.server.Flush();
        rig.fake.capacity[A] = 1U << 20;
        const Msgs messages = rig.New(A);
        CHECK(OpcodesOf(messages) ==
              std::vector<W::Opcode>{W::Opcode::Time, W::Opcode::PointerEnter,
                                     W::Opcode::PointerMotion, W::Opcode::Time,
                                     W::Opcode::PointerMotion});
        CHECK(TimesOf(messages) == std::vector<uint32_t>{100, 180});
        Wait(rig, A, Heard(rig, A));
        CHECK(rig.server.AllQuiet());
    }
}

TEST_CASE("server T6: with no wake and nothing owed, time queues nothing and asks for no wake",
          "[server][time]")
{
    Rig rig;
    rig.show_time = true;
    rig.Connect(A);
    Wait(rig, A, Heard(rig, A));
    REQUIRE(rig.server.AllQuiet());
    CHECK(rig.server.NextWake() == -1);
    for (int tick = 1; tick <= 10; ++tick)
    {
        rig.now += 100;
        rig.server.Tick(rig.now);
        rig.server.SetUiNow(rig.now);
        CHECK_FALSE(rig.server.TimeReached(rig.now));
    }
    CHECK(rig.server.QueuedBytes(A) == 0);
    CHECK(rig.New(A).empty());
    CHECK(rig.server.NextWake() == -1);

    SECTION("a wake is reported once, delivered by one Time, and then no longer asked for")
    {
        Wait(rig, A, Heard(rig, A), 1500);
        CHECK(rig.server.NextWake() == 1500);
        CHECK_FALSE(rig.server.TimeReached(1499));
        CHECK(rig.server.NextWake() == 1500);
        CHECK(rig.server.TimeReached(1500));
        const Msgs told = rig.New(A);
        REQUIRE(told.size() == 1);
        CHECK(told[0].opcode == W::Opcode::Time);
        CHECK(told[0].body.time.now_low == 1500);
        CHECK(rig.server.NextWake() == -1);
        CHECK_FALSE(rig.server.TimeReached(1500));
    }
}

TEST_CASE("server T7: Advance needs the Tester role, Wait does not", "[server][time][roles]")
{
    SECTION("a client without the role is ended with NotPermitted")
    {
        Rig rig;
        rig.Connect(A);
        rig.Req(A, 0, W::Advance{1, 10});
        CHECK(EndedWith(rig, A) == NotPermitted);
        CHECK_FALSE(rig.server.CurrentAdvance().active);
        CHECK_FALSE(rig.server.TimePacer().Held());
    }
    SECTION("a role other than the Tester's does not do")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleAssistive)));
        ConnectAs(rig, A, 4001);
        rig.Req(A, 0, W::Advance{1, 10});
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("the role without the Service right does not do either")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
        ConnectAs(rig, A, 4001, "test", false);
        CHECK(rig.server.RolesOf(A) == 0);
        rig.Req(A, 0, W::Advance{1, 10});
        CHECK(EndedWith(rig, A) == NotPermitted);
    }
    SECTION("any client may Wait")
    {
        Rig rig;
        rig.Connect(A);
        Wait(rig, A, 3);
        CHECK(EndedWith(rig, A) == 0);
    }
    SECTION("the Tester's Advance is recorded and takes the hold")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
        ConnectAs(rig, A, 4001);
        CHECK(rig.server.RolesOf(A) == S::RoleTester);
        rig.now = 2000;
        rig.Req(A, 0, W::Advance{7, 300});
        CHECK(EndedWith(rig, A) == 0);
        const Server::ActiveAdvance& advance = rig.server.CurrentAdvance();
        REQUIRE(advance.active);
        CHECK(advance.tester == A);
        CHECK(advance.serial == 7);
        CHECK(advance.steps == 0);
        CHECK(advance.stall_since == 2000);
        CHECK(rig.server.TimePacer().Held());
        CHECK(advance.target == rig.server.UiNow() + 300);
    }
    SECTION("a request of more than MaxAdvanceMs is a BadMessage, the maximum is not")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
        ConnectAs(rig, A, 4001);
        rig.Req(A, 0, W::Advance{1, W::MaxAdvanceMs});
        CHECK(EndedWith(rig, A) == 0);
        Rig other;
        REQUIRE(other.server.GrantRole(GrantFor(4001, S::RoleTester)));
        ConnectAs(other, A, 4001);
        other.Req(A, 0, W::Advance{1, W::MaxAdvanceMs + 1});
        CHECK(EndedWith(other, A) == BadMessage);
        CHECK_FALSE(other.server.CurrentAdvance().active);
    }
    SECTION("a second Advance meanwhile is answered Busy and changes nothing")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
        ConnectAs(rig, A, 4001);
        rig.Req(A, 0, W::Advance{1, 100});
        const int64_t target = rig.server.CurrentAdvance().target;
        rig.Req(A, 0, W::Advance{2, 500});
        const Msgs answers = rig.New(A);
        REQUIRE(answers.size() == 1);
        REQUIRE(answers[0].opcode == W::Opcode::Advanced);
        CHECK(answers[0].body.advanced.serial == 2);
        CHECK(answers[0].body.advanced.status == W::AdvanceBusy);
        CHECK(rig.server.CurrentAdvance().serial == 1);
        CHECK(rig.server.CurrentAdvance().target == target);
    }
    SECTION("AnswerAdvance sends Advanced to the Tester with the stalling app and ends the advance")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
        ConnectAs(rig, A, 4001);
        rig.Req(A, 0, W::Advance{5, 0});
        rig.server.SetUiNow(40);
        rig.server.AnswerAdvance(W::AdvanceStalled, W::AdvancedWorked, "org.test.slow");
        CHECK_FALSE(rig.server.CurrentAdvance().active);
        const Msgs answers = rig.New(A);
        REQUIRE(answers.size() == 1);
        const W::Advanced& answer = answers[0].body.advanced;
        CHECK(answer.serial == 5);
        CHECK(answer.status == W::AdvanceStalled);
        CHECK(answer.flags == W::AdvancedWorked);
        CHECK(answer.now_low == 40);
        CHECK(std::string(answer.app_id) == "org.test.slow");
        rig.server.AnswerAdvance(W::AdvanceDone, 0, nullptr);
        CHECK(rig.New(A).empty());
    }
}

TEST_CASE("server T9: who is waited for", "[server][time]")
{
    Rig rig;
    rig.show_time = true;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 100, 80);
    rig.New(A);

    SECTION("a client that never sent Wait is not in the quiet set, whatever it left unread")
    {
        rig.server.SetOutput(800, 600);
        CHECK(rig.server.AllQuiet());
        CHECK(rig.server.FirstBusy() == 0);
        Wait(rig, A, Heard(rig, A));
        CHECK(rig.server.AllQuiet());
    }
    SECTION("a timed client is quiet only while it has acked everything sent to it")
    {
        Wait(rig, A, Heard(rig, A));
        REQUIRE(rig.server.AllQuiet());
        rig.server.SetOutput(800, 600);
        CHECK_FALSE(rig.server.AllQuiet());
        CHECK(rig.server.FirstBusy() == A);
        // Behind by one: not quiet. Exactly even: quiet.
        Wait(rig, A, Heard(rig, A) - 1);
        CHECK(rig.server.FirstBusy() == A);
        Wait(rig, A, Heard(rig, A));
        CHECK(rig.server.AllQuiet());
    }
    SECTION("a request other than Wait and Pong ends the quiet until the next Wait")
    {
        Wait(rig, A, Heard(rig, A));
        REQUIRE(rig.server.AllQuiet());
        const uint64_t timed = rig.server.TimedRequests();
        rig.Req(A, 1, W::SetTitle{});
        CHECK(rig.server.TimedRequests() == timed + 1);
        CHECK(rig.server.FirstBusy() == A);
        Wait(rig, A, Heard(rig, A));
        CHECK(rig.server.AllQuiet());
        CHECK(rig.server.TimedRequests() == timed + 1);
    }
    SECTION("a ping is an event the client must ack, and its Pong is no activity")
    {
        Wait(rig, A, Heard(rig, A));
        REQUIRE(rig.server.AllQuiet());
        rig.now += PingInterval + 100;
        rig.server.Tick(rig.now);
        rig.server.Flush();
        CHECK(rig.server.FirstBusy() == A);
        Wait(rig, A, Heard(rig, A));
        REQUIRE(rig.server.AllQuiet());
        const uint64_t timed = rig.server.TimedRequests();
        rig.Req(A, 0, W::Pong{1});
        CHECK(rig.server.AllQuiet());
        CHECK(rig.server.TimedRequests() == timed);
    }
    SECTION("requests of a client that was not quiet are counted for the stall limit")
    {
        const uint64_t busy = rig.server.BusyRequests();
        Wait(rig, A, Heard(rig, A));
        CHECK(rig.server.BusyRequests() == busy);
        REQUIRE(rig.server.AllQuiet());
        Wait(rig, A, Heard(rig, A));
        CHECK(rig.server.BusyRequests() == busy);
        rig.server.SetOutput(800, 600);
        Wait(rig, A, 0);
        CHECK(rig.server.BusyRequests() == busy + 1);
    }
    SECTION("a client that ends stops being waited for at once")
    {
        Wait(rig, A, Heard(rig, A));
        rig.server.SetOutput(800, 600);
        REQUIRE(rig.server.FirstBusy() == A);
        rig.server.ClientGone(A);
        CHECK(rig.server.AllQuiet());
        CHECK(rig.server.NextWake() == -1);
    }
    SECTION("a client ended by an error stops being waited for")
    {
        Wait(rig, A, Heard(rig, A));
        rig.server.SetOutput(800, 600);
        REQUIRE(rig.server.FirstBusy() == A);
        rig.Req(A, 99, W::Attach{1});
        REQUIRE_FALSE(rig.server.HasClient(A));
        CHECK(rig.server.AllQuiet());
    }
    SECTION("an excluded client is not waited for until its next Wait")
    {
        Wait(rig, A, Heard(rig, A));
        rig.server.SetOutput(800, 600);
        char app[W::AppIdLength] = {};
        REQUIRE(rig.server.ExcludeBusy(app));
        CHECK(std::string(app) == "test");
        CHECK(rig.server.AllQuiet());
        CHECK_FALSE(rig.server.ExcludeBusy(app));
        Wait(rig, A, 0);
        CHECK(rig.server.FirstBusy() == A);
    }
    SECTION("a wake at or before what the client has heard is stale and asks for nothing")
    {
        rig.server.SetUiNow(100);
        rig.server.SetOutput(800, 600);
        Wait(rig, A, Heard(rig, A), 100);
        CHECK(rig.server.NextWake() == -1);
        Wait(rig, A, Heard(rig, A), 101);
        CHECK(rig.server.NextWake() == 101);
    }
}

TEST_CASE("server T13: the hold ends with the Tester's connection and ui goes on from its value",
          "[server][time]")
{
    Rig rig;
    REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
    ConnectAs(rig, A, 4001);
    rig.now = 2000;
    rig.Req(A, 0, W::Advance{1, 100000 / 10});
    REQUIRE(rig.server.TimePacer().Held());
    rig.server.SetUiNow(9000);
    CHECK(rig.server.TimePacer().Now(2500) == 9000);
    rig.server.ClientGone(A);
    CHECK_FALSE(rig.server.TimePacer().Held());
    CHECK_FALSE(rig.server.CurrentAdvance().active);
    CHECK(rig.server.TimePacer().Now(2100) == 9100);
}

namespace
{

constexpr uint32_t BadObject = static_cast<uint32_t>(W::ErrorCode::BadObject);

W::Capture ScreenCapture(uint32_t serial, uint32_t buffer)
{
    return W::Capture{serial, buffer, W::CaptureScreen, 0, 0, 0, 0, 0, 0};
}

// A connection of process 4000 + client with `roles` (none: no grant) and one ARGB buffer,
// number 1. Returns the buffer's descriptor.
int CaptureClient(Rig& rig, ClientId client, uint32_t roles, bool by_user = true,
                  bool service = true)
{
    if (roles != 0)
    {
        S::Grant grant = GrantFor(4000 + client, roles);
        grant.flags = by_user ? S::GrantByUser : 0;
        REQUIRE(rig.server.GrantRole(grant));
    }
    ConnectAs(rig, client, 4000 + client, "test", service);
    const int descriptor = rig.CreateBuffer(client, 1, 8, 8, W::FormatPremultipliedArgb);
    rig.New(client);
    return descriptor;
}

// The status of the one Captured the client got since the last look, 0 for none.
uint32_t CapturedStatus(Rig& rig, ClientId client)
{
    const Msgs events = rig.New(client);
    REQUIRE(Count(events, W::Opcode::Captured) <= 1);
    for (const W::Message& message : events)
    {
        if (message.opcode == W::Opcode::Captured)
        {
            return message.body.captured.status;
        }
    }
    return 0;
}

// Whether the client's capture is the next, which is then answered Done.
bool RunNext(Rig& rig, ClientId client)
{
    ClientId next = 0;
    W::Capture capture = {};
    if (!rig.server.NextCapture(&next, &capture) || next != client)
    {
        return false;
    }
    return rig.server.AnswerCapture(next, {capture.serial, W::CaptureDone, 0, 0, 8, 8, 0});
}

bool Waiting(const Rig& rig)
{
    ClientId client = 0;
    W::Capture capture = {};
    return rig.server.NextCapture(&client, &capture);
}

} // namespace

TEST_CASE("server.capture: only an ARGB buffer is mapped for writing", "[desktop][server]")
{
    Rig rig;
    const int argb = CaptureClient(rig, 1, 0);
    const int xrgb = rig.CreateBuffer(1, 2, 8, 8, W::FormatXrgb);
    CHECK(rig.fake.mapping_of.at(argb)->writable);
    CHECK_FALSE(rig.fake.mapping_of.at(xrgb)->writable);
}

TEST_CASE("server.capture: who may ask", "[desktop][server]")
{
    struct Asker
    {
        uint32_t roles;
        bool by_user;
        bool service;
        bool permitted;
    };
    const Asker askers[] = {
        {0, true, true, false},
        {S::RoleCapture, false, true, false},
        {S::RoleShell, true, true, false},
        {S::RoleTester, true, false, false},
        {S::RoleCapture, true, true, true},
        {S::RoleCapture, true, false, true},
        {S::RoleTester, false, true, true},
    };
    for (const Asker& asker : askers)
    {
        CAPTURE(asker.roles, asker.by_user, asker.service);
        Rig rig;
        CaptureClient(rig, 1, asker.roles, asker.by_user, asker.service);
        rig.Req(1, 0, ScreenCapture(5, 1));
        if (!asker.permitted)
        {
            CHECK_FALSE(Waiting(rig));
            ExpectDisconnected(rig, 1, W::ErrorCode::NotPermitted);
            continue;
        }
        CHECK(RunNext(rig, 1));
        CHECK(CapturedStatus(rig, 1) == W::CaptureDone);
    }
}

TEST_CASE("server.capture: the answer goes to the asker alone and no buffer is written",
          "[desktop][server]")
{
    Rig rig;
    std::vector<int> buffers;
    for (ClientId client = 1; client <= 3; ++client)
    {
        buffers.push_back(CaptureClient(rig, client, client == 2 ? S::RoleCapture : 0));
        auto& storage = rig.fake.mapping_of[buffers.back()]->storage;
        std::fill(storage.begin(), storage.end(), 0xCAFE0000U + client);
    }
    rig.Req(2, 0, ScreenCapture(5, 1));
    CHECK(rig.New(2).empty());
    ClientId asker = 0;
    W::Capture capture = {};
    REQUIRE(rig.server.NextCapture(&asker, &capture));
    CHECK(asker == 2);
    CHECK(capture.serial == 5);
    CHECK(capture.buffer == 1);
    CHECK(rig.server.AnswerCapture(asker, {5, W::CaptureClosed, 0, 0, 0, 0, 0}));
    CHECK_FALSE(rig.server.AnswerCapture(asker, {5, W::CaptureClosed, 0, 0, 0, 0, 0}));
    const Msgs events = rig.New(2);
    REQUIRE(events.size() == 1);
    CHECK(events[0].opcode == W::Opcode::Captured);
    CHECK(events[0].object == 0);
    CHECK(events[0].body.captured.serial == 5);
    CHECK(rig.New(1).empty());
    CHECK(rig.New(3).empty());
    for (ClientId client = 1; client <= 3; ++client)
    {
        for (uint32_t pixel : rig.fake.mapping_of[buffers[client - 1]]->storage)
        {
            REQUIRE(pixel == 0xCAFE0000U + client);
        }
    }
}

TEST_CASE("server.capture: a bad request or buffer ends the client", "[desktop][server]")
{
    Rig rig;
    CaptureClient(rig, 1, S::RoleCapture);
    W::Capture capture = ScreenCapture(5, 1);
    uint32_t expected = BadObject;
    SECTION("unknown kind")
    {
        capture.kind = 4;
        expected = BadMessage;
    }
    SECTION("a rectangle where none belongs")
    {
        capture.width = 1;
        expected = BadMessage;
    }
    SECTION("a rectangle too wide")
    {
        capture.kind = W::CaptureRectangle;
        capture.width = static_cast<int32_t>(W::MaxBufferSide) + 1;
        capture.height = 1;
        expected = BadMessage;
    }
    SECTION("unknown buffer")
    {
        capture.buffer = 2;
    }
    SECTION("a destroyed buffer")
    {
        rig.Bare(1, W::Opcode::DestroyBuffer, 1);
    }
    SECTION("a buffer without alpha")
    {
        rig.CreateBuffer(1, 2, 8, 8);
        capture.buffer = 2;
    }
    SECTION("a buffer pending on a surface")
    {
        rig.CreateSurface(1, 3);
        rig.Attach(1, 3, 1);
    }
    SECTION("a buffer shown on a surface")
    {
        rig.CreateSurface(1, 3);
        rig.Attach(1, 3, 1);
        rig.Commit(1, 3);
    }
    rig.New(1);
    rig.Req(1, 0, capture);
    CHECK_FALSE(Waiting(rig));
    CHECK(EndedWith(rig, 1) == expected);
}

TEST_CASE("server.capture: one waits for each client, and the oldest is next", "[desktop][server]")
{
    Rig rig;
    CaptureClient(rig, 1, S::RoleCapture);
    CaptureClient(rig, 2, S::RoleCapture);
    CHECK_FALSE(Waiting(rig));
    rig.Req(2, 0, ScreenCapture(20, 1));
    rig.Req(1, 0, ScreenCapture(10, 1));
    rig.Req(2, 0, ScreenCapture(21, 1));
    const Msgs events = rig.New(2);
    REQUIRE(events.size() == 1);
    CHECK(events[0].body.captured.serial == 21);
    CHECK(events[0].body.captured.status == W::CaptureBusy);

    // The buffer's later fate is for the run to see.
    rig.CreateSurface(2, 3);
    rig.Attach(2, 3, 1);
    rig.Bare(1, W::Opcode::DestroyBuffer, 1);

    ClientId asker = 0;
    W::Capture capture = {};
    REQUIRE(rig.server.NextCapture(&asker, &capture));
    CHECK(asker == 2);
    CHECK(capture.serial == 20);
    CHECK(RunNext(rig, 2));
    CHECK(RunNext(rig, 1));
    CHECK_FALSE(Waiting(rig));
}

TEST_CASE("server.capture: a client that goes takes its capture with it", "[desktop][server]")
{
    Rig rig;
    CaptureClient(rig, 1, S::RoleCapture);
    CaptureClient(rig, 2, S::RoleCapture);
    rig.Req(1, 0, ScreenCapture(10, 1));
    rig.Req(2, 0, ScreenCapture(20, 1));
    SECTION("it hangs up")
    {
        rig.server.ClientGone(1);
    }
    SECTION("it is ended")
    {
        rig.Req(1, 0, ScreenCapture(11, 9));
    }
    CHECK_FALSE(rig.server.AnswerCapture(1, {10, W::CaptureClosed, 0, 0, 0, 0, 0}));
    CHECK(RunNext(rig, 2));
    CHECK_FALSE(Waiting(rig));
}

TEST_CASE("server.capture: four a second for the Capture role, no rate for the Tester",
          "[desktop][server]")
{
    Rig rig;
    CaptureClient(rig, 1, S::RoleCapture);
    CaptureClient(rig, 2, S::RoleTester);
    const auto ask = [&rig](ClientId client, int64_t at)
    {
        rig.now = at;
        rig.Req(client, 0, ScreenCapture(1, 1));
        const uint32_t refused = CapturedStatus(rig, client);
        if (refused != 0)
        {
            return refused;
        }
        REQUIRE(RunNext(rig, client));
        return CapturedStatus(rig, client);
    };
    for (int64_t at : {100, 200, 300, 400})
    {
        CHECK(ask(1, at) == W::CaptureDone);
    }
    CHECK(ask(1, 500) == W::CaptureRate);
    CHECK_FALSE(Waiting(rig));
    CHECK(ask(1, 1099) == W::CaptureRate);
    CHECK(ask(1, 1100) == W::CaptureDone);
    CHECK(ask(1, 1100) == W::CaptureRate);
    CHECK(ask(1, 1200) == W::CaptureDone);
    for (int count = 0; count < 12; ++count)
    {
        CHECK(ask(2, 1200) == W::CaptureDone);
    }
}

TEST_CASE("server T24: a capture client's Revoke read before its Notify keeps the Show flag",
          "[server][notices]")
{
    Rig rig;
    CaptureClient(rig, 1, S::RoleCapture);
    rig.Req(1, 0, ScreenCapture(5, 1));
    REQUIRE(rig.server.AnswerCapture(1, {5, W::CaptureClosed, 0, 0, 0, 0, 0}));

    // `screenshot` exits right after Notify, and the control socket is read first.
    rig.server.RevokeRole(4001);
    rig.Req(1, 0, MakeNotify(1, "saved", W::NoticeShowFolder | W::NoticeShowFile));
    REQUIRE(rig.server.NoticeFront() != nullptr);
    CHECK(rig.server.NoticeFront()->body.flags == (W::NoticeShowFolder | W::NoticeShowFile));
}

TEST_CASE("server T14: only the Tester may inject", "[desktop][server][inject]")
{
    for (const uint32_t roles :
         {0U, S::RoleCapture, S::RoleShell, S::RoleAssistive, S::RoleSettings})
    {
        for (const bool key : {true, false})
        {
            CAPTURE(roles, key);
            Rig rig;
            if (roles != 0)
            {
                REQUIRE(rig.server.GrantRole(GrantFor(4001, roles)));
            }
            ConnectAs(rig, A, 4001);
            if (key)
            {
                rig.Req(A, 0, W::InjectKey{1, 30, 1});
            }
            else
            {
                rig.Req(A, 0, W::InjectPointer{1, 0, 0, 1, 0, 0});
            }
            CHECK_FALSE(rig.server.InjectionPending());
            ExpectDisconnected(rig, A, W::ErrorCode::NotPermitted);
        }
    }
}

TEST_CASE("server: an injection out of range is a bad message", "[desktop][server][inject]")
{
    const W::InjectKey keys[] = {{1, 0, 1}, {1, 0x300, 1}, {1, 30, 2}};
    const W::InjectPointer pointers[] = {{1, 16385, 0, 0, 0, 0},
                                         {1, 0, -16385, 0, 0, 0},
                                         {1, 0, 0, 256, 0, 0},
                                         {1, 0, 0, 0, 33, 0},
                                         {1, 0, 0, 0, 0, -33}};
    const auto refused = [](const auto& body)
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
        ConnectAs(rig, A, 4001);
        rig.Req(A, 0, body);
        CHECK_FALSE(rig.server.InjectionPending());
        ExpectDisconnected(rig, A, W::ErrorCode::BadMessage);
    };
    for (const W::InjectKey& key : keys)
    {
        refused(key);
    }
    for (const W::InjectPointer& pointer : pointers)
    {
        refused(pointer);
    }
}

TEST_CASE("server T18: the 65th injection and a second connection's are Busy",
          "[desktop][server][inject]")
{
    Rig rig;
    REQUIRE(rig.server.GrantRole(GrantFor(4001, S::RoleTester)));
    ConnectAs(rig, A, 4001);
    ConnectAs(rig, B, 4001);
    rig.New(A);
    rig.New(B);
    for (uint32_t serial = 1; serial <= W::MaxInjectQueue; ++serial)
    {
        rig.Req(A, 0, W::InjectKey{serial, 30, serial % 2});
    }
    CHECK(rig.New(A).empty());
    rig.Req(A, 0, W::InjectPointer{65, 0, 0, 0, 0, 0});
    rig.Req(B, 0, W::InjectKey{66, 30, 1});
    const auto busy = [&rig](ClientId client, uint32_t serial)
    {
        const auto answers = rig.New(client);
        REQUIRE(answers.size() == 1);
        REQUIRE(answers[0].opcode == W::Opcode::Injected);
        CHECK(answers[0].body.injected.serial == serial);
        CHECK(answers[0].body.injected.status == W::InjectBusy);
    };
    busy(A, 65);
    busy(B, 66);
    rig.server.RevokeRole(4001);
    CHECK_FALSE(rig.server.InjectionPending());
}

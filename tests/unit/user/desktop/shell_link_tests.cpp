#include <catch2/catch_test_macros.hpp>

#include "fake_transport.h"
#include "user/desktop/client/shell.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/shell_link.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/art.h"
#include "user/ui/render_support.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Testing;
namespace W = FeatherOS::Desktop::Wire;
namespace G = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace S = FeatherOS::Desktop::Session;

namespace
{

constexpr int32_t OutputWidth = 800;
constexpr int32_t OutputHeight = 600;
constexpr ClientId ShellId = 90;
// One message the link may put on top of the limit: the check is before each message.
constexpr size_t Overshoot = W::HeaderSize + sizeof(W::ShellWindow);

void Setup()
{
    static bool done = false;
    if (!done)
    {
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == G::OutlineStatus::Ok);
        UITest::UseSystemFonts();
        done = true;
    }
}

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

S::Grant GrantFor(uint64_t process, uint32_t roles, const char* app, uint32_t flags = 0)
{
    S::Grant grant = {};
    grant.process_low = static_cast<uint32_t>(process);
    grant.process_high = static_cast<uint32_t>(process >> 32);
    grant.roles = roles;
    grant.flags = flags;
    std::strncpy(grant.app_id, app, sizeof(grant.app_id) - 1);
    return grant;
}

// The server, the desk, the seat and the link over the fake transport, and a shell's copy of what
// the link sent, filled from the bytes the server wrote to the shell's connection.
struct Rig
{
    FakeTransport fake;
    Scene scene;
    Server server;
    Desk desk;
    Seat seat;
    ShellLink link;
    ShellMirror mirror;
    int64_t now = 0;
    size_t decoded = 0;
    // The shell's events in the order they came, as "opcode:object".
    std::vector<std::string> heard;
    W::Decoder decoder{W::Direction::Events};
    std::map<ClientId, uint32_t> numbers;

    Rig() : server(&fake, &scene), desk(&server, &scene), seat(&desk, false), link(&server, &desk)
    {
        Setup();
        desk.SetTheme(UI::ThemeId::Dusk, UI::AccentId::Default);
        scene.SetOutput(OutputWidth, OutputHeight);
        server.SetOutput(OutputWidth, OutputHeight);
        server.SetTheme(0, 0, 0);
        desk.SetOutput(OutputWidth, OutputHeight);
        seat.SetOutput(OutputWidth, OutputHeight);
        server.SetClientLimits(0, W::MaxClients);
        Settle();
    }

    void Settle()
    {
        desk.Tick(now);
        desk.Settle(&seat);
    }

    void Send(ClientId client, const Bytes& bytes, const std::vector<int>& descriptors = {})
    {
        server.Receive(client, bytes.data(), bytes.size(), descriptors.data(), descriptors.size(),
                       false, now);
        Settle();
    }

    template <typename Body> void Req(ClientId client, uint32_t object, const Body& body)
    {
        Send(client, Make(object, body));
    }

    void Connect(ClientId client, const char* app, int64_t process = 0, bool service = true)
    {
        REQUIRE(server.Accept(client, process != 0 ? process : 1000 + client, now, service, 1000,
                              1000));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, app);
        Req(client, 0, hello);
    }

    // The client's next window, numbered from 1.
    SurfaceId Window(ClientId client, uint32_t width = 120, uint32_t height = 80)
    {
        const uint32_t number = ++numbers[client];
        Req(client, number, W::CreateSurface{W::RoleWindow});
        const int descriptor = fake.Open(uint64_t{width} * height * 4);
        Send(client, Make(number, W::CreateBuffer{width, height, W::FormatXrgb}), {descriptor});
        Req(client, number, W::Attach{number});
        Req(client, number, W::Commit{1});
        return server.FindSurface(client, number);
    }

    void Title(ClientId client, uint32_t number, const std::string& text)
    {
        W::SetTitle title = {};
        W::CopyString(title.title, W::TitleLength, text.c_str());
        Req(client, number, title);
    }

    void MakeShell()
    {
        REQUIRE(server.GrantRole(GrantFor(1000 + ShellId, S::RoleShell, "shell")));
        Connect(ShellId, "shell");
        Req(ShellId, 0, W::ShellAttach{0});
    }

    void Pump()
    {
        Settle();
        link.Flush(now);
        server.Flush();
        Drain();
    }

    void Drain()
    {
        const Bytes& bytes = fake.sent[ShellId];
        while (decoded < bytes.size())
        {
            const size_t used = decoder.Feed(bytes.data() + decoded, bytes.size() - decoded);
            decoded += used;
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
                if (mirror.Apply(message))
                {
                    heard.push_back(Name(message.opcode, message.object));
                }
            }
            if (used == 0)
            {
                break;
            }
        }
    }

    static std::string Name(W::Opcode opcode, uint32_t object)
    {
        return std::to_string(static_cast<uint32_t>(opcode)) + ":" + std::to_string(object);
    }

    size_t Heard(W::Opcode opcode, uint32_t object) const
    {
        return static_cast<size_t>(std::count(heard.begin(), heard.end(), Name(opcode, object)));
    }

    // Until the link has nothing left to send, with the shell reading everything.
    void PumpAll()
    {
        fake.capacity.erase(ShellId);
        for (int round = 0; round < 400; ++round)
        {
            Pump();
            if (link.DirtyCount() == 0 && !link.Waiting())
            {
                return;
            }
        }
        FAIL("the link never finished");
    }

    // What the shell holds is what the server and the desk say.
    void CheckMirror()
    {
        std::vector<Wm::WindowInfo> infos;
        desk.GetManager().Infos(&infos);
        size_t listed = 0;
        uint32_t order = 0;
        for (const Wm::WindowInfo& info : infos)
        {
            const ClientId app = server.ClientOf(info.id);
            if (app == 0)
            {
                continue;
            }
            ++listed;
            const auto found = mirror.windows.find(info.id);
            REQUIRE(found != mirror.windows.end());
            const W::ShellWindow& body = found->second;
            CHECK(body.app == app);
            CHECK(((body.flags & W::ShellWindowFocused) != 0) == info.focused);
            CHECK(((body.flags & W::ShellWindowMinimized) != 0) == info.minimized);
            CHECK(((body.flags & W::ShellWindowVisible) != 0) == info.visible);
            CHECK(body.workspace == info.workspace);
            CHECK(body.x == info.frame.x);
            CHECK(body.y == info.frame.y);
            CHECK(body.width == info.frame.width);
            CHECK(body.height == info.frame.height);
            CHECK(body.order == order++);
            CHECK(std::strcmp(body.title, server.TitleOf(info.id)) == 0);
        }
        CHECK(mirror.windows.size() == listed);
        std::vector<Server::AppInfo> apps;
        server.AppsOf(&apps);
        REQUIRE(mirror.apps.size() >= apps.size());
        for (const Server::AppInfo& info : apps)
        {
            const auto found = mirror.apps.find(info.client);
            REQUIRE(found != mirror.apps.end());
            CHECK(found->second.flags == info.flags);
            CHECK(found->second.windows == info.windows);
            CHECK(std::strcmp(found->second.app_id, info.app_id) == 0);
        }
        REQUIRE(mirror.has_state);
        const Wm::Manager& manager = desk.GetManager();
        CHECK(mirror.state.workspace == manager.Workspace());
        CHECK(mirror.state.workspace_count == manager.WorkspaceCount());
        CHECK(mirror.state.focused_window == manager.Focused());
        CHECK(mirror.state.focused_app == server.ClientOf(manager.Focused()));
        CHECK(mirror.state.area_width == manager.GetArea().width);
    }

    size_t Queued() const
    {
        return server.QueuedBytes(ShellId);
    }

    // Output the shell has not read, up to `room` bytes below the link's limit: 96 windows do not
    // fill the queue by themselves, so the queue of a slow shell is made by hand.
    void FillQueue(size_t room = 0)
    {
        fake.capacity[ShellId] = 0;
        uint8_t message[W::MaxMessageSize];
        W::ShellHint filler = {};
        filler.kind = 99;
        const size_t size = W::Encode(0, filler, message, sizeof(message));
        REQUIRE(size != 0);
        while (Queued() + room < ShellLink::QueueLimit)
        {
            REQUIRE(server.SendEvent(ShellId, W::Opcode::ShellHint, 0, message, size));
        }
    }
};

} // namespace

TEST_CASE("shell link T8: a shell that attaches is sent the state, then the changes",
          "[shell-link][desktop]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Connect(2, "notes");
    const SurfaceId first = rig.Window(1);
    const SurfaceId second = rig.Window(2);
    rig.MakeShell();
    rig.Pump();
    REQUIRE(rig.mirror.has_state);
    CHECK(rig.mirror.windows.size() == 2);
    CHECK(rig.mirror.apps.size() == 2);
    rig.CheckMirror();
    CHECK(rig.mirror.state.output_width == OutputWidth);
    CHECK(rig.mirror.windows.at(second).order == 0);
    CHECK(rig.mirror.windows.at(first).order == 1);
    CHECK((rig.mirror.windows.at(second).flags & W::ShellWindowFocused) != 0);
    CHECK(std::strcmp(rig.mirror.apps.at(1).app_id, "calc") == 0);
    CHECK(rig.mirror.apps.at(1).windows == 1);

    SECTION("nothing changed, nothing sent; a title is one update")
    {
        const uint64_t before = rig.mirror.messages;
        rig.Pump();
        CHECK(rig.mirror.messages == before);
        rig.Title(1, 1, "Calculator");
        rig.Pump();
        CHECK(rig.mirror.messages == before + 1);
        CHECK(std::string(rig.mirror.windows.at(first).title) == "Calculator");
        rig.CheckMirror();
    }
    SECTION("a window that goes is told once")
    {
        rig.Send(1, MakeBare(W::Opcode::DestroySurface, 1));
        rig.Pump();
        CHECK(rig.mirror.windows.count(first) == 0);
        CHECK(rig.Heard(W::Opcode::ShellWindowGone, first) == 1);
        rig.Pump();
        CHECK(rig.Heard(W::Opcode::ShellWindowGone, first) == 1);
        rig.CheckMirror();
    }
    SECTION("the focus and the workspace are the newest state")
    {
        rig.Req(ShellId, 0, W::ShellAction{W::ActionActivate, first, 0, 0});
        rig.Pump();
        CHECK(rig.mirror.state.focused_window == first);
        CHECK(rig.mirror.state.focused_app == 1);
        rig.CheckMirror();
        rig.Req(ShellId, 0, W::ShellAction{W::ActionSetWorkspace, 0, 0, 2});
        rig.Pump();
        CHECK(rig.mirror.state.workspace == 2);
        rig.CheckMirror();
    }
    SECTION("a closed screen is ShellLocked in the state, an open one is not")
    {
        CHECK((rig.mirror.state.flags & W::ShellLocked) == 0);
        FeatherOS::Desktop::Session::SetSession closing = {};
        closing.phase = static_cast<uint32_t>(FeatherOS::Desktop::Session::SessionPhase::Locked);
        closing.look = static_cast<uint32_t>(FeatherOS::Desktop::Session::SessionLook::Wallpaper);
        REQUIRE(rig.server.SetSession(closing));
        rig.Pump();
        CHECK((rig.mirror.state.flags & W::ShellLocked) != 0);
        closing.phase = static_cast<uint32_t>(FeatherOS::Desktop::Session::SessionPhase::Active);
        REQUIRE(rig.server.SetSession(closing));
        rig.Pump();
        CHECK((rig.mirror.state.flags & W::ShellLocked) == 0);
        rig.CheckMirror();
    }
    SECTION("a reader attached is ShellReaderAttached in the state, and the windows tell their buttons")
    {
        CHECK((rig.mirror.state.flags & W::ShellReaderAttached) == 0);
        REQUIRE(rig.server.GrantRole(GrantFor(1000 + 91, S::RoleAssistive, "uitest")));
        rig.Connect(91, "uitest");
        rig.Req(91, 0, W::AccessAttach{W::AccessAttachTree});
        rig.Pump();
        CHECK((rig.mirror.state.flags & W::ShellReaderAttached) != 0);
        std::vector<FeatherOS::Desktop::AccessWindow> windows;
        REQUIRE(rig.desk.AccessWindows(&windows));
        REQUIRE_FALSE(windows.empty());
        for (const FeatherOS::Desktop::AccessWindow& window : windows)
        {
            CHECK(window.surface != 0);
            CHECK(window.close.width > 0);
            CHECK(window.minimize.width > 0);
            CHECK(window.maximize.width > 0);
            CHECK(window.close.x >= window.frame.x);
            CHECK(window.close.y >= window.frame.y);
        }
        rig.server.ClientGone(91);
        rig.Pump();
        CHECK((rig.mirror.state.flags & W::ShellReaderAttached) == 0);
    }
    SECTION("a client's end takes its windows and its app")
    {
        rig.server.ClientGone(2);
        rig.Pump();
        CHECK(rig.mirror.windows.size() == 1);
        CHECK(rig.mirror.apps.size() == 1);
        rig.CheckMirror();
    }
}

TEST_CASE("shell link T8: nothing is sent before a shell attaches; a new shell is told it all",
          "[shell-link][desktop]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.Pump();
    CHECK(rig.link.DirtyCount() == 0);
    CHECK(rig.fake.sent[ShellId].empty());
    rig.MakeShell();
    rig.Pump();
    rig.CheckMirror();
    CHECK(rig.link.KnownWindows() == 1);
    CHECK(rig.link.KnownApps() == 1);

    rig.server.ClientGone(ShellId);
    rig.link.Flush(rig.now);
    CHECK(rig.link.DirtyCount() == 0);
    constexpr ClientId Second = ShellId + 1;
    rig.Connect(Second, "shell", 1000 + ShellId);
    rig.Req(Second, 0, W::ShellAttach{0});
    REQUIRE(rig.server.ShellClient() == Second);
    rig.link.Flush(rig.now);
    rig.server.Flush();
    const Bytes& bytes = rig.fake.sent[Second];
    W::Decoder events(W::Direction::Events);
    ShellMirror again;
    size_t at = 0;
    while (at < bytes.size())
    {
        const size_t used = events.Feed(bytes.data() + at, bytes.size() - at);
        at += used;
        W::Message message;
        while (events.Next(&message) == W::DecodeStatus::Ready)
        {
            again.Apply(message);
        }
        REQUIRE(used != 0);
    }
    CHECK(again.has_state);
    CHECK(again.windows.size() == 1);
    CHECK(again.apps.size() == 1);
}

TEST_CASE("shell link T8: which connections are apps", "[shell-link][desktop]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.Connect(2, "idle");
    rig.Connect(3, "daemon");
    rig.Req(3, 0, W::SetAppFlags{W::AppOpensWindows | W::AppQuitsWithLastWindow});
    REQUIRE(rig.server.GrantRole(GrantFor(1004, 0, "terminal", S::GrantByUser)));
    rig.Connect(4, "something else");
    rig.MakeShell();
    rig.Pump();
    CHECK(rig.mirror.apps.count(2) == 0);
    REQUIRE(rig.mirror.apps.count(3) == 1);
    CHECK((rig.mirror.apps.at(3).flags & W::ShellAppOpensWindows) != 0);
    CHECK((rig.mirror.apps.at(3).flags & W::ShellAppQuitsWithLastWindow) != 0);
    CHECK((rig.mirror.apps.at(3).flags & W::ShellAppLaunched) == 0);
    REQUIRE(rig.mirror.apps.count(4) == 1);
    CHECK(std::string(rig.mirror.apps.at(4).app_id) == "terminal");
    CHECK((rig.mirror.apps.at(4).flags & W::ShellAppLaunched) != 0);
    CHECK(std::string(rig.mirror.apps.at(1).app_id) == "calc");
    CHECK((rig.mirror.apps.at(1).flags & W::ShellAppLaunched) == 0);
    CHECK(rig.mirror.apps.count(ShellId) == 0);
    rig.CheckMirror();
}

TEST_CASE("shell link T8: an unresponsive app is flagged and answering clears it",
          "[shell-link][desktop]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.Connect(3, "daemon");
    rig.Req(3, 0, W::SetAppFlags{W::AppOpensWindows});
    rig.MakeShell();
    rig.Pump();
    rig.now = 2000;
    rig.server.Tick(rig.now);
    rig.now = 7500;
    rig.server.Tick(rig.now);
    rig.Pump();
    REQUIRE(rig.server.Unresponsive(1));
    CHECK((rig.mirror.apps.at(1).flags & W::ShellAppUnresponsive) != 0);
    rig.Req(1, 0, W::Pong{1});
    rig.Pump();
    CHECK((rig.mirror.apps.at(1).flags & W::ShellAppUnresponsive) == 0);
    rig.CheckMirror();
}

TEST_CASE("shell link T8: a slow shell is sent the newest state, never more than the limit queued",
          "[shell-link][desktop]")
{
    Rig rig;
    rig.MakeShell();
    for (ClientId client = 1; client <= 8; ++client)
    {
        rig.Connect(client, "app");
        for (int index = 0; index < 8; ++index)
        {
            rig.Window(client, 100, 60);
        }
    }
    rig.Pump();
    rig.FillQueue();
    for (int round = 0; round < 3; ++round)
    {
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + Overshoot);
    }

    for (int step = 0; step < 50; ++step)
    {
        for (ClientId client = 1; client <= 8; ++client)
        {
            rig.Title(client, 1, "title " + std::to_string(step));
        }
    }
    rig.Pump();
    CHECK(rig.Queued() <= ShellLink::QueueLimit + Overshoot);
    const uint64_t before = rig.mirror.messages - rig.mirror.hints.size();
    rig.PumpAll();
    rig.CheckMirror();
    CHECK(std::string(rig.mirror.windows.at(rig.server.FindSurface(1, 1)).title) == "title 49");
    // 400 changes while the queue was full, 8 windows changed: one message each.
    CHECK(rig.mirror.messages - rig.mirror.hints.size() - before <= 8 + 1 + 8 + 1);
}

TEST_CASE("shell link T8: a full queue does not lose a dirty object", "[shell-link][desktop]")
{
    Rig rig;
    rig.MakeShell();
    for (ClientId client = 1; client <= 12; ++client)
    {
        rig.Connect(client, "app");
        for (int index = 0; index < 8; ++index)
        {
            rig.Window(client, 100, 60);
        }
    }
    rig.Pump();
    rig.FillQueue();
    for (int round = 0; round < 6; ++round)
    {
        for (ClientId client = 1; client <= 12; ++client)
        {
            rig.Title(client, 1, "round " + std::to_string(round));
        }
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + Overshoot);
    }
    REQUIRE(rig.link.DirtyCount() > 0);
    // The shell reads a little at a time, and things go on changing.
    for (int round = 0; round < 400 && (rig.link.DirtyCount() > 0 || rig.link.Waiting()); ++round)
    {
        rig.fake.capacity[ShellId] = 4096;
        rig.Pump();
        if (round % 40 == 0)
        {
            rig.Title(1 + static_cast<ClientId>(round / 40 % 12), 1, "late " + std::to_string(round));
        }
    }
    rig.PumpAll();
    rig.CheckMirror();
}

TEST_CASE("shell link T8: the later objects are reached when the queue is full again and again",
          "[shell-link][desktop]")
{
    Rig rig;
    rig.MakeShell();
    std::vector<SurfaceId> windows;
    for (ClientId client = 1; client <= 12; ++client)
    {
        rig.Connect(client, "app");
        for (int index = 0; index < 8; ++index)
        {
            windows.push_back(rig.Window(client, 100, 60));
        }
    }
    rig.PumpAll();
    rig.CheckMirror();
    // Every window changes every round, and the shell takes about a third of what that costs.
    std::string last;
    int updates = 0;
    for (int round = 0; round < 60; ++round)
    {
        for (ClientId client = 1; client <= 12; ++client)
        {
            for (uint32_t number = 1; number <= 8; ++number)
            {
                rig.Title(client, number, "r" + std::to_string(round));
            }
        }
        // Room for about five messages: the link sends that many, then the shell reads it all.
        rig.FillQueue(5 * (W::HeaderSize + sizeof(W::ShellWindow)));
        rig.Pump();
        rig.fake.capacity.erase(ShellId);
        rig.server.Flush();
        rig.Drain();
        const std::string title = rig.mirror.windows.at(windows.back()).title;
        if (title != last)
        {
            ++updates;
            last = title;
        }
    }
    CHECK(updates >= 3);
    rig.PumpAll();
    rig.CheckMirror();
}

TEST_CASE("shell link T8: AppEnded gives hint 3 before the app is gone", "[shell-link][desktop]")
{
    SECTION("the socket ends first, as it does: the app is held until `desktop` revokes")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc", S::GrantByUser)));
        rig.Connect(1, "calc");
        rig.Window(1);
        rig.MakeShell();
        rig.Pump();
        REQUIRE(rig.mirror.apps.count(1) == 1);
        rig.server.ClientGone(1);
        rig.Pump();
        CHECK(rig.mirror.windows.empty());
        REQUIRE(rig.mirror.apps.count(1) == 1);
        CHECK(rig.mirror.apps.at(1).windows == 0);
        CHECK(rig.link.NextDeadline() == rig.now + ShellLink::DepartedHoldMs);
        rig.link.AppEnded(1001);
        rig.server.RevokeRole(1001);
        rig.Pump();
        REQUIRE(rig.mirror.hints.size() == 1);
        CHECK(rig.mirror.hints[0].hint.kind == W::HintAppEndedBadly);
        CHECK(rig.mirror.hints[0].hint.value == 1);
        REQUIRE(rig.mirror.hints[0].app_known);
        CHECK(std::string(rig.mirror.hints[0].app.app_id) == "calc");
        CHECK(rig.mirror.apps.count(1) == 0);
        const auto hint_at = std::find(rig.heard.begin(), rig.heard.end(),
                                       Rig::Name(W::Opcode::ShellHint, 0));
        const auto gone_at = std::find(rig.heard.begin(), rig.heard.end(),
                                       Rig::Name(W::Opcode::ShellAppGone, 1));
        REQUIRE(hint_at != rig.heard.end());
        REQUIRE(gone_at != rig.heard.end());
        CHECK(hint_at < gone_at);
    }
    SECTION("a clean end: the revoke alone releases the app, no hint")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc", S::GrantByUser)));
        rig.Connect(1, "calc");
        rig.Window(1);
        rig.MakeShell();
        rig.Pump();
        rig.server.ClientGone(1);
        rig.Pump();
        CHECK(rig.mirror.apps.count(1) == 1);
        rig.server.RevokeRole(1001);
        rig.Pump();
        CHECK(rig.mirror.apps.count(1) == 0);
        CHECK(rig.mirror.hints.empty());
    }
    SECTION("a grant that is never revoked holds the app for DepartedHoldMs only")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc")));
        rig.Connect(1, "calc");
        rig.Window(1);
        rig.MakeShell();
        rig.Pump();
        rig.server.ClientGone(1);
        rig.Pump();
        CHECK(rig.mirror.apps.count(1) == 1);
        rig.now += ShellLink::DepartedHoldMs - 1;
        rig.Pump();
        CHECK(rig.mirror.apps.count(1) == 1);
        rig.now += 1;
        rig.Pump();
        CHECK(rig.mirror.apps.count(1) == 0);
        CHECK(rig.link.NextDeadline() == -1);
    }
    SECTION("a program `desktop` did not start is gone at once, and an AppEnded names nothing")
    {
        Rig rig;
        rig.Connect(1, "calc");
        rig.Window(1);
        rig.MakeShell();
        rig.Pump();
        rig.server.ClientGone(1);
        rig.Pump();
        CHECK(rig.mirror.apps.count(1) == 0);
        rig.link.AppEnded(1001);
        rig.Pump();
        CHECK(rig.mirror.hints.empty());
    }
    SECTION("an app the shell never heard of has no hint")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc")));
        rig.MakeShell();
        rig.Pump();
        rig.link.AppEnded(1001);
        rig.Pump();
        CHECK(rig.mirror.hints.empty());
    }
    SECTION("no shell attached: nothing is kept")
    {
        Rig rig;
        REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc")));
        rig.Connect(1, "calc");
        rig.Window(1);
        rig.link.AppEnded(1001);
        rig.MakeShell();
        rig.Pump();
        CHECK(rig.mirror.hints.empty());
    }
}

TEST_CASE("shell link T8: a departed app leaves no deadline behind while no shell is attached",
          "[shell-link][desktop]")
{
    Rig rig;
    REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc", S::GrantByUser)));
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.MakeShell();
    rig.Pump();
    rig.server.ClientGone(1);
    rig.Pump();
    REQUIRE(rig.link.NextDeadline() == rig.now + ShellLink::DepartedHoldMs);
    // The shell ends inside the hold.
    rig.server.ClientGone(ShellId);
    rig.link.Flush(rig.now);
    CHECK(rig.link.NextDeadline() == -1);
    rig.now += ShellLink::DepartedHoldMs + 5000;
    rig.link.Flush(rig.now);
    CHECK(rig.link.NextDeadline() == -1);
    CHECK_FALSE(rig.link.Waiting());

    SECTION("the next shell is not told of an app that left")
    {
        rig.fake.sent.erase(ShellId + 1);
        rig.Connect(ShellId + 1, "shell", 1000 + ShellId);
        rig.Req(ShellId + 1, 0, W::ShellAttach{0});
        rig.link.Flush(rig.now);
        rig.server.Flush();
        const Bytes& bytes = rig.fake.sent[ShellId + 1];
        W::Decoder events(W::Direction::Events);
        ShellMirror second;
        size_t at = 0;
        while (at < bytes.size())
        {
            const size_t used = events.Feed(bytes.data() + at, bytes.size() - at);
            at += used;
            W::Message message;
            while (events.Next(&message) == W::DecodeStatus::Ready)
            {
                second.Apply(message);
            }
            REQUIRE(used != 0);
        }
        CHECK(second.apps.empty());
        CHECK(second.windows.empty());
        CHECK(second.hints.empty());
        CHECK(rig.link.Records() == 0);
    }
}

TEST_CASE("shell link T8: the records stay bounded while the shell's queue is full (I10)",
          "[shell-link][desktop]")
{
    Rig rig;
    rig.MakeShell();
    rig.Connect(1, "steady");
    rig.Window(1);
    rig.Pump();
    rig.FillQueue();
    const size_t base = rig.link.Records();
    size_t most = base;
    for (int round = 0; round < 200; ++round)
    {
        const ClientId client = 2 + static_cast<ClientId>(round % 20);
        rig.numbers.erase(client);
        rig.Connect(client, "churn");
        rig.Req(client, 0, W::SetAppFlags{W::AppOpensWindows});
        rig.Window(client, 60, 40);
        rig.Window(client, 60, 40);
        rig.Pump();
        rig.server.ClientGone(client);
        rig.Pump();
        most = std::max(most, rig.link.Records());
    }
    // Nothing the shell was never told about is kept after it left.
    CHECK(most <= base + 3 * 2);
    CHECK(rig.link.Records() <= base);
    rig.PumpAll();
    rig.CheckMirror();
    CHECK(rig.mirror.windows.size() == 1);
}

TEST_CASE("shell link T8: the hints are bounded while the shell reads nothing",
          "[shell-link][desktop]")
{
    Rig rig;
    rig.MakeShell();
    for (ClientId client = 1; client <= 20; ++client)
    {
        REQUIRE(rig.server.GrantRole(GrantFor(1000 + client, 0, "app")));
        rig.Connect(client, "app");
        rig.Window(client);
    }
    rig.Pump();
    rig.FillQueue();
    for (int round = 0; round < 3; ++round)
    {
        for (ClientId client = 1; client <= 20; ++client)
        {
            rig.link.AppEnded(1000 + client);
        }
        rig.Pump();
    }
    rig.PumpAll();
    // Not the filler hints of kind 99: those are the test's.
    size_t real = 0;
    for (const auto& heard : rig.mirror.hints)
    {
        real += heard.hint.kind == W::HintAppEndedBadly ? 1 : 0;
    }
    CHECK(real == ShellLink::MaxHints);
}

TEST_CASE("shell link T8: random windows, apps, actions and a shell that reads when it likes",
          "[shell-link][desktop][random]")
{
    Rig rig;
    rig.MakeShell();
    std::mt19937 random(20261203);
    std::vector<ClientId> live;
    const auto pick = [&random](size_t bound) { return static_cast<size_t>(random() % bound); };
    for (int step = 0; step < 3000; ++step)
    {
        rig.now += 1 + static_cast<int64_t>(pick(40));
        switch (pick(10))
        {
        case 0:
        case 1:
            if (live.size() < 10)
            {
                ClientId client = 1;
                while (std::find(live.begin(), live.end(), client) != live.end())
                {
                    ++client;
                }
                rig.numbers.erase(client);
                if (pick(2) == 0)
                {
                    REQUIRE(rig.server.GrantRole(GrantFor(
                        1000 + client, 0, "granted", pick(2) == 0 ? S::GrantByUser : 0)));
                }
                rig.Connect(client, pick(2) == 0 ? "calc" : "notes");
                if (pick(3) == 0)
                {
                    rig.Req(client, 0, W::SetAppFlags{static_cast<uint32_t>(pick(4))});
                }
                live.push_back(client);
            }
            break;
        case 2:
        case 3:
            if (!live.empty())
            {
                const ClientId client = live[pick(live.size())];
                if (rig.numbers[client] < 4)
                {
                    rig.Window(client, 60 + static_cast<uint32_t>(pick(100)), 50);
                }
            }
            break;
        case 4:
            if (!live.empty())
            {
                const ClientId client = live[pick(live.size())];
                if (rig.numbers[client] != 0)
                {
                    rig.Title(client, 1, "t" + std::to_string(step));
                }
            }
            break;
        case 5:
            if (!live.empty())
            {
                const size_t at = pick(live.size());
                const ClientId client = live[at];
                if (pick(2) == 0)
                {
                    rig.link.AppEnded(1000 + client);
                }
                rig.server.ClientGone(client);
                rig.server.RevokeRole(1000 + client);
                live.erase(live.begin() + static_cast<std::ptrdiff_t>(at));
            }
            break;
        case 6:
        {
            std::vector<Wm::WindowInfo> infos;
            rig.desk.GetManager().Infos(&infos);
            const uint32_t window = infos.empty() || pick(4) == 0
                                        ? static_cast<uint32_t>(pick(60))
                                        : infos[pick(infos.size())].id;
            const uint32_t actions[] = {W::ActionActivate, W::ActionMinimize, W::ActionRestore,
                                        W::ActionClose, W::ActionShowDesktop};
            rig.Req(ShellId, 0, W::ShellAction{actions[pick(5)], window, 0, 0});
            break;
        }
        case 7:
            rig.Req(ShellId, 0,
                    W::ShellAction{W::ActionSetWorkspace, 0, 0, 1 + static_cast<uint32_t>(pick(4))});
            break;
        case 8:
            rig.fake.capacity[ShellId] = pick(3) == 0 ? 0 : 200 + pick(5000);
            break;
        default:
            rig.server.Tick(rig.now);
            break;
        }
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + 2 * Overshoot);
        if (step % 150 == 149)
        {
            rig.PumpAll();
            rig.CheckMirror();
        }
    }
}

// ----------------------------------------------------------------------------------------------
// M42 A1e2: the focused app's menus (design 1.6, D8, I10, I12, T8)

namespace
{

W::MenuItem Entry(uint32_t serial, uint32_t index, uint32_t menu, uint32_t id, const char* text,
                  uint32_t flags = W::MenuEnabled)
{
    W::MenuItem item = {};
    item.serial = serial;
    item.index = index;
    item.menu = menu;
    item.flags = flags;
    item.id = id;
    W::CopyString(item.text, W::MenuTextLength, text);
    return item;
}

// One title, then `count - 1` items of it with ids 1 and up.
Bytes ListBytes(uint32_t serial, uint32_t count)
{
    Bytes all = Make(0, W::MenuBegin{serial, count});
    for (uint32_t index = 0; index < count; ++index)
    {
        const Bytes one = Make(0, index == 0 ? Entry(serial, 0, 0, 0, "File")
                                             : Entry(serial, index, 1, index, "Open"));
        all.insert(all.end(), one.begin(), one.end());
    }
    const Bytes end = Make(0, W::MenuEnd{serial});
    all.insert(all.end(), end.begin(), end.end());
    return all;
}

// What the shell holds for the focused app is what the server holds.
void CheckMenuMirror(Rig& rig, ClientId app)
{
    Server::MenuInfo info = {};
    REQUIRE(rig.server.MenuOf(app, &info));
    REQUIRE(rig.mirror.state.focused_app == app);
    const auto found = rig.mirror.menus.find(app);
    REQUIRE(found != rig.mirror.menus.end());
    CHECK(found->second.serial == info.serial);
    REQUIRE(found->second.items.size() == info.count);
    for (uint32_t index = 0; index < info.count; ++index)
    {
        const W::MenuItem* item = rig.server.MenuItemOf(app, index);
        REQUIRE(item != nullptr);
        CHECK(std::memcmp(&found->second.items[index], item, sizeof(W::MenuItem)) == 0);
    }
}

// Time for the rate to allow a begin, and the shell reads all.
void SettleMenus(Rig& rig)
{
    rig.now += ShellLink::MenuIntervalMs;
    rig.PumpAll();
}

W::ShellApp AppOf(Rig& rig, ClientId app)
{
    return rig.mirror.apps.at(app);
}

constexpr size_t MenuMessage = W::HeaderSize + sizeof(W::MenuItem);

} // namespace

TEST_CASE("shell link T8: the focused app's list goes out item by item, and nobody else's",
          "[shell-link][desktop][menus]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Connect(2, "notes");
    rig.Window(1);
    rig.Window(2);
    rig.Send(1, ListBytes(4, 6));
    rig.Send(2, ListBytes(9, 3));
    rig.MakeShell();
    SettleMenus(rig);
    rig.CheckMirror();
    // Window 2 has the focus.
    REQUIRE(rig.mirror.state.focused_app == 2);
    CheckMenuMirror(rig, 2);
    CHECK(rig.mirror.menus.count(1) == 0);
    CHECK((AppOf(rig, 2).flags & W::ShellAppHasMenus) != 0);
    CHECK((AppOf(rig, 1).flags & W::ShellAppHasMenus) != 0);
    CHECK(rig.mirror.menu_errors == 0);
    CHECK(rig.link.MenuBegins() == 1);
    // Begin, three items and End, in that order, under the app's number.
    const std::vector<std::string> expected = {
        Rig::Name(W::Opcode::AppMenuBegin, 2), Rig::Name(W::Opcode::AppMenuItem, 2),
        Rig::Name(W::Opcode::AppMenuItem, 2),  Rig::Name(W::Opcode::AppMenuItem, 2),
        Rig::Name(W::Opcode::AppMenuEnd, 2)};
    std::vector<std::string> menu;
    for (const std::string& name : rig.heard)
    {
        if (name.rfind("129:", 0) == 0 || name.rfind("130:", 0) == 0 ||
            name.rfind("131:", 0) == 0 || name.rfind("132:", 0) == 0)
        {
            menu.push_back(name);
        }
    }
    CHECK(menu == expected);

    SECTION("nothing more is sent while nothing changes")
    {
        const uint64_t before = rig.mirror.messages;
        SettleMenus(rig);
        SettleMenus(rig);
        CHECK(rig.mirror.messages == before);
    }
    SECTION("an app without a list sends the shell nothing")
    {
        rig.Connect(3, "mail");
        rig.Req(ShellId, 0, W::ShellAction{W::ActionActivate, rig.Window(3), 0, 0});
        SettleMenus(rig);
        REQUIRE(rig.mirror.state.focused_app == 3);
        CHECK(rig.mirror.menus.count(3) == 0);
        CHECK((AppOf(rig, 3).flags & W::ShellAppHasMenus) == 0);
        CHECK(rig.link.MenuBegins() == 1);
    }
    SECTION("a replaced list is sent whole again, and the old one stays until its end")
    {
        rig.Send(2, ListBytes(10, 8));
        rig.Pump();
        // Within the interval: nothing begins, and the loop is told when to wake.
        CHECK(rig.link.MenuBegins() == 1);
        CHECK(rig.mirror.menus.at(2).serial == 9);
        CHECK_FALSE(rig.link.Waiting());
        CHECK(rig.link.NextDeadline() >= 0);
        CHECK(rig.link.NextDeadline() <= rig.now + ShellLink::MenuIntervalMs);
        SettleMenus(rig);
        CheckMenuMirror(rig, 2);
        CHECK(rig.link.MenuBegins() == 2);
        CHECK(rig.mirror.menu_errors == 0);
    }
    SECTION("the same serial again is another list")
    {
        rig.Send(2, ListBytes(9, 4));
        SettleMenus(rig);
        CheckMenuMirror(rig, 2);
        CHECK(rig.mirror.menus.at(2).items.size() == 4);
    }
    SECTION("a new shell is told the list again")
    {
        rig.server.ClientGone(ShellId);
        rig.link.Flush(rig.now);
        constexpr ClientId Second = ShellId + 1;
        rig.Connect(Second, "shell", 1000 + ShellId);
        rig.Req(Second, 0, W::ShellAttach{0});
        REQUIRE(rig.server.ShellClient() == Second);
        for (int round = 0; round < 20; ++round)
        {
            rig.now += ShellLink::MenuIntervalMs;
            rig.link.Flush(rig.now);
            rig.server.Flush();
        }
        const Bytes& bytes = rig.fake.sent[Second];
        W::Decoder events(W::Direction::Events);
        ShellMirror again;
        size_t at = 0;
        while (at < bytes.size())
        {
            const size_t used = events.Feed(bytes.data() + at, bytes.size() - at);
            at += used;
            W::Message message;
            while (events.Next(&message) == W::DecodeStatus::Ready)
            {
                again.Apply(message);
            }
            REQUIRE(used != 0);
        }
        REQUIRE(again.menus.count(2) == 1);
        CHECK(again.menus.at(2).serial == 9);
        CHECK(again.menus.at(2).items.size() == 3);
        CHECK(rig.link.MenuBegins() == 1);
    }
    SECTION("an app that goes takes its list from the shell")
    {
        rig.server.ClientGone(2);
        rig.Pump();
        CHECK(rig.mirror.menus.count(2) == 0);
        SettleMenus(rig);
        // The focus moved to the app that is left, which has a list.
        REQUIRE(rig.mirror.state.focused_app == 1);
        CheckMenuMirror(rig, 1);
    }
}

TEST_CASE("shell link T8: the list follows the focus, at the interval", "[shell-link][desktop][menus]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Connect(2, "notes");
    rig.Connect(3, "mail");
    const SurfaceId first = rig.Window(1);
    const SurfaceId second = rig.Window(2);
    rig.Window(3);
    rig.Send(1, ListBytes(4, 6));
    rig.Send(2, ListBytes(9, 3));
    rig.MakeShell();
    SettleMenus(rig);
    REQUIRE(rig.mirror.state.focused_app == 3);
    CHECK(rig.mirror.menus.empty());

    rig.Req(ShellId, 0, W::ShellAction{W::ActionActivate, first, 0, 0});
    rig.Pump();
    REQUIRE(rig.mirror.state.focused_app == 1);
    // The interval is counted from the last begin, and there was none yet.
    CheckMenuMirror(rig, 1);
    CHECK(rig.link.MenuBegins() == 1);

    // Two changes of focus in 100 ms: the second waits, then the newest is sent.
    rig.now += 10;
    rig.Req(ShellId, 0, W::ShellAction{W::ActionActivate, second, 0, 0});
    rig.Pump();
    CHECK(rig.mirror.menus.count(2) == 0);
    CHECK(rig.link.MenuBegins() == 1);
    CHECK_FALSE(rig.link.Waiting());
    CHECK(rig.link.NextDeadline() == rig.now + ShellLink::MenuIntervalMs - 10);
    rig.now += ShellLink::MenuIntervalMs - 10;
    rig.PumpAll();
    CheckMenuMirror(rig, 2);
    CHECK(rig.link.MenuBegins() == 2);
    CHECK(rig.link.NextDeadline() == -1);

    // Back to the first: sent again, as the shell only keeps the focused one's up to date.
    SettleMenus(rig);
    rig.Req(ShellId, 0, W::ShellAction{W::ActionActivate, first, 0, 0});
    rig.PumpAll();
    CHECK(rig.link.MenuBegins() == 3);
    CheckMenuMirror(rig, 1);
    // The list of the app that has the focus again was replaced meanwhile? Not sent while it
    // had none: the shell's copy of app 2 is not looked at.
    rig.Send(2, ListBytes(11, 5));
    SettleMenus(rig);
    CHECK(rig.link.MenuBegins() == 3);
    CHECK(rig.mirror.menus.at(2).serial == 9);
    CHECK(rig.mirror.menu_errors == 0);
}

TEST_CASE("shell link T8: a state of an item that went out is sent, one that did not goes with it",
          "[shell-link][desktop][menus]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.Send(1, ListBytes(4, 10));
    rig.MakeShell();
    SettleMenus(rig);
    CheckMenuMirror(rig, 1);
    const size_t states_before = rig.Heard(W::Opcode::AppMenuState, 1);

    rig.Req(1, 0, W::MenuState{4, 3, 0});
    rig.Req(1, 0, W::MenuState{4, 5, W::MenuEnabled | W::MenuCheck | W::MenuChecked});
    rig.Pump();
    CHECK(rig.Heard(W::Opcode::AppMenuState, 1) == states_before + 2);
    CheckMenuMirror(rig, 1);
    // A change and its undoing between two rounds is nothing to send.
    rig.Req(1, 0, W::MenuState{4, 3, W::MenuEnabled});
    rig.Req(1, 0, W::MenuState{4, 3, 0});
    rig.Pump();
    CHECK(rig.Heard(W::Opcode::AppMenuState, 1) == states_before + 2);
    CheckMenuMirror(rig, 1);

    SECTION("with the queue full the states wait")
    {
        rig.FillQueue();
        rig.Req(1, 0, W::MenuState{4, 7, 0});
        rig.Pump();
        CHECK(rig.Heard(W::Opcode::AppMenuState, 1) == states_before + 2);
        CHECK(rig.Queued() <= ShellLink::QueueLimit + Overshoot);
        rig.PumpAll();
        CheckMenuMirror(rig, 1);
    }
    SECTION("a state between the begin and the end of the list on its way")
    {
        rig.Send(1, ListBytes(5, 200));
        rig.now += ShellLink::MenuIntervalMs;
        rig.FillQueue(40 * MenuMessage);
        rig.Pump();
        REQUIRE(rig.link.Waiting() == false);
        // Items 1 to 30 or so are out, the rest is not.
        rig.Req(1, 0, W::MenuState{5, 2, 0});
        rig.Req(1, 0, W::MenuState{5, 190, 0});
        rig.PumpAll();
        CheckMenuMirror(rig, 1);
        CHECK(rig.mirror.menu_errors == 0);
    }
}

TEST_CASE("shell link T8: a 256-item list at each queue length around the limit, replaced halfway",
          "[shell-link][desktop][menus]")
{
    const size_t rooms[] = {0,   1,    131,  132,  133,  263,   264,   265,
                            500, 4096, 9999, 20000, 32000, 32636, 32637, 33000};
    for (const size_t room : rooms)
    {
        INFO("room " << room);
        Rig rig;
        rig.Connect(1, "calc");
        rig.Window(1);
        rig.Pump();
        rig.MakeShell();
        rig.Pump();
        rig.Send(1, ListBytes(2, W::MaxMenuItems));
        rig.now += ShellLink::MenuIntervalMs;
        rig.FillQueue(room);
        rig.Pump();
        // The queue stops at the limit and one message, never at the 64 KiB that ends the shell.
        CHECK(rig.Queued() <= ShellLink::QueueLimit + MenuMessage);
        CHECK(rig.server.HasClient(ShellId));
        // Replaced while the list is half sent; the old one is not finished, the new is begun at
        // the next interval.
        rig.Send(1, ListBytes(3, W::MaxMenuItems));
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + MenuMessage);
        rig.now += ShellLink::MenuIntervalMs;
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + MenuMessage);
        CHECK(rig.server.HasClient(ShellId));
        // The shell reads, and holds the newest list; the half of the old one was never ended.
        rig.PumpAll();
        CheckMenuMirror(rig, 1);
        CHECK(rig.mirror.menus.at(1).serial == 3);
        CHECK(rig.mirror.menu_errors == 0);
        CHECK(rig.mirror.menu_swaps == 1);
    }
}

TEST_CASE("shell link T8: a new list every millisecond is sent ten times a second at most",
          "[shell-link][desktop][menus]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.MakeShell();
    rig.Pump();
    size_t most_queued = 0;
    for (uint32_t step = 1; step <= 1500; ++step)
    {
        rig.now += 1;
        rig.Send(1, ListBytes(step, W::MaxMenuItems));
        rig.Pump();
        most_queued = std::max(most_queued, rig.Queued());
        REQUIRE(rig.server.HasClient(ShellId));
    }
    CHECK(most_queued <= ShellLink::QueueLimit + MenuMessage);
    // 1500 ms: 15 begins at most, and the first at once.
    CHECK(rig.link.MenuBegins() <= 15 + 1);
    CHECK(rig.link.MenuBegins() >= 5);
    CHECK(rig.server.MenuBytesOf(1) <= 2 * W::MaxMenuItems * sizeof(W::MenuItem));
    // The flood stops and the shell has the newest list within one interval.
    SettleMenus(rig);
    CheckMenuMirror(rig, 1);
    CHECK(rig.mirror.menus.at(1).serial == 1500);
    CHECK(rig.mirror.menu_errors == 0);
}

TEST_CASE("shell link T8: a list that never ends keeps the shell on the list it has",
          "[shell-link][desktop][menus]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.Send(1, ListBytes(1, 4));
    rig.MakeShell();
    SettleMenus(rig);
    CheckMenuMirror(rig, 1);
    const uint64_t begins = rig.link.MenuBegins();
    rig.Send(1, Make(0, W::MenuBegin{2, 100}));
    for (int step = 0; step < 50; ++step)
    {
        rig.now += 100;
        rig.Pump();
    }
    CHECK(rig.link.MenuBegins() == begins);
    CHECK(rig.mirror.menus.at(1).serial == 1);
}

TEST_CASE("shell link T8: random lists, states, focus and a slow shell end with the newest list",
          "[shell-link][desktop][menus][random]")
{
    Rig rig;
    rig.MakeShell();
    std::mt19937 random(2026120302);
    const auto pick = [&random](size_t bound) { return static_cast<size_t>(random() % bound); };
    constexpr ClientId Apps = 4;
    std::vector<SurfaceId> windows;
    for (ClientId client = 1; client <= Apps; ++client)
    {
        rig.Connect(client, "app");
        windows.push_back(rig.Window(client));
    }
    uint32_t serial = 0;
    uint64_t begins_at_sync = 0;
    for (int step = 0; step < 20000; ++step)
    {
        rig.now += pick(3) == 0 ? 0 : 1 + static_cast<int64_t>(pick(30));
        const ClientId client = 1 + static_cast<ClientId>(pick(Apps));
        switch (pick(10))
        {
        case 0:
        case 1:
            rig.Send(client, ListBytes(++serial, static_cast<uint32_t>(pick(3) == 0 ? 256 : pick(40))));
            break;
        case 2:
        {
            Server::MenuInfo info = {};
            if (rig.server.MenuOf(client, &info))
            {
                rig.Req(client, 0,
                        W::MenuState{info.serial, static_cast<uint32_t>(pick(20)),
                                     pick(2) == 0 ? W::MenuEnabled : 0});
            }
            break;
        }
        case 3:
            rig.Req(ShellId, 0, W::ShellAction{W::ActionActivate, windows[pick(Apps)], 0, 0});
            break;
        case 4:
            rig.fake.capacity[ShellId] = pick(3) == 0 ? 0 : 100 + pick(9000);
            break;
        case 5:
            // A list that is begun and left, or a begin with nothing after it.
            rig.Send(client, Make(0, W::MenuBegin{++serial, static_cast<uint32_t>(pick(257))}));
            break;
        default:
            break;
        }
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + MenuMessage + Overshoot);
        if (step % 500 == 499)
        {
            SettleMenus(rig);
            rig.CheckMirror();
            const ClientId focused = rig.mirror.state.focused_app;
            Server::MenuInfo info = {};
            if (focused != 0 && rig.server.MenuOf(focused, &info))
            {
                CheckMenuMirror(rig, focused);
            }
            CHECK(rig.link.MenuBegins() >= begins_at_sync);
            begins_at_sync = rig.link.MenuBegins();
        }
    }
    CHECK(rig.mirror.menu_errors == 0);
}

namespace
{

constexpr size_t NoticeMessage = W::HeaderSize + sizeof(W::Notify);

W::Notify MakeNotice(uint32_t id, const char* text)
{
    W::Notify notify = {};
    notify.id = id;
    W::CopyString(notify.text, W::NoticeTextLength, text);
    return notify;
}

} // namespace

TEST_CASE("shell link T8: a notification reaches the shell with the app it came from",
          "[shell-link][desktop][notices]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1);
    rig.Connect(2, "cli");
    rig.MakeShell();
    rig.Pump();
    REQUIRE(rig.mirror.notices.empty());

    rig.Req(1, 0, MakeNotice(5, "Done\nAll saved"));
    rig.Req(2, 0, MakeNotice(6, "From an app with no window"));
    rig.Pump();
    REQUIRE(rig.mirror.notices.size() == 2);
    CHECK(rig.mirror.notices[0].app == 1);
    CHECK(rig.mirror.notices[0].body.id == 5);
    CHECK(std::string(rig.mirror.notices[0].body.text) == "Done\nAll saved");
    CHECK(rig.mirror.notices[1].app == 2);
    CHECK(rig.mirror.notices[1].body.id == 6);
    CHECK(rig.server.NoticeCount() == 0);
    // The shell was told of the app with a window before its notification.
    const std::string app = Rig::Name(W::Opcode::ShellApp, 1);
    const std::string note = Rig::Name(W::Opcode::Notification, 1);
    const auto first_app = std::find(rig.heard.begin(), rig.heard.end(), app);
    const auto first_note = std::find(rig.heard.begin(), rig.heard.end(), note);
    REQUIRE(first_app != rig.heard.end());
    REQUIRE(first_note != rig.heard.end());
    CHECK(first_app < first_note);

    SECTION("nothing is sent twice")
    {
        rig.Pump();
        rig.Pump();
        CHECK(rig.mirror.notices.size() == 2);
    }
}

TEST_CASE("shell link T8: notifications wait for a shell that is away, at most 32 of them",
          "[shell-link][desktop][notices]")
{
    Rig rig;
    for (ClientId client = 1; client <= 5; ++client)
    {
        rig.Connect(client, "app");
        for (uint32_t id = 1; id <= W::NoticeBurst; ++id)
        {
            rig.Req(client, 0, MakeNotice(client * 100 + id, "x"));
        }
    }
    rig.Pump();
    CHECK(rig.server.NoticeCount() == W::MaxPendingNotices);
    rig.MakeShell();
    rig.Pump();
    REQUIRE(rig.mirror.notices.size() == W::MaxPendingNotices);
    CHECK(rig.server.NoticeCount() == 0);
    // Oldest first; the first eight were lost.
    CHECK(rig.mirror.notices.front().body.id == 2 * 100 + 1);
    CHECK(rig.mirror.notices.back().body.id == 5 * 100 + W::NoticeBurst);
    for (size_t index = 1; index < rig.mirror.notices.size(); ++index)
    {
        CHECK(rig.mirror.notices[index].body.id != rig.mirror.notices[index - 1].body.id);
    }
}

TEST_CASE("shell link T8: a slow shell is sent notifications only while its queue has room",
          "[shell-link][desktop][notices]")
{
    Rig rig;
    rig.MakeShell();
    for (ClientId client = 1; client <= 4; ++client)
    {
        rig.Connect(client, "app");
        for (uint32_t id = 1; id <= W::NoticeBurst; ++id)
        {
            rig.Req(client, 0, MakeNotice(client * 100 + id, "a notification of some length"));
        }
    }
    rig.Pump();
    rig.mirror.notices.clear();
    // The queue is full: the notifications stay in the ring, the shell is not ended.
    rig.FillQueue();
    for (ClientId client = 5; client <= 8; ++client)
    {
        rig.Connect(client, "app");
        for (uint32_t id = 1; id <= W::NoticeBurst; ++id)
        {
            rig.Req(client, 0, MakeNotice(client * 100 + id, "x"));
        }
    }
    rig.Pump();
    CHECK(rig.mirror.notices.empty());
    CHECK(rig.server.NoticeCount() == W::MaxPendingNotices);
    CHECK(rig.server.HasClient(ShellId));
    CHECK(rig.Queued() <= ShellLink::QueueLimit + NoticeMessage);
    CHECK(rig.link.Waiting() == false);

    // The socket takes what is queued and then a few notifications' worth: some arrive, and the
    // queue never passes the limit by one message.
    rig.fake.capacity[ShellId] = rig.Queued() + 3000;
    for (int round = 0; round < 4; ++round)
    {
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + NoticeMessage);
    }
    CHECK(rig.mirror.notices.size() > 0);
    CHECK(rig.mirror.notices.size() < W::MaxPendingNotices);
    rig.PumpAll();
    REQUIRE(rig.mirror.notices.size() == W::MaxPendingNotices);
    CHECK(rig.server.NoticeCount() == 0);
    CHECK(rig.server.HasClient(ShellId));
}

TEST_CASE("shell link T8: random notifications and a slow shell: all that passed the rate arrive in "
          "order",
          "[shell-link][desktop][notices][random]")
{
    Rig rig;
    rig.MakeShell();
    std::mt19937 random(2026120303);
    const auto pick = [&random](size_t bound) { return static_cast<size_t>(random() % bound); };
    constexpr ClientId Apps = 5;
    for (ClientId client = 1; client <= Apps; ++client)
    {
        rig.Connect(client, "app");
        rig.Window(client);
    }
    uint64_t sent = 0;
    uint32_t next = 0;
    for (int step = 0; step < 30000; ++step)
    {
        rig.now += pick(4) == 0 ? 0 : static_cast<int64_t>(pick(120));
        switch (pick(6))
        {
        case 0:
        case 1:
        case 2:
        {
            const ClientId client = 1 + static_cast<ClientId>(pick(Apps));
            rig.Req(client, 0, MakeNotice(++next, "random"));
            ++sent;
            break;
        }
        case 3:
            rig.fake.capacity[ShellId] = pick(3) == 0 ? 0 : 100 + pick(9000);
            break;
        default:
            break;
        }
        rig.Pump();
        CHECK(rig.Queued() <= ShellLink::QueueLimit + NoticeMessage + Overshoot);
        CHECK(rig.server.NoticeCount() <= W::MaxPendingNotices);
    }
    rig.PumpAll();
    CHECK(rig.server.HasClient(ShellId));
    CHECK(rig.server.NoticeCount() == 0);
    // Each notification was dropped for its rate or the ring, or is here, once and in order.
    CHECK(rig.mirror.notices.size() + rig.server.NoticesDropped() == sent);
    for (size_t index = 1; index < rig.mirror.notices.size(); ++index)
    {
        CHECK(rig.mirror.notices[index].body.id > rig.mirror.notices[index - 1].body.id);
    }
    rig.CheckMirror();
}

// M44 C1, T16: the settings relay between the Settings role's clients and the shell.
namespace
{

constexpr ClientId SettingsA = 11;
constexpr ClientId SettingsB = 12;
constexpr ClientId Plain = 13;

W::SettingSet MakeAsk(uint32_t serial, const char* text)
{
    W::SettingSet set = {};
    set.serial = serial;
    W::CopyString(set.text, W::SettingTextLength, text);
    return set;
}

W::SettingValue MakeValue(uint32_t serial, const char* text)
{
    W::SettingValue value = {};
    value.serial = serial;
    W::CopyString(value.text, W::SettingTextLength, text);
    return value;
}

// What a client received, decoded from the bytes the server wrote to it.
std::vector<W::Message> Heard(Rig& rig, ClientId client, size_t* seen)
{
    rig.server.Flush();
    W::Decoder decoder(W::Direction::Events);
    const Bytes& bytes = rig.fake.sent[client];
    std::vector<W::Message> all;
    size_t fed = 0;
    for (;;)
    {
        W::Message message;
        const W::DecodeStatus status = decoder.Next(&message);
        if (status == W::DecodeStatus::Ready)
        {
            all.push_back(message);
        }
        else if (status == W::DecodeStatus::Need && fed < bytes.size())
        {
            const size_t used = decoder.Feed(bytes.data() + fed, bytes.size() - fed);
            fed += used;
            if (used == 0)
            {
                break;
            }
        }
        else
        {
            break;
        }
    }
    std::vector<W::Message> fresh(all.begin() + static_cast<std::ptrdiff_t>(*seen), all.end());
    *seen = all.size();
    return fresh;
}

std::vector<W::Message> Changes(const std::vector<W::Message>& messages)
{
    std::vector<W::Message> found;
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::SettingChanged)
        {
            found.push_back(message);
        }
    }
    return found;
}

struct RelayRig
{
    Rig rig;
    size_t seen_a = 0;
    size_t seen_b = 0;
    size_t seen_plain = 0;

    RelayRig()
    {
        REQUIRE(rig.server.GrantRole(GrantFor(1000 + SettingsA, S::RoleSettings, "settings")));
        REQUIRE(rig.server.GrantRole(GrantFor(1000 + SettingsB, S::RoleSettings, "settings")));
        rig.Connect(SettingsA, "settings");
        rig.Connect(SettingsB, "settings");
        rig.Connect(Plain, "plain");
        rig.MakeShell();
        rig.Pump();
        rig.mirror.settings.clear();
        Heard(rig, SettingsA, &seen_a);
        Heard(rig, SettingsB, &seen_b);
        Heard(rig, Plain, &seen_plain);
    }

    void Answer(uint32_t serial, const char* text)
    {
        rig.Req(ShellId, 0, MakeValue(serial, text));
    }
};

} // namespace

TEST_CASE("settings relay T16: set, answered, and every Settings client hears the value",
          "[settings][relay][server]")
{
    RelayRig relay;
    Rig& rig = relay.rig;
    rig.Req(SettingsA, 0, MakeAsk(5, "theme.mode=light"));
    rig.Pump();
    REQUIRE(rig.mirror.settings.size() == 1);
    CHECK(rig.mirror.settings[0].app == SettingsA);
    CHECK(std::string(rig.mirror.settings[0].body.text) == "theme.mode=light");
    const uint32_t number = rig.mirror.settings[0].body.serial;
    CHECK(number != 0);
    CHECK(rig.server.SettingsPending() == 1);

    relay.Answer(number, "theme.mode=light");
    const auto heard_a = Changes(Heard(rig, SettingsA, &relay.seen_a));
    const auto heard_b = Changes(Heard(rig, SettingsB, &relay.seen_b));
    REQUIRE(heard_a.size() == 1);
    REQUIRE(heard_b.size() == 1);
    CHECK(heard_a[0].body.setting_value.serial == 5);
    CHECK(heard_b[0].body.setting_value.serial == 0);
    CHECK(std::string(heard_a[0].body.setting_value.text) == "theme.mode=light");
    CHECK(std::string(heard_b[0].body.setting_value.text) == "theme.mode=light");
    CHECK(rig.server.SettingsPending() == 0);
    CHECK(Changes(Heard(rig, Plain, &relay.seen_plain)).empty());
    CHECK(Changes(Heard(rig, ShellId, &relay.seen_plain)).empty());
}

TEST_CASE("settings relay T16: the ask form, a refusal and a change of the shell's own",
          "[settings][relay][server]")
{
    RelayRig relay;
    Rig& rig = relay.rig;
    rig.Req(SettingsB, 0, MakeAsk(1, "motion"));
    rig.Pump();
    REQUIRE(rig.mirror.settings.size() == 1);
    CHECK(std::string(rig.mirror.settings[0].body.text) == "motion");
    relay.Answer(rig.mirror.settings[0].body.serial, "motion=on");
    auto heard = Changes(Heard(rig, SettingsB, &relay.seen_b));
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].body.setting_value.serial == 1);
    CHECK(std::string(heard[0].body.setting_value.text) == "motion=on");

    rig.Req(SettingsA, 0, MakeAsk(2, "dock.size=999"));
    rig.Pump();
    REQUIRE(rig.mirror.settings.size() == 2);
    relay.Answer(rig.mirror.settings[1].body.serial, "dock.size=");
    heard = Changes(Heard(rig, SettingsA, &relay.seen_a));
    REQUIRE(heard.size() == 2);
    CHECK(std::string(heard[1].body.setting_value.text) == "dock.size=");
    CHECK(heard[1].body.setting_value.serial == 2);

    relay.Answer(0, "notify.dnd=on");
    heard = Changes(Heard(rig, SettingsA, &relay.seen_a));
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].body.setting_value.serial == 0);
    CHECK(Changes(Heard(rig, SettingsB, &relay.seen_b)).size() == 2);
}

TEST_CASE("settings relay T16: a client without the role is NotPermitted and reaches nothing",
          "[settings][relay][server]")
{
    for (const ClientId client : {Plain, ShellId})
    {
        RelayRig relay;
        Rig& rig = relay.rig;
        rig.Req(client, 0, MakeAsk(1, "theme.mode=light"));
        rig.Pump();
        CHECK_FALSE(rig.server.HasClient(client));
        CHECK(rig.mirror.settings.empty());
        CHECK(rig.server.SettingsPending() == 0);
        CHECK(rig.server.SettingsUnsent() == 0);
    }
}

TEST_CASE("settings relay T16: a value of the shell is the shell's alone", "[settings][relay][server]")
{
    for (const ClientId client : {SettingsA, Plain})
    {
        RelayRig relay;
        Rig& rig = relay.rig;
        rig.Req(client, 0, MakeValue(0, "theme.mode=light"));
        rig.Pump();
        CHECK_FALSE(rig.server.HasClient(client));
        CHECK(Changes(Heard(rig, SettingsB, &relay.seen_b)).empty());
        CHECK(Changes(Heard(rig, SettingsA, &relay.seen_a)).empty());
    }
}

TEST_CASE("settings relay T16: a text that is not a key or a key=value ends the client and goes nowhere",
          "[settings][relay][server]")
{
    const char* const bad[] = {"",       "=on",     "Theme=on", "theme mode=on", "a=\x1b",
                               "a=b\nc=d", "key\t=1", "../x=1",   "UPPER"};
    for (const char* text : bad)
    {
        INFO(text);
        RelayRig relay;
        Rig& rig = relay.rig;
        rig.Req(SettingsA, 0, MakeAsk(1, text));
        rig.Pump();
        CHECK_FALSE(rig.server.HasClient(SettingsA));
        CHECK(rig.mirror.settings.empty());
        CHECK(rig.server.SettingsPending() == 0);
    }
    SECTION("a key of 65 bytes, an unterminated text")
    {
        RelayRig relay;
        Rig& rig = relay.rig;
        rig.Req(SettingsA, 0, MakeAsk(1, std::string(65, 'k').c_str()));
        CHECK_FALSE(rig.server.HasClient(SettingsA));
        // No terminator: the encoder would refuse it, so the bytes are made by hand.
        Bytes whole = Make(0, MakeAsk(1, "k"));
        std::memset(whole.data() + W::HeaderSize + 4, 'k', W::SettingTextLength);
        rig.Send(SettingsB, whole);
        CHECK_FALSE(rig.server.HasClient(SettingsB));
        CHECK(rig.mirror.settings.empty());
    }
    SECTION("the longest key and a long value pass")
    {
        RelayRig relay;
        Rig& rig = relay.rig;
        const std::string text = std::string(64, 'k') + "=" + std::string(400, 'v');
        rig.Req(SettingsA, 0, MakeAsk(1, text.c_str()));
        rig.Pump();
        CHECK(rig.server.HasClient(SettingsA));
        REQUIRE(rig.mirror.settings.size() == 1);
        CHECK(std::string(rig.mirror.settings[0].body.text) == text);
    }
}

TEST_CASE("settings relay T16: a ninth pending ask is dropped, and the room is back after 2 s",
          "[settings][relay][server]")
{
    RelayRig relay;
    Rig& rig = relay.rig;
    for (uint32_t index = 1; index <= W::MaxPendingSettings + 1; ++index)
    {
        rig.Req(SettingsA, 0, MakeAsk(index, "motion"));
    }
    rig.Pump();
    CHECK(rig.server.HasClient(SettingsA));
    CHECK(rig.mirror.settings.size() == W::MaxPendingSettings);
    CHECK(rig.server.SettingsPending() == W::MaxPendingSettings);
    CHECK(rig.server.SettingsDropped() == 1);
    // Another client has its own eight.
    rig.Req(SettingsB, 0, MakeAsk(1, "motion"));
    rig.Pump();
    CHECK(rig.mirror.settings.size() == W::MaxPendingSettings + 1);

    // The shell never answers: the asks end after 2 s, and a late answer is still its value.
    const uint32_t late = rig.mirror.settings[0].body.serial;
    rig.now += W::SettingAnswerMs;
    rig.server.Tick(rig.now);
    CHECK(rig.server.SettingsPending() == 0);
    relay.Answer(late, "motion=off");
    const auto heard = Changes(Heard(rig, SettingsA, &relay.seen_a));
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].body.setting_value.serial == 0);
    rig.Req(SettingsA, 0, MakeAsk(30, "motion"));
    rig.Pump();
    CHECK(rig.server.SettingsPending() == 1);
}

TEST_CASE("settings relay T16: an ask waits for a shell that is away and ends with a shell",
          "[settings][relay][server]")
{
    Rig rig;
    REQUIRE(rig.server.GrantRole(GrantFor(1000 + SettingsA, S::RoleSettings, "settings")));
    rig.Connect(SettingsA, "settings");
    rig.Req(SettingsA, 0, MakeAsk(1, "motion"));
    rig.Pump();
    CHECK(rig.server.SettingsUnsent() == 1);
    rig.MakeShell();
    rig.Pump();
    CHECK(rig.mirror.settings.size() == 1);
    CHECK(rig.server.SettingsUnsent() == 0);
    CHECK(rig.server.SettingsPending() == 1);
    rig.server.ClientGone(ShellId);
    CHECK(rig.server.SettingsPending() == 0);

    SECTION("a client that ends takes its asks")
    {
        Rig second;
        REQUIRE(second.server.GrantRole(GrantFor(1000 + SettingsA, S::RoleSettings, "settings")));
        second.Connect(SettingsA, "settings");
        second.Req(SettingsA, 0, MakeAsk(1, "motion"));
        CHECK(second.server.SettingsPending() == 1);
        second.server.ClientGone(SettingsA);
        CHECK(second.server.SettingsPending() == 0);
        CHECK(second.server.SettingsUnsent() == 0);
    }
}

TEST_CASE("settings relay T16: a Settings client that reads nothing is not given more and not ended",
          "[settings][relay][server]")
{
    RelayRig relay;
    Rig& rig = relay.rig;
    rig.fake.capacity[SettingsA] = 0;
    for (int index = 0; index < 5000; ++index)
    {
        relay.Answer(0, "dock.items=files,terminal,notes,calc,featherfall,wickdeep,settings");
        rig.server.Flush();
    }
    CHECK(rig.server.HasClient(SettingsA));
    CHECK(rig.server.QueuedBytes(SettingsA) <= W::MaxQueuedOutput / 2 + W::MaxMessageSize);
    // The one that reads got every one.
    CHECK(Changes(Heard(rig, SettingsB, &relay.seen_b)).size() == 5000);
    rig.fake.capacity.erase(SettingsA);
    Heard(rig, SettingsA, &relay.seen_a);
    relay.Answer(0, "motion=on");
    const auto heard = Changes(Heard(rig, SettingsA, &relay.seen_a));
    REQUIRE(!heard.empty());
    CHECK(std::string(heard.back().body.setting_value.text) == "motion=on");
}

TEST_CASE("settings relay T16: random frames from every kind of client", "[settings][relay][random]")
{
    std::mt19937 random(1600);
    RelayRig relay;
    Rig& rig = relay.rig;
    const ClientId clients[] = {SettingsA, SettingsB, Plain, ShellId};
    const char alphabet[] = "abcz09._-=\n\x1b ";
    for (int round = 0; round < 100000; ++round)
    {
        const ClientId client = clients[random() % 4];
        if (!rig.server.HasClient(client))
        {
            if (client == ShellId)
            {
                rig.Connect(ShellId, "shell");
                rig.Req(ShellId, 0, W::ShellAttach{0});
            }
            else
            {
                rig.Connect(client, client == Plain ? "plain" : "settings");
            }
            continue;
        }
        char text[W::SettingTextLength] = {};
        const size_t length = random() % 3 == 0 ? random() % W::SettingTextLength : random() % 20;
        for (size_t at = 0; at < length; ++at)
        {
            text[at] = random() % 8 == 0 ? static_cast<char>(random()) : alphabet[random() % (sizeof(alphabet) - 1)];
        }
        if (random() % 2 == 0)
        {
            rig.Req(client, 0, MakeAsk(random() % 4, text));
        }
        else
        {
            rig.Req(client, 0, MakeValue(random() % 40, text));
        }
        if (random() % 7 == 0)
        {
            rig.now += random() % 700;
            rig.server.Tick(rig.now);
            rig.Pump();
        }
        REQUIRE(rig.server.SettingsPending() <= 2 * W::MaxPendingSettings);
        if (const SettingsRelay::Ask* ask = rig.server.SettingUnsent())
        {
            REQUIRE(W::ValidSetting(ask->body));
        }
    }
    // What the shell heard is valid, and only the Settings clients asked.
    for (const auto& entry : rig.mirror.settings)
    {
        CHECK(W::ValidSetting(entry.body));
        CHECK((entry.app == SettingsA || entry.app == SettingsB));
    }
}

TEST_CASE("shell link T12: an app the user ended by Force Quit has no quit hint",
          "[shell-link][desktop]")
{
    Rig rig;
    REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc", S::GrantByUser)));
    rig.Connect(1, "calc", 0, false);
    rig.Window(1);
    rig.MakeShell();
    rig.Pump();
    rig.now = 2000;
    rig.server.Tick(rig.now);
    rig.now = 7500;
    rig.server.Tick(rig.now);
    REQUIRE(rig.server.Unresponsive(1));
    REQUIRE(rig.server.ForceQuit(1));
    rig.Pump();
    rig.link.AppEnded(1001);
    rig.server.RevokeRole(1001);
    rig.Pump();
    CHECK(rig.mirror.hints.empty());
    // The pid is used again.
    REQUIRE(rig.server.GrantRole(GrantFor(1001, 0, "calc", S::GrantByUser)));
    rig.Connect(2, "calc", 1001, false);
    rig.Window(2);
    rig.Pump();
    rig.link.AppEnded(1001);
    rig.Pump();
    CHECK(rig.mirror.hints.size() == 1);
}

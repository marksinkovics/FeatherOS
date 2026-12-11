#include <catch2/catch_test_macros.hpp>

#include "fake_transport.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/shell_link.h"
#include "user/desktop/compositor/tasks_link.h"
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
constexpr ClientId TasksId = 91;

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

S::Grant GrantFor(uint64_t process, uint32_t roles, const char* app, uint32_t session = 0)
{
    S::Grant grant = {};
    grant.process_low = static_cast<uint32_t>(process);
    grant.process_high = static_cast<uint32_t>(process >> 32);
    grant.roles = roles;
    grant.flags = session << S::GrantSessionShift;
    std::strncpy(grant.app_id, app, sizeof(grant.app_id) - 1);
    return grant;
}

S::SetSession PhaseOf(S::SessionPhase phase)
{
    S::SetSession message = {};
    message.phase = static_cast<uint32_t>(phase);
    message.session = 1;
    message.look = static_cast<uint32_t>(S::SessionLook::Wallpaper);
    return message;
}

struct Rig
{
    FakeTransport fake;
    Scene scene;
    Server server;
    Desk desk;
    Seat seat;
    ShellLink link;
    int64_t now = 0;
    size_t decoded = 0;
    W::Decoder decoder{W::Direction::Events};
    std::map<uint32_t, W::TaskApp> apps;
    std::vector<uint32_t> gone;
    uint64_t app_messages = 0;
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

    void Connect(ClientId client, const char* app, bool service = true)
    {
        REQUIRE(server.Accept(client, 1000 + client, now, service, 1000, 1000));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, app);
        Send(client, Make(0, hello));
    }

    void Window(ClientId client, const std::string& title)
    {
        const uint32_t number = ++numbers[client];
        Send(client, Make(number, W::CreateSurface{W::RoleWindow}));
        const int descriptor = fake.Open(uint64_t{120} * 80 * 4);
        Send(client, Make(number, W::CreateBuffer{120, 80, W::FormatXrgb}), {descriptor});
        Send(client, Make(number, W::Attach{number}));
        Send(client, Make(number, W::Commit{1}));
        W::SetTitle set = {};
        W::CopyString(set.title, W::TitleLength, title.c_str());
        Send(client, Make(number, set));
    }

    void OpenSession()
    {
        server.SetSessionChannel(true);
        REQUIRE(server.SetSession(PhaseOf(S::SessionPhase::Active)));
    }

    void MakeTasks(bool attach = true, uint32_t session = 0)
    {
        REQUIRE(server.GrantRole(GrantFor(1000 + TasksId, S::RoleTasks, "tasks", session)));
        Connect(TasksId, "tasks");
        if (attach)
        {
            Send(TasksId, MakeBare(W::Opcode::TasksAttach, 0));
        }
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
        const Bytes& bytes = fake.sent[TasksId];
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
                if (message.opcode == W::Opcode::TaskApp)
                {
                    ++app_messages;
                    apps[message.object] = message.body.task_app;
                }
                else if (message.opcode == W::Opcode::TaskAppGone)
                {
                    apps.erase(message.object);
                    gone.push_back(message.object);
                }
            }
            if (used == 0)
            {
                break;
            }
        }
    }

    // The raw bytes of what the Tasks client was sent: no title may be in them.
    bool Mentions(const std::string& text) const
    {
        const Bytes& bytes = fake.sent.at(TasksId);
        return std::search(bytes.begin(), bytes.end(), text.begin(), text.end()) != bytes.end();
    }
};

} // namespace

TEST_CASE("tasks link T26: the role is needed to attach (I24)", "[tasks-link][desktop][server]")
{
    Rig rig;
    rig.Connect(5, "tasks");
    rig.Send(5, MakeBare(W::Opcode::TasksAttach, 0));
    CHECK(rig.server.TasksClient() == 0);
    CHECK_FALSE(rig.server.HasClient(5));

    Rig other;
    REQUIRE(other.server.GrantRole(GrantFor(1005, S::RoleShell, "shell")));
    other.Connect(5, "shell");
    other.Send(5, MakeBare(W::Opcode::TasksAttach, 0));
    CHECK_FALSE(other.server.HasClient(5));
    CHECK(other.server.TasksClient() == 0);
}

TEST_CASE("tasks link T26: an attached Tasks role is told the apps, never a title",
          "[tasks-link][desktop][server]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.Window(1, "SecretBudget2026");
    rig.Connect(2, "notes");
    rig.Window(2, "PrivateLetter");
    rig.MakeTasks();
    CHECK(rig.server.TasksClient() == TasksId);
    rig.Pump();
    REQUIRE(rig.apps.count(1) == 1);
    REQUIRE(rig.apps.count(2) == 1);
    CHECK(std::string(rig.apps.at(1).app_id) == "calc");
    CHECK(rig.apps.at(1).process_low == 1001);
    CHECK(rig.apps.at(1).windows == 0);
    CHECK_FALSE(rig.Mentions("SecretBudget2026"));
    CHECK_FALSE(rig.Mentions("PrivateLetter"));

    SECTION("nothing changed, nothing sent; a title change sends nothing at all")
    {
        const uint64_t before = rig.app_messages;
        rig.Pump();
        rig.Send(1, Make(1, [] {
                     W::SetTitle title = {};
                     W::CopyString(title.title, W::TitleLength, "AnotherTitle");
                     return title;
                 }()));
        rig.Pump();
        CHECK(rig.app_messages == before);
        CHECK_FALSE(rig.Mentions("AnotherTitle"));
    }
    SECTION("an app that leaves is gone")
    {
        rig.server.ClientGone(2);
        rig.Pump();
        CHECK(rig.apps.count(2) == 0);
        CHECK(rig.gone == std::vector<uint32_t>{2});
    }
    SECTION("a second attach ends the connection")
    {
        rig.Send(TasksId, MakeBare(W::Opcode::TasksAttach, 0));
        CHECK_FALSE(rig.server.HasClient(TasksId));
    }
}

TEST_CASE("tasks link T26: a lock empties the list, and opening the desk sends it again (I24)",
          "[tasks-link][desktop][server]")
{
    Rig rig;
    rig.OpenSession();
    rig.Connect(1, "calc");
    rig.Window(1, "SecretBudget2026");
    rig.MakeTasks(true, 1);
    rig.Pump();
    CHECK(rig.apps.size() == 2);
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked)));
    rig.Pump();
    INFO(rig.apps.size() << " tc=" << rig.server.TasksClient());
    CHECK(rig.apps.empty());
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Active)));
    rig.Pump();
    CHECK(rig.apps.size() == 2);
    CHECK_FALSE(rig.Mentions("SecretBudget2026"));
}

TEST_CASE("tasks link T26: attaching while the desk is closed is refused",
          "[tasks-link][desktop][server]")
{
    Rig rig;
    rig.Connect(1, "calc");
    rig.OpenSession();
    REQUIRE(rig.server.SetSession(PhaseOf(S::SessionPhase::Locked)));
    rig.MakeTasks(false, 1);
    rig.Send(TasksId, MakeBare(W::Opcode::TasksAttach, 0));
    CHECK(rig.server.TasksClient() == 0);
    CHECK_FALSE(rig.server.HasClient(TasksId));
    rig.Pump();
    CHECK(rig.apps.empty());
}

TEST_CASE("tasks link: every connection the server allows fits in the list",
          "[tasks-link][desktop][server]")
{
    CHECK(TasksLink::MaxApps >= W::MaxClients);
}

#include <catch2/catch_test_macros.hpp>

#include "fake_transport.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/round.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/shell_link.h"
#include "user/desktop/compositor/stage.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Testing;
namespace UI = FeatherOS::UI;
namespace W = FeatherOS::Desktop::Wire;
namespace S = FeatherOS::Desktop::Session;
namespace G = FeatherOS::Graphics;

namespace
{

constexpr int32_t OutputWidth = 640;
constexpr int32_t OutputHeight = 480;
constexpr ClientId A = 1;
constexpr ClientId B = 2;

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

S::Grant GrantFor(uint64_t process, uint32_t roles)
{
    S::Grant grant = {};
    grant.process_low = static_cast<uint32_t>(process);
    grant.process_high = static_cast<uint32_t>(process >> 32);
    grant.roles = roles;
    std::strncpy(grant.app_id, "granted", sizeof(grant.app_id) - 1);
    return grant;
}

} // namespace

// Round integration of compositor time (docs/design/compositor-time.md 4 and 8): the Round steps
// the Tester's Advance over a server, a desk and a fake host, with timed clients that answer Wait
// the way the toolkit will.

namespace
{

class TimeHost final : public RoundHost
{
public:
    int64_t real = 1000;
    G::Surface target{OutputWidth, OutputHeight};
    int presents = 0;
    int inputs = 0;

    int64_t Time() override
    {
        return real;
    }
    G::Surface* Target() override
    {
        return &target;
    }
    bool Present(const G::Region&) override
    {
        ++presents;
        return true;
    }
    bool MayPresent() override
    {
        return true;
    }
    bool ApplyNextInput() override
    {
        return inputs > 0 && inputs-- > 0;
    }
    void ReadClient(ClientId, int64_t) override {}
};

constexpr ClientId TesterId = 90;
constexpr int64_t TesterProcess = 4001;

struct TimeRig
{
    FakeTransport fake;
    Stage stage;
    Server server;
    Desk desk;
    ShellLink link;
    Seat seat;
    TimeHost host;
    Round round;
    std::map<ClientId, W::Decoder> decoders;
    std::map<ClientId, size_t> consumed;
    std::map<ClientId, size_t> counted;
    // The ui after each wake, for the tests that watch it move.
    std::vector<int64_t> trail;

    TimeRig()
        : server(&fake, &stage.GetScene()), desk(&server, &stage.GetScene()), link(&server, &desk),
          seat(&desk, false), round(&host, &stage, &server, &desk, &link, &seat, 1)
    {
        server.SetCurtain(&stage.GetCurtain());
        stage.SetOutput(OutputWidth, OutputHeight);
        stage.SetTheme(UI::ThemeId::Dusk, UI::AccentId::Default);
        seat.SetOutput(OutputWidth, OutputHeight);
        desk.SetTheme(UI::ThemeId::Dusk, UI::AccentId::Default);
        desk.SetLayout(Wm::ButtonLayout::Left);
        desk.SetReserved({});
        desk.SetWorkspaceCount(1);
        desk.SetMotion(true, 0);
        desk.SetOutput(OutputWidth, OutputHeight);
        server.SetOutput(OutputWidth, OutputHeight);
        server.SetTheme(static_cast<uint32_t>(UI::ThemeId::Dusk), 0, 0);
        server.SetClientLimits(0, W::MaxClients);
        REQUIRE(server.GrantRole(GrantFor(TesterProcess, S::RoleTester)));
        round.Tick(host.real);
    }

    template <typename Body>
    void Req(ClientId client, uint32_t object, const Body& body, const std::vector<int>& fds = {})
    {
        const Bytes bytes = Make(object, body);
        server.Receive(client, bytes.data(), bytes.size(), fds.data(), fds.size(), false,
                       host.real);
    }

    void Join(ClientId client, int64_t process, const char* name = "test")
    {
        REQUIRE(server.Accept(client, process, host.real, true, 1000, 1000, false, true));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, name);
        Req(client, 0, hello);
        New(client);
    }

    void JoinTester()
    {
        Join(TesterId, TesterProcess, "tester");
    }

    void Window(ClientId client, uint32_t surface, uint32_t buffer)
    {
        Req(client, surface, W::CreateSurface{W::RoleWindow});
        const int descriptor = fake.Open(uint64_t{40} * 40 * 4);
        Req(client, buffer, W::CreateBuffer{40, 40, W::FormatXrgb}, {descriptor});
        Req(client, surface, W::Attach{buffer});
        Req(client, surface, W::Commit{1});
    }

    void Bare(ClientId client, W::Opcode opcode, uint32_t object)
    {
        const Bytes bytes = MakeBare(opcode, object);
        server.Receive(client, bytes.data(), bytes.size(), nullptr, 0, false, host.real);
    }

    // What the client was sent since the last call, Time included.
    std::vector<W::Message> New(ClientId client)
    {
        server.Flush();
        const auto decoder = decoders.try_emplace(client, W::Direction::Events).first;
        const Bytes& bytes = fake.sent[client];
        size_t& offset = consumed[client];
        std::vector<W::Message> messages;
        while (offset < bytes.size())
        {
            offset += decoder->second.Feed(bytes.data() + offset, bytes.size() - offset);
            for (;;)
            {
                W::Message message;
                const W::DecodeStatus status = decoder->second.Next(&message);
                REQUIRE(status != W::DecodeStatus::Bad);
                if (status == W::DecodeStatus::Need)
                {
                    break;
                }
                messages.push_back(message);
            }
        }
        counted[client] += messages.size();
        return messages;
    }

    // The Advanced answers the Tester has not read yet.
    std::vector<W::Advanced> Answers()
    {
        std::vector<W::Advanced> answers;
        for (const W::Message& message : New(TesterId))
        {
            if (message.opcode == W::Opcode::Advanced)
            {
                answers.push_back(message.body.advanced);
            }
        }
        return answers;
    }

    void Wake()
    {
        round.Tick(host.real);
        round.Finish({}, host.real);
        trail.push_back(server.UiNow());
    }
};

// A client that answers like the toolkit: every event batch is acked with a Wait that carries the
// wake its timers ask for, which is `next` of the last Time it heard.
struct TimedApp
{
    ClientId id;
    std::function<int64_t(int64_t heard)> next;
    bool acks = true;
    std::vector<int64_t> times;
    int frames = 0;

    // True when it sent a Wait.
    bool Answer(TimeRig& rig, bool force = false)
    {
        const std::vector<W::Message> fresh = rig.New(id);
        for (const W::Message& message : fresh)
        {
            times.push_back(message.opcode == W::Opcode::Time ? message.body.time.now_low : -1);
            frames += message.opcode == W::Opcode::Frame ? 1 : 0;
        }
        if ((fresh.empty() && !force) || !acks || !rig.server.HasClient(id))
        {
            return false;
        }
        int64_t heard = 0;
        for (auto at = times.rbegin(); at != times.rend(); ++at)
        {
            if (*at >= 0)
            {
                heard = *at;
                break;
            }
        }
        const int64_t wake = next ? next(heard) : -1;
        const uint64_t at = wake < 0 ? UINT64_MAX : static_cast<uint64_t>(wake);
        rig.Req(id, 0,
                W::Wait{static_cast<uint32_t>(rig.counted[id]), static_cast<uint32_t>(at),
                        static_cast<uint32_t>(at >> 32)});
        return true;
    }

    std::vector<int64_t> Heard() const
    {
        std::vector<int64_t> heard;
        for (const int64_t time : times)
        {
            if (time >= 0)
            {
                heard.push_back(time);
            }
        }
        return heard;
    }
};

// Wakes the compositor until the Tester is answered or nothing moves; returns the answers.
std::vector<W::Advanced> RunAdvance(TimeRig& rig, std::vector<TimedApp*> apps, int limit = 6000)
{
    std::vector<W::Advanced> answers;
    for (int round = 0; round < limit; ++round)
    {
        const bool paced = rig.round.CanPace();
        rig.Wake();
        bool answered = false;
        for (TimedApp* app : apps)
        {
            answered = app->Answer(rig) || answered;
        }
        answers = rig.Answers();
        if (!answers.empty() || (!paced && !answered && !rig.round.CanPace()))
        {
            break;
        }
    }
    return answers;
}

// An app that has joined, been greeted and acked all of it, with a wake `wake` (-1 for none).
TimedApp Quiet(TimeRig& rig, ClientId id, int64_t wake = -1, bool window = false)
{
    rig.Join(id, 1000 + id);
    if (window)
    {
        rig.Window(id, 1, 1);
    }
    TimedApp app;
    app.id = id;
    rig.Wake();
    app.Answer(rig, true);
    if (wake >= 0)
    {
        const auto at = static_cast<uint64_t>(wake);
        rig.Req(id, 0,
                W::Wait{static_cast<uint32_t>(rig.counted[id]), static_cast<uint32_t>(at),
                        static_cast<uint32_t>(at >> 32)});
    }
    return app;
}

} // namespace

TEST_CASE("round T3: held time moves only to a wake, a frame tick or the target", "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp app = Quiet(rig, A, 1300);
    rig.Wake();
    REQUIRE(rig.server.UiNow() == 1000);
    rig.Req(TesterId, 0, W::Advance{1, 1000});
    rig.trail.clear();
    const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].status == W::AdvanceDone);
    CHECK(answers[0].now_low == 2000);
    REQUIRE_FALSE(rig.trail.empty());
    bool wake_seen = false;
    for (const int64_t ui : rig.trail)
    {
        CHECK(ui <= 2000);
        CHECK((ui == 1000 || ui == 1300 || ui == 2000 || ui % FrameGrid == 0));
        wake_seen = wake_seen || ui == 1300;
    }
    CHECK(wake_seen);
    CHECK(rig.trail.back() == 2000);
    CHECK(app.Heard().back() == 1300);
    // The hold stays: nothing moves it without an Advance.
    for (int wake = 0; wake < 5; ++wake)
    {
        rig.host.real += 100;
        rig.Wake();
    }
    CHECK(rig.server.UiNow() == 2000);
}

TEST_CASE("round T4: Done only when every client has acked, none is busy and no frame is due",
          "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp app = Quiet(rig, A, -1, true);
    rig.Wake();
    app.Answer(rig);
    rig.Wake();

    SECTION("a client that acks late holds the advance, and time does not move meanwhile")
    {
        rig.server.SetOutput(801, 600);
        rig.Req(TesterId, 0, W::Advance{1, 100});
        for (int wake = 0; wake < 5; ++wake)
        {
            rig.Wake();
            CHECK(rig.Answers().empty());
            CHECK(rig.server.UiNow() == 1000);
        }
        app.Answer(rig);
        const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
        REQUIRE(answers.size() == 1);
        CHECK(answers[0].status == W::AdvanceDone);
        CHECK(answers[0].now_low == 1100);
    }
    SECTION("a request after the ack ends the quiet again, and the advance reports the work")
    {
        rig.Req(TesterId, 0, W::Advance{1, 100});
        rig.Req(A, 1, W::SetTitle{});
        for (int wake = 0; wake < 3; ++wake)
        {
            rig.Wake();
            CHECK(rig.Answers().empty());
        }
        app.Answer(rig, true);
        const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
        REQUIRE(answers.size() == 1);
        CHECK(answers[0].status == W::AdvanceDone);
        CHECK((answers[0].flags & W::AdvancedWorked) != 0);
    }
    SECTION("a frame that is due at the target is presented before Done, and its Frame is acked")
    {
        rig.Req(TesterId, 0, W::Advance{1, 100});
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Req(A, 1, W::Commit{2});
        app.Answer(rig, true);
        const int presents = rig.host.presents;
        const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
        REQUIRE(answers.size() == 1);
        CHECK(answers[0].status == W::AdvanceDone);
        CHECK(rig.host.presents > presents);
        CHECK(app.frames == 1);
        CHECK(rig.server.AllQuiet());
        CHECK_FALSE(rig.server.NeedsFrame());
    }
    SECTION("an idle advance reports no work")
    {
        rig.Req(TesterId, 0, W::Advance{1, 100});
        const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
        REQUIRE(answers.size() == 1);
        CHECK(answers[0].flags == 0);
    }
}

TEST_CASE("round T8: an advance is bounded in real time and in steps", "[round][time]")
{
    SECTION("a client that never acks ends it with AdvanceStalled naming it, and is then skipped")
    {
        TimeRig rig;
        rig.JoinTester();
        TimedApp app = Quiet(rig, A);
        rig.Wake();
        rig.server.SetOutput(801, 600);
        app.acks = false;
        rig.Req(TesterId, 0, W::Advance{1, 100});
        rig.Wake();
        // A second Advance meanwhile is Busy and changes nothing.
        rig.Req(TesterId, 0, W::Advance{2, 500});
        rig.Wake();
        std::vector<W::Advanced> told = rig.Answers();
        REQUIRE(told.size() == 1);
        CHECK(told[0].serial == 2);
        CHECK(told[0].status == W::AdvanceBusy);
        CHECK(rig.server.CurrentAdvance().serial == 1);
        rig.host.real += AdvanceStallMs - 1;
        rig.Wake();
        CHECK(rig.Answers().empty());
        rig.host.real += 1;
        rig.Wake();
        told = rig.Answers();
        REQUIRE(told.size() == 1);
        CHECK(told[0].serial == 1);
        CHECK(told[0].status == W::AdvanceStalled);
        CHECK(std::string(told[0].app_id) == "test");
        CHECK_FALSE(rig.server.CurrentAdvance().active);
        CHECK(rig.server.UiNow() == 1000);

        rig.Req(TesterId, 0, W::Advance{3, 100});
        const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
        REQUIRE(answers.size() == 1);
        CHECK(answers[0].status == W::AdvanceDone);
        CHECK(answers[0].now_low == 1100);
        // Its next Wait puts it back into the set.
        rig.server.SetOutput(802, 600);
        app.acks = true;
        app.Answer(rig, true);
        CHECK(rig.server.AllQuiet());
    }
    SECTION("a request of a busy client starts the stall limit over")
    {
        TimeRig rig;
        rig.JoinTester();
        TimedApp app = Quiet(rig, A, -1, true);
        rig.Wake();
        rig.server.SetOutput(801, 600);
        app.acks = false;
        rig.Req(TesterId, 0, W::Advance{1, 100});
        rig.Wake();
        rig.host.real += AdvanceStallMs - 100;
        rig.Req(A, 1, W::SetTitle{});
        rig.Wake();
        rig.host.real += 200;
        rig.Wake();
        CHECK(rig.Answers().empty());
        rig.host.real += AdvanceStallMs - 200;
        rig.Wake();
        const std::vector<W::Advanced> told = rig.Answers();
        REQUIRE(told.size() == 1);
        CHECK(told[0].status == W::AdvanceStalled);
    }
    SECTION("a wake one millisecond on, over and over, ends with AdvanceSteps after 4096 steps")
    {
        TimeRig rig;
        rig.JoinTester();
        TimedApp app = Quiet(rig, A, 1001);
        app.next = [](int64_t heard) { return heard + 1; };
        rig.Wake();
        rig.Req(TesterId, 0, W::Advance{1, W::MaxAdvanceMs});
        const std::vector<W::Advanced> answers = RunAdvance(rig, {&app}, 10000);
        REQUIRE(answers.size() == 1);
        CHECK(answers[0].status == W::AdvanceSteps);
        CHECK(std::string(answers[0].app_id) == "test");
        CHECK(answers[0].now_low == 1000 + MaxAdvanceSteps);
        CHECK_FALSE(rig.server.CurrentAdvance().active);
    }
    SECTION("more than MaxAdvanceMs is a BadMessage")
    {
        TimeRig rig;
        rig.JoinTester();
        rig.Req(TesterId, 0, W::Advance{1, W::MaxAdvanceMs + 1});
        rig.Wake();
        CHECK_FALSE(rig.server.HasClient(TesterId));
        CHECK_FALSE(rig.server.TimePacer().Held());
    }
}

TEST_CASE("round T10: while held, pings and the unresponsive mark follow real time", "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp app = Quiet(rig, A, -1, true);
    rig.Req(TesterId, 0, W::Advance{1, 0});
    REQUIRE(RunAdvance(rig, {&app}).size() == 1);
    const int64_t held = rig.server.UiNow();
    int pings = 0;
    for (int second = 0; second < 8; ++second)
    {
        rig.host.real += 1000;
        rig.Wake();
        for (const W::Message& message : rig.New(A))
        {
            pings += message.opcode == W::Opcode::Ping ? 1 : 0;
        }
        app.Answer(rig);
    }
    CHECK(pings >= 1);
    CHECK(rig.server.Unresponsive(A));
    CHECK(rig.server.UiNow() == held);
    CHECK(rig.server.TimePacer().Held());
}

TEST_CASE("round T11: a wake at or before what a client heard is stale and costs one Time",
          "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp app = Quiet(rig, A, 1000);
    rig.Wake();
    REQUIRE(rig.server.NextWake() == -1);
    const size_t before = app.Heard().size();
    rig.Req(TesterId, 0, W::Advance{1, 100});
    rig.trail.clear();
    const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].status == W::AdvanceDone);
    CHECK(answers[0].now_low == 1100);
    CHECK(rig.trail.size() <= 6 + 2);
    CHECK(app.Heard().size() == before + 1);
}

TEST_CASE("round T13: when the Tester ends, ui goes on from its held value at real rate",
          "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    rig.host.real = 2000;
    rig.Wake();
    rig.Req(TesterId, 0, W::Advance{1, 0});
    rig.Wake();
    REQUIRE(rig.server.TimePacer().Held());
    rig.server.SetUiNow(9000);
    rig.Wake();
    CHECK(rig.server.UiNow() == 9000);
    rig.server.ClientGone(TesterId);
    rig.host.real = 2100;
    rig.Wake();
    CHECK_FALSE(rig.server.TimePacer().Held());
    CHECK(rig.server.UiNow() == 9100);
}

TEST_CASE("round T1: ui never goes down through a hold, an advance and the release",
          "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp app = Quiet(rig, A);
    const std::vector<int64_t> reals = {1500, 1200, 3000, 2900};
    int64_t last = 0;
    const auto step = [&](int64_t real)
    {
        rig.host.real = real;
        rig.Wake();
        CHECK(rig.server.UiNow() >= last);
        last = rig.server.UiNow();
    };
    for (const int64_t real : reals)
    {
        step(real);
    }
    rig.Req(TesterId, 0, W::Advance{1, 400});
    REQUIRE(RunAdvance(rig, {&app}).size() == 1);
    last = rig.server.UiNow();
    step(1000);
    CHECK(rig.server.UiNow() == last);
    rig.server.ClientGone(TesterId);
    step(900);
    step(800);
    step(5000);
    CHECK(rig.server.UiNow() >= last);
}

namespace
{

// A hidden window whose thumbnail is shown, that has just been sent a Frame and asks for the next.
struct Thumbnailed
{
    TimeRig& rig;
    TimedApp& app;

    void Show()
    {
        const SurfaceId surface = rig.server.FindSurface(A, 1);
        rig.stage.GetScene().SetVisible(rig.server.NodeOf(surface), false);
        rig.server.SetThumbnailed({surface});
        Ask();
        rig.host.real += 20;
        rig.Wake();
        app.Answer(rig);
        REQUIRE(app.frames == 1);
    }

    void Ask()
    {
        rig.Bare(A, W::Opcode::RequestFrame, 1);
        rig.Req(A, 1, W::Commit{2});
        app.Answer(rig, true);
    }
};

} // namespace

TEST_CASE("round fix: the thumbnail frame throttle is real time, also after a hold ended",
          "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp app = Quiet(rig, A, -1, true);
    rig.Req(TesterId, 0, W::Advance{1, 5000});
    REQUIRE(RunAdvance(rig, {&app}).size() == 1);
    rig.server.ClientGone(TesterId);
    rig.host.real += 20;
    rig.Wake();
    REQUIRE(rig.server.TimePacer().Offset() > 1000);
    Thumbnailed thumbnail{rig, app};
    thumbnail.Show();
    thumbnail.Ask();
    rig.host.real += 20;
    rig.Wake();
    REQUIRE(rig.server.FrameWake() > 0);
    const int32_t timeout = rig.round.Timeout(rig.host.real * 1000);
    CHECK(timeout > 0);
    CHECK(timeout <= ThumbnailFrameInterval);
}

TEST_CASE("round fix: held, a frame owed to a thumbnail is sent before Done", "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp app = Quiet(rig, A, -1, true);
    Thumbnailed thumbnail{rig, app};
    thumbnail.Show();
    thumbnail.Ask();
    rig.Req(TesterId, 0, W::Advance{1, 40});
    const std::vector<W::Advanced> answers = RunAdvance(rig, {&app});
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].status == W::AdvanceDone);
    CHECK(app.frames == 2);
    CHECK((answers[0].flags & W::AdvancedFrameOwed) == 0);
}

TEST_CASE("round fix: output a client's full queue holds back stalls the advance in real time",
          "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    rig.Join(B, 1000 + B);
    rig.Wake();
    rig.fake.capacity[B] = 0;
    rig.server.SetOutput(801, 600);
    rig.Req(TesterId, 0, W::Advance{1, 100});
    rig.Wake();
    REQUIRE(rig.server.OutputPending());
    CHECK(rig.Answers().empty());
    rig.host.real += AdvanceStallMs - 1;
    rig.Wake();
    CHECK(rig.Answers().empty());
    const int32_t timeout = rig.round.Timeout(rig.host.real * 1000);
    CHECK(timeout > 0);
    rig.host.real += 1;
    rig.Wake();
    const std::vector<W::Advanced> answers = rig.Answers();
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].status == W::AdvanceStalled);
    CHECK(std::string(answers[0].app_id) == "test");
    CHECK_FALSE(rig.server.CurrentAdvance().active);
}

TEST_CASE("round fix: a wake set after time reached it gets its Time before Done", "[round][time]")
{
    TimeRig rig;
    rig.JoinTester();
    TimedApp mover = Quiet(rig, A, 1020);
    TimedApp late = Quiet(rig, B);
    rig.Wake();
    rig.Req(TesterId, 0, W::Advance{1, 20});
    for (int wake = 0; wake < 50 && rig.server.UiNow() < 1020; ++wake)
    {
        rig.Wake();
        mover.Answer(rig);
        late.Answer(rig);
    }
    REQUIRE(rig.server.UiNow() == 1020);
    REQUIRE(rig.round.CanPace());
    const auto heard = late.Heard().size();
    const uint64_t at = 1010;
    rig.Req(B, 0,
            W::Wait{static_cast<uint32_t>(rig.counted[B]), static_cast<uint32_t>(at),
                    static_cast<uint32_t>(at >> 32)});
    const std::vector<W::Advanced> answers = RunAdvance(rig, {&mover, &late});
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].status == W::AdvanceDone);
    CHECK(late.Heard().size() == heard + 1);
}

TEST_CASE("round T14: a process id whose grant was revoked is refused Advance when it comes back",
          "[round][time]")
{
    TimeRig rig;
    rig.server.RevokeRole(TesterProcess);
    rig.JoinTester();
    rig.Req(TesterId, 0, W::Advance{1, 1000});
    rig.Wake();
    CHECK(rig.Answers().empty());
    CHECK(rig.server.UiNow() == 1000);
}

TEST_CASE("round T19: idle lock closes the desk once, input and a new period move it, injection does not",
          "[round][idle]")
{
    TimeRig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.SetSession(S::SetSession{2, 1, 1, 0}));
    const auto look = [&rig](uint32_t seconds)
    {
        rig.desk.ShellLooked(W::SetLook{0, 0, 0, 1, 32, 0, seconds});
        rig.round.Settle();
    };
    // Off: never, however long.
    rig.host.real += 3600 * 1000;
    rig.Wake();
    CHECK_FALSE(rig.server.Closed());
    look(60);
    CHECK(rig.round.Timeout(rig.host.real * 1000) <= 60 * 1000);
    rig.host.real += 59 * 1000;
    rig.host.inputs = 1;
    rig.round.ApplyInput();
    rig.host.real += 59 * 1000;
    rig.Wake();
    CHECK_FALSE(rig.server.Closed());
    rig.host.real += 2 * 1000;
    rig.Wake();
    CHECK(rig.server.Closed());
    CHECK(rig.server.TakeLockAsked());
    CHECK_FALSE(rig.server.TakeLockAsked());
    // Off again before the period ends: no lock.
    TimeRig other;
    other.server.SetSessionChannel(true);
    REQUIRE(other.server.SetSession(S::SetSession{2, 1, 1, 0}));
    other.desk.ShellLooked(W::SetLook{0, 0, 0, 1, 32, 0, 60});
    other.round.Settle();
    other.host.real += 30 * 1000;
    other.desk.ShellLooked(W::SetLook{0, 0, 0, 1, 32, 0, 0});
    other.round.Settle();
    other.host.real += 3600 * 1000;
    other.Wake();
    CHECK_FALSE(other.server.Closed());
}

TEST_CASE("round T19: the screen goes black after its period, input wakes it, the lock may come first",
          "[round][idle]")
{
    TimeRig rig;
    rig.server.SetSessionChannel(true);
    REQUIRE(rig.server.SetSession(S::SetSession{2, 1, 1, 0}));
    const uint32_t five = 1U << W::LookScreenOffShift;
    rig.desk.ShellLooked(W::SetLook{0, 0, five, 1, 32, 0, 60});
    rig.round.Settle();
    CHECK_FALSE(rig.round.Blanked());
    rig.host.real += 61 * 1000;
    rig.Wake();
    CHECK(rig.server.Closed());
    CHECK_FALSE(rig.round.Blanked());
    rig.host.real += 250 * 1000;
    rig.Wake();
    CHECK(rig.round.Blanked());
    rig.host.inputs = 1;
    rig.round.ApplyInput();
    CHECK_FALSE(rig.round.Blanked());
    rig.host.real += 200 * 1000;
    rig.Wake();
    CHECK_FALSE(rig.round.Blanked());
    rig.host.real += 101 * 1000;
    rig.Wake();
    CHECK(rig.round.Blanked());
    // Never again: the screen comes back at once.
    rig.desk.ShellLooked(W::SetLook{0, 0, 0, 1, 32, 0, 60});
    rig.round.Settle();
    CHECK_FALSE(rig.round.Blanked());
}

#include <catch2/catch_test_macros.hpp>

#include "../desktop/fake_peer.h"
#include "render_support.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/session/gate.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"
#include "user/ui/application.h"
#include "user/ui/clock.h"
#include "user/ui/clipboard.h"
#include "user/ui/connection_hub.h"
#include "user/ui/controls/label.h"
#include "user/ui/layer_host.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window_host.h"

#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace D = FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;
namespace G = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using FakePeers::FakePeer;

namespace
{

constexpr UI::Size SmallWindow{24, 16};

struct Rig
{
    FakePeer peer;
    D::Connection connection;
    UI::ConnectionHub hub;

    Rig() : connection(&peer), hub(connection)
    {
        REQUIRE(connection.Open("test"));
    }

    // The next event of any host, which must be there.
    UI::HostEvent Next(UI::WindowHost** host)
    {
        UI::HostEvent event;
        REQUIRE(hub.Wait(hub.NowMs(), host, &event));
        return event;
    }

    bool Idle()
    {
        UI::WindowHost* host = nullptr;
        UI::HostEvent event;
        return !hub.Wait(hub.NowMs(), &host, &event);
    }
};

bool Is(UI::Point point, int32_t x, int32_t y)
{
    return point.x == x && point.y == y;
}

bool Draw(UI::SurfaceHost& host, uint32_t color)
{
    G::Surface* surface = host.BeginFrame();
    if (surface == nullptr)
    {
        return false;
    }
    surface->Fill(color);
    host.EndFrame(G::Region(G::Rectangle{0, 0, surface->Width(), surface->Height()}));
    return true;
}

// The popup surfaces the server knows, in the order they were made.
std::vector<uint32_t> PopupSurfaces(const FakePeer& peer)
{
    std::vector<uint32_t> numbers;
    for (const auto& [number, surface] : peer.surfaces)
    {
        if (surface.role == W::RolePopup)
        {
            numbers.push_back(number);
        }
    }
    return numbers;
}

W::SetLayer BarPlacement()
{
    W::SetLayer placement = {};
    placement.layer = W::LayerBar;
    placement.edges = W::EdgeLeft | W::EdgeTop | W::EdgeRight;
    placement.exclusive = 28;
    return placement;
}

} // namespace

TEST_CASE("hub: events go to the host of their surface, in the order they were read", "[hub]")
{
    Rig rig;
    UI::WindowHost a(rig.hub);
    UI::WindowHost b(rig.hub);
    REQUIRE(a.Open(SmallWindow));
    REQUIRE(b.Open({30, 20}));
    const uint32_t sa = a.GetWindow().Number();
    const uint32_t sb = b.GetWindow().Number();
    REQUIRE(sa != sb);

    rig.peer.Say(sa, W::PointerEnter{1, 2});
    rig.peer.Say(sb, W::PointerEnter{3, 4});
    rig.peer.Say(sa, W::PointerMotion{5, 6, 1});
    rig.peer.Say(sb, W::KeyEnter{0});

    UI::WindowHost* host = nullptr;
    UI::HostEvent event = rig.Next(&host);
    CHECK(host == &a);
    CHECK(event.kind == UI::HostEventKind::PointerEnter);
    CHECK(Is(event.position, 1, 2));
    event = rig.Next(&host);
    CHECK(host == &b);
    CHECK(event.kind == UI::HostEventKind::PointerEnter);
    CHECK(Is(event.position, 3, 4));
    event = rig.Next(&host);
    CHECK(host == &a);
    CHECK(event.kind == UI::HostEventKind::PointerMove);
    CHECK(Is(event.position, 5, 6));
    event = rig.Next(&host);
    CHECK(host == &b);
    CHECK(event.kind == UI::HostEventKind::KeyFocus);
    CHECK(rig.Idle());
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("hub: a host's own Wait takes only its events and leaves the others queued", "[hub]")
{
    Rig rig;
    UI::WindowHost a(rig.hub);
    UI::WindowHost b(rig.hub);
    REQUIRE(a.Open(SmallWindow));
    REQUIRE(b.Open(SmallWindow));
    rig.peer.Say(a.GetWindow().Number(), W::PointerEnter{1, 1});
    rig.peer.Say(b.GetWindow().Number(), W::PointerEnter{2, 2});

    UI::HostEvent event;
    REQUIRE(b.Wait(b.NowMs(), &event));
    CHECK(Is(event.position, 2, 2));
    CHECK_FALSE(b.Wait(b.NowMs(), &event));
    UI::WindowHost* host = nullptr;
    event = rig.Next(&host);
    CHECK(host == &a);
    CHECK(Is(event.position, 1, 1));
}

TEST_CASE("hub: a Configure comes first for its surface and is answered once", "[hub]")
{
    Rig rig;
    UI::WindowHost a(rig.hub);
    UI::WindowHost b(rig.hub);
    REQUIRE(a.Open(SmallWindow));
    REQUIRE(b.Open(SmallWindow));
    REQUIRE(Draw(a, 0xFF0000));
    REQUIRE(Draw(b, 0x0000FF));
    const uint32_t sa = a.GetWindow().Number();
    const uint32_t sb = b.GetWindow().Number();

    rig.peer.Say(sa, W::Frame{1});
    rig.peer.Configure(sa, 40, 30);
    rig.peer.Configure(sb, 50, 20);
    const uint32_t serial_b = rig.peer.configure_serial;

    UI::WindowHost* host = nullptr;
    UI::HostEvent event = rig.Next(&host);
    CHECK(host == &a);
    CHECK(event.kind == UI::HostEventKind::Resized);
    CHECK(a.GetSize() == UI::Size{40, 30});
    // a's Frame was read before b's Configure, though a's Configure was handed out ahead of it.
    event = rig.Next(&host);
    CHECK(host == &a);
    CHECK(event.kind == UI::HostEventKind::FrameReady);
    event = rig.Next(&host);
    CHECK(host == &b);
    CHECK(event.kind == UI::HostEventKind::Resized);
    CHECK(b.GetSize() == UI::Size{50, 20});
    CHECK(rig.Idle());
    CHECK(rig.peer.violations.empty());

    // Each surface acknowledges its own serial with its own next picture.
    G::Surface* picture = b.BeginFrame();
    REQUIRE(picture != nullptr);
    CHECK(picture->Width() == 50);
    picture->Fill(1);
    b.EndFrame(G::Region(G::Rectangle{0, 0, 50, 20}));
    CHECK(rig.peer.surfaces.at(sb).last_serial == serial_b);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("hub: a theme change reaches every host and the end of the connection each once", "[hub]")
{
    Rig rig;
    UI::WindowHost a(rig.hub);
    UI::WindowHost b(rig.hub);
    REQUIRE(a.Open(SmallWindow));
    REQUIRE(b.Open(SmallWindow));
    rig.peer.Say(0, W::Theme{6, 0, 0});
    UI::WindowHost* host = nullptr;
    UI::HostEvent first = rig.Next(&host);
    UI::WindowHost* first_host = host;
    UI::HostEvent second = rig.Next(&host);
    CHECK(first.kind == UI::HostEventKind::ThemeChanged);
    CHECK(second.kind == UI::HostEventKind::ThemeChanged);
    CHECK(first.theme == UI::ThemeId::ContrastDark);
    CHECK(first_host != host);

    rig.peer.server_eof = true;
    std::vector<UI::WindowHost*> told;
    UI::HostEvent event;
    while (rig.hub.Wait(rig.hub.NowMs(), &host, &event))
    {
        CHECK(event.kind == UI::HostEventKind::Disconnected);
        told.push_back(host);
    }
    CHECK(told.size() == 2);
    CHECK(rig.hub.Ended());

    // A host made afterwards is told too.
    UI::WindowHost late(rig.hub);
    REQUIRE(late.Wait(late.NowMs(), &event));
    CHECK(event.kind == UI::HostEventKind::Disconnected);
    CHECK_FALSE(late.Wait(late.NowMs(), &event));
}

TEST_CASE("hub: a popup's end reaches the host that opened it, not the other's", "[hub]")
{
    Rig rig;
    UI::WindowHost a(rig.hub);
    UI::WindowHost b(rig.hub);
    REQUIRE(a.Open({200, 120}));
    REQUIRE(b.Open({200, 120}));
    REQUIRE(Draw(a, 1));
    REQUIRE(Draw(b, 2));
    const UI::PopupPlacement placement{{10, 20, 30, 26}, UI::PopupSide::Below, {0, 0, 0, 0}};
    std::unique_ptr<UI::SurfaceHost> popup_a =
        a.OpenPopup(placement, {90, 60}, UI::PopupKind::Popup);
    std::unique_ptr<UI::SurfaceHost> popup_b =
        b.OpenPopup(placement, {90, 60}, UI::PopupKind::Popup);
    REQUIRE(popup_a != nullptr);
    REQUIRE(popup_b != nullptr);
    const std::vector<uint32_t> popups = PopupSurfaces(rig.peer);
    REQUIRE(popups.size() == 2);

    // The server's one popup per client: the second ends the first, which is a's.
    rig.peer.EndPopup(popups[0]);
    UI::WindowHost* host = nullptr;
    UI::HostEvent event = rig.Next(&host);
    CHECK(host == &a);
    CHECK(event.kind == UI::HostEventKind::PopupDone);
    CHECK(event.surface == popup_a.get());
    CHECK(rig.Idle());

    // A pointer event of b's popup names that popup and b.
    rig.peer.Say(popups[1], W::PointerEnter{3, 4});
    event = rig.Next(&host);
    CHECK(host == &b);
    CHECK(event.kind == UI::HostEventKind::PointerEnter);
    CHECK(event.surface == popup_b.get());
    popup_a.reset();
    popup_b.reset();
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("hub: a layer host maps without a Configure and takes its events", "[hub][layer]")
{
    Rig rig;
    UI::LayerHost layer(rig.hub);
    UI::WindowHost window(rig.hub);
    REQUIRE(window.Open(SmallWindow));
    REQUIRE(layer.Open(BarPlacement(), {64, 28}));
    CHECK_FALSE(layer.Open(BarPlacement(), {64, 28}));
    const uint32_t number = layer.GetWindow().Number();
    CHECK(layer.GetSize() == UI::Size{64, 28});
    layer.SetTitle("a layer has no title");

    const auto& server = rig.peer.surfaces.at(number);
    CHECK(server.role == W::RoleLayer);
    CHECK(server.layer_pending);
    G::Surface* picture = layer.BeginFrame();
    REQUIRE(picture != nullptr);
    CHECK(picture->Format() == G::PixelFormat::PremultipliedArgb);
    picture->Fill(0xFF102030);
    layer.EndFrame(G::Region(G::Rectangle{0, 0, 64, 28}));
    CHECK(server.layer_set);
    CHECK(server.layer.exclusive == 28);
    CHECK(server.layer.layer == W::LayerBar);

    rig.peer.Say(number, W::PointerEnter{7, 8});
    UI::WindowHost* host = nullptr;
    UI::HostEvent event = rig.Next(&host);
    CHECK(host == &layer);
    CHECK(event.kind == UI::HostEventKind::PointerEnter);
    CHECK(Is(event.position, 7, 8));

    // The output changed under a layer that spans the width.
    rig.peer.Configure(number, 80, 28);
    event = rig.Next(&host);
    CHECK(host == &layer);
    CHECK(event.kind == UI::HostEventKind::Resized);
    CHECK(layer.GetSize() == UI::Size{80, 28});

    W::SetLayer moved = BarPlacement();
    moved.exclusive = 30;
    const uint32_t commits = server.commits;
    CHECK(layer.Place(moved, true));
    CHECK(server.commits == commits + 1);
    CHECK(server.layer.exclusive == 30);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("hub: a layer host that is destroyed first leaves its surface and popups clean",
          "[hub][layer]")
{
    Rig rig;
    std::unique_ptr<UI::SurfaceHost> popup;
    {
        UI::LayerHost layer(rig.hub);
        REQUIRE(layer.Open(BarPlacement(), {200, 28}));
        REQUIRE(Draw(layer, 1));
        popup = layer.OpenPopup({{10, 20, 30, 26}, UI::PopupSide::Below, {0, 0, 0, 0}}, {90, 60},
                                UI::PopupKind::Popup);
        REQUIRE(popup != nullptr);
    }
    popup.reset();
    CHECK(rig.peer.Count(W::Opcode::DestroySurface) == 2);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("hub: the compositor's requests to the application are handled between events",
          "[hub][application]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    application.SetStill(true);
    int quits = 0;
    std::vector<uint32_t> notified;
    UI::Window* opened = nullptr;
    size_t windows_at_request = 0;
    application.SetOpensWindows(
        [&]
        {
            windows_at_request = application.WindowCount();
            // Opening reads the connection, so it must not run inside a read.
            opened = application.OpenWindow("second", {50, 40});
            opened->AddTimer(100, [&] { opened->Quit(); });
        });
    application.SetQuitRequestedHandler(
        [&]
        {
            ++quits;
            return false;
        });
    application.SetNotifyActivatedHandler([&](uint32_t id) { notified.push_back(id); });
    UI::Window* first = application.OpenWindow("first", {50, 40});
    REQUIRE(first != nullptr);
    REQUIRE(peer.Count(W::Opcode::SetAppFlags) >= 1);
    uint32_t flags = 0;
    for (const W::Message& message : peer.requests)
    {
        if (message.opcode == W::Opcode::SetAppFlags)
        {
            flags = message.body.set_app_flags.flags;
        }
    }
    CHECK(flags == W::AppOpensWindows);

    peer.SayBare(W::Opcode::OpenWindow, 0);
    peer.Say(0, W::NotifyActivated{7});
    peer.SayBare(W::Opcode::QuitRequested, 0);
    first->AddTimer(300, [first] { first->Quit(); });
    application.SetQuitsWithLastWindow(true);
    // Each window quits itself; the program ends with the last.
    application.Run();
    CHECK(windows_at_request == 1);
    CHECK(opened != nullptr);
    CHECK(quits == 1);
    CHECK(peer.Count(W::Opcode::QuitRefuse) == 1);
    CHECK(notified == std::vector<uint32_t>{7});
    CHECK(peer.violations.empty());
}

TEST_CASE("hub: the clock is the connection's until one is set", "[hub][clock]")
{
    class Fixed final : public UI::Clock
    {
    public:
        uint64_t NowMs() override
        {
            return 424242;
        }
    };

    Rig rig;
    CHECK(rig.hub.NowMs() == static_cast<uint64_t>(rig.peer.now));
    rig.peer.now = 2500;
    CHECK(rig.hub.NowMs() == 2500);

    UI::WindowHost host(rig.hub);
    CHECK(host.NowMs() == 2500);

    Fixed fixed;
    rig.hub.SetClock(&fixed);
    CHECK(&rig.hub.GetClock() == &fixed);
    CHECK(rig.hub.NowMs() == 424242);
    CHECK(host.NowMs() == 424242);

    rig.hub.SetClock(nullptr);
    CHECK(rig.hub.NowMs() == 2500);
    CHECK(host.NowMs() == 2500);

    D::Connection other(&rig.peer);
    UI::ConnectionHub custom(other, &fixed);
    CHECK(custom.NowMs() == 424242);
}

namespace
{

// A compositor of a test build says Time before Welcome.
struct TimedRig
{
    static constexpr int64_t Start = 1000;
    FakePeer peer;
    D::Connection connection;
    UI::ConnectionHub hub;

    explicit TimedRig(bool timed = true) : connection(&peer), hub(connection)
    {
        peer.now = 5;
        if (timed)
        {
            peer.SayTime(Start);
        }
        REQUIRE(connection.Open("test"));
        peer.wait_timeouts.clear();
    }
};

constexpr uint64_t None = std::numeric_limits<uint64_t>::max();

} // namespace

TEST_CASE("hub: the compositor's clock is picked only when Time came before Welcome",
          "[hub][clock][time]")
{
    TimedRig timed;
    CHECK(timed.hub.NowMs() == 1000);
    timed.peer.now = 77;
    CHECK(timed.hub.NowMs() == 1000);
    timed.peer.SayTime(1300);
    timed.connection.Dispatch(0);
    CHECK(timed.hub.NowMs() == 1300);
    timed.hub.SetClock(nullptr);
    CHECK(timed.hub.NowMs() == 1300);

    class Fixed final : public UI::Clock
    {
    public:
        uint64_t NowMs() override
        {
            return 9;
        }
    };
    Fixed fixed;
    timed.hub.SetClock(&fixed);
    CHECK(timed.hub.NowMs() == 9);
    D::Connection other(&timed.peer);
    UI::ConnectionHub explicit_clock(other, &fixed);
    CHECK(explicit_clock.NowMs() == 9);

    TimedRig plain(false);
    CHECK(plain.hub.NowMs() == 5);
    plain.peer.SayTime(900);
    plain.connection.Dispatch(0);
    CHECK(plain.hub.NowMs() == 5);
}

TEST_CASE("hub: with the compositor's clock Wait blocks without a timeout unless a timer is due",
          "[hub][clock][time]")
{
    TimedRig rig;
    UI::WindowHost* host = nullptr;
    UI::HostEvent event;
    rig.peer.on_wait = [&]
    {
        rig.hub.Wake();
        rig.peer.spurious_ready = true;
    };

    CHECK_FALSE(rig.hub.Wait(None, &host, &event));
    REQUIRE(rig.peer.wait_timeouts.size() == 1);
    CHECK(rig.peer.wait_timeouts.back() == -1);

    // A deadline ahead is the compositor's to wake at, not a real-time timeout.
    CHECK_FALSE(rig.hub.Wait(rig.hub.NowMs() + 250, &host, &event));
    CHECK(rig.peer.wait_timeouts.back() == -1);

    rig.peer.wait_timeouts.clear();
    rig.peer.on_wait = nullptr;
    CHECK_FALSE(rig.hub.Wait(rig.hub.NowMs(), &host, &event));
    REQUIRE(rig.peer.wait_timeouts.size() == 1);
    CHECK(rig.peer.wait_timeouts.back() == 0);
}

TEST_CASE("hub: a peer clock still blocks on its real-time timeout", "[hub][clock][time]")
{
    TimedRig rig(false);
    UI::WindowHost* host = nullptr;
    UI::HostEvent event;
    CHECK_FALSE(rig.hub.Wait(rig.hub.NowMs() + 250, &host, &event));
    REQUIRE_FALSE(rig.peer.wait_timeouts.empty());
    CHECK(rig.peer.wait_timeouts.front() == 250);
    CHECK(rig.peer.wait_requests.empty());
}

TEST_CASE("hub: Wait tells the compositor only what changed since the last one",
          "[hub][clock][time]")
{
    TimedRig rig;
    UI::WindowHost* host = nullptr;
    UI::HostEvent event;
    int calls = 0;
    rig.peer.on_wait = [&]
    {
        if (++calls == 1)
        {
            rig.peer.SayTime(1010);
            return;
        }
        rig.hub.Wake();
        rig.peer.spurious_ready = true;
    };

    // Time, Welcome, Output and Theme were heard; then one more Time.
    CHECK_FALSE(rig.hub.Wait(None, &host, &event));
    REQUIRE(rig.peer.wait_requests.size() == 2);
    CHECK(rig.peer.wait_requests[0].received == 4);
    CHECK(rig.peer.wait_requests[1].received == 5);
    CHECK(rig.peer.wait_requests[1].wake_low == W::NoWake);

    SECTION("nothing changed: no Wait")
    {
        CHECK_FALSE(rig.hub.Wait(None, &host, &event));
        CHECK(rig.peer.wait_requests.size() == 2);
    }
    SECTION("a new wake")
    {
        rig.hub.SetWake(1500);
        CHECK_FALSE(rig.hub.Wait(None, &host, &event));
        REQUIRE(rig.peer.wait_requests.size() == 3);
        CHECK(rig.peer.wait_requests[2].received == 5);
        CHECK(rig.peer.wait_requests[2].wake_low == 1500);
        CHECK(rig.peer.wait_requests[2].wake_high == 0);
    }
    SECTION("a request was written")
    {
        REQUIRE(rig.connection.SetAppFlags(1));
        CHECK_FALSE(rig.hub.Wait(None, &host, &event));
        CHECK(rig.peer.wait_requests.size() == 3);
    }
    SECTION("a wake already past is not announced")
    {
        rig.hub.SetWake(900);
        CHECK_FALSE(rig.hub.Wait(None, &host, &event));
        CHECK(rig.peer.wait_requests.size() == 2);
    }
}

TEST_CASE("hub: with no handler a request to quit ends the program", "[hub][application]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    REQUIRE(application.OpenWindow("w", {50, 40}) != nullptr);
    peer.SayBare(W::Opcode::QuitRequested, 0);
    CHECK(application.Run() == 0);
    CHECK_FALSE(application.Disconnected());
}

TEST_CASE("hub: a quit handler that says yes ends the program", "[hub][application]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    REQUIRE(application.OpenWindow("w", {50, 40}) != nullptr);
    application.SetQuitRequestedHandler([] { return true; });
    peer.SayBare(W::Opcode::QuitRequested, 0);
    CHECK(application.Run() == 0);
    CHECK(peer.Count(W::Opcode::QuitRefuse) == 0);
}

TEST_CASE("hub: two windows have their own timers and the nearest wakes the loop",
          "[hub][application]")
{
    UITest::UseSystemFonts();
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    application.SetStill(true);
    UI::Window* a = application.OpenWindow("a", {40, 30});
    UI::Window* b = application.OpenWindow("b", {40, 30});
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    std::string order;
    a->AddTimer(200, [&] { order += 'a'; });
    b->AddTimer(100, [&] { order += 'b'; });
    a->AddTimer(300,
                [&, a]
                {
                    order += 'A';
                    a->Quit();
                });
    b->AddTimer(400,
                [&, b]
                {
                    order += 'B';
                    b->Quit();
                });
    CHECK(application.Run() == 0);
    CHECK(order == "baAB");
    CHECK(application.WindowCount() == 0);
    CHECK(peer.Count(W::Opcode::DestroySurface) == 2);
    CHECK(peer.violations.empty());
}

TEST_CASE("hub: pointer events reach the window they are for", "[hub][application]")
{
    UITest::UseSystemFonts();
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    application.SetStill(true);
    UI::Window* a = application.OpenWindow("a", {40, 30});
    UI::Window* b = application.OpenWindow("b", {40, 30});
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    peer.Say(application.HostOf(b)->GetWindow().Number(), W::PointerEnter{5, 5});
    a->AddTimer(300, [a] { a->Quit(); });
    b->AddTimer(300, [b] { b->Quit(); });
    CHECK(application.Run() == 0);
    CHECK(peer.violations.empty());
}

TEST_CASE("hub: closing one window leaves the others", "[hub][application]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    UI::Window* a = application.OpenWindow("a", {40, 30});
    UI::Window* b = application.OpenWindow("b", {40, 30});
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    peer.SayBare(W::Opcode::Close, application.HostOf(a)->GetWindow().Number());
    b->AddTimer(200, [b] { b->Quit(); });
    application.SetQuitsWithLastWindow(true);
    CHECK(application.Run() == 0);
    CHECK(application.WindowCount() == 0);
    CHECK(peer.Count(W::Opcode::DestroySurface) == 2);
    CHECK(peer.violations.empty());
}

TEST_CASE("hub: an application's layer is a layer host and closes like a window",
          "[hub][application][layer]")
{
    UITest::UseSystemFonts();
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    application.SetStill(true);
    UI::Window* bar = application.OpenLayer(BarPlacement(), {64, 28});
    REQUIRE(bar != nullptr);
    CHECK(application.LayerOf(bar) != nullptr);
    UI::Window* window = application.OpenWindow("w", {40, 30});
    REQUIRE(window != nullptr);
    CHECK(application.LayerOf(window) == nullptr);
    W::SetLayer refused = BarPlacement();
    refused.layer = 0;
    CHECK(application.OpenLayer(refused, {64, 28}) == nullptr);
    bar->AddTimer(200, [&, bar] { application.Close(bar); });
    window->AddTimer(400, [window] { window->Quit(); });
    CHECK(application.Run() == 0);
    CHECK(peer.Count(W::Opcode::SetLayer) == 1);
    CHECK(peer.violations.empty());
}

TEST_CASE("hub: an ARGB layer shows nothing where nothing is painted, an opaque one its theme",
          "[hub][application][layer]")
{
    UITest::UseSystemFonts();
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    UI::Window* panel = application.OpenLayer(BarPlacement(), {64, 28});
    UI::Window* bar =
        application.OpenLayer(BarPlacement(), {64, 28}, FeatherOS::Graphics::PixelFormat::Xrgb);
    REQUIRE(panel != nullptr);
    REQUIRE(bar != nullptr);

    FeatherOS::Graphics::Surface clear(64, 28, FeatherOS::Graphics::PixelFormat::PremultipliedArgb);
    FeatherOS::Graphics::Surface opaque(64, 28, FeatherOS::Graphics::PixelFormat::Xrgb);
    REQUIRE(clear.Valid());
    REQUIRE(opaque.Valid());
    clear.Fill(0xff112233);
    opaque.Fill(0);
    panel->GetRoot().Paint(clear, 0);
    bar->GetRoot().Paint(opaque, 0);
    CHECK(clear.Pixels()[0] == 0);
    CHECK((opaque.Pixels()[0] & 0x00ffffff) != 0);
}

namespace
{

W::MenuItem FindItem(const std::vector<W::Message>& requests, uint32_t index, uint32_t serial)
{
    for (const W::Message& message : requests)
    {
        if (message.opcode == W::Opcode::MenuItem && message.body.menu_item.index == index &&
            message.body.menu_item.serial == serial)
        {
            return message.body.menu_item;
        }
    }
    FAIL("no such item sent");
    return {};
}

} // namespace

TEST_CASE("hub: a menu export numbers its rows, flags them and cleans the text", "[hub][menus]")
{
    UI::MenuBarModel model;
    UI::MenuModel* file = model.AddMenu("File\n\x01");
    REQUIRE(file != nullptr);
    file->AddItem("New\twindow", [] {}).shortcut = "Super+N";
    file->AddSeparator();
    file->AddHeader("Recent\x1b[31m");
    UI::MenuItem& off = file->AddItem("Off", [] {});
    off.enabled = false;
    UI::MenuItem& on = file->AddCheckItem("Wrap", true, [] {});
    on.glyph = UI::GlyphId::Check;
    UI::MenuModel* edit = model.AddMenu("Edit");
    edit->AddItem("Undo\xff\xfe", [] {});

    const std::vector<W::MenuItem> items = model.Export(5);
    REQUIRE(items.size() == 8);
    for (size_t index = 0; index < items.size(); ++index)
    {
        CAPTURE(index);
        CHECK(items[index].serial == 5);
        CHECK(items[index].index == index);
        CHECK(W::ValidMenuItem(items[index]));
    }
    CHECK(items[0].menu == 0);
    CHECK(std::string(items[0].text).find('\n') == std::string::npos);
    CHECK(std::string(items[1].text) == "New window\tSuper+N");
    CHECK(items[1].id == 1);
    CHECK(items[1].flags == W::MenuEnabled);
    CHECK(items[2].kind == W::MenuKindSeparator);
    CHECK(items[3].kind == W::MenuKindHeader);
    CHECK(std::string(items[3].text).find('\x1b') == std::string::npos);
    CHECK(items[4].id == 2);
    CHECK(items[4].flags == 0);
    CHECK(items[5].id == 3);
    CHECK(items[5].flags == (W::MenuEnabled | W::MenuCheck | W::MenuChecked));
    CHECK(items[5].glyph == W::GlyphByName("check", 5));
    CHECK(items[6].menu == 0);
    CHECK(items[7].menu == 2);
    CHECK(items[7].id == 4);
    CHECK(model.IdOf(1, 0) == 4);
    CHECK(model.IdOf(0, 1) == 0);
    for (const char* name : {"folder", "trashfull", "error"})
    {
        CAPTURE(name);
        const uint32_t wire = W::GlyphByName(name, std::strlen(name));
        UI::MenuItem item;
        item.glyph = static_cast<UI::GlyphId>(wire - 1);
        CHECK(UI::WireGlyph(item) == wire);
    }
}

TEST_CASE("hub: a submenu row exports as a header with its rows and each can be chosen",
          "[hub][menus]")
{
    UI::MenuBarModel model;
    UI::MenuModel* view = model.AddMenu("View");
    std::string ran;
    UI::MenuModel& sort = view->AddSubmenu("Sort By");
    sort.AddItem("Name", [&ran] { ran += "name;"; });
    sort.AddItem("Size", [&ran] { ran += "size;"; });
    view->AddItem("Refresh", [&ran] { ran += "refresh;"; });

    const std::vector<W::MenuItem> items = model.Export(1);
    REQUIRE(items.size() == 5);
    CHECK(items[1].kind == W::MenuKindHeader);
    CHECK(std::string(items[1].text) == "Sort By");
    CHECK(items[2].id == 1);
    CHECK(items[2].flags == W::MenuEnabled);
    CHECK(std::string(items[2].text) == "  Name");
    CHECK(items[3].id == 2);
    CHECK(items[4].id == 3);
    CHECK(model.Choose(2));
    CHECK(model.Choose(3));
    CHECK(ran == "size;refresh;");
    CHECK(model.IdOf(0, 0) == 0);
    CHECK(model.IdOf(0, 1) == 3);
}

TEST_CASE("hub: a menu export stops at twelve menus and 256 rows with every row valid",
          "[hub][menus]")
{
    UI::MenuBarModel model;
    for (size_t index = 0; index < UI::MenuBarModel::MaxMenus; ++index)
    {
        CHECK(model.AddMenu("M") != nullptr);
    }
    CHECK(model.AddMenu("one more") == nullptr);
    UI::MenuModel& last = model.MenuAt(11);
    for (int index = 0; index < 400; ++index)
    {
        last.AddItem(std::string(200, 'x'), [] {});
    }
    const std::vector<W::MenuItem> items = model.Export(1);
    CHECK(items.size() == UI::MenuBarModel::MaxItems);
    for (const W::MenuItem& item : items)
    {
        CHECK(W::ValidMenuItem(item));
    }
}

TEST_CASE("hub: a choice runs the action of the current list only", "[hub][menus]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    REQUIRE(application.OpenWindow("w", {40, 30}) != nullptr);
    std::string ran;
    UI::MenuBarModel first;
    UI::MenuModel* menu = first.AddMenu("File");
    menu->AddItem("Open", [&] { ran += "open "; });
    menu->AddItem("Off", [&] { ran += "off "; }).enabled = false;
    REQUIRE(application.SetMenus(first));
    const uint32_t old_serial = application.MenuSerial();
    CHECK(old_serial == 1);
    CHECK(peer.Count(W::Opcode::MenuBegin) == 1);
    CHECK(peer.Count(W::Opcode::MenuItem) == 3);
    CHECK(peer.Count(W::Opcode::MenuEnd) == 1);
    CHECK(std::string(FindItem(peer.requests, 1, 1).text) == "Open");

    UI::MenuBarModel second;
    second.AddMenu("View")->AddItem("Zoom", [&] { ran += "zoom "; });
    REQUIRE(application.SetMenus(second));
    CHECK(application.MenuSerial() == 2);

    // The server may still send a choice of the list it replaced, and a choice the list refuses.
    peer.Say(0, W::MenuChosen{old_serial, 1});
    peer.Say(0, W::MenuChosen{2, 1});
    peer.Say(0, W::MenuChosen{2, 99});
    peer.Say(0, W::MenuChosen{3, 1});
    UI::Window* window = application.GetWindow();
    window->AddTimer(100, [window] { window->Quit(); });
    application.SetQuitsWithLastWindow(true);
    CHECK(application.Run() == 0);
    CHECK(ran == "zoom ");
    CHECK(peer.violations.empty());
}

TEST_CASE("hub: the same list sent again keeps its serial, so a choice meanwhile still runs",
          "[hub][menus]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    REQUIRE(application.OpenWindow("w", {40, 30}) != nullptr);
    std::string ran;
    const auto make = [&ran](const char* tag)
    {
        UI::MenuBarModel model;
        model.AddMenu("View")->AddCheckItem("as List", false, [&ran, tag] { ran += tag; });
        return model;
    };
    REQUIRE(application.SetMenus(make("a")));
    REQUIRE(application.SetMenus(make("b")));
    CHECK(application.MenuSerial() == 1);
    CHECK(peer.Count(W::Opcode::MenuBegin) == 1);

    peer.Say(0, W::MenuChosen{1, 1});
    UI::Window* window = application.GetWindow();
    window->AddTimer(100, [window] { window->Quit(); });
    application.SetQuitsWithLastWindow(true);
    CHECK(application.Run() == 0);
    CHECK(ran == "b");
}

TEST_CASE("hub: a disabled row and a row without an action choose nothing", "[hub][menus]")
{
    UI::MenuBarModel model;
    UI::MenuModel* menu = model.AddMenu("File");
    int ran = 0;
    menu->AddItem("Off", [&] { ++ran; }).enabled = false;
    menu->AddItem("None");
    menu->AddItem("On", [&] { ++ran; });
    CHECK_FALSE(model.Choose(1));
    CHECK_FALSE(model.Choose(2));
    CHECK(model.Choose(3));
    CHECK_FALSE(model.Choose(0));
    CHECK_FALSE(model.Choose(4));
    CHECK(ran == 1);
    uint32_t flags = 99;
    CHECK(model.FlagsOf(1, &flags));
    CHECK(flags == 0);
    CHECK_FALSE(model.FlagsOf(9, &flags));
}

TEST_CASE("hub: tips show without the keyboard only when the window asks", "[hub][window_host]")
{
    UITest::UseSystemFonts();
    for (const bool asks : {false, true})
    {
        CAPTURE(asks);
        FakePeer peer;
        D::Connection connection(&peer);
        REQUIRE(connection.Open("test"));
        UI::Application application(connection);
        application.SetStill(true);
        application.SetQuitsWithLastWindow(true);
        UI::Window* bar = application.OpenLayer(BarPlacement(), {200, 28});
        REQUIRE(bar != nullptr);
        bar->SetTooltipsWithoutFocus(asks);
        auto content = std::make_unique<UI::Label>("Item");
        content->SetTip("a tip");
        bar->GetRoot().SetContent(std::move(content));
        // The layer had the keyboard and lost it, then the pointer rests over the label.
        const uint32_t number = application.LayerOf(bar)->GetWindow().Number();
        peer.Say(number, W::KeyEnter{0});
        peer.SayBare(W::Opcode::KeyLeave, number);
        bar->AddTimer(200, [&peer, number] { peer.Say(number, W::PointerEnter{20, 10}); });
        bar->AddTimer(3000, [bar] { bar->Quit(); });
        CHECK(application.Run() == 0);
        CHECK(peer.Count(W::Opcode::PlacePopup) == (asks ? 1 : 0));
        CHECK(peer.violations.empty());
    }
}

TEST_CASE("hub: the gate's note reaches the opens-windows handler once, at the start",
          "[hub][application][note]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    application.SetStill(true);
    application.SetQuitsWithLastWindow(true);
    D::Session::GateLaunch launch;
    launch.note = "cd /home";
    D::Session::SetLaunchedWith(launch);
    std::vector<std::string> notes;
    application.SetOpensWindows([&](std::string_view note) { notes.emplace_back(note); });
    UI::Window* window = application.OpenWindow("w", {50, 40});
    REQUIRE(window != nullptr);
    window->AddTimer(100, [window] { window->Quit(); });
    peer.SayBare(W::Opcode::OpenWindow, 0);
    application.Run();
    D::Session::SetLaunchedWith(D::Session::GateLaunch());
    CHECK(notes == std::vector<std::string>{"cd /home", ""});
    CHECK(peer.violations.empty());
}

TEST_CASE("hub: a copy too large to share is told and shadows only until the keyboard leaves",
          "[hub][application][clipboard]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("w", {200, 150});
    REQUIRE(window != nullptr);
    UI::HostEvent focus;
    focus.kind = UI::HostEventKind::KeyFocus;
    focus.pressed = true;
    window->Dispatch(focus, 0);

    const std::string big(UI::Clipboard::RemoteLimit + 1, 'q');
    UI::Clipboard::Set(big);
    CHECK(window->ToastCount() == 1);
    const std::optional<std::string> here =
        UI::Clipboard::Ask(&application, [](const std::string&) {});
    REQUIRE(here.has_value());
    CHECK(*here == big);

    focus.pressed = false;
    window->Dispatch(focus, 0);
    CHECK_FALSE(UI::Clipboard::Ask(&application, [](const std::string&) {}));
    CHECK(peer.Count(W::Opcode::ClipboardGet) == 1);
    UI::Clipboard::Cancel(&application);
    UI::Clipboard::Clear();
}

TEST_CASE("hub: the clipboard goes out in chunks and an answer reaches the one who asked",
          "[hub][application][clipboard]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("test"));
    UI::Application application(connection);
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("w", {50, 40});
    REQUIRE(window != nullptr);

    const auto chunks = [&](size_t from)
    {
        std::string text;
        uint32_t serial = 0;
        size_t count = 0;
        for (size_t index = from; index < peer.requests.size(); ++index)
        {
            const W::Message& message = peer.requests[index];
            if (message.opcode != W::Opcode::ClipboardSet)
            {
                continue;
            }
            const W::ClipboardSet& chunk = message.body.clipboard_set;
            CHECK(W::ValidClipboardChunk(chunk));
            CHECK((count == 0) == ((chunk.flags & W::ClipboardFirst) != 0));
            CHECK((serial == 0 || serial == chunk.serial));
            serial = chunk.serial;
            text.append(chunk.text, chunk.length);
            ++count;
        }
        return std::make_pair(text, count);
    };

    UI::Clipboard::Set("hello");
    auto [small, small_count] = chunks(0);
    CHECK(small == "hello");
    CHECK(small_count == 1);

    const size_t before = peer.requests.size();
    const std::string big(W::MaxClipboardBytes, 'q');
    UI::Clipboard::Set(big);
    auto [sent, sent_count] = chunks(before);
    CHECK(sent == big);
    CHECK(sent_count ==
          (W::MaxClipboardBytes + W::ClipboardChunkLength - 1) / W::ClipboardChunkLength);
    CHECK(peer.violations.empty());

    const size_t gets = peer.Count(W::Opcode::ClipboardGet);
    std::vector<std::string> pasted;
    CHECK(!UI::Clipboard::Ask(&application,
                              [&](const std::string& text) { pasted.push_back(text); }));
    REQUIRE(peer.Count(W::Opcode::ClipboardGet) == gets + 1);
    uint32_t asked = 0;
    for (const W::Message& message : peer.requests)
    {
        if (message.opcode == W::Opcode::ClipboardGet)
        {
            asked = message.body.clipboard_get.serial;
        }
    }

    const auto say = [&](uint32_t serial, uint32_t flags, const char* text)
    {
        W::ClipboardSet chunk = {};
        chunk.serial = serial;
        chunk.flags = flags;
        chunk.length = static_cast<uint32_t>(strlen(text));
        memcpy(chunk.text, text, chunk.length);
        uint8_t message[W::MaxMessageSize];
        const size_t size = W::EncodeRelayed(0, chunk, message, sizeof(message));
        REQUIRE(size != 0);
        peer.PushRaw(std::vector<uint8_t>(message, message + size));
    };
    say(asked + 1, W::ClipboardFirst | W::ClipboardLast, "unasked");
    say(asked, W::ClipboardFirst, "an ");
    say(asked, W::ClipboardLast, "answer");
    window->AddTimer(100, [window] { window->Quit(); });
    application.SetQuitsWithLastWindow(true);
    application.Run();
    CHECK(pasted == std::vector<std::string>{"an answer"});
    CHECK(UI::Clipboard::Get() == "an answer");
    CHECK(peer.violations.empty());
}

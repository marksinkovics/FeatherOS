#include <catch2/catch_test_macros.hpp>

#include "../desktop/fake_peer.h"
#include "render_support.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"
#include "user/ui/application.h"
#include "user/ui/gallery.h"
#include "user/ui/window_host.h"

#include <cstdint>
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
constexpr uint32_t Red = 0x00FF0000;
constexpr uint32_t Blue = 0x000000FF;
constexpr uint32_t ButtonLeft = 0x110;
constexpr uint32_t ButtonRight = 0x111;

G::Region Whole(const G::Surface& surface)
{
    return G::Region(G::Rectangle{0, 0, surface.Width(), surface.Height()});
}

// A connection to the scripted server with a window host on it.
struct Rig
{
    FakePeer peer;
    std::unique_ptr<D::Connection> connection;
    std::unique_ptr<UI::WindowHost> host;

    explicit Rig(bool with_host = true, UI::Size size = SmallWindow)
    {
        connection = std::make_unique<D::Connection>(&peer);
        REQUIRE(connection->Open("test"));
        if (with_host)
        {
            host = std::make_unique<UI::WindowHost>(*connection);
            REQUIRE(host->Open(size));
        }
    }

    uint32_t Number()
    {
        return host->GetWindow().Number();
    }

    const FakePeer::ServerSurface& Server()
    {
        return peer.surfaces.at(Number());
    }

    // The next event, which must be there.
    UI::HostEvent Next()
    {
        UI::HostEvent event;
        REQUIRE(host->Wait(host->NowMs(), &event));
        return event;
    }

    bool Idle()
    {
        UI::HostEvent event;
        return !host->Wait(host->NowMs(), &event);
    }

    // One frame of one colour over the whole window; false when no buffer was free.
    bool Draw(uint32_t color)
    {
        G::Surface* surface = host->BeginFrame();
        if (surface == nullptr)
        {
            return false;
        }
        surface->Fill(color);
        host->EndFrame(Whole(*surface));
        return true;
    }
};

} // namespace

TEST_CASE("ui window host: the first Configure is acknowledged and the size is the one asked for",
          "[ui][window_host]")
{
    Rig rig;
    CHECK(rig.host->GetSize() == SmallWindow);
    CHECK(rig.Idle());
    CHECK(rig.Server().commits == 0);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: a Configure and a Frame read together give one commit of the new size "
          "with the new serial",
          "[ui][window_host]")
{
    for (const bool configure_first : {true, false})
    {
        CAPTURE(configure_first);
        Rig rig;
        REQUIRE(rig.Draw(Red));
        const uint32_t commits = rig.Server().commits;
        const uint32_t surface = rig.Number();
        if (configure_first)
        {
            rig.peer.Configure(surface, 40, 30);
            rig.peer.Say(surface, W::Frame{5});
        }
        else
        {
            rig.peer.Say(surface, W::Frame{5});
            rig.peer.Configure(surface, 40, 30);
        }
        const uint32_t serial = rig.peer.configure_serial;

        UI::HostEvent event = rig.Next();
        REQUIRE(event.kind == UI::HostEventKind::Resized);
        CHECK(rig.host->GetSize() == UI::Size{40, 30});
        // The toolkit draws nothing between: no commit carries the new serial at the old size.
        CHECK(rig.Server().commits == commits);
        event = rig.Next();
        REQUIRE(event.kind == UI::HostEventKind::FrameReady);
        G::Surface* picture = rig.host->BeginFrame();
        REQUIRE(picture != nullptr);
        CHECK(picture->Width() == 40);
        CHECK(picture->Height() == 30);
        picture->Fill(Blue);
        rig.host->EndFrame(Whole(*picture));
        CHECK(rig.Server().commits == commits + 1);
        CHECK(rig.Server().last_serial == serial);
        CHECK(rig.Server().picture_width == 40);
        CHECK(rig.Idle());
        CHECK(rig.peer.violations.empty());
    }
}

TEST_CASE("ui window host: three Configures give one Resized", "[ui][window_host]")
{
    Rig rig;
    REQUIRE(rig.Draw(Red));
    const uint32_t surface = rig.Number();
    rig.peer.Configure(surface, 30, 20);
    rig.peer.Configure(surface, 31, 21);
    rig.peer.Configure(surface, 32, 22);
    const uint32_t serial = rig.peer.configure_serial;
    CHECK(rig.Next().kind == UI::HostEventKind::Resized);
    CHECK(rig.host->GetSize() == UI::Size{32, 22});
    CHECK(rig.Idle());
    REQUIRE(rig.Draw(Blue));
    CHECK(rig.Server().last_serial == serial);
    CHECK(rig.Server().picture_width == 32);
}

TEST_CASE("ui window host: a Configure of 0x0, of the current size or of one the library refuses "
          "is acknowledged and hands out nothing",
          "[ui][window_host]")
{
    Rig rig;
    REQUIRE(rig.Draw(Red));
    const uint32_t surface = rig.Number();
    const uint32_t commits = rig.Server().commits;

    rig.peer.Configure(surface, 0, 0);
    CHECK(rig.Idle());
    CHECK(rig.Server().last_serial == rig.peer.configure_serial);
    CHECK(rig.Server().commits == commits + 1);

    rig.peer.Configure(surface, 24, 16);
    CHECK(rig.Idle());
    CHECK(rig.Server().last_serial == rig.peer.configure_serial);

    rig.peer.Configure(surface, 100000, 10);
    CHECK(rig.Idle());
    CHECK(rig.host->GetSize() == SmallWindow);
    CHECK(rig.Server().last_serial == rig.peer.configure_serial);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: the first frame request is answered at once, later ones by the "
          "compositor's Frame",
          "[ui][window_host]")
{
    Rig rig;
    rig.host->RequestFrame();
    CHECK(rig.peer.Count(W::Opcode::RequestFrame) == 0);
    CHECK(rig.Next().kind == UI::HostEventKind::FrameReady);
    CHECK(rig.Idle());

    REQUIRE(rig.Draw(Red));
    CHECK(rig.Idle());
    rig.host->RequestFrame();
    CHECK(rig.peer.Count(W::Opcode::RequestFrame) == 1);
    CHECK(rig.Next().kind == UI::HostEventKind::FrameReady);
    CHECK(rig.Idle());
    // A Frame nobody asked for is still a frame.
    rig.peer.Say(rig.Number(), W::Frame{9});
    CHECK(rig.Next().kind == UI::HostEventKind::FrameReady);
}

TEST_CASE("ui window host: a frame holds the last frame's pixels outside its damage",
          "[ui][window_host]")
{
    Rig rig;
    REQUIRE(rig.Draw(Red));
    G::Surface* surface = rig.host->BeginFrame();
    REQUIRE(surface != nullptr);
    CHECK(surface->PixelAt(0, 0) == Red);
    CHECK(surface->PixelAt(23, 15) == Red);
    surface->FillRectangle(0, 0, 4, 4, Blue);
    rig.host->EndFrame(G::Region(G::Rectangle{0, 0, 4, 4}));
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: no free buffer, then a Release", "[ui][window_host]")
{
    Rig rig;
    // Three commits before anything is read leave the compositor holding every buffer.
    REQUIRE(rig.Draw(Red));
    REQUIRE(rig.Draw(Blue));
    REQUIRE(rig.Draw(Red));
    const int64_t before = rig.peer.now;
    CHECK(rig.host->BeginFrame() == nullptr);
    UI::HostEvent event;
    REQUIRE(rig.host->Wait(rig.host->NowMs() + 5000, &event));
    CHECK(event.kind == UI::HostEventKind::FrameReady);
    CHECK(rig.peer.now - before < 100);
    CHECK(rig.host->BeginFrame() != nullptr);
}

TEST_CASE("ui window host: no free buffer and no Release gives a FrameReady after 100 ms",
          "[ui][window_host]")
{
    Rig rig;
    REQUIRE(rig.Draw(Red));
    rig.peer.fail_memory = true;
    const uint64_t start = rig.host->NowMs();
    CHECK(rig.host->BeginFrame() == nullptr);

    UI::HostEvent event;
    CHECK_FALSE(rig.host->Wait(start + 60, &event));
    CHECK(rig.host->NowMs() >= start + 60);
    CHECK(rig.host->NowMs() < start + UI::WindowHost::BufferRetryMs);
    REQUIRE(rig.host->Wait(start + 1000, &event));
    CHECK(event.kind == UI::HostEventKind::FrameReady);
    CHECK(rig.host->NowMs() == start + UI::WindowHost::BufferRetryMs);

    // Still no buffer: the toolkit asks again and waits another 100 ms.
    CHECK(rig.host->BeginFrame() == nullptr);
    CHECK_FALSE(rig.host->Wait(rig.host->NowMs() + 99, &event));
    REQUIRE(rig.host->Wait(rig.host->NowMs() + 1000, &event));
    CHECK(event.kind == UI::HostEventKind::FrameReady);

    rig.peer.fail_memory = false;
    CHECK(rig.host->BeginFrame() != nullptr);
}

TEST_CASE("ui window host: the compositor's theme and the toolkit's pointer shapes", "[ui][window_host]")
{
    Rig rig;
    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    bool still = true;
    REQUIRE(rig.host->CurrentTheme(&theme, &accent, &still));
    CHECK(theme == UI::ThemeId::Airy);
    CHECK(accent == UI::AccentId::Teal);
    CHECK_FALSE(still);

    rig.peer.Say(0, W::Theme{3, 4, W::ThemeFlagReduceMotion});
    UI::HostEvent event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::ThemeChanged);
    CHECK(event.theme == UI::ThemeId::Paper);
    CHECK(event.accent == UI::AccentId::Amber);
    CHECK(event.reduce_motion);
    // Ids the toolkit does not know are not passed on.
    rig.peer.Say(0, W::Theme{8, 0, 0});
    rig.peer.Say(0, W::Theme{0, 8, 0});
    CHECK(rig.Idle());

    struct Mapping
    {
        UI::PointerId id;
        W::PointerShape shape;
    };
    const Mapping table[] = {
        {UI::PointerId::Arrow, W::PointerShape::Arrow},
        {UI::PointerId::Link, W::PointerShape::Link},
        {UI::PointerId::Text, W::PointerShape::Text},
        {UI::PointerId::Working, W::PointerShape::Working},
        {UI::PointerId::Busy, W::PointerShape::Busy},
        {UI::PointerId::Move, W::PointerShape::Move},
        {UI::PointerId::Moving, W::PointerShape::Moving},
        {UI::PointerId::ResizeVertical, W::PointerShape::ResizeVertical},
        {UI::PointerId::ResizeHorizontal, W::PointerShape::ResizeHorizontal},
        {UI::PointerId::ResizeNwse, W::PointerShape::ResizeNwse},
        {UI::PointerId::ResizeNesw, W::PointerShape::ResizeNesw},
        {UI::PointerId::NotAllowed, W::PointerShape::NotAllowed},
        {UI::PointerId::Precise, W::PointerShape::Precise},
    };
    for (const Mapping& mapping : table)
    {
        rig.host->SetPointerShape(mapping.id);
        const W::Message& sent = rig.peer.requests.back();
        REQUIRE(sent.opcode == W::Opcode::SetPointer);
        CHECK(sent.body.set_pointer.shape == static_cast<uint32_t>(mapping.shape));
    }
    rig.host->SetTitle("hello");
    CHECK(rig.peer.requests.back().opcode == W::Opcode::SetTitle);
}

TEST_CASE("ui window host: pointer, key and close events", "[ui][window_host]")
{
    Rig rig;
    const uint32_t surface = rig.Number();

    rig.peer.Say(surface, W::PointerEnter{5, 6});
    UI::HostEvent event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerEnter);
    CHECK(event.position.x == 5);
    CHECK(event.position.y == 6);
    CHECK(event.surface == nullptr);

    rig.peer.Say(surface, W::PointerMotion{7, 8, 100});
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerMove);
    CHECK(event.position.x == 7);
    CHECK(event.position.y == 8);

    rig.peer.Say(surface, W::PointerButton{ButtonRight, 1, 101, 0x21});
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerButton);
    CHECK(event.button == UI::Button::Right);
    CHECK(event.pressed);
    // The wire's button carries no position: the pointer's last.
    CHECK(event.position.x == 7);
    CHECK(event.position.y == 8);
    // The wire's modifier bits the toolkit does not know are cut.
    CHECK(event.modifiers == 1);
    rig.peer.Say(surface, W::PointerButton{ButtonLeft, 0, 102, 0});
    event = rig.Next();
    CHECK(event.button == UI::Button::Left);
    CHECK_FALSE(event.pressed);
    // The side button is the toolkit's back button, as BTN_BACK is.
    rig.peer.Say(surface, W::PointerButton{0x113, 1, 103, 0});
    event = rig.Next();
    CHECK(event.button == UI::Button::Back);
    CHECK(event.pressed);
    rig.peer.Say(surface, W::PointerButton{0x116, 0, 104, 0});
    event = rig.Next();
    CHECK(event.button == UI::Button::Back);
    CHECK_FALSE(event.pressed);
    // A button the toolkit has no name for is dropped, its release too.
    rig.peer.Say(surface, W::PointerButton{0x117, 1, 103, 0});
    rig.peer.Say(surface, W::PointerButton{0x117, 0, 104, 0});
    CHECK(rig.Idle());

    // Notches count up on the wire and down in the toolkit.
    rig.peer.Say(surface, W::PointerScroll{2, 3, 105});
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerScroll);
    CHECK(event.scroll_x == 2);
    CHECK(event.scroll_y == -3);
    CHECK(event.position.x == 7);
    CHECK(event.position.y == 8);
    rig.peer.Say(surface, W::PointerScroll{0, INT32_MIN, 106});
    CHECK(rig.Next().scroll_y == INT32_MAX);

    rig.peer.SayBare(W::Opcode::PointerLeave, surface);
    CHECK(rig.Next().kind == UI::HostEventKind::PointerLeave);

    rig.peer.Say(surface, W::KeyEnter{2});
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::KeyFocus);
    CHECK(event.pressed);
    rig.peer.Say(surface, W::Key{30, W::KeyPress, 2, 107});
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::Key);
    CHECK(event.key.code == 30);
    CHECK(event.key.action == UI::KeyAction::Press);
    CHECK(event.key.modifiers == 2);
    rig.peer.Say(surface, W::Key{30, W::KeyRepeat, 0, 108});
    CHECK(rig.Next().key.action == UI::KeyAction::Repeat);
    rig.peer.Say(surface, W::Key{30, W::KeyRelease, 0, 109});
    CHECK(rig.Next().key.action == UI::KeyAction::Release);
    rig.peer.Say(surface, W::Key{0x10000, W::KeyPress, 0, 110});
    CHECK(rig.Idle());
    rig.peer.SayBare(W::Opcode::KeyLeave, surface);
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::KeyFocus);
    CHECK_FALSE(event.pressed);

    rig.peer.SayBare(W::Opcode::Close, surface);
    CHECK(rig.Next().kind == UI::HostEventKind::CloseRequested);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: pointer events carry the modifiers last heard", "[ui][window_host]")
{
    Rig rig;
    const uint32_t surface = rig.Number();
    rig.peer.Say(surface, W::Key{42, W::KeyPress, 1, 1});
    rig.Next();
    rig.peer.Say(surface, W::PointerMotion{1, 1, 2});
    CHECK(rig.Next().modifiers == 1);
    rig.peer.Say(surface, W::KeyEnter{4});
    rig.Next();
    rig.peer.Say(surface, W::PointerScroll{0, 1, 3});
    CHECK(rig.Next().modifiers == 4);
}

TEST_CASE("ui window host: events come in the order they were sent, a frame after them",
          "[ui][window_host]")
{
    Rig rig;
    REQUIRE(rig.Draw(Red));
    const uint32_t surface = rig.Number();
    rig.peer.Say(surface, W::Frame{1});
    rig.peer.Say(surface, W::PointerMotion{1, 1, 1});
    rig.peer.Say(surface, W::PointerMotion{2, 2, 2});
    CHECK(rig.Next().position.x == 1);
    CHECK(rig.Next().position.x == 2);
    CHECK(rig.Next().kind == UI::HostEventKind::FrameReady);
    CHECK(rig.Idle());
}

TEST_CASE("ui window host: the end of the connection is one event, then Wait gives nothing",
          "[ui][window_host]")
{
    Rig rig;
    rig.peer.server_eof = true;
    CHECK(rig.Next().kind == UI::HostEventKind::Disconnected);
    CHECK(rig.Idle());
    CHECK(rig.Idle());
    CHECK(rig.peer.hung_waits == 0);
}

TEST_CASE("ui window host: events for another window are not the host's", "[ui][window_host]")
{
    Rig rig;
    rig.peer.Say(rig.Number() + 100, W::PointerMotion{1, 1, 1});
    CHECK(rig.Idle());
}

TEST_CASE("ui window host: a window the library cannot make is not opened", "[ui][window_host]")
{
    Rig rig(false);
    UI::WindowHost host(*rig.connection);
    CHECK_FALSE(host.Open({0, 10}));
    CHECK_FALSE(host.Open({100000, 10}));
    CHECK(host.Open({10, 10}));
}

TEST_CASE("ui window host: Open fails when the connection ends before the first Configure",
          "[ui][window_host]")
{
    Rig rig(false);
    rig.peer.fail_reads = true;
    UI::WindowHost host(*rig.connection);
    CHECK_FALSE(host.Open({10, 10}));
}

TEST_CASE("ui application: closing the window ends the program only when it opted out",
          "[ui][window_host][application]")
{
    UITest::UseSystemFonts();
    for (const bool opted_out : {false, true})
    {
        CAPTURE(opted_out);
        Rig rig(false);
        UI::Application application(*rig.connection);
        application.SetQuitsWithLastWindow(opted_out);
        UI::Window* window = application.OpenWindow("t", {200, 120});
        REQUIRE(window != nullptr);
        UI::BuildGallery(*window, {});
        const uint32_t surface = application.GetHost()->GetWindow().Number();
        rig.peer.SayBare(W::Opcode::Close, surface);
        if (!opted_out)
        {
            // It outlives the window and waits for another; only the compositor going ends it.
            rig.peer.rejoin = FeatherOS::Desktop::Peer::Rejoin::Never;
            rig.peer.server_eof = true;
        }
        const int result = application.Run();
        CHECK(application.GetWindow() == nullptr);
        CHECK(result == (opted_out ? 0 : 1));
        CHECK(application.Disconnected() == !opted_out);
        if (opted_out)
        {
            CHECK(rig.peer.Count(W::Opcode::DestroySurface) == 1);
        }
        CHECK(rig.peer.violations.empty());
    }
}

TEST_CASE("ui application: a window that has drawn its page asks for nothing more",
          "[ui][window_host][application]")
{
    UITest::UseSystemFonts();
    Rig rig(false);
    UI::Application application(*rig.connection);
    application.SetQuitsWithLastWindow(true);
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("t", {300, 200});
    REQUIRE(window != nullptr);
    UI::BuildGallery(*window, {});
    UI::Window* const opened = window;
    window->AddTimer(500, [opened] { opened->Quit(); });
    CHECK(application.Run() == 0);
    // One commit with the picture, no frame request without damage, an animation or a layout.
    CHECK(rig.peer.Count(W::Opcode::Commit) == 1);
    CHECK(rig.peer.Count(W::Opcode::RequestFrame) == 0);
    CHECK(rig.peer.Count(W::Opcode::Attach) == 1);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui application: a click on a button of the page prints its line",
          "[ui][window_host][application]")
{
    UITest::UseSystemFonts();
    Rig rig(false);
    UI::Application application(*rig.connection);
    application.SetQuitsWithLastWindow(true);
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("t", UI::GalleryWindowSize);
    REQUIRE(window != nullptr);
    std::vector<std::string> lines;
    UI::GalleryOptions options;
    options.log = [&lines](const std::string& line) { lines.push_back(line); };
    UI::BuildGallery(*window, options);
    const uint32_t surface = application.GetHost()->GetWindow().Number();
    // The middle of the Primary button, wherever the page puts it.
    window->GetRoot().Layout();
    UI::Widget* primary = window->GetRoot().Content()->Find(UI::Role::Button, "Primary");
    REQUIRE(primary != nullptr);
    UI::Rectangle area = primary->Bounds();
    for (const UI::Widget* parent = primary->Parent(); parent != nullptr; parent = parent->Parent())
    {
        area.x += parent->Bounds().x;
        area.y += parent->Bounds().y;
    }
    const int32_t X = area.x + area.width / 2;
    const int32_t Y = area.y + area.height / 2;
    rig.peer.Say(surface, W::PointerEnter{X, Y});
    rig.peer.Say(surface, W::PointerMotion{X, Y, 1});
    rig.peer.Say(surface, W::PointerButton{ButtonLeft, 1, 2, 0});
    rig.peer.Say(surface, W::PointerButton{ButtonLeft, 0, 3, 0});
    window->AddTimer(300, [window] { window->Quit(); });
    CHECK(application.Run() == 0);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "focus Button Primary");
    CHECK(lines[1] == "activated Primary");
}

TEST_CASE("ui window host: a popup is a popup surface placed before its first commit",
          "[ui][window_host][popup]")
{
    Rig rig(true, {200, 120});
    REQUIRE(rig.Draw(Red));
    CHECK(rig.host->OutputSize() == UI::Size{640, 480});
    const UI::PopupPlacement placement{{10, 20, 30, 26}, UI::PopupSide::Below, {4, 5, 6, 7}};
    std::unique_ptr<UI::SurfaceHost> popup =
        rig.host->OpenPopup(placement, {90, 60}, UI::PopupKind::Popup);
    REQUIRE(popup != nullptr);
    CHECK(popup->GetSize() == UI::Size{90, 60});

    // The surface before it exists nowhere else: the only one that is not the window's.
    uint32_t number = 0;
    for (const auto& [id, surface] : rig.peer.surfaces)
    {
        if (id != rig.Number())
        {
            number = id;
        }
    }
    REQUIRE(number != 0);
    const auto& server = rig.peer.surfaces.at(number);
    CHECK(server.role == W::RolePopup);
    CHECK(server.placed);
    CHECK(server.place.parent == rig.Number());
    CHECK(server.place.anchor_x == 10);
    CHECK(server.place.anchor_y == 20);
    CHECK(server.place.anchor_width == 30);
    CHECK(server.place.anchor_height == 26);
    CHECK(server.place.side == 1);
    CHECK(server.place.margin_left == 4);
    CHECK(server.place.margin_top == 5);
    CHECK(server.place.margin_right == 6);
    CHECK(server.place.margin_bottom == 7);
    CHECK(server.commits == 0);

    G::Surface* picture = popup->BeginFrame();
    REQUIRE(picture != nullptr);
    CHECK(picture->Format() == G::PixelFormat::PremultipliedArgb);
    picture->Fill(0xFF102030);
    popup->EndFrame(Whole(*picture));
    CHECK(server.commits == 1);

    popup.reset();
    CHECK(rig.peer.surfaces.count(number) == 0);
    CHECK(rig.peer.violations.empty());

    const UI::PopupPlacement tip{{10, 20, 30, 26}, UI::PopupSide::Above, {0, 0, 0, 0}};
    popup = rig.host->OpenPopup(tip, {40, 20}, UI::PopupKind::Tooltip);
    REQUIRE(popup != nullptr);
    bool found = false;
    for (const auto& [id, surface] : rig.peer.surfaces)
    {
        found = found || (id != rig.Number() && surface.role == W::RoleTooltip &&
                          surface.place.side == 4);
    }
    CHECK(found);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: a popup before the window has drawn, or of no size, is refused",
          "[ui][window_host][popup]")
{
    Rig rig(true, {200, 120});
    const UI::PopupPlacement placement{{10, 20, 30, 26}, UI::PopupSide::Below, {0, 0, 0, 0}};
    CHECK(rig.host->OpenPopup(placement, {90, 60}, UI::PopupKind::Popup) == nullptr);
    REQUIRE(rig.Draw(Red));
    CHECK(rig.host->OpenPopup(placement, {0, 60}, UI::PopupKind::Popup) == nullptr);
    CHECK(rig.host->OpenPopup(placement, {90, 60}, UI::PopupKind::Popup) != nullptr);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: a popup's pointer events name its surface, the window's name none",
          "[ui][window_host][popup]")
{
    Rig rig(true, {200, 120});
    REQUIRE(rig.Draw(Red));
    const UI::PopupPlacement placement{{10, 20, 30, 26}, UI::PopupSide::Below, {0, 0, 0, 0}};
    std::unique_ptr<UI::SurfaceHost> popup =
        rig.host->OpenPopup(placement, {90, 60}, UI::PopupKind::Popup);
    REQUIRE(popup != nullptr);
    uint32_t number = 0;
    for (const auto& [id, surface] : rig.peer.surfaces)
    {
        number = id != rig.Number() ? id : number;
    }
    rig.peer.Say(number, W::PointerEnter{11, 12});
    UI::HostEvent event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerEnter);
    CHECK(event.surface == popup.get());
    CHECK(event.position.x == 11);
    CHECK(event.position.y == 12);
    rig.peer.Say(rig.Number(), W::PointerEnter{3, 4});
    event = rig.Next();
    CHECK(event.surface == nullptr);
    CHECK(event.position.x == 3);
    // A button carries the position of that surface's own last motion.
    rig.peer.Say(number, W::PointerMotion{21, 22, 1});
    CHECK(rig.Next().position.x == 21);
    rig.peer.Say(number, W::PointerButton{ButtonLeft, 1, 2, 0x2});
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerButton);
    CHECK(event.surface == popup.get());
    CHECK(event.pressed);
    CHECK(event.position.x == 21);
    CHECK(event.position.y == 22);
    CHECK(event.modifiers == 0x2);
    rig.peer.Say(rig.Number(), W::PointerButton{ButtonLeft, 1, 3, 0});
    event = rig.Next();
    CHECK(event.surface == nullptr);
    CHECK(event.position.x == 3);
    rig.peer.Say(number, W::PointerScroll{0, 1, 4});
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerScroll);
    CHECK(event.surface == popup.get());
    CHECK(event.scroll_y == -1);
    rig.peer.SayBare(W::Opcode::PointerLeave, number);
    event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PointerLeave);
    CHECK(event.surface == popup.get());
    // Keys are the window's alone: a popup is given none.
    rig.peer.Say(number, W::Key{30, W::KeyPress, 0, 5});
    CHECK(rig.Idle());
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: PopupDone names the popup, and nothing more is sent for it",
          "[ui][window_host][popup]")
{
    Rig rig(true, {200, 120});
    REQUIRE(rig.Draw(Red));
    const UI::PopupPlacement placement{{10, 20, 30, 26}, UI::PopupSide::Below, {0, 0, 0, 0}};
    std::unique_ptr<UI::SurfaceHost> popup =
        rig.host->OpenPopup(placement, {90, 60}, UI::PopupKind::Popup);
    REQUIRE(popup != nullptr);
    G::Surface* picture = popup->BeginFrame();
    REQUIRE(picture != nullptr);
    popup->EndFrame(Whole(*picture));
    uint32_t number = 0;
    for (const auto& [id, surface] : rig.peer.surfaces)
    {
        number = id != rig.Number() ? id : number;
    }
    rig.peer.EndPopup(number);
    UI::HostEvent event = rig.Next();
    CHECK(event.kind == UI::HostEventKind::PopupDone);
    CHECK(event.surface == popup.get());
    // Drawing after it gives no buffer and sends nothing the server would object to.
    CHECK(popup->BeginFrame() == nullptr);
    popup.reset();
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui window host: a popup with no free buffer gets the window's FrameReady after a Release",
          "[ui][window_host][popup]")
{
    Rig rig(true, {200, 120});
    REQUIRE(rig.Draw(Red));
    const UI::PopupPlacement placement{{10, 20, 30, 26}, UI::PopupSide::Below, {0, 0, 0, 0}};
    std::unique_ptr<UI::SurfaceHost> popup =
        rig.host->OpenPopup(placement, {90, 60}, UI::PopupKind::Popup);
    REQUIRE(popup != nullptr);
    for (int round = 0; round < 3; ++round)
    {
        G::Surface* picture = popup->BeginFrame();
        REQUIRE(picture != nullptr);
        popup->EndFrame(Whole(*picture));
    }
    CHECK(popup->BeginFrame() == nullptr);
    UI::HostEvent event;
    REQUIRE(rig.host->Wait(rig.host->NowMs() + 5000, &event));
    CHECK(event.kind == UI::HostEventKind::FrameReady);
    CHECK(event.surface == nullptr);
    CHECK(popup->BeginFrame() != nullptr);
}

TEST_CASE("ui window host: destroying the host with a popup open leaves nothing behind",
          "[ui][window_host][popup]")
{
    Rig rig(true, {200, 120});
    REQUIRE(rig.Draw(Red));
    const UI::PopupPlacement placement{{10, 20, 30, 26}, UI::PopupSide::Below, {0, 0, 0, 0}};
    std::unique_ptr<UI::SurfaceHost> popup =
        rig.host->OpenPopup(placement, {90, 60}, UI::PopupKind::Popup);
    REQUIRE(popup != nullptr);
    rig.host.reset();
    // The surface host outlives the window host that made it, and is safe to destroy.
    popup.reset();
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui application: the compositor's theme at the start and when it changes",
          "[ui][window_host][application]")
{
    UITest::UseSystemFonts();
    Rig rig(false);
    UI::Application application(*rig.connection);
    UI::Window* window = application.OpenWindow("t", {200, 120});
    REQUIRE(window != nullptr);
    CHECK(window->GetRoot().GetTheme().id == UI::ThemeId::Airy);
    CHECK_FALSE(window->ReduceMotion());

    application.SetQuitsWithLastWindow(true);
    application.SetStill(true);
    rig.peer.Say(0, W::Theme{6, 0, 0});
    UI::ThemeId seen = UI::ThemeId::Dusk;
    bool still = false;
    window->AddTimer(300, [window, &seen, &still] {
        seen = window->GetRoot().GetTheme().id;
        still = window->ReduceMotion();
        window->Quit();
    });
    CHECK(application.Run() == 0);
    CHECK(seen == UI::ThemeId::ContrastDark);
    // --still holds motion down whatever the compositor's flags say.
    CHECK(still);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui application: a failed window leaves none and the ninth is refused",
          "[ui][window_host][application]")
{
    Rig rig(false);
    UI::Application application(*rig.connection);
    CHECK(application.OpenWindow("t", {0, 0}) == nullptr);
    CHECK(application.GetWindow() == nullptr);
    for (size_t index = 0; index < UI::Application::MaxWindows; ++index)
    {
        CAPTURE(index);
        CHECK(application.OpenWindow("t", {50, 50}) != nullptr);
    }
    CHECK(application.WindowCount() == UI::Application::MaxWindows);
    CHECK(application.OpenWindow("u", {50, 50}) == nullptr);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("ui application: the end of the connection ends Run", "[ui][window_host][application]")
{
    Rig rig(false);
    UI::Application application(*rig.connection);
    REQUIRE(application.OpenWindow("t", {50, 50}) != nullptr);
    rig.peer.rejoin = FeatherOS::Desktop::Peer::Rejoin::Never;
    rig.peer.server_eof = true;
    CHECK(application.Run() == 1);
    CHECK(application.Disconnected());
    CHECK(application.GetWindow() == nullptr);
}

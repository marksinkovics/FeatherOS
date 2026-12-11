#include <catch2/catch_test_macros.hpp>

#include "fake_peer.h"

#include "libc/include/featheros/framebuffer.h"
#include "user/desktop/client/window_display.h"
#include "user/desktop/compositor/seat.h"
#include "user/graphics/display.h"
#include "user/graphics/surface.h"

#include <cstdint>
#include <memory>

using namespace FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;
namespace G = FeatherOS::Graphics;
using FakePeers::FakePeer;

namespace
{

static_assert(ModShift == FB_MOD_SHIFT && ModControl == FB_MOD_CONTROL && ModAlt == FB_MOD_ALT &&
                  ModSuper == FB_MOD_SUPER,
              "the compositor forwards the kernel's modifier bits");

struct Rig
{
    FakePeer* peer;
    std::unique_ptr<WindowDisplayBackend> backend;

    Rig()
    {
        auto owned = std::make_unique<FakePeer>();
        peer = owned.get();
        backend = std::make_unique<WindowDisplayBackend>(std::move(owned), "featherfall");
    }

    uint32_t Surface() const
    {
        REQUIRE_FALSE(peer->surfaces.empty());
        return peer->surfaces.begin()->first;
    }

    // The compositor answers the full-screen request once it has the first buffer.
    void AnswerFullscreen(uint32_t width = 640, uint32_t height = 480)
    {
        peer->on_wait = [this, width, height]
        {
            for (const W::Message& message : peer->requests)
            {
                if (message.opcode == W::Opcode::SetFullscreen && message.body.set_fullscreen.on != 0 &&
                    !answered)
                {
                    answered = true;
                    peer->Configure(Surface(), width, height, W::StateFullscreen | W::StateFocused);
                }
            }
        };
    }

    G::Status Open(int32_t* width, int32_t* height)
    {
        uint32_t console = 99;
        const G::Status status = backend->Open(width, height, &console);
        CHECK(console == 0);
        return status;
    }

    bool answered = false;
};

} // namespace

TEST_CASE("window display: open makes a full-screen window of the output's size (T30)",
          "[display][window-display]")
{
    Rig rig;
    rig.AnswerFullscreen();
    int32_t width = 0;
    int32_t height = 0;
    REQUIRE(rig.Open(&width, &height) == G::Status::Ok);
    CHECK(width == 640);
    CHECK(height == 480);
    CHECK(rig.backend->Start(0) == G::Status::Ok);
    bool title = false;
    bool full = false;
    for (const W::Message& message : rig.peer->requests)
    {
        title = title || (message.opcode == W::Opcode::SetTitle &&
                          std::string(message.body.set_title.title) == "featherfall");
        full = full || (message.opcode == W::Opcode::SetFullscreen && message.body.set_fullscreen.on == 1);
        if (message.opcode == W::Opcode::Hello)
        {
            CHECK(std::string(message.body.hello.app_id) == "featherfall");
        }
    }
    CHECK(title);
    CHECK(full);
    CHECK(rig.peer->violations.empty());
}

TEST_CASE("window display: a compositor that never answers leaves a windowed game", "[display][window-display]")
{
    Rig rig;
    int32_t width = 0;
    int32_t height = 0;
    REQUIRE(rig.Open(&width, &height) == G::Status::Ok);
    CHECK(width == 640);
    CHECK(height == 480);
    CHECK(rig.peer->now >= 1000 + WindowDisplayBackend::FullscreenWaitMs);
}

TEST_CASE("window display: a full-screen size other than the output's is taken", "[display][window-display]")
{
    Rig rig;
    rig.AnswerFullscreen(320, 200);
    int32_t width = 0;
    int32_t height = 0;
    REQUIRE(rig.Open(&width, &height) == G::Status::Ok);
    CHECK(width == 320);
    CHECK(height == 200);
    CHECK(rig.peer->violations.empty());
}

TEST_CASE("window display: present copies exactly the rectangles told (T30)",
          "[display][window-display]")
{
    Rig rig;
    rig.AnswerFullscreen(64, 48);
    int32_t width = 0;
    int32_t height = 0;
    REQUIRE(rig.Open(&width, &height) == G::Status::Ok);
    G::Surface screen(width, height);
    screen.Fill(0x00112233);
    const G::Rectangle first[] = {{0, 0, 64, 48}};
    REQUIRE(rig.backend->Present(screen, first, 1) == G::Status::Ok);
    rig.peer->Configure(rig.Surface(), 64, 48, W::StateFullscreen);
    screen.FillRectangle(5, 6, 10, 4, 0x00ABCDEF);
    screen.FillRectangle(40, 30, 3, 3, 0x00FEDCBA);
    const G::Rectangle areas[] = {{5, 6, 10, 4}, {40, 30, 3, 3}};
    REQUIRE(rig.backend->Present(screen, areas, 2) == G::Status::Ok);
    const auto& surface = rig.peer->surfaces.at(rig.Surface());
    REQUIRE(surface.picture.size() == 64U * 48U);
    CHECK(surface.picture[6 * 64 + 5] == 0x00ABCDEF);
    CHECK(surface.picture[9 * 64 + 14] == 0x00ABCDEF);
    CHECK(surface.picture[10 * 64 + 5] == 0x00112233);
    CHECK(surface.picture[30 * 64 + 40] == 0x00FEDCBA);
    CHECK(surface.picture[32 * 64 + 42] == 0x00FEDCBA);
    CHECK(surface.picture[0] == 0x00112233);
    CHECK(rig.peer->violations.empty());
}

TEST_CASE("window display: keys keep the wire's codes, focus is Shown and Hidden (T30)",
          "[display][window-display]")
{
    Rig rig;
    rig.AnswerFullscreen();
    int32_t width = 0;
    int32_t height = 0;
    REQUIRE(rig.Open(&width, &height) == G::Status::Ok);
    const uint32_t surface = rig.Surface();
    G::Event event = {};
    CHECK(rig.backend->WaitEvent(0, &event) == G::Status::Timeout);

    rig.peer->Say(surface, W::KeyEnter{FB_MOD_SHIFT});
    rig.peer->Say(surface, W::Key{105, W::KeyPress, FB_MOD_CONTROL, 11});
    rig.peer->Say(surface, W::Key{105, W::KeyRepeat, FB_MOD_CONTROL, 12});
    rig.peer->Say(surface, W::Key{105, W::KeyRelease, 0, 13});
    rig.peer->SayBare(W::Opcode::KeyLeave, surface);

    REQUIRE(rig.backend->WaitEvent(0, &event) == G::Status::Ok);
    CHECK(event.kind == G::EventKind::Shown);
    REQUIRE(rig.backend->WaitEvent(0, &event) == G::Status::Ok);
    CHECK(event.kind == G::EventKind::Press);
    CHECK(event.code == 105);
    CHECK(event.modifiers == FB_MOD_CONTROL);
    CHECK(event.time_ms == 11);
    REQUIRE(rig.backend->WaitEvent(0, &event) == G::Status::Ok);
    CHECK(event.kind == G::EventKind::Repeat);
    REQUIRE(rig.backend->WaitEvent(0, &event) == G::Status::Ok);
    CHECK(event.kind == G::EventKind::Release);
    CHECK(event.time_ms == 13);
    REQUIRE(rig.backend->WaitEvent(0, &event) == G::Status::Ok);
    CHECK(event.kind == G::EventKind::Hidden);
    CHECK(rig.backend->WaitEvent(0, &event) == G::Status::Timeout);
    uint32_t dropped = 5;
    CHECK(rig.backend->DroppedEvents(&dropped) == G::Status::Ok);
    CHECK(dropped == 0);
}

TEST_CASE("window display: a closed window is a read failure and a present failure",
          "[display][window-display]")
{
    Rig rig;
    rig.AnswerFullscreen();
    int32_t width = 0;
    int32_t height = 0;
    REQUIRE(rig.Open(&width, &height) == G::Status::Ok);

    SECTION("a close request")
    {
        rig.peer->SayBare(W::Opcode::Close, rig.Surface());
        G::Event event = {};
        CHECK(rig.backend->WaitEvent(0, &event) == G::Status::ReadFailed);
        CHECK(rig.backend->Error() != 0);
        G::Surface screen(width, height);
        const G::Rectangle area[] = {{0, 0, 1, 1}};
        CHECK(rig.backend->Present(screen, area, 1) == G::Status::PresentFailed);
    }
    SECTION("the server going away")
    {
        rig.peer->server_eof = true;
        G::Event event = {};
        CHECK(rig.backend->WaitEvent(0, &event) == G::Status::ReadFailed);
    }
}

#include <catch2/catch_test_macros.hpp>

#include "fake_peer.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/client/peer.h"
#include "user/desktop/client/popup.h"
#include "user/desktop/client/window.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;
namespace G = FeatherOS::Graphics;

namespace
{

using namespace FakePeers;

constexpr uint32_t Window0Width = 24;
constexpr uint32_t Window0Height = 16;

class Events final : public Listener
{
public:
    std::vector<std::string> log;
    int disconnects = 0;
    DisconnectReason reason = DisconnectReason::None;
    uint32_t code = 0;
    std::string text;
    std::function<void(Window*)> on_frame;
    std::function<void()> on_disconnected;
    std::function<void(Window*, uint32_t, uint32_t, uint32_t, uint32_t)> on_configure;
    std::function<void()> on_output;
    std::function<void(Window*)> on_popup_done;
    std::function<void(Window*)> on_release;
    uint32_t last_width = 0;
    uint32_t last_height = 0;

    void OnOutput(uint32_t, uint32_t, uint32_t) override
    {
        log.push_back("output");
        if (on_output)
        {
            on_output();
        }
    }
    void OnTheme(uint32_t, uint32_t, uint32_t) override { log.push_back("theme"); }
    void OnConfigure(Window* window, uint32_t serial, uint32_t width, uint32_t height,
                     uint32_t state) override
    {
        log.push_back("configure " + std::to_string(serial));
        last_width = width;
        last_height = height;
        if (on_configure)
        {
            on_configure(window, serial, width, height, state);
        }
    }
    void OnCloseRequest(Window*) override { log.push_back("close"); }
    void OnPopupDone(Window* popup) override
    {
        log.push_back("popup done");
        if (on_popup_done)
        {
            on_popup_done(popup);
        }
    }
    void OnFrame(Window* window, uint32_t) override
    {
        log.push_back("frame");
        if (on_frame)
        {
            on_frame(window);
        }
    }
    void OnRelease(Window* window) override
    {
        log.push_back("release");
        if (on_release)
        {
            on_release(window);
        }
    }
    void OnPointerMotion(Window*, int32_t x, int32_t y, uint32_t) override
    {
        log.push_back("motion " + std::to_string(x) + " " + std::to_string(y));
    }
    void OnPointerButton(Window*, uint32_t button, bool pressed, uint32_t, uint32_t) override
    {
        log.push_back("button " + std::to_string(button) + (pressed ? " down" : " up"));
    }
    void OnKey(Window*, uint32_t code, uint32_t kind, uint32_t, uint32_t) override
    {
        log.push_back("key " + std::to_string(code) + " " + std::to_string(kind));
    }
    void OnDisconnected(DisconnectReason why, uint32_t why_code, const char* why_text) override
    {
        ++disconnects;
        reason = why;
        code = why_code;
        text = why_text;
        if (on_disconnected)
        {
            on_disconnected();
        }
    }
};

struct Rig
{
    FakePeer peer;
    Events events;
    std::unique_ptr<Connection> connection;

    explicit Rig(bool open = true)
    {
        connection = std::make_unique<Connection>(&peer);
        connection->SetListener(&events);
        if (open)
        {
            REQUIRE(connection->Open("test"));
        }
    }

    void Settle()
    {
        for (int i = 0; i < 100 && connection->Dispatch(0) > 0; ++i)
        {
        }
    }

    bool Make(Window* window, uint32_t width = Window0Width, uint32_t height = Window0Height,
              G::PixelFormat format = G::PixelFormat::Xrgb)
    {
        if (!window->Create(connection.get(), width, height, format))
        {
            return false;
        }
        Settle();
        return true;
    }
};

G::Region Whole(uint32_t width, uint32_t height)
{
    return G::Region(G::Rectangle{0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height)});
}

bool Draw(Window* window, uint32_t color, const G::Rectangle& part)
{
    G::Region stale;
    G::Surface* surface = window->BeginDraw(&stale);
    if (surface == nullptr)
    {
        return false;
    }
    surface->FillRectangle(part.x, part.y, part.width, part.height, color);
    return window->EndDraw(G::Region(part));
}

} // namespace

TEST_CASE("client: open, the limits and the events that follow Welcome", "[desktop][client]")
{
    Rig rig;
    REQUIRE(rig.connection->Connected());
    CHECK(rig.connection->OutputWidth() == 640);
    CHECK(rig.connection->OutputHeight() == 480);
    CHECK(rig.connection->Theme() == 1);
    CHECK(rig.connection->Limits().max_buffers == W::MaxBuffersPerClient);
    CHECK(rig.events.log == std::vector<std::string>{"output", "theme"});
    REQUIRE(rig.peer.requests.size() == 1);
    CHECK(rig.peer.requests[0].opcode == W::Opcode::Hello);
    CHECK(rig.peer.requests[0].body.hello.magic == W::Magic);
    CHECK(std::string(rig.peer.requests[0].body.hello.app_id) == "test");
    CHECK_FALSE(rig.connection->Open("again"));
}

TEST_CASE("client: Open times out without a Welcome", "[desktop][client]")
{
    Rig rig(false);
    rig.peer.answer_hello = false;
    CHECK_FALSE(rig.connection->Open("test", 300));
    CHECK(rig.events.disconnects == 1);
    CHECK(rig.events.reason == DisconnectReason::Timeout);
    CHECK(rig.peer.closed_by_client);
    CHECK(rig.peer.now >= 1300);
}

TEST_CASE("client: a Welcome with another version or a zero limit ends the connection",
          "[desktop][client]")
{
    SECTION("version")
    {
        Rig rig(false);
        rig.peer.welcome.version = W::Version + 1;
        CHECK_FALSE(rig.connection->Open("test"));
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("zero buffers")
    {
        Rig rig(false);
        rig.peer.welcome.max_buffers = 0;
        CHECK_FALSE(rig.connection->Open("test"));
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("larger limits are cut to ours")
    {
        Rig rig(false);
        rig.peer.welcome.max_buffer_side = 0xFFFFFFFF;
        rig.peer.welcome.max_buffer_pixels = 0xFFFFFFFF;
        rig.peer.welcome.max_buffers = 1000;
        REQUIRE(rig.connection->Open("test"));
        CHECK(rig.connection->Limits().max_buffer_side == W::MaxBufferSide);
        CHECK(rig.connection->Limits().max_buffer_pixels == W::MaxBufferPixels);
        CHECK(rig.connection->Limits().max_buffers == W::MaxBuffersPerClient);
    }
}

TEST_CASE("client: window sizes are checked before any memory is made", "[desktop][client]")
{
    Rig rig;
    Window window;
    CHECK_FALSE(window.Create(rig.connection.get(), 0, 10));
    CHECK_FALSE(window.Create(rig.connection.get(), 10, 0));
    CHECK_FALSE(window.Create(rig.connection.get(), W::MaxBufferSide + 1, 10));
    CHECK_FALSE(window.Create(rig.connection.get(), 0xFFFFFFFF, 0xFFFFFFFF));
    CHECK_FALSE(window.Create(rig.connection.get(), 65536, 65536));
    // 4096 x 4096 is 64 MiB: one buffer fits the client's 64 MiB, but a window needs two, so the
    // largest is 32 MiB (4096 x 2048); one row more is refused.
    CHECK_FALSE(window.Create(rig.connection.get(), 4096, 4096));
    CHECK_FALSE(window.Create(rig.connection.get(), 4096, 2049));
    CHECK(window.Create(rig.connection.get(), 4096, 2048));
    CHECK_FALSE(window.Resize(0, 5));
    CHECK_FALSE(window.Resize(0xFFFFFFFF, 0xFFFFFFFF));
    CHECK_FALSE(window.Resize(4096, 4097));
    CHECK_FALSE(window.Resize(4096, 4096));
    CHECK_FALSE(window.Resize(4096, 2049));
    CHECK(window.Resize(4096, 2048));
    CHECK(rig.peer.mappings.empty());
    CHECK(rig.peer.descriptors.empty());
}

TEST_CASE("client: a window's two buffers must fit the mapped bytes, to the byte", "[desktop][client]")
{
    // 10 x 10 is 400 bytes, two of them 800: the whole of what the server allows.
    Rig rig(false);
    rig.peer.welcome.max_mapped_bytes = 800;
    REQUIRE(rig.connection->Open("test"));
    Window window;
    CHECK_FALSE(window.Create(rig.connection.get(), 11, 10));
    CHECK_FALSE(window.Create(rig.connection.get(), 10, 11));
    REQUIRE(window.Create(rig.connection.get(), 10, 10));
    CHECK_FALSE(window.Resize(11, 10));
    CHECK_FALSE(window.Resize(10, 11));
    CHECK(window.Resize(10, 10));
    CHECK(window.Resize(5, 5));
    CHECK(window.Resize(10, 10));
    Rig tight(false);
    tight.peer.welcome.max_mapped_bytes = 799;
    REQUIRE(tight.connection->Open("test"));
    Window other;
    CHECK_FALSE(other.Create(tight.connection.get(), 10, 10));
    CHECK(other.Create(tight.connection.get(), 9, 10));
}

TEST_CASE("client: a window needs a connection that is open and a free surface", "[desktop][client]")
{
    Rig closed(false);
    Window early;
    CHECK_FALSE(early.Create(closed.connection.get(), 10, 10));

    Rig rig;
    std::vector<std::unique_ptr<Window>> windows;
    for (uint32_t i = 0; i < W::MaxSurfacesPerClient; ++i)
    {
        windows.push_back(std::make_unique<Window>());
        REQUIRE(windows.back()->Create(rig.connection.get(), 8, 8));
    }
    Window extra;
    CHECK_FALSE(extra.Create(rig.connection.get(), 8, 8));
    windows.pop_back();
    CHECK(extra.Create(rig.connection.get(), 8, 8));
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: buffer choice", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    CHECK(window.Configured());

    G::Region stale;
    G::Surface* first = window.BeginDraw(&stale);
    REQUIRE(first != nullptr);
    CHECK(window.BufferCount() == 1);
    CHECK(stale == Whole(Window0Width, Window0Height));
    CHECK(first->Width() == static_cast<int32_t>(Window0Width));
    first->Fill(0x111111);
    REQUIRE(window.EndDraw(Whole(Window0Width, Window0Height)));

    // The first is held and its release not yet read: a second is made, then a third.
    G::Surface* second = window.BeginDraw(&stale);
    REQUIRE(second != nullptr);
    CHECK(second != first);
    REQUIRE(window.EndDraw(G::Region(G::Rectangle{0, 0, 4, 4})));
    G::Surface* third = window.BeginDraw(&stale);
    REQUIRE(third != nullptr);
    CHECK(window.BufferCount() == 3);
    REQUIRE(window.EndDraw(G::Region(G::Rectangle{4, 4, 4, 4})));
    // All three held as far as the client has read: none beyond.
    CHECK(window.BeginDraw(&stale) == nullptr);
    CHECK(window.BufferCount() == 3);

    // The server released the first two; reading it makes them free again and no fourth is made.
    CHECK(rig.connection->Dispatch(0) > 0);
    G::Surface* again = window.BeginDraw(&stale);
    REQUIRE(again != nullptr);
    CHECK(window.BufferCount() == 3);
    CHECK(again == first); // the oldest first
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: two buffers are enough when releases are read between draws", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    for (int i = 0; i < 20; ++i)
    {
        REQUIRE(Draw(&window, 0xFF0000U + static_cast<uint32_t>(i), G::Rectangle{0, 0, 8, 8}));
        rig.Settle();
    }
    CHECK(window.BufferCount() == 2);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: BeginDraw twice and EndDraw without BeginDraw", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    CHECK_FALSE(window.EndDraw(Whole(Window0Width, Window0Height)));
    CHECK(rig.peer.Count(W::Opcode::Commit) == 0);

    G::Region first_stale;
    G::Surface* first = window.BeginDraw(&first_stale);
    REQUIRE(first != nullptr);
    first->Fill(0x123456);
    const uint32_t number = window.DrawingBuffer();
    CHECK(number != 0);
    G::Region second_stale;
    G::Surface* second = window.BeginDraw(&second_stale);
    CHECK(second == first);
    CHECK(second_stale == first_stale);
    CHECK(first->PixelAt(0, 0) == 0x123456);
    CHECK(window.BufferCount() == 1);
    CHECK(rig.peer.Count(W::Opcode::Attach) == 0);

    // A draw that is never ended ends with the window: nothing leaks
    window.Destroy();
    CHECK(rig.peer.mappings.empty());
    CHECK(rig.peer.descriptors.empty());
    CHECK(rig.peer.buffers.empty());
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: EndDraw with empty damage commits nothing and keeps the picture",
          "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 0xAA0000, G::Rectangle{0, 0, 24, 16}));
    rig.Settle();
    const size_t commits = rig.peer.Count(W::Opcode::Commit);

    G::Region stale;
    G::Surface* surface = window.BeginDraw(&stale);
    REQUIRE(surface != nullptr);
    CHECK(stale == Whole(Window0Width, Window0Height)); // a second buffer, never drawn
    CHECK(surface->PixelAt(5, 5) == 0xAA0000);          // copied from the newest
    CHECK(window.EndDraw(G::Region()));
    CHECK(window.EndDraw(G::Region()) == false);
    CHECK(rig.peer.Count(W::Opcode::Commit) == commits);

    // Damage outside the buffer is empty too
    surface = window.BeginDraw(&stale);
    REQUIRE(surface != nullptr);
    CHECK(stale.Empty()); // it holds the newest picture already
    CHECK(window.EndDraw(G::Region(G::Rectangle{100, 100, 5, 5})));
    CHECK(rig.peer.Count(W::Opcode::Commit) == commits);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: a frame is asked for with the next commit or alone", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    G::Region stale;
    REQUIRE(window.BeginDraw(&stale) != nullptr);
    CHECK(window.RequestFrame());
    CHECK(rig.peer.Count(W::Opcode::RequestFrame) == 0); // with the commit
    REQUIRE(window.EndDraw(Whole(Window0Width, Window0Height)));
    CHECK(rig.peer.Count(W::Opcode::RequestFrame) == 1);
    rig.Settle();
    CHECK(rig.events.log.back() == "frame");

    CHECK(window.RequestFrame()); // no draw: its own commit
    CHECK(rig.peer.Count(W::Opcode::RequestFrame) == 2);
    CHECK(rig.peer.Count(W::Opcode::Commit) == 2);
    rig.Settle();
    CHECK(rig.peer.violations.empty());
}

// The stale region and the picture, against a full redraw, over random edits

namespace
{

struct Editor
{
    Rig* rig;
    Window* window;
    std::mt19937 random;
    std::vector<uint32_t> model;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t color = 1;
    int draws = 0;
    uint32_t max_buffers_seen = 0;

    uint32_t Next() { return random(); }

    uint32_t Pixel() { return 0xFF000000U | (color++ * 2654435761U); }

    void Step(int dispatch_percent, bool resizes, bool empty_damage_allowed)
    {
        if (resizes && Next() % 11 == 0)
        {
            const uint32_t new_width = 1 + Next() % 40;
            const uint32_t new_height = 1 + Next() % 30;
            REQUIRE(window->Resize(new_width, new_height));
        }
        if (static_cast<int>(Next() % 100) < dispatch_percent)
        {
            rig->connection->Dispatch(0);
        }
        G::Region stale;
        G::Surface* surface = window->BeginDraw(&stale);
        if (surface == nullptr)
        {
            // Every buffer held as far as the client has read: reading the releases frees two.
            rig->connection->Dispatch(0);
            surface = window->BeginDraw(&stale);
        }
        REQUIRE(surface != nullptr);
        max_buffers_seen = std::max(max_buffers_seen, window->BufferCount());
        REQUIRE(window->BufferCount() <= Window::MaxBuffers);

        // Never a buffer the server holds
        const FakePeer::ServerBuffer* held = rig->peer.BufferOf(surface->Pixels());
        REQUIRE(held != nullptr);
        for (const auto& entry : rig->peer.buffers)
        {
            if (&entry.second == held)
            {
                REQUIRE_FALSE(entry.second.current);
                REQUIRE(rig->peer.ClientKnowsFree(entry.first));
            }
        }

        const bool fresh = static_cast<uint32_t>(surface->Width()) != width ||
                           static_cast<uint32_t>(surface->Height()) != height || draws == 0;
        G::Region damage;
        if (fresh)
        {
            width = static_cast<uint32_t>(surface->Width());
            height = static_cast<uint32_t>(surface->Height());
            REQUIRE(stale == Whole(width, height));
            model.assign(static_cast<size_t>(width) * height, 0);
            for (uint32_t i = 0; i < model.size(); ++i)
            {
                model[i] = Pixel();
                surface->Pixels()[i] = model[i];
            }
            damage = Whole(width, height);
        }
        else
        {
            // The surface already shows the whole of the last committed picture
            for (uint32_t i = 0; i < model.size(); ++i)
            {
                REQUIRE(surface->Pixels()[i] == model[i]);
            }
            const uint32_t edits = Next() % 4;
            for (uint32_t edit = 0; edit < edits; ++edit)
            {
                const int32_t x = static_cast<int32_t>(Next() % width);
                const int32_t y = static_cast<int32_t>(Next() % height);
                const int32_t w = 1 + static_cast<int32_t>(Next() % (width - x));
                const int32_t h = 1 + static_cast<int32_t>(Next() % (height - y));
                const uint32_t value = Pixel();
                for (int32_t row = y; row < y + h; ++row)
                {
                    for (int32_t col = x; col < x + w; ++col)
                    {
                        surface->Pixels()[row * width + col] = value;
                        model[row * width + col] = value;
                    }
                }
                damage.Add(G::Rectangle{x, y, w, h});
            }
            if (Next() % 5 == 0)
            {
                // More damage than was drawn is allowed, and so are rectangles off the edge
                damage.Add(G::Rectangle{static_cast<int32_t>(Next() % width) - 3,
                                        static_cast<int32_t>(Next() % height) - 3, 7, 5});
            }
            if (!empty_damage_allowed && damage.Empty())
            {
                damage.Add(G::Rectangle{0, 0, 1, 1});
            }
        }
        if (Next() % 7 == 0)
        {
            REQUIRE(window->BeginDraw(&stale) == surface);
        }
        REQUIRE(window->EndDraw(damage));
        ++draws;
        const FakePeer::ServerSurface& shown = rig->peer.surfaces.at(window->Number());
        REQUIRE(shown.picture_width == width);
        REQUIRE(shown.picture_height == height);
        REQUIRE(shown.picture == model);
    }
};

void RunEdits(uint32_t seed, int steps, int dispatch_percent, bool resizes,
              uint32_t* max_buffers)
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window, 17, 11));
    Editor editor{&rig, &window, std::mt19937(seed), {}, 0, 0, 1, 0, 0};
    for (int step = 0; step < steps; ++step)
    {
        editor.Step(dispatch_percent, resizes, true);
    }
    CHECK(rig.peer.violations.empty());
    *max_buffers = editor.max_buffers_seen;
    window.Destroy();
    CHECK(rig.peer.mappings.empty());
    CHECK(rig.peer.descriptors.empty());
    CHECK(rig.peer.buffers.empty());
    CHECK(rig.peer.bad_closes == 0);
    CHECK(rig.peer.bad_unmaps == 0);
}

} // namespace

TEST_CASE("client: the stale region with two buffers against a full redraw", "[desktop][client]")
{
    for (uint32_t seed = 1; seed <= 12; ++seed)
    {
        uint32_t most = 0;
        RunEdits(seed, 400, 100, false, &most);
        CHECK(most == 2);
    }
}

TEST_CASE("client: the stale region with three buffers against a full redraw", "[desktop][client]")
{
    bool three = false;
    for (uint32_t seed = 1; seed <= 12; ++seed)
    {
        uint32_t most = 0;
        RunEdits(seed, 400, 40, false, &most);
        three = three || most == 3;
        CHECK(most >= 2);
    }
    CHECK(three);
}

TEST_CASE("client: no release is read for a long time", "[desktop][client]")
{
    // Three buffers held, then the releases arrive in one read: the oldest picture is up to
    // three commits behind
    for (uint32_t seed = 1; seed <= 6; ++seed)
    {
        uint32_t most = 0;
        RunEdits(seed, 400, 5, false, &most);
        CHECK(most == 3);
    }
}

TEST_CASE("client: the stale region survives resizes", "[desktop][client]")
{
    for (uint32_t seed = 1; seed <= 12; ++seed)
    {
        uint32_t most = 0;
        RunEdits(seed, 500, 60, true, &most);
        CHECK(most <= 3);
    }
}

TEST_CASE("client: resize destroys the old buffers when the new size is drawn", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 0x112233, G::Rectangle{0, 0, 24, 16}));
    REQUIRE(Draw(&window, 0x223344, G::Rectangle{0, 0, 24, 16}));
    rig.Settle();
    CHECK(window.BufferCount() == 2);
    CHECK(rig.peer.Count(W::Opcode::DestroyBuffer) == 0);

    CHECK(window.Resize(30, 20));
    CHECK(window.Width() == 30);
    // Nothing changes until the next draw
    CHECK(rig.peer.Count(W::Opcode::DestroyBuffer) == 0);
    CHECK(window.BufferCount() == 2);

    G::Region stale;
    G::Surface* surface = window.BeginDraw(&stale);
    REQUIRE(surface != nullptr);
    CHECK(surface->Width() == 30);
    CHECK(surface->Height() == 20);
    CHECK(stale == Whole(30, 20));
    CHECK(rig.peer.Count(W::Opcode::DestroyBuffer) == 2);
    // The server still shows the old one: its mapping stays until the new size is committed, and
    // the client counts it until then
    CHECK(window.BufferCount() == 2); // the new one and the one the server shows
    CHECK(rig.peer.LiveServerBuffers() == 2);
    surface->Fill(0x445566);
    REQUIRE(window.EndDraw(Whole(30, 20)));
    CHECK(window.BufferCount() == 1);
    CHECK(rig.peer.LiveServerBuffers() == 1);
    const auto& shown = rig.peer.surfaces.at(window.Number());
    CHECK(shown.picture_width == 30);
    CHECK(shown.picture[0] == 0x445566);
    CHECK(rig.peer.violations.empty());
    rig.Settle(); // the Release of a destroyed buffer is not sent, and one in flight is ignored
}

TEST_CASE("client: a resize between BeginDraw and EndDraw keeps the draw's size", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    G::Region stale;
    G::Surface* surface = window.BeginDraw(&stale);
    REQUIRE(surface != nullptr);
    surface->Fill(0x777777);
    CHECK(window.Resize(10, 10));
    CHECK(window.BeginDraw(&stale) == surface); // still the draw in progress
    CHECK(surface->Width() == static_cast<int32_t>(Window0Width));
    REQUIRE(window.EndDraw(Whole(Window0Width, Window0Height)));
    CHECK(rig.peer.surfaces.at(window.Number()).picture_width == Window0Width);
    surface = window.BeginDraw(&stale);
    REQUIRE(surface != nullptr);
    CHECK(surface->Width() == 10);
    CHECK(window.EndDraw(Whole(10, 10)));
    CHECK(rig.peer.surfaces.at(window.Number()).picture_width == 10);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: a Configure that is read but not acknowledged is in no commit",
          "[desktop][client][acknowledge]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    CHECK(window.ConfigureSerial() == 1);
    const auto& surface = rig.peer.surfaces.at(window.Number());
    G::Region stale;
    REQUIRE(window.BeginDraw(&stale) != nullptr);
    rig.peer.Configure(window.Number(), 50, 40, W::StateFocused);
    rig.Settle();
    CHECK(window.ConfigureSerial() == 2);
    CHECK(window.ConfiguredWidth() == 50);
    CHECK(window.ConfiguredState() == W::StateFocused);
    CHECK(rig.events.last_width == 50);
    REQUIRE(window.EndDraw(Whole(Window0Width, Window0Height)));
    CHECK(surface.last_serial == 0);
    REQUIRE(Draw(&window, 0x010101, G::Rectangle{0, 0, 2, 2}));
    CHECK(surface.last_serial == 0);
    CHECK(window.RequestFrame());
    CHECK(surface.last_serial == 0);

    // What the server sends as a size is passed on and never used as one
    rig.peer.Configure(window.Number(), 0xFFFFFFFF, 0xFFFFFFFF);
    rig.Settle();
    CHECK(rig.events.last_width == 0xFFFFFFFF);
    CHECK(window.Width() == Window0Width);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: Acknowledge refuses a serial never received and ignores a lower one",
          "[desktop][client][acknowledge]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    const auto& surface = rig.peer.surfaces.at(window.Number());
    CHECK_FALSE(window.Acknowledge(2));
    CHECK_FALSE(window.Acknowledge(0xFFFFFFFF));
    // Nothing drawn yet: there is no size to acknowledge in a commit of its own
    CHECK(window.Acknowledge(1));
    CHECK(surface.commits == 0);
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    CHECK(surface.last_serial == 1);

    rig.peer.Configure(window.Number(), 0, 0);
    rig.Settle();
    CHECK(window.ConfigureSerial() == 2);
    CHECK_FALSE(window.Acknowledge(3));
    const uint32_t commits = surface.commits;
    CHECK(window.Acknowledge(1)); // lower than the acknowledged one: nothing changes
    CHECK(window.Acknowledge(0));
    CHECK(surface.commits == commits);
    CHECK(window.Acknowledge(2)); // a program that keeps its size need not draw
    CHECK(surface.commits == commits + 1);
    CHECK(surface.last_serial == 2);
    CHECK(window.Acknowledge(2));
    CHECK(surface.commits == commits + 1);
    CHECK(rig.peer.violations.empty());

    window.Destroy();
    CHECK_FALSE(window.Acknowledge(1));
}

TEST_CASE("client: a draw begun before the acknowledgement keeps its serial while a resize is "
          "pending",
          "[desktop][client][acknowledge]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    const auto& surface = rig.peer.surfaces.at(window.Number());
    REQUIRE(window.Acknowledge(1));
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    CHECK(surface.last_serial == 1);

    SECTION("a resize is pending: the draw is of the old size")
    {
        G::Region stale;
        REQUIRE(window.BeginDraw(&stale) != nullptr);
        rig.peer.Configure(window.Number(), 30, 20);
        rig.Settle();
        CHECK(window.Resize(30, 20));
        CHECK(window.Acknowledge(2));
        const uint32_t commits = surface.commits;
        REQUIRE(window.EndDraw(Whole(4, 4)));
        CHECK(surface.commits == commits + 1);
        CHECK(surface.last_serial == 1);
        // The next draw is of the new size and carries the acknowledgement
        G::Surface* next = window.BeginDraw(&stale);
        REQUIRE(next != nullptr);
        CHECK(next->Width() == 30);
        REQUIRE(window.EndDraw(Whole(30, 20)));
        CHECK(surface.last_serial == 2);
    }
    SECTION("no resize is pending: the acknowledgement joins the draw")
    {
        G::Region stale;
        REQUIRE(window.BeginDraw(&stale) != nullptr);
        rig.peer.Configure(window.Number(), 0, 0);
        rig.Settle();
        const uint32_t commits = surface.commits;
        CHECK(window.Acknowledge(2));
        CHECK(surface.commits == commits); // not sent on its own while a draw is open
        REQUIRE(window.EndDraw(Whole(4, 4)));
        CHECK(surface.commits == commits + 1);
        CHECK(surface.last_serial == 2);
    }
    SECTION("a resize back to the size the window has is no resize")
    {
        G::Region stale;
        REQUIRE(window.BeginDraw(&stale) != nullptr);
        rig.peer.Configure(window.Number(), 0, 0);
        rig.Settle();
        CHECK(window.Resize(Window0Width, Window0Height));
        CHECK(window.Acknowledge(2));
        REQUIRE(window.EndDraw(Whole(4, 4)));
        CHECK(surface.last_serial == 2);
    }
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: the limits count the buffer the server still shows after a resize",
          "[desktop][client]")
{
    Rig rig(false);
    rig.peer.welcome.max_buffers = 3;
    REQUIRE(rig.connection->Open("test"));
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    REQUIRE(Draw(&window, 2, G::Rectangle{0, 0, 4, 4}));
    rig.Settle();
    for (int i = 0; i < 12; ++i)
    {
        REQUIRE(window.Resize(5 + static_cast<uint32_t>(i), 6));
        G::Region stale;
        G::Surface* surface = window.BeginDraw(&stale);
        REQUIRE(surface != nullptr);
        REQUIRE(window.EndDraw(Whole(static_cast<uint32_t>(surface->Width()), 6)));
        rig.Settle();
        REQUIRE(Draw(&window, 3, G::Rectangle{0, 0, 2, 2}));
        rig.Settle();
    }
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: a window's third buffer leaves other windows their first two", "[desktop][client]")
{
    Rig rig(false);
    rig.peer.welcome.max_buffers = 4;
    rig.peer.one_window = false;
    REQUIRE(rig.connection->Open("test"));
    Window a;
    Window b;
    REQUIRE(rig.Make(&a));
    REQUIRE(rig.Make(&b));
    REQUIRE(Draw(&a, 1, G::Rectangle{0, 0, 4, 4}));
    REQUIRE(Draw(&a, 2, G::Rectangle{0, 0, 4, 4}));
    G::Region stale;
    // two buffers of a, none of b: a third would leave b one short of its two
    CHECK(a.BeginDraw(&stale) == nullptr);
    REQUIRE(Draw(&b, 3, G::Rectangle{0, 0, 4, 4}));
    REQUIRE(Draw(&b, 4, G::Rectangle{0, 0, 4, 4}));
    CHECK(a.BeginDraw(&stale) == nullptr);
    CHECK(b.BeginDraw(&stale) == nullptr);
    rig.Settle();
    CHECK(a.BeginDraw(&stale) != nullptr);
    INFO(std::string(rig.peer.violations.empty() ? "" : rig.peer.violations.front()));
    CHECK(rig.peer.violations.empty());
    CHECK(rig.connection->Connected());
}

// Memory

TEST_CASE("client: memory that cannot be made fails BeginDraw and leaks nothing", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    rig.peer.fail_memory = true;
    G::Region stale;
    CHECK(window.BeginDraw(&stale) == nullptr);
    CHECK(window.BufferCount() == 0);
    CHECK(rig.connection->Connected());
    CHECK(rig.peer.descriptors.empty());
    CHECK(rig.peer.mappings.empty());
    CHECK(rig.peer.Count(W::Opcode::CreateBuffer) == 0);
    rig.peer.fail_memory = false;
    CHECK(Draw(&window, 1, G::Rectangle{0, 0, 3, 3}));
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: the descriptor is closed once the message that carries it is written",
          "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    rig.peer.block_writes = true;
    G::Region stale;
    REQUIRE(window.BeginDraw(&stale) != nullptr);
    // Queued, not written: the descriptor is still open
    CHECK(rig.peer.descriptors.size() == 1);
    CHECK(rig.connection->HasOutput());
    rig.peer.block_writes = false;
    CHECK(rig.connection->Flush());
    CHECK(rig.peer.descriptors.empty());
    CHECK(rig.peer.Count(W::Opcode::CreateBuffer) == 1);
    CHECK(window.EndDraw(Whole(Window0Width, Window0Height)));
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: a partial write of the descriptor's message is finished by plain writes",
          "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    rig.peer.write_limit = 3;
    REQUIRE(Draw(&window, 0x5, G::Rectangle{0, 0, 24, 16}));
    CHECK(rig.connection->Flush(100));
    CHECK(rig.peer.descriptors.empty());
    CHECK(rig.peer.Count(W::Opcode::CreateBuffer) == 1);
    CHECK(rig.peer.Count(W::Opcode::Commit) == 1);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: dropping the connection at any write leaks no descriptor or mapping",
          "[desktop][client]")
{
    for (int mode = 0; mode < 3; ++mode)
    {
        for (int fail = 0; fail < 60; ++fail)
        {
            FakePeer peer;
            peer.fail_write_at = fail;
            peer.write_limit = mode == 1 ? 5 : 0;
            {
                Events events;
                Connection connection(&peer);
                connection.SetListener(&events);
                Window window;
                if (connection.Open("test") &&
                    window.Create(&connection, Window0Width, Window0Height))
                {
                    // Writes blocked from here on: the descriptors stay queued
                    peer.block_writes = mode == 2;
                    G::Region stale;
                    for (int i = 0; i < 6; ++i)
                    {
                        G::Surface* surface = window.BeginDraw(&stale);
                        if (surface != nullptr)
                        {
                            surface->Fill(0xFF);
                            window.EndDraw(Whole(Window0Width, Window0Height));
                        }
                        if (i == 2)
                        {
                            window.Resize(9, 9);
                        }
                        connection.Dispatch(0);
                    }
                }
                CHECK(events.disconnects <= 1);
            }
            INFO("mode " << mode << " fail " << fail);
            CHECK(peer.descriptors.empty());
            CHECK(peer.mappings.empty());
            CHECK(peer.bad_closes == 0);
            CHECK(peer.bad_unmaps == 0);
        }
    }
}

TEST_CASE("client: a connection destroyed before its window frees the window's memory",
          "[desktop][client]")
{
    FakePeer peer;
    {
        Window window;
        {
            Events events;
            Connection connection(&peer);
            connection.SetListener(&events);
            REQUIRE(connection.Open("test"));
            REQUIRE(window.Create(&connection, 8, 8));
            for (int i = 0; i < 3; ++i)
            {
                connection.Dispatch(0);
                G::Region stale;
                G::Surface* surface = window.BeginDraw(&stale);
                REQUIRE(surface != nullptr);
                REQUIRE(window.EndDraw(Whole(8, 8)));
            }
            CHECK(window.BufferCount() >= 2);
        }
        CHECK_FALSE(window.Valid());
        CHECK(window.BufferCount() == 0);
        G::Region stale;
        CHECK(window.BeginDraw(&stale) == nullptr);
        CHECK_FALSE(window.SetTitle("late"));
    }
    CHECK(peer.mappings.empty());
    CHECK(peer.descriptors.empty());
    CHECK(peer.bad_unmaps == 0);
}

TEST_CASE("client: a window destroyed with a buffer the server holds frees it at the server",
          "[desktop][client]")
{
    Rig rig;
    {
        Window window;
        REQUIRE(rig.Make(&window));
        REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 8, 8}));
        REQUIRE(Draw(&window, 2, G::Rectangle{0, 0, 8, 8}));
        CHECK(rig.peer.LiveServerBuffers() == 2);
        window.Destroy();
        CHECK_FALSE(window.Valid());
        CHECK(rig.peer.LiveServerBuffers() == 0);
        CHECK(rig.peer.surfaces.empty());
        CHECK(rig.peer.mappings.empty());
        // The number is not reused, and a second Destroy does nothing
        window.Destroy();
        CHECK(rig.peer.Count(W::Opcode::DestroySurface) == 1);
        rig.Settle(); // a Release for the buffers still in flight is ignored
        CHECK(rig.connection->Connected());
        CHECK(window.Create(rig.connection.get(), 8, 8));
        CHECK(window.Number() == 2);
    }
    CHECK(rig.peer.violations.empty());
}

// The connection

TEST_CASE("client: partial reads give the same events", "[desktop][client]")
{
    for (size_t chunk : {size_t{1}, size_t{3}, size_t{7}, size_t{2048}})
    {
        Rig rig(false);
        rig.peer.read_chunk = chunk;
        REQUIRE(rig.connection->Open("test"));
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.Say(window.Number(), W::PointerMotion{10, 20, 5});
        rig.peer.Say(window.Number(), W::PointerButton{272, 1, 6, 0});
        rig.peer.Say(window.Number(), W::Key{30, W::KeyPress, 0, 7});
        rig.Settle();
        const std::vector<std::string> tail(rig.events.log.end() - 3, rig.events.log.end());
        CHECK(tail == std::vector<std::string>{"motion 10 20", "button 272 down", "key 30 1"});
    }
}

TEST_CASE("client: Ping is answered by the library", "[desktop][client]")
{
    Rig rig;
    rig.peer.Say(0, W::Ping{41});
    CHECK(rig.connection->Dispatch(0) == 1);
    CHECK(rig.peer.pongs == 1);
    CHECK(rig.peer.last_pong == 41);
    rig.peer.Say(0, W::Ping{42});
    rig.peer.block_writes = true;
    CHECK(rig.connection->Dispatch(0) == 1);
    CHECK(rig.peer.pongs == 1); // queued, not lost
    rig.peer.block_writes = false;
    CHECK(rig.connection->Flush());
    CHECK(rig.peer.pongs == 2);
    CHECK(rig.peer.last_pong == 42);
}

TEST_CASE("client: Dispatch waits as long as it is told and no longer", "[desktop][client]")
{
    Rig rig;
    const int64_t before = rig.peer.now;
    CHECK(rig.connection->Dispatch(250) == 0);
    CHECK(rig.peer.now - before == 250);
    CHECK(rig.connection->Dispatch(0) == 0);
    CHECK(rig.peer.hung_waits == 0);
    // Queued output makes it wait for room to write as well
    rig.peer.block_writes = true;
    Window window;
    REQUIRE(window.Create(rig.connection.get(), 8, 8));
    CHECK(rig.connection->HasOutput());
    CHECK(rig.connection->Dispatch(10) == 0);
    rig.peer.block_writes = false;
    CHECK(rig.connection->Dispatch(10) >= 0);
    CHECK_FALSE(rig.connection->HasOutput());
}

TEST_CASE("client: Flush does not block unless told to, and gives up at its timeout",
          "[desktop][client]")
{
    Rig rig;
    rig.peer.block_writes = true;
    Window window;
    REQUIRE(window.Create(rig.connection.get(), 8, 8));
    const int waits = rig.peer.waits;
    CHECK_FALSE(rig.connection->Flush());
    CHECK(rig.peer.waits == waits);
    const int64_t before = rig.peer.now;
    CHECK_FALSE(rig.connection->Flush(80));
    CHECK(rig.peer.now - before == 80);
    CHECK(rig.connection->Connected());
    rig.peer.block_writes = false;
    CHECK(rig.connection->Flush(80));
    CHECK(rig.peer.Count(W::Opcode::CreateSurface) == 1);
}

TEST_CASE("client: a server that does not read ends the connection at the output limit, once",
          "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    rig.peer.block_writes = true;
    int sent = 0;
    while (window.SetTitle("title") && sent < 10000)
    {
        ++sent;
    }
    CHECK(sent < 600);
    CHECK_FALSE(rig.connection->Connected());
    CHECK(rig.events.disconnects == 0); // reported by the next Dispatch
    CHECK(rig.connection->Reason() == DisconnectReason::OutputFull);
    CHECK_FALSE(window.SetTitle("title"));
    CHECK(rig.connection->Dispatch(0) == -1);
    CHECK(rig.events.disconnects == 1);
    CHECK(rig.events.reason == DisconnectReason::OutputFull);
    CHECK(rig.connection->Dispatch(0) == -1);
    CHECK(rig.connection->Descriptor() == -1);
    CHECK(rig.events.disconnects == 1);
}

TEST_CASE("client: a lost connection is reported once and then every call fails", "[desktop][client]")
{
    SECTION("the server closes")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.server_eof = true;
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.disconnects == 1);
        CHECK(rig.events.reason == DisconnectReason::PeerClosed);
    }
    SECTION("a read fails")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.fail_reads = true;
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::IoError);
    }
    SECTION("a write fails")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.fail_write_at = rig.peer.write_calls;
        CHECK_FALSE(window.SetTitle("x"));
        CHECK(rig.connection->Reason() == DisconnectReason::IoError);
        CHECK(rig.events.disconnects == 0);
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::IoError);
    }
    SECTION("the program closes it: no callback")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.connection->Close();
        CHECK(rig.events.disconnects == 0);
        CHECK(rig.connection->Reason() == DisconnectReason::Closed);
    }
}

TEST_CASE("client: after the connection ended nothing works and nothing is reported again",
          "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 3, 3}));
    rig.peer.server_eof = true;
    CHECK(rig.connection->Dispatch(0) == -1);
    for (int i = 0; i < 3; ++i)
    {
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.connection->Dispatch(-1) == -1);
        CHECK_FALSE(rig.connection->Flush());
        CHECK_FALSE(rig.connection->Flush(50));
        G::Region stale;
        CHECK(window.BeginDraw(&stale) == nullptr);
        CHECK_FALSE(window.EndDraw(Whole(Window0Width, Window0Height)));
        CHECK_FALSE(window.SetTitle("t"));
        CHECK_FALSE(window.SetSizeLimits(1, 1, 0, 0));
        CHECK_FALSE(window.SetPointer(W::PointerShape::Arrow));
        CHECK_FALSE(window.SetOpaque(G::Rectangle{0, 0, 1, 1}));
        CHECK_FALSE(window.RequestFrame());
        CHECK_FALSE(window.Resize(5, 5));
        CHECK_FALSE(rig.connection->SendRaw(reinterpret_cast<const uint8_t*>("abcd"), 4));
    }
    Window other;
    CHECK_FALSE(other.Create(rig.connection.get(), 8, 8));
    CHECK(rig.events.disconnects == 1);
    CHECK(rig.peer.close_calls == 1);
    window.Destroy();
    CHECK(rig.peer.mappings.empty());
    CHECK(rig.peer.descriptors.empty());
}

TEST_CASE("client: the server's Error is reported with its code and text", "[desktop][client]")
{
    Rig rig;
    W::Error error = {};
    error.code = 4;
    W::CopyString(error.text, W::ErrorTextLength, "buffer limit");
    rig.peer.Say(0, error);
    rig.peer.Say(0, W::Ping{9}); // never reached: the Error is the last message
    CHECK(rig.connection->Dispatch(0) == -1);
    CHECK(rig.events.disconnects == 1);
    CHECK(rig.events.reason == DisconnectReason::ServerError);
    CHECK(rig.events.code == 4);
    CHECK(rig.events.text == "buffer limit");
    CHECK(std::string(rig.connection->ErrorText()) == "buffer limit");
    CHECK(rig.peer.pongs == 0);
}

TEST_CASE("client: garbage from the server ends the connection cleanly", "[desktop][client]")
{
    SECTION("an unknown opcode")
    {
        Rig rig;
        Bytes garbage = {0xFF, 0x7F, 8, 0, 0, 0, 0, 0};
        rig.peer.PushRaw(garbage);
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
        CHECK(rig.events.disconnects == 1);
    }
    SECTION("a size that is not the opcode's")
    {
        Rig rig;
        Bytes garbage = {106, 0, 12, 0, 1, 0, 0, 0, 0, 0, 0, 0};
        rig.peer.PushRaw(garbage);
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("a request opcode where an event belongs")
    {
        Rig rig;
        Bytes garbage = {14, 0, 12, 0, 0, 0, 0, 0, 1, 0, 0, 0};
        rig.peer.PushRaw(garbage);
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("a second Welcome")
    {
        Rig rig;
        rig.peer.Say(0, rig.peer.welcome);
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("an event before Welcome")
    {
        Rig rig(false);
        rig.peer.answer_hello = false;
        rig.peer.Say(0, W::Output{1, 1, 1000});
        CHECK_FALSE(rig.connection->Open("test", 100));
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("a key that is neither press nor release nor repeat")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.Say(window.Number(), W::Key{30, 9, 0, 7});
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("random bytes")
    {
        std::mt19937 random(7);
        for (int round = 0; round < 200; ++round)
        {
            Rig rig;
            Bytes garbage(1 + random() % 300);
            for (uint8_t& byte : garbage)
            {
                byte = static_cast<uint8_t>(random());
            }
            rig.peer.PushRaw(garbage);
            rig.peer.read_chunk = 1 + random() % 40;
            for (int i = 0; i < 400 && rig.connection->Connected(); ++i)
            {
                rig.connection->Dispatch(0);
            }
            CHECK(rig.events.disconnects <= 1);
            CHECK(rig.peer.bad_closes == 0);
        }
    }
}

TEST_CASE("client: events for a window that is gone and releases of buffers that are gone are ignored",
          "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    const uint32_t number = window.Number();
    window.Destroy();
    rig.peer.Say(number, W::PointerMotion{1, 2, 3});
    rig.peer.SayBare(W::Opcode::Release, 99);
    rig.peer.SayBare(W::Opcode::Close, number);
    CHECK(rig.connection->Dispatch(0) == 3);
    CHECK(rig.connection->Connected());
    CHECK(rig.events.log.back() != "close");
}

TEST_CASE("client: a Release for the buffer the server shows or one already free is ignored",
          "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    G::Region stale;
    G::Surface* first = window.BeginDraw(&stale);
    REQUIRE(first != nullptr);
    const uint32_t number = window.DrawingBuffer();
    REQUIRE(window.EndDraw(Whole(Window0Width, Window0Height)));
    // The server never releases what it shows; one that does is not obeyed
    rig.peer.SayBare(W::Opcode::Release, number);
    rig.Settle();
    G::Surface* second = window.BeginDraw(&stale);
    REQUIRE(second != nullptr);
    CHECK(second != first);
    CHECK(window.EndDraw(Whole(Window0Width, Window0Height)));
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: a Release is reported once the window's state is updated", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    // Three commits before anything is read: the server holds every buffer the window has.
    REQUIRE(Draw(&window, 0x00FF0000, G::Rectangle{0, 0, 4, 4}));
    REQUIRE(Draw(&window, 0x0000FF00, G::Rectangle{0, 0, 4, 4}));
    REQUIRE(Draw(&window, 0x000000FF, G::Rectangle{0, 0, 4, 4}));
    G::Region stale;
    CHECK(window.BeginDraw(&stale) == nullptr);
    rig.events.log.clear();
    bool could_draw = false;
    rig.events.on_release = [&](Window* released) {
        G::Region ignored;
        could_draw = could_draw || released->BeginDraw(&ignored) != nullptr;
    };
    rig.Settle();
    CHECK(std::count(rig.events.log.begin(), rig.events.log.end(), "release") == 2);
    CHECK(could_draw);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: a Release for a buffer that is gone is not reported", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    rig.events.log.clear();
    rig.peer.SayBare(W::Opcode::Release, 999);
    rig.Settle();
    CHECK(std::count(rig.events.log.begin(), rig.events.log.end(), "release") == 0);
}

TEST_CASE("client: a callback may destroy a window or close the connection", "[desktop][client]")
{
    SECTION("destroys the window in OnFrame, with more events queued behind")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.events.on_frame = [&](Window* which) { which->Destroy(); };
        rig.peer.Say(window.Number(), W::Frame{1});
        rig.peer.Say(window.Number(), W::PointerMotion{1, 1, 1});
        rig.peer.Say(window.Number(), W::Frame{2});
        CHECK(rig.connection->Dispatch(0) == 3);
        CHECK(rig.connection->Connected());
        CHECK_FALSE(window.Valid());
        CHECK(std::count(rig.events.log.begin(), rig.events.log.end(), "frame") == 1);
        CHECK(rig.peer.surfaces.empty());
    }
    SECTION("closes the connection in OnFrame")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 3, 3}));
        rig.events.on_frame = [&](Window*) { rig.connection->Close(); };
        rig.peer.Say(window.Number(), W::Frame{1});
        rig.peer.Say(window.Number(), W::PointerMotion{1, 1, 1});
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(std::count(rig.events.log.begin(), rig.events.log.end(), "motion 1 1") == 0);
        CHECK(rig.events.disconnects == 0);
        window.Destroy();
        CHECK(rig.peer.mappings.empty());
        CHECK(rig.peer.descriptors.empty());
    }
    SECTION("creates a window in OnConfigure")
    {
        Rig rig;
        Window first;
        Window second;
        REQUIRE(first.Create(rig.connection.get(), 8, 8));
        rig.events.on_configure = [&](Window*, uint32_t, uint32_t, uint32_t, uint32_t)
        {
            if (!second.Valid())
            {
                second.Create(rig.connection.get(), 8, 8);
            }
        };
        rig.Settle();
        CHECK(second.Valid());
        rig.Settle();
        CHECK(second.Configured());
    }
    SECTION("closes the connection in OnOutput during Open")
    {
        Rig rig(false);
        rig.events.on_output = [&] { rig.connection->Close(); };
        CHECK_FALSE(rig.connection->Open("test"));
        CHECK(rig.events.disconnects == 0);
    }
}

TEST_CASE("client: pointer shape, title, limits and opaque area go out as sent", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    CHECK(window.SetTitle("héllo"));
    CHECK(window.SetSizeLimits(10, 20, 300, 400));
    CHECK(window.SetPointer(W::PointerShape::Text));
    CHECK_FALSE(window.SetPointer(static_cast<W::PointerShape>(0)));
    CHECK_FALSE(window.SetPointer(static_cast<W::PointerShape>(99)));
    CHECK(window.SetOpaque(G::Rectangle{1, 2, 3, 4}));
    bool title = false;
    bool limits = false;
    bool shape = false;
    bool opaque = false;
    for (const W::Message& message : rig.peer.requests)
    {
        title = title || (message.opcode == W::Opcode::SetTitle &&
                          std::string(message.body.set_title.title) == "héllo");
        limits = limits || (message.opcode == W::Opcode::SetSizeLimits &&
                            message.body.set_size_limits.max_height == 400);
        shape = shape || (message.opcode == W::Opcode::SetPointer &&
                          message.body.set_pointer.shape == 3);
        opaque = opaque || (message.opcode == W::Opcode::SetOpaque && message.body.set_opaque.x == 1);
    }
    CHECK(title);
    CHECK(limits);
    CHECK(shape);
    CHECK(opaque);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: more than the server's damage limit becomes the bounding box", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window, 200, 8));
    G::Region stale;
    G::Surface* surface = window.BeginDraw(&stale);
    REQUIRE(surface != nullptr);
    surface->Fill(0x99);
    G::Region many;
    for (int i = 0; i < 40; ++i)
    {
        many.Add(G::Rectangle{i * 5, 0, 2, 8});
    }
    REQUIRE(many.RectangleCount() > W::MaxPendingDamage);
    REQUIRE(window.EndDraw(many));
    CHECK(rig.peer.Count(W::Opcode::Damage) == 1);
    CHECK(rig.peer.surfaces.at(window.Number()).picture[0] == 0x99);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("client: an ARGB window's buffers are ARGB", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window, 8, 8, G::PixelFormat::PremultipliedArgb));
    G::Region stale;
    G::Surface* surface = window.BeginDraw(&stale);
    REQUIRE(surface != nullptr);
    CHECK(surface->Format() == G::PixelFormat::PremultipliedArgb);
    for (const W::Message& message : rig.peer.requests)
    {
        if (message.opcode == W::Opcode::CreateBuffer)
        {
            CHECK(message.body.create_buffer.format == W::FormatPremultipliedArgb);
        }
    }
}

// A failure inside a Window call is reported by the next Dispatch, never from inside the call

namespace
{

enum class Handler
{
    Destroy,
    Delete,
};

enum class Fails
{
    SetTitle,
    EndDraw,
    BeginDraw,
    Flush,
    Dispatch,
    DispatchRead,
};

void RunDeferred(Fails where, Handler how)
{
    Rig rig;
    auto window = std::make_unique<Window>();
    REQUIRE(rig.Make(window.get()));
    int called = 0;
    rig.events.on_disconnected = [&]
    {
        ++called;
        if (how == Handler::Delete)
        {
            window.reset();
        }
        else
        {
            window->Destroy();
        }
    };
    G::Region stale;
    switch (where)
    {
    case Fails::SetTitle:
        rig.peer.fail_write_at = rig.peer.write_calls;
        CHECK_FALSE(window->SetTitle("x"));
        break;
    case Fails::EndDraw:
    {
        G::Surface* surface = window->BeginDraw(&stale);
        REQUIRE(surface != nullptr);
        surface->Fill(1);
        rig.peer.fail_write_at = rig.peer.write_calls;
        CHECK_FALSE(window->EndDraw(Whole(Window0Width, Window0Height)));
        break;
    }
    case Fails::BeginDraw:
        rig.peer.fail_write_at = rig.peer.write_calls; // the write of CreateBuffer
        CHECK(window->BeginDraw(&stale) == nullptr);
        break;
    case Fails::Flush:
        rig.peer.block_writes = true;
        CHECK(window->SetTitle("x"));
        rig.peer.block_writes = false;
        rig.peer.fail_write_at = rig.peer.write_calls;
        CHECK_FALSE(rig.connection->Flush());
        break;
    case Fails::Dispatch:
        rig.peer.block_writes = true;
        CHECK(window->SetTitle("x"));
        rig.peer.block_writes = false;
        rig.peer.fail_write_at = rig.peer.write_calls;
        CHECK(rig.connection->HasOutput());
        break;
    case Fails::DispatchRead:
        rig.peer.server_eof = true;
        break;
    }
    if (where != Fails::Dispatch && where != Fails::DispatchRead)
    {
        CHECK_FALSE(rig.connection->Connected());
    }
    // Nothing was called during the failing call
    if (where != Fails::Dispatch && where != Fails::DispatchRead)
    {
        CHECK(called == 0);
        CHECK(rig.events.disconnects == 0);
    }
    CHECK(rig.connection->Dispatch(0) == -1);
    CHECK(called == 1);
    CHECK(rig.events.disconnects == 1);
    CHECK(rig.connection->Dispatch(0) == -1);
    CHECK(rig.connection->Dispatch(0) == -1);
    CHECK(called == 1);
    window.reset();
    CHECK(rig.peer.mappings.empty());
    CHECK(rig.peer.descriptors.empty());
    CHECK(rig.peer.bad_closes == 0);
    CHECK(rig.peer.bad_unmaps == 0);
}

} // namespace

TEST_CASE("client: a failure inside a call is reported by the next Dispatch only", "[desktop][client]")
{
    for (Handler how : {Handler::Destroy, Handler::Delete})
    {
        for (Fails where : {Fails::SetTitle, Fails::EndDraw, Fails::BeginDraw, Fails::Flush,
                            Fails::Dispatch, Fails::DispatchRead})
        {
            INFO("where " << static_cast<int>(where) << " how " << static_cast<int>(how));
            RunDeferred(where, how);
        }
    }
}

TEST_CASE("client: Close before the report cancels it", "[desktop][client]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    rig.peer.fail_write_at = rig.peer.write_calls;
    CHECK_FALSE(window.SetTitle("x"));
    rig.connection->Close();
    CHECK(rig.connection->Dispatch(0) == -1);
    CHECK(rig.events.disconnects == 0);
}

TEST_CASE("client: Open reports before it returns false", "[desktop][client]")
{
    SECTION("its own write fails")
    {
        Rig rig(false);
        rig.peer.fail_write_at = 0;
        CHECK_FALSE(rig.connection->Open("test"));
        CHECK(rig.events.disconnects == 1);
        CHECK(rig.events.reason == DisconnectReason::IoError);
    }
    SECTION("the server answers with an Error")
    {
        Rig rig(false);
        rig.peer.answer_hello = false;
        W::Error error = {};
        error.code = 6;
        W::CopyString(error.text, W::ErrorTextLength, "unsupported version");
        rig.peer.Say(0, error);
        CHECK_FALSE(rig.connection->Open("test"));
        CHECK(rig.events.disconnects == 1);
        CHECK(rig.events.reason == DisconnectReason::ServerError);
        CHECK(rig.events.code == 6);
    }
    SECTION("the write meets a closed socket and an Error waits")
    {
        Rig rig(false);
        rig.peer.answer_hello = false;
        rig.peer.write_closed = true;
        W::Error error = {};
        error.code = 6;
        W::CopyString(error.text, W::ErrorTextLength, "unsupported version");
        rig.peer.Say(0, error);
        CHECK_FALSE(rig.connection->Open("test"));
        CHECK(rig.events.disconnects == 1);
        CHECK(rig.events.reason == DisconnectReason::ServerError);
    }
}

// A write that finds the socket closed still lets the server's last Error be read

namespace
{

void QueueError(FakePeer* peer)
{
    W::Error error = {};
    error.code = 2;
    W::CopyString(error.text, W::ErrorTextLength, "no such surface");
    peer->Say(0, error);
}

} // namespace

TEST_CASE("client: the server's Error is not lost when a write meets the closed socket",
          "[desktop][client]")
{
    SECTION("from a Window call")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        QueueError(&rig.peer);
        rig.peer.write_closed = true;
        CHECK_FALSE(window.SetTitle("x"));
        CHECK_FALSE(rig.connection->Connected());
        CHECK_FALSE(window.SetTitle("y"));
        G::Region stale;
        CHECK(window.BeginDraw(&stale) == nullptr);
        CHECK(rig.connection->Descriptor() != -1); // still read from
        CHECK(rig.events.disconnects == 0);
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.disconnects == 1);
        CHECK(rig.events.reason == DisconnectReason::ServerError);
        CHECK(rig.events.code == 2);
        CHECK(rig.events.text == "no such surface");
        CHECK(rig.connection->Descriptor() == -1);
    }
    SECTION("from the first write of Dispatch")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.block_writes = true;
        CHECK(window.SetTitle("x"));
        rig.peer.block_writes = false;
        QueueError(&rig.peer);
        rig.peer.write_closed = true;
        CHECK(rig.connection->Connected());
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::ServerError);
        CHECK(rig.events.text == "no such surface");
    }
    SECTION("from Flush")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.block_writes = true;
        CHECK(window.SetTitle("x"));
        rig.peer.block_writes = false;
        QueueError(&rig.peer);
        rig.peer.write_closed = true;
        CHECK_FALSE(rig.connection->Flush(50));
        CHECK(rig.events.disconnects == 0);
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::ServerError);
    }
    SECTION("with no Error, a peer that shut only its reading side is PeerClosed at once")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.write_closed = true;
        CHECK_FALSE(window.SetTitle("x"));
        const int waits = rig.peer.waits;
        CHECK(rig.connection->Dispatch(-1) == -1);
        CHECK(rig.peer.waits == waits); // never waited
        CHECK(rig.events.reason == DisconnectReason::PeerClosed);
        CHECK(rig.events.disconnects == 1);
    }
    SECTION("with the end of the stream behind the Error")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        QueueError(&rig.peer);
        rig.peer.server_eof = true;
        rig.peer.write_closed = true;
        CHECK_FALSE(window.SetTitle("x"));
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::ServerError);
    }
    SECTION("the output and its descriptors are dropped")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.block_writes = true;
        G::Region stale;
        REQUIRE(window.BeginDraw(&stale) != nullptr); // CreateBuffer queued with its descriptor
        CHECK(rig.peer.descriptors.size() == 1);
        rig.peer.block_writes = false;
        rig.peer.write_closed = true;
        CHECK_FALSE(rig.connection->Flush());
        CHECK(rig.peer.descriptors.empty());
        CHECK_FALSE(rig.connection->HasOutput());
        CHECK(rig.connection->Dispatch(0) == -1);
        window.Destroy();
        CHECK(rig.peer.mappings.empty());
        CHECK(rig.peer.bad_closes == 0);
    }
}

TEST_CASE("client: a commit that attaches nothing acknowledges only a size that was drawn",
          "[desktop][client][acknowledge]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    const auto& surface = rig.peer.surfaces.at(window.Number());
    // Before any commit: serial 0, though Configure 1 has been read and acknowledged
    CHECK(window.Acknowledge(1));
    CHECK(window.RequestFrame());
    CHECK(surface.last_serial == 0);

    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    CHECK(surface.last_serial == 1);
    rig.peer.Configure(window.Number(), 50, 40);
    rig.Settle();
    CHECK(window.ConfigureSerial() == 2);
    // Read, not acknowledged
    CHECK(window.RequestFrame());
    CHECK(surface.last_serial == 1);

    // Acknowledged with a resize pending: the newest buffer is not the window's size
    CHECK(window.Resize(50, 40));
    CHECK(window.Acknowledge(2));
    CHECK(window.RequestFrame());
    CHECK(surface.last_serial == 1);

    // An empty draw with a frame, begun at the new size: no buffer of it is committed yet
    G::Region stale;
    REQUIRE(window.BeginDraw(&stale) != nullptr);
    CHECK(window.RequestFrame());
    const uint32_t commits = surface.commits;
    CHECK(window.EndDraw(G::Region()));
    CHECK(surface.commits == commits + 1);
    CHECK(surface.last_serial == 1);
    CHECK(rig.peer.violations.empty());

    // A real commit of the new size acknowledges it, and from then on so does one without a buffer
    REQUIRE(Draw(&window, 2, G::Rectangle{0, 0, 2, 2}));
    CHECK(surface.last_serial == 2);
    CHECK(window.RequestFrame());
    CHECK(surface.last_serial == 2);

    // A new Configure that is acknowledged at once while nothing is drawn needs no draw
    rig.peer.Configure(window.Number(), 0, 0);
    rig.Settle();
    CHECK(window.RequestFrame());
    CHECK(surface.last_serial == 2);
    CHECK(window.Acknowledge(3));
    CHECK(surface.last_serial == 3);
    CHECK(rig.peer.violations.empty());
}

namespace
{

const PopupPlacement TestPlacement = {
    G::Rectangle{4, 5, 10, 6}, PopupSide::Below, PopupMargin{1, 2, 3, 4}};

bool DrawPopup(Popup* popup, uint32_t color)
{
    G::Region stale;
    Window* surface = popup->Surface();
    G::Surface* pixels = surface != nullptr ? surface->BeginDraw(&stale) : nullptr;
    if (pixels == nullptr)
    {
        return false;
    }
    pixels->FillRectangle(0, 0, pixels->Width(), pixels->Height(), color);
    return surface->EndDraw(Whole(static_cast<uint32_t>(pixels->Width()),
                                   static_cast<uint32_t>(pixels->Height())));
}

} // namespace

TEST_CASE("popup client: open, draw, done, destroy and open again", "[desktop][client][popup]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    Popup popup;
    CHECK(popup.Surface() == nullptr);
    CHECK_FALSE(popup.Done());
    REQUIRE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    rig.Settle();
    CHECK_FALSE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    REQUIRE(popup.Surface() != nullptr);
    CHECK(popup.Surface()->Role() == W::RolePopup);
    const uint32_t number = popup.Surface()->Number();

    // The role and PlacePopup go out right after CreateSurface, before any commit
    const auto& requests = rig.peer.requests;
    const auto created = std::find_if(requests.begin(), requests.end(), [&](const W::Message& m) {
        return m.opcode == W::Opcode::CreateSurface && m.object == number;
    });
    REQUIRE(created != requests.end());
    CHECK(created->body.create_surface.role == W::RolePopup);
    const auto placed = created + 1;
    REQUIRE(placed != requests.end());
    CHECK(placed->opcode == W::Opcode::PlacePopup);
    CHECK(placed->object == number);
    CHECK(placed->body.place_popup.parent == window.Number());
    CHECK(placed->body.place_popup.anchor_x == 4);
    CHECK(placed->body.place_popup.anchor_height == 6);
    CHECK(placed->body.place_popup.side == W::SideBelow);
    CHECK(placed->body.place_popup.margin_left == 1);
    CHECK(placed->body.place_popup.margin_bottom == 4);

    // A popup gets no Configure and commits serial 0 though the window acknowledged 1
    CHECK(window.Acknowledge(1));
    CHECK(std::count(rig.events.log.begin(), rig.events.log.end(), "configure 1") == 1);
    REQUIRE(DrawPopup(&popup, 0x80808080));
    CHECK(rig.peer.surfaces.at(number).last_serial == 0);
    CHECK(rig.peer.surfaces.at(number).commits == 1);
    CHECK(popup.Surface()->RequestFrame());
    CHECK(rig.peer.surfaces.at(number).last_serial == 0);
    CHECK_FALSE(popup.Done());

    rig.peer.EndPopup(number);
    rig.Settle();
    CHECK(rig.events.log.back() == "popup done");
    CHECK(popup.Done());
    CHECK(popup.Surface() != nullptr);

    popup.Destroy();
    CHECK(popup.Surface() == nullptr);
    CHECK_FALSE(popup.Done());
    rig.Settle();
    CHECK(rig.peer.surfaces.count(number) == 0);
    CHECK(rig.peer.buffers.size() == window.BufferCount());

    REQUIRE(popup.Open(window, TestPlacement, 24, 16, PopupKind::Popup));
    REQUIRE(DrawPopup(&popup, 0x40404040));
    CHECK(popup.Surface()->Number() != number);
    popup.Destroy();
    window.Destroy();
    CHECK(rig.peer.violations.empty());
    CHECK(rig.peer.mappings.empty());
    CHECK(rig.peer.bad_closes == 0);
    CHECK(rig.peer.bad_unmaps == 0);
}

TEST_CASE("popup client: a tooltip may belong to a popup, a popup only to a window",
          "[desktop][client][popup]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    Popup popup;
    Popup tip;
    Popup second;
    REQUIRE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    REQUIRE(DrawPopup(&popup, 0x80808080));

    CHECK_FALSE(second.Open(*popup.Surface(), TestPlacement, 10, 8, PopupKind::Popup));
    REQUIRE(tip.Open(*popup.Surface(), TestPlacement, 10, 8, PopupKind::Tooltip));
    CHECK(tip.Surface()->Role() == W::RoleTooltip);
    const auto& place = rig.peer.surfaces.at(tip.Surface()->Number()).place;
    CHECK(place.parent == popup.Surface()->Number());
    REQUIRE(DrawPopup(&tip, 0x20202020));

    // Not under a tooltip, and not under a window that is gone
    CHECK_FALSE(second.Open(*tip.Surface(), TestPlacement, 10, 8, PopupKind::Tooltip));
    Popup on_window;
    REQUIRE(on_window.Open(window, TestPlacement, 10, 8, PopupKind::Tooltip));
    on_window.Destroy();
    tip.Destroy();
    popup.Destroy();
    Window gone;
    CHECK_FALSE(second.Open(gone, TestPlacement, 10, 8, PopupKind::Popup));
    window.Destroy();
    CHECK_FALSE(second.Open(window, TestPlacement, 10, 8, PopupKind::Popup));
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("popup client: nothing is sent after PopupDone but the destruction",
          "[desktop][client][popup]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    Popup popup;
    REQUIRE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    REQUIRE(DrawPopup(&popup, 0x80808080));
    Window* surface = popup.Surface();
    // One draw is open when the popup ends
    G::Region stale;
    REQUIRE(surface->BeginDraw(&stale) != nullptr);
    const uint32_t number = surface->Number();
    rig.peer.EndPopup(number);
    rig.Settle();
    REQUIRE(popup.Done());

    const size_t sent = rig.peer.requests.size();
    CHECK(surface->BeginDraw(&stale) == nullptr);
    CHECK_FALSE(surface->EndDraw(Whole(20, 12)));
    CHECK_FALSE(surface->RequestFrame());
    CHECK_FALSE(surface->SetOpaque(G::Rectangle{0, 0, 2, 2}));
    CHECK_FALSE(surface->SetPointer(W::PointerShape::Link));
    CHECK_FALSE(surface->Resize(30, 20));
    CHECK_FALSE(surface->SetTitle("x"));
    CHECK_FALSE(surface->SetSizeLimits(1, 1, 2, 2));
    CHECK_FALSE(surface->Valid());
    CHECK_FALSE(DrawPopup(&popup, 1));
    CHECK_FALSE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    rig.Settle();
    CHECK(rig.peer.requests.size() == sent);

    // Events for it after that are ignored, a second PopupDone included
    rig.peer.SayBare(W::Opcode::PopupDone, number);
    rig.Settle();
    CHECK(std::count(rig.events.log.begin(), rig.events.log.end(), "popup done") == 1);
    CHECK(rig.connection->Connected());

    popup.Destroy();
    rig.Settle();
    CHECK(rig.peer.Count(W::Opcode::DestroySurface) == 1);
    CHECK(rig.peer.violations.empty());
    CHECK(rig.peer.mappings.size() == window.BufferCount());
    CHECK(rig.peer.bad_closes == 0);
    CHECK(rig.peer.bad_unmaps == 0);
}

TEST_CASE("popup client: a parent with no committed buffer refuses the popup, and nothing is sent",
          "[desktop][client][popup]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    Popup popup;
    const size_t sent = rig.peer.requests.size();
    CHECK_FALSE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    CHECK_FALSE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Tooltip));
    CHECK(popup.Surface() == nullptr);
    rig.Settle();
    CHECK(rig.peer.requests.size() == sent);
    CHECK(rig.connection->Connected());

    // A drawn but not yet committed buffer is no committed one either
    G::Region stale;
    REQUIRE(window.BeginDraw(&stale) != nullptr);
    CHECK_FALSE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    REQUIRE(window.EndDraw(Whole(Window0Width, Window0Height)));
    CHECK(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    popup.Destroy();

    // After a resize, until the new size is committed
    CHECK(window.Resize(30, 20));
    REQUIRE(window.BeginDraw(&stale) != nullptr);
    CHECK_FALSE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    REQUIRE(window.EndDraw(Whole(30, 20)));
    CHECK(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));

    // A tooltip's parent popup with nothing committed yet
    Popup tip;
    CHECK_FALSE(tip.Open(*popup.Surface(), TestPlacement, 10, 8, PopupKind::Tooltip));
    REQUIRE(DrawPopup(&popup, 0x80808080));
    CHECK(tip.Open(*popup.Surface(), TestPlacement, 10, 8, PopupKind::Tooltip));
    CHECK(rig.connection->Connected());
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("popup client: a popup destroyed in its own callback", "[desktop][client][popup]")
{
    Rig rig;
    Window window;
    REQUIRE(rig.Make(&window));
    REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
    Popup popup;
    REQUIRE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    REQUIRE(DrawPopup(&popup, 0x80808080));
    const uint32_t number = popup.Surface()->Number();
    int calls = 0;
    rig.events.on_popup_done = [&](Window* ended)
    {
        ++calls;
        CHECK(ended == popup.Surface());
        CHECK(popup.Done());
        popup.Destroy();
        // and a new one at once
        CHECK(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
    };
    rig.peer.EndPopup(number);
    rig.Settle();
    CHECK(calls == 1);
    REQUIRE(popup.Surface() != nullptr);
    CHECK(popup.Surface()->Number() != number);
    CHECK_FALSE(popup.Done());
    REQUIRE(DrawPopup(&popup, 0x10101010));
    popup.Destroy();
    CHECK(rig.peer.violations.empty());
    CHECK(rig.peer.bad_closes == 0);
    CHECK(rig.peer.bad_unmaps == 0);
}

TEST_CASE("popup client: PopupDone for a window, or for a surface that is gone", "[desktop][client][popup]")
{
    SECTION("a window")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        rig.peer.SayBare(W::Opcode::PopupDone, window.Number());
        CHECK(rig.connection->Dispatch(0) == -1);
        CHECK(rig.events.reason == DisconnectReason::BadMessage);
    }
    SECTION("a surface the program destroyed")
    {
        Rig rig;
        Window window;
        REQUIRE(rig.Make(&window));
        REQUIRE(Draw(&window, 1, G::Rectangle{0, 0, 4, 4}));
        Popup popup;
        REQUIRE(popup.Open(window, TestPlacement, 20, 12, PopupKind::Popup));
        const uint32_t number = popup.Surface()->Number();
        popup.Destroy();
        rig.peer.SayBare(W::Opcode::PopupDone, number);
        rig.Settle();
        CHECK(rig.connection->Connected());
        CHECK(rig.events.log.back() != "popup done");
    }
}

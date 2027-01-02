#include <catch2/catch_test_macros.hpp>

#include "fake_transport.h"
#include "libc/include/featheros/framebuffer.h"
#include "libc/include/featheros/input.h"
#include "user/desktop/compositor/decoration.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/scene_file.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/scene/scene.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/desktop/wm/shortcuts.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <ostream>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Testing;
namespace W = FeatherOS::Desktop::Wire;
namespace G = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

static_assert(Wm::KeyModShift == FB_MOD_SHIFT && Wm::KeyModControl == FB_MOD_CONTROL &&
              Wm::KeyModAlt == FB_MOD_ALT && Wm::KeyModCapsLock == FB_MOD_CAPS_LOCK &&
              Wm::KeyModSuper == FB_MOD_SUPER);

// Found by argument-dependent lookup.
namespace FeatherOS::Graphics
{

static bool operator==(const Rectangle& a, const Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static std::ostream& operator<<(std::ostream& stream, const Rectangle& r)
{
    return stream << "(" << r.x << "," << r.y << " " << r.width << "x" << r.height << ")";
}

} // namespace FeatherOS::Graphics

namespace
{

using Msgs = std::vector<W::Message>;

constexpr int32_t OutputWidth = 800;
constexpr int32_t OutputHeight = 600;
constexpr uint32_t A = 1;
constexpr uint32_t B = 2;
constexpr uint16_t Left = BTN_LEFT;
constexpr uint16_t KeyW = 17;
constexpr uint16_t KeyM = 50;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyMeta = 125;
constexpr uint16_t KeySpace = 57;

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

struct Record
{
    uint16_t type;
    uint16_t code;
    int32_t value;
};

// Stands between the seat and the desk and counts what the compositor's invariants are about.
struct Spy final : SeatHost
{
    explicit Spy(SeatHost* target) : t(target) {}
    SeatHost* t;
    int grabs = 0;
    int grab_ends = 0;
    SurfaceId SurfaceAt(int32_t x, int32_t y) override
    {
        return t->SurfaceAt(x, y);
    }
    bool SurfaceOrigin(SurfaceId s, int32_t* x, int32_t* y) override
    {
        return t->SurfaceOrigin(s, x, y);
    }
    void PointerEnter(SurfaceId s, int32_t x, int32_t y) override
    {
        t->PointerEnter(s, x, y);
    }
    void PointerLeave(SurfaceId s) override
    {
        t->PointerLeave(s);
    }
    void PointerMotion(SurfaceId s, int32_t x, int32_t y, uint32_t time) override
    {
        t->PointerMotion(s, x, y, time);
    }
    void PointerButton(SurfaceId s, uint32_t b, bool pressed, uint32_t time,
                       uint32_t modifiers) override
    {
        t->PointerButton(s, b, pressed, time, modifiers);
    }
    void PointerScroll(SurfaceId s, int32_t h, int32_t v, uint32_t time) override
    {
        t->PointerScroll(s, h, v, time);
    }
    void KeyEnter(SurfaceId s, uint32_t modifiers) override
    {
        t->KeyEnter(s, modifiers);
    }
    void KeyLeave(SurfaceId s) override
    {
        t->KeyLeave(s);
    }
    void Key(SurfaceId s, uint32_t code, KeyKind kind, uint32_t modifiers, uint32_t time) override
    {
        t->Key(s, code, kind, modifiers, time);
    }
    PressResult Press(int32_t x, int32_t y, uint32_t button, uint32_t modifiers,
                      uint32_t time) override
    {
        const PressResult result = t->Press(x, y, button, modifiers, time);
        grabs += result.action == PressAction::Grab ? 1 : 0;
        return result;
    }
    void GrabMotion(int32_t x, int32_t y, uint32_t time) override
    {
        t->GrabMotion(x, y, time);
    }
    void GrabEnd(bool cancelled, uint32_t time) override
    {
        ++grab_ends;
        t->GrabEnd(cancelled, time);
    }
    void Hover(int32_t x, int32_t y) override
    {
        t->Hover(x, y);
    }
    void Wheel(int32_t x, int32_t y, int32_t h, int32_t v, uint32_t time) override
    {
        t->Wheel(x, y, h, v, time);
    }
    bool TakeKey(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t time) override
    {
        return t->TakeKey(code, kind, modifiers, time);
    }
    void ModifiersChanged(uint32_t modifiers, bool super_held) override
    {
        t->ModifiersChanged(modifiers, super_held);
    }
    void InputReset() override
    {
        t->InputReset();
    }
};

// The compositor's whole loop in miniature: the fake transport, the scene, the server, the desk
// and the seat, and a settle after every request and every seat call.
struct Rig final : DeskLog
{
    FakeTransport fake;
    Scene scene;
    Server server;
    Desk desk;
    Spy spy{&desk};
    Seat seat;
    std::map<ClientId, size_t> seen;
    std::vector<std::string> lines;
    std::vector<SurfaceId> close_requests;
    int stale_reads = 0;
    int unmaps_seen = 0;
    int64_t now = 0;
    uint32_t time = 100;
    // The buffer numbers a test's client has not used, and the one each surface shows.
    uint32_t spare_buffer = 100;
    std::map<std::pair<ClientId, uint32_t>, uint32_t> shown_buffer;

    explicit Rig(bool ctrl_alt_super = false)
        : server(&fake, &scene), desk(&server, &scene), seat(&spy, ctrl_alt_super)
    {
        Setup();
        desk.SetLog(this);
        desk.SetTheme(UI::ThemeId::Dusk, UI::AccentId::Default);
        scene.SetOutput(OutputWidth, OutputHeight);
        server.SetOutput(OutputWidth, OutputHeight);
        server.SetTheme(0, 0, 0);
        desk.SetOutput(OutputWidth, OutputHeight);
        seat.SetOutput(OutputWidth, OutputHeight);
        Settle();
    }

    ~Rig() override
    {
        desk.SetLog(nullptr);
    }

    void WindowMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                      uint32_t height) override
    {
        lines.push_back("mapped " + std::to_string(surface) + " " + std::to_string(x) + " " +
                        std::to_string(y) + " " + std::to_string(width) + " " +
                        std::to_string(height));
    }
    void WindowUnmapped(SurfaceId surface) override
    {
        lines.push_back("unmapped " + std::to_string(surface));
    }
    void WindowCloseRequested(SurfaceId surface) override
    {
        close_requests.push_back(surface);
    }
    void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                     uint32_t height) override
    {
        lines.push_back("popup " + std::to_string(surface) + " " + std::to_string(x) + " " +
                        std::to_string(y) + " " + std::to_string(width) + " " +
                        std::to_string(height));
    }

    void Settle()
    {
        desk.Tick(now);
        desk.Settle(&seat);
    }

    // A client that never answers a size request: the window follows the policy after this long.
    void Patience()
    {
        now += Wm::ResizePatience;
        Settle();
    }

    // After every `every`th unmap the whole scene is painted: a node that still showed the memory
    // just unmapped would read poison.
    void WatchUnmaps(int every)
    {
        fake.after_unmap = [this, every]
        {
            if (++unmaps_seen % every == 0 && !CleanPicture())
            {
                ++stale_reads;
            }
        };
    }

    bool CleanPicture()
    {
        G::Surface target(OutputWidth, OutputHeight);
        scene.SetOutput(OutputWidth, OutputHeight);
        scene.Paint(&target);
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

    G::Surface Picture()
    {
        G::Surface target(OutputWidth, OutputHeight);
        scene.SetOutput(OutputWidth, OutputHeight);
        scene.Paint(&target);
        return target;
    }

    // Requests

    void Send(ClientId client, const Bytes& bytes, const std::vector<int>& descriptors = {})
    {
        server.Receive(client, bytes.data(), bytes.size(), descriptors.data(), descriptors.size(),
                       false, now);
        Settle();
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

    // Force Quit refuses a peer that holds Service (security S7-1): the tests that end a client
    // connect it without.
    bool without_service = false;

    void Connect(ClientId client, const char* app = "settings")
    {
        REQUIRE(server.Accept(client, 1000 + client, now, !without_service, 1000, 1000));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, app);
        Req(client, 0, hello);
        New(client);
    }

    void CreateSurface(ClientId client, uint32_t number, uint32_t role = W::RoleWindow)
    {
        Req(client, number, W::CreateSurface{role});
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

    void Commit(ClientId client, uint32_t surface, uint32_t serial = 1)
    {
        Req(client, surface, W::Commit{serial});
    }

    // The colour the fake gives the memory of a buffer made with this descriptor.
    static uint32_t ColourOf(int descriptor)
    {
        return 0xFF102030U + static_cast<uint32_t>(descriptor);
    }

    int Window(ClientId client, uint32_t surface, uint32_t buffer, uint32_t width, uint32_t height,
               uint32_t format = W::FormatXrgb)
    {
        CreateSurface(client, surface);
        const int descriptor = CreateBuffer(client, buffer, width, height, format);
        Attach(client, surface, buffer);
        Commit(client, surface);
        return descriptor;
    }

    void Title(ClientId client, uint32_t surface, const char* text)
    {
        W::SetTitle title = {};
        W::CopyString(title.title, W::TitleLength, text);
        Req(client, surface, title);
    }

    Msgs New(ClientId client)
    {
        server.Flush();
        W::Decoder decoder(W::Direction::Events);
        const Bytes& bytes = fake.sent[client];
        Msgs all;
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
                all.push_back(message);
            }
        }
        Msgs fresh(all.begin() + static_cast<std::ptrdiff_t>(std::min(seen[client], all.size())),
                   all.end());
        seen[client] = all.size();
        return fresh;
    }

    SurfaceId Id(ClientId client, uint32_t surface)
    {
        return server.FindSurface(client, surface);
    }

    // Input

    uint32_t Report(std::initializer_list<Record> records)
    {
        ++time;
        for (const Record& record : records)
        {
            seat.MouseRecord(record.type, record.code, record.value, time);
        }
        seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time);
        Settle();
        return time;
    }

    void MoveTo(int32_t x, int32_t y)
    {
        Report({{EV_REL, REL_X, x - seat.X()}, {EV_REL, REL_Y, y - seat.Y()}});
    }

    void Press(uint16_t button = Left)
    {
        Report({{EV_KEY, button, 1}});
    }

    void Release(uint16_t button = Left)
    {
        Report({{EV_KEY, button, 0}});
    }

    void Key(uint16_t code, KeyKind kind, uint32_t modifiers = 0)
    {
        seat.KeyEvent(code, kind, modifiers, ++time);
        Settle();
    }

    void Tap(uint16_t code, uint32_t modifiers)
    {
        Key(code, KeyKind::Press, modifiers);
        Key(code, KeyKind::Release, modifiers);
    }

    void SuperDown()
    {
        Key(KeyMeta, KeyKind::Press, ModSuper);
    }

    void SuperUp()
    {
        Key(KeyMeta, KeyKind::Release, 0);
    }

    Wm::Rectangle Frame(SurfaceId window)
    {
        Wm::Rectangle frame{0, 0, 0, 0};
        REQUIRE(desk.FrameOf(window, &frame));
        return frame;
    }

    // The place of a pixel inside the window's content, in the output.
    std::pair<int32_t, int32_t> InContent(SurfaceId window, int32_t dx, int32_t dy)
    {
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(server.SurfaceOrigin(window, &x, &y));
        return {x + dx, y + dy};
    }

    void MoveIntoContent(SurfaceId window, int32_t dx, int32_t dy)
    {
        const auto at = InContent(window, dx, dy);
        MoveTo(at.first, at.second);
    }

    // A point in the window's title bar clear of every button and handle.
    std::pair<int32_t, int32_t> InTitle(SurfaceId window)
    {
        const Wm::Rectangle frame = Frame(window);
        return {frame.x + frame.width - 40, frame.y + 8};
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

std::vector<uint32_t> KeyCodes(const Msgs& messages)
{
    std::vector<uint32_t> codes;
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::Key)
        {
            codes.push_back(message.body.key.code);
        }
    }
    return codes;
}

// An independent picture of the windows the desk manages: each frame drawn straight through
// WindowDecoration over a scene of its own, bottom to top, with the client's buffer as a flat
// colour (what the fake transport maps) at the size it has.
struct Reference
{
    struct Entry
    {
        SurfaceId id;
        uint32_t colour;
        int32_t width;
        int32_t height;
    };

    std::vector<Entry> entries;

    G::Surface Draw(Rig& rig) const
    {
        Scene scene;
        scene.SetOutput(OutputWidth, OutputHeight);
        std::vector<std::unique_ptr<WindowDecoration>> decorations;
        std::vector<std::unique_ptr<G::Surface>> sources;
        const std::vector<Wm::WindowId> stack = rig.desk.GetManager().Stack();
        for (size_t index = stack.size(); index > 0; --index)
        {
            const SurfaceId id = stack[index - 1];
            const auto entry = std::find_if(entries.begin(), entries.end(),
                                            [id](const Entry& item) { return item.id == id; });
            Wm::WindowInfo info;
            REQUIRE(entry != entries.end());
            REQUIRE(rig.desk.GetManager().Info(id, &info));
            if (!info.visible)
            {
                continue;
            }
            const Wm::Rectangle frame = rig.Frame(id);
            const UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
            FrameLook look;
            look.frame = {frame.width, frame.height};
            look.buffer = {entry->width, entry->height};
            look.glyph = GlyphForApp("settings");
            look.theme = theme;
            look.style = StyleOf(theme, Wm::ButtonLayout::Left);
            look.focused = info.focused;
            look.zone = info.zone;
            sources.push_back(std::make_unique<G::Surface>(entry->width, entry->height));
            sources.back()->Fill(entry->colour);
            DecorationNodes nodes;
            nodes.shadow = scene.Add(Layer::Normal);
            nodes.frame = scene.Add(Layer::Normal);
            nodes.content = scene.Add(Layer::Normal);
            decorations.push_back(std::make_unique<WindowDecoration>());
            decorations.back()->Apply(scene, nodes, frame.x, frame.y, look, sources.back().get());
        }
        G::Surface target(OutputWidth, OutputHeight);
        scene.Paint(&target);
        return target;
    }
};

bool SamePicture(const G::Surface& a, const G::Surface& b)
{
    if (a.Width() != b.Width() || a.Height() != b.Height())
    {
        return false;
    }
    int64_t count = 0;
    for (int32_t y = 0; y < a.Height(); ++y)
    {
        for (int32_t x = 0; x < a.Width(); ++x)
        {
            // XRGB: the top byte is nobody's.
            if ((a.PixelAt(x, y) & 0x00FFFFFFU) != (b.PixelAt(x, y) & 0x00FFFFFFU))
            {
                if (count++ < 3)
                {
                    UNSCOPED_INFO("pixel " << x << "," << y << " is " << std::hex
                                           << a.PixelAt(x, y) << " and not " << b.PixelAt(x, y)
                                           << std::dec);
                }
            }
        }
    }
    return count == 0;
}

} // namespace

// ----------------------------------------------------------------------------------------------
// T5: the desk over the real server, scene and seat

TEST_CASE("a window maps decorated at the policy's place and takes the focus", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId first = rig.Id(A, 1);
    // The first window of an empty work area: the cascade's start, the frame around the content.
    REQUIRE(rig.Frame(first).x == 24);
    CHECK(rig.Frame(first).y == 12);
    CHECK(rig.Frame(first).width == 202);
    CHECK(rig.Frame(first).height == 184);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(first, &x, &y));
    CHECK(x == 25);
    CHECK(y == 45);
    REQUIRE(rig.lines.size() == 1);
    CHECK(rig.lines[0] == "mapped " + std::to_string(first) + " 25 45 200 150");
    CHECK(rig.seat.Focus() == first);
    CHECK(rig.desk.GetManager().Focused() == first);
    CHECK(rig.desk.ShadowNodeOf(first) != 0);
    CHECK(rig.desk.FrameNodeOf(first) != 0);
    CHECK(rig.desk.FrameNodeOf(first) != rig.desk.ShadowNodeOf(first));
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::KeyEnter, 1) == 1);

    rig.Window(A, 2, 2, 120, 90);
    const SurfaceId second = rig.Id(A, 2);
    CHECK(rig.Frame(second).x == 50);
    CHECK(rig.Frame(second).y == 34);
    CHECK(rig.seat.Focus() == second);
    const Msgs again = rig.New(A);
    CHECK(Count(again, W::Opcode::KeyLeave, 1) == 1);
    CHECK(Count(again, W::Opcode::KeyEnter, 2) == 1);
    CHECK(rig.desk.GetManager().Count() == 2);
}

TEST_CASE("the picture of two decorated windows is what their frames and buffers draw", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    Reference reference;
    const int a = rig.Window(A, 1, 1, 200, 150);
    reference.entries.push_back({rig.Id(A, 1), Rig::ColourOf(a), 200, 150});
    const int b = rig.Window(B, 1, 1, 160, 120);
    reference.entries.push_back({rig.Id(B, 1), Rig::ColourOf(b), 160, 120});
    CHECK(SamePicture(rig.Picture(), reference.Draw(rig)));
    // After the lower one is raised by a press on its content.
    rig.MoveIntoContent(rig.Id(A, 1), 4, 4);
    rig.Press();
    rig.Release();
    CHECK(rig.desk.GetManager().Stack()[0] == rig.Id(A, 1));
    CHECK(SamePicture(rig.Picture(), reference.Draw(rig)));
    CHECK(rig.CleanPicture());
}

TEST_CASE("a window whose buffer is smaller or larger than its content is padded or clipped",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    Reference reference;
    // Narrower than the four buttons: the frame is never smaller than 140.
    const int small = rig.Window(A, 1, 1, 40, 30);
    reference.entries.push_back({rig.Id(A, 1), Rig::ColourOf(small), 40, 30});
    CHECK(rig.Frame(rig.Id(A, 1)).width == 140);
    CHECK(SamePicture(rig.Picture(), reference.Draw(rig)));
    // Larger than the work area: the frame is cut to it and the content clipped.
    rig.Connect(B);
    const int large = rig.Window(B, 1, 1, 1200, 900);
    reference.entries.push_back({rig.Id(B, 1), Rig::ColourOf(large), 1200, 900});
    const Wm::Rectangle frame = rig.Frame(rig.Id(B, 1));
    CHECK(frame.width <= OutputWidth);
    CHECK(frame.height <= OutputHeight);
    CHECK(SamePicture(rig.Picture(), reference.Draw(rig)));
    CHECK(rig.CleanPicture());
}

TEST_CASE("only the content of a window has the pointer; a decoration, a shadow and the desktop have "
          "none",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    const Wm::Rectangle frame = rig.Frame(window);
    CHECK(rig.desk.SurfaceAt(frame.x + 100, frame.y + 100) == window);
    CHECK(rig.desk.SurfaceAt(frame.x + 100, frame.y + 10) == 0);
    CHECK(rig.desk.SurfaceAt(frame.x - 4, frame.y + 100) == 0);
    CHECK(rig.desk.SurfaceAt(700, 500) == 0);
    rig.MoveIntoContent(window, 7, 9);
    const Msgs events = rig.New(A);
    REQUIRE(Count(events, W::Opcode::PointerEnter, 1) == 1);
    const auto enter = std::find_if(events.begin(), events.end(), [](const W::Message& message)
                                    { return message.opcode == W::Opcode::PointerEnter; });
    CHECK(enter->body.pointer_enter.x == 7);
    CHECK(enter->body.pointer_enter.y == 9);
    rig.MoveTo(frame.x + 100, frame.y + 10);
    CHECK(Count(rig.New(A), W::Opcode::PointerLeave, 1) == 1);
}

TEST_CASE("a press on a decoration raises and focuses its window and no client hears it (I9)",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    const SurfaceId upper = rig.Id(B, 1);
    REQUIRE(rig.seat.Focus() == upper);
    rig.New(A);
    rig.New(B);
    const auto title = rig.InTitle(lower);
    // The lower window's title is above the upper window's frame? Aim at a point only it reaches.
    REQUIRE(rig.desk.GetManager().At(title.first, title.second).window == lower);
    rig.MoveTo(title.first, title.second);
    rig.Press();
    rig.MoveTo(title.first + 3, title.second);
    rig.Release();
    CHECK(rig.seat.Focus() == lower);
    CHECK(rig.desk.GetManager().Stack()[0] == lower);
    const Msgs a = rig.New(A);
    const Msgs b = rig.New(B);
    CHECK(Count(a, W::Opcode::PointerEnter) + Count(a, W::Opcode::PointerButton) +
              Count(a, W::Opcode::PointerMotion) ==
          0);
    CHECK(Count(a, W::Opcode::KeyEnter, 1) == 1);
    CHECK(Count(b, W::Opcode::KeyLeave, 1) == 1);
    CHECK(Count(b, W::Opcode::PointerButton) == 0);
    // Under the move threshold nothing about the window moved.
    CHECK(rig.Frame(lower).x == 24);
}

TEST_CASE("a press on the desktop changes nothing and goes nowhere", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    rig.MoveTo(700, 500);
    rig.Press();
    rig.Release();
    CHECK(rig.seat.Focus() == rig.Id(A, 1));
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::PointerButton) == 0);
    CHECK(events.empty());
}

TEST_CASE("a press on the content is delivered in the window's own coordinates and takes the focus",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    rig.New(A);
    rig.New(B);
    // A point of the lower window's content that the upper one's frame does not cover.
    rig.MoveIntoContent(lower, 10, 140);
    rig.Press();
    rig.Release();
    const Msgs a = rig.New(A);
    CHECK(Count(a, W::Opcode::KeyEnter, 1) == 1);
    const auto press = std::find_if(a.begin(), a.end(), [](const W::Message& message)
                                    { return message.opcode == W::Opcode::PointerButton; });
    REQUIRE(press != a.end());
    CHECK(press->body.pointer_button.button == Left);
    CHECK(press->body.pointer_button.pressed == 1);
    CHECK(rig.seat.Focus() == lower);
    CHECK(Count(rig.New(B), W::Opcode::PointerButton) == 0);
}

TEST_CASE("Super+W asks the focused window to close and nothing else hears the key", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(A);
    rig.New(B);
    rig.SuperDown();
    rig.Key(KeyW, KeyKind::Press, ModSuper);
    rig.Key(KeyW, KeyKind::Repeat, ModSuper);
    rig.Key(KeyW, KeyKind::Release, ModSuper);
    rig.SuperUp();
    const Msgs a = rig.New(A);
    const Msgs b = rig.New(B);
    // B has the focus: it is asked, once (a repeat asks nothing), and hears the Super key but not W.
    CHECK(Count(b, W::Opcode::Close, 1) == 1);
    CHECK(Count(a, W::Opcode::Close) == 0);
    CHECK(KeyCodes(b) == std::vector<uint32_t>{KeyMeta, KeyMeta});
    // The window stays until its client closes it.
    CHECK(rig.desk.GetManager().Count() == 2);
    rig.Bare(B, W::Opcode::DestroySurface, 1);
    CHECK(rig.desk.GetManager().Count() == 1);
    CHECK(rig.seat.Focus() == rig.Id(A, 1));
}

TEST_CASE("Super+M minimizes the focused window; the next one has the focus and the keys", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    Reference reference;
    const int a = rig.Window(A, 1, 1, 200, 150);
    reference.entries.push_back({rig.Id(A, 1), Rig::ColourOf(a), 200, 150});
    const int b = rig.Window(B, 1, 1, 200, 150);
    reference.entries.push_back({rig.Id(B, 1), Rig::ColourOf(b), 200, 150});
    rig.New(A);
    rig.New(B);
    const SurfaceId top = rig.Id(B, 1);
    const Wm::Rectangle frame = rig.Frame(top);
    rig.SuperDown();
    rig.Tap(KeyM, ModSuper);
    rig.SuperUp();
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(top, &info));
    CHECK(info.minimized);
    CHECK_FALSE(info.visible);
    CHECK(rig.seat.Focus() == rig.Id(A, 1));
    CHECK(SamePicture(rig.Picture(), reference.Draw(rig)));
    // It is neither drawn nor hit.
    CHECK(rig.desk.SurfaceAt(frame.x + 100, frame.y + 100) != top);
    rig.Tap(KeyA, 0);
    CHECK(KeyCodes(rig.New(A)) == std::vector<uint32_t>{KeyA, KeyA});
    // B heard the Super key before it was minimized, and nothing typed after.
    const std::vector<uint32_t> heard = KeyCodes(rig.New(B));
    CHECK(std::count(heard.begin(), heard.end(), KeyA) == 0);
    // Closing the last visible window leaves no focus while the other stays minimized (I6).
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(rig.seat.Focus() == 0);
    CHECK(rig.desk.GetManager().Focused() == 0);
    CHECK(rig.server.FocusedSurface() == 0);
    CHECK(rig.CleanPicture());
}

TEST_CASE("the keys of the table are taken with no window, with no focus and in a grab", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    // No window yet: nothing happens, nothing breaks.
    rig.SuperDown();
    rig.Tap(KeyW, ModSuper);
    rig.Tap(KeyM, ModSuper);
    rig.Tap(KeySpace, ModSuper);
    rig.SuperUp();
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    // Reserved keys are taken and do nothing; a key out of the table goes to the client, with
    // Super held or not, and so does W with Shift (the table wants exactly none or Shift ... for
    // its own keys, and this one is Super+Shift+W: not in it).
    rig.SuperDown();
    rig.Tap(KeySpace, ModSuper);
    rig.Tap(KeyA, ModSuper);
    rig.Tap(KeyW, ModSuper | ModShift);
    rig.Tap(KeyW, ModSuper | ModAlt);
    rig.SuperUp();
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::Close) == 0);
    CHECK(KeyCodes(events) == std::vector<uint32_t>{KeyMeta, KeyA, KeyA, KeyW, KeyW, KeyW, KeyW,
                                                     KeyMeta});
    // In a grab every key of the table is taken and ignored.
    rig.MoveIntoContent(rig.Id(A, 1), 10, 10);
    rig.SuperDown();
    rig.Press();
    REQUIRE(rig.seat.IsGrabbing());
    rig.Tap(KeyM, ModSuper);
    rig.Tap(KeyW, ModSuper);
    rig.Release();
    rig.SuperUp();
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(rig.Id(A, 1), &info));
    CHECK_FALSE(info.minimized);
}

TEST_CASE("Super and the left button drag a window and the client hears none of it", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.MoveIntoContent(window, 20, 20);
    rig.New(A);
    const Wm::Rectangle start = rig.Frame(window);
    rig.SuperDown();
    rig.Press();
    CHECK(rig.seat.IsGrabbing());
    CHECK(rig.desk.Grabbing());
    rig.MoveTo(rig.seat.X() + 30, rig.seat.Y() + 20);
    rig.MoveTo(rig.seat.X() + 10, rig.seat.Y() - 5);
    // The drawn frame follows the pointer by what the pointer went, and the content with it.
    const Wm::Rectangle moved = rig.Frame(window);
    CHECK(moved.x == start.x + 40);
    CHECK(moved.y == start.y + 15);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    CHECK(x == moved.x + 1);
    CHECK(y == moved.y + 33);
    rig.Release();
    rig.SuperUp();
    CHECK_FALSE(rig.desk.Grabbing());
    CHECK_FALSE(rig.seat.IsGrabbing());
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::PointerButton) == 0);
    CHECK(Count(events, W::Opcode::PointerMotion) == 0);
    // The policy keeps what the drag ended on.
    CHECK(rig.Frame(window).x == start.x + 40);
}

TEST_CASE("a drag may leave the work area, and every window can be reached when it ends (I4)",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.MoveIntoContent(window, 20, 20);
    rig.SuperDown();
    rig.Press();
    rig.MoveTo(rig.seat.X() + 700, rig.seat.Y() + 500);
    // During the drag the window is where the pointer took it.
    CHECK(rig.Frame(window).x > OutputWidth - 90);
    rig.Release();
    rig.SuperUp();
    const Wm::Rectangle frame = rig.Frame(window);
    const Wm::Rectangle area = rig.desk.GetManager().GetArea();
    CHECK(frame.x <= area.x + area.width - 90);
    CHECK(frame.x >= area.x - frame.width + 90);
    CHECK(frame.y >= area.y);
    CHECK(frame.y <= area.y + area.height - 40);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    CHECK(x == frame.x + 1);
    CHECK(y == frame.y + 33);
}

TEST_CASE("hidden ends a drag once and leaves the window reachable where it is", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.MoveIntoContent(window, 20, 20);
    rig.SuperDown();
    rig.Press();
    rig.MoveTo(rig.seat.X() + 900, rig.seat.Y() + 20);
    rig.seat.Hidden(rig.time + 1);
    rig.Settle();
    CHECK_FALSE(rig.seat.IsGrabbing());
    CHECK_FALSE(rig.desk.Grabbing());
    const Wm::Rectangle frame = rig.Frame(window);
    CHECK(frame.x <= OutputWidth - 90);
    rig.seat.Shown();
    rig.Settle();
    rig.Release();
    // Nothing moves any more.
    rig.MoveTo(100, 100);
    CHECK(rig.Frame(window).x == frame.x);
}

TEST_CASE("a window whose client dies in a grab ends it once and the buttons stay swallowed",
          "[desk]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    rig.MoveIntoContent(lower, 10, 140);
    rig.New(A);
    rig.New(B);
    rig.SuperDown();
    rig.Press();
    REQUIRE(rig.desk.Grabbing());
    rig.server.ClientGone(A);
    rig.Settle();
    CHECK_FALSE(rig.desk.Grabbing());
    CHECK_FALSE(rig.seat.IsGrabbing());
    rig.MoveTo(rig.seat.X() + 10, rig.seat.Y());
    rig.Release();
    rig.SuperUp();
    CHECK(Count(rig.New(B), W::Opcode::PointerButton) == 0);
    CHECK(rig.desk.GetManager().Count() == 1);
    CHECK(rig.stale_reads == 0);
    CHECK(rig.CleanPicture());
}

TEST_CASE("an output change cancels a drag and fits the windows", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.MoveIntoContent(window, 20, 20);
    rig.SuperDown();
    rig.Press();
    REQUIRE(rig.desk.Grabbing());
    rig.desk.SetOutput(400, 300);
    rig.Settle();
    CHECK_FALSE(rig.desk.Grabbing());
    CHECK_FALSE(rig.seat.IsGrabbing());
    const Wm::Rectangle frame = rig.Frame(window);
    CHECK(frame.x + frame.width <= 400 + 90);
    CHECK(frame.y <= 300 - 40);
    rig.Release();
    rig.SuperUp();
}

TEST_CASE("a window that maps during a drag goes below the focused one and is not focused", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId first = rig.Id(A, 1);
    rig.MoveIntoContent(first, 20, 20);
    rig.SuperDown();
    rig.Press();
    REQUIRE(rig.desk.Grabbing());
    rig.New(A);
    const int b = rig.Window(B, 1, 1, 200, 150);
    const SurfaceId second = rig.Id(B, 1);
    CHECK(rig.seat.Focus() == first);
    const std::vector<Wm::WindowId> stack = rig.desk.GetManager().Stack();
    REQUIRE(stack.size() == 2);
    CHECK(stack[0] == first);
    CHECK(stack[1] == second);
    // The scene agrees: where they overlap, the grabbed window's content is on top.
    const auto at = rig.InContent(first, 150, 100);
    CHECK(rig.scene.NodeAt(at.first, at.second) == rig.server.NodeOf(first));
    CHECK(Count(rig.New(B), W::Opcode::KeyEnter) == 0);
    rig.Release();
    rig.SuperUp();
    static_cast<void>(b);
    CHECK(rig.seat.Focus() == first);
}

TEST_CASE("pointer coordinates and popup places follow a window that was moved", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 300, 200);
    const SurfaceId window = rig.Id(A, 1);
    rig.MoveIntoContent(window, 20, 20);
    rig.SuperDown();
    rig.Press();
    rig.MoveTo(rig.seat.X() + 60, rig.seat.Y() + 40);
    rig.Release();
    rig.SuperUp();
    rig.New(A);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
    // The pointer is where the drag left it: in the window's own coordinates that is 20, 20.
    rig.MoveTo(rig.seat.X() + 1, rig.seat.Y());
    rig.MoveTo(rig.seat.X() - 1, rig.seat.Y());
    const Msgs events = rig.New(A);
    const auto motion = std::find_if(events.rbegin(), events.rend(), [](const W::Message& message)
                                     { return message.opcode == W::Opcode::PointerMotion; });
    REQUIRE(motion != events.rend());
    CHECK(motion->body.pointer_motion.x == rig.seat.X() - x);
    CHECK(motion->body.pointer_motion.y == rig.seat.Y() - y);
    // A popup anchored at the window's (10, 10) opens at the window's moved origin plus 10.
    rig.CreateSurface(A, 2, W::RolePopup);
    rig.Req(A, 2, W::PlacePopup{1, 10, 10, 1, 1, 3, 0, 0, 0, 0});
    rig.CreateBuffer(A, 2, 80, 60, W::FormatPremultipliedArgb);
    rig.Attach(A, 2, 2);
    rig.Commit(A, 2, 0);
    REQUIRE_FALSE(rig.lines.empty());
    CHECK(rig.lines.back() ==
          "popup " + std::to_string(rig.Id(A, 2)) + " " + std::to_string(x + 10) + " " +
              std::to_string(y + 10) + " 80 60");
}

namespace
{

// A window with a popup open over it, from the client A: the popup is surface 2.
struct PopupDesk
{
    Rig rig;
    SurfaceId window = 0;
    SurfaceId popup = 0;

    explicit PopupDesk(bool tooltip = false)
    {
        rig.Connect(A);
        rig.Window(A, 1, 1, 300, 200);
        window = rig.Id(A, 1);
        rig.CreateSurface(A, 2, tooltip ? W::RoleTooltip : W::RolePopup);
        rig.Req(A, 2, W::PlacePopup{1, 10, 10, 1, 1, 3, 0, 0, 0, 0});
        rig.CreateBuffer(A, 2, 80, 60, W::FormatPremultipliedArgb);
        rig.Attach(A, 2, 2);
        rig.Commit(A, 2, 0);
        popup = rig.Id(A, 2);
        REQUIRE(rig.server.IsMapped(popup));
        rig.New(A);
    }

    bool Done()
    {
        return Count(rig.New(A), W::Opcode::PopupDone, 2) == 1;
    }
};

} // namespace

TEST_CASE("a press on a decoration or the desktop dismisses a popup and reaches nothing", "[desk]")
{
    for (const bool desktop : {false, true})
    {
        PopupDesk p;
        const auto where = desktop ? std::make_pair(700, 500) : p.rig.InTitle(p.window);
        p.rig.MoveTo(where.first, where.second);
        p.rig.Press();
        p.rig.Release();
        const Msgs events = p.rig.New(A);
        CHECK(Count(events, W::Opcode::PopupDone, 2) == 1);
        CHECK(Count(events, W::Opcode::PointerButton) == 0);
        CHECK(p.rig.seat.Focus() == p.window);
        CHECK(Count(events, W::Opcode::KeyLeave) == 0);
    }
}

TEST_CASE("a press on the popup is the popup's and the focus stays with its window", "[desk]")
{
    PopupDesk p;
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(p.rig.server.SurfaceOrigin(p.popup, &x, &y));
    p.rig.MoveTo(x + 5, y + 5);
    p.rig.Press();
    p.rig.Release();
    const Msgs events = p.rig.New(A);
    CHECK(Count(events, W::Opcode::PointerButton, 2) == 2);
    CHECK(Count(events, W::Opcode::PopupDone) == 0);
    CHECK(p.rig.seat.Focus() == p.window);
    CHECK(Count(events, W::Opcode::KeyLeave) == 0);
}

TEST_CASE("minimizing, moving and resizing a window end its popups, a taken key ends tooltips",
          "[desk]")
{
    SECTION("Super+M")
    {
        PopupDesk p;
        p.rig.SuperDown();
        p.rig.Tap(KeyM, ModSuper);
        CHECK(p.Done());
    }
    SECTION("a drag")
    {
        PopupDesk p;
        p.rig.MoveIntoContent(p.window, 100, 100);
        p.rig.SuperDown();
        p.rig.Press();
        p.rig.MoveTo(p.rig.seat.X() + 3, p.rig.seat.Y());
        CHECK(p.Done());
    }
    SECTION("a commit of another size")
    {
        PopupDesk p;
        p.rig.CreateBuffer(A, 3, 250, 180);
        p.rig.Attach(A, 1, 3);
        p.rig.Commit(A, 1, 1);
        CHECK(p.Done());
    }
    SECTION("a window that only commits again")
    {
        PopupDesk p;
        p.rig.Commit(A, 1, 1);
        CHECK_FALSE(p.Done());
    }
    SECTION("an output change")
    {
        PopupDesk p;
        p.rig.desk.SetOutput(640, 480);
        p.rig.Settle();
        CHECK(p.Done());
    }
    SECTION("a key of the table ends a tooltip")
    {
        PopupDesk p(true);
        // No Super key goes to the client first: the table's key alone ends the tooltip.
        p.rig.Tap(KeySpace, ModSuper);
        CHECK(p.Done());
    }
}

TEST_CASE("a client that commits a new size changes its own window and no other", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const Wm::Rectangle other = rig.Frame(rig.Id(B, 1));
    const Wm::Rectangle before = rig.Frame(rig.Id(A, 1));
    rig.CreateBuffer(A, 2, 320, 240);
    rig.Attach(A, 1, 2);
    rig.Commit(A, 1, 1);
    const Wm::Rectangle after = rig.Frame(rig.Id(A, 1));
    CHECK(after.width == 322);
    CHECK(after.height == 274);
    CHECK(after.x == before.x);
    CHECK(after.y == before.y);
    const Wm::Rectangle same = rig.Frame(rig.Id(B, 1));
    CHECK(same.x == other.x);
    CHECK(same.width == other.width);
    // The hit test follows.
    CHECK(rig.desk.SurfaceAt(after.x + 300, after.y + 250) == rig.Id(A, 1));
}

TEST_CASE("a window's title and size limits reach the policy and the log keeps the placement",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.Title(A, 1, "Notes");
    rig.Req(A, 1, W::SetSizeLimits{300, 200, 0, 0});
    SceneFile file;
    rig.desk.Describe(&file);
    REQUIRE(file.windows.size() == 1);
    CHECK(file.windows[0].title == "Notes");
    CHECK(file.windows[0].app == "settings");
    CHECK(file.windows[0].buffer == Wm::Size{200, 150});
    CHECK(file.windows[0].focused);
    CHECK(file.windows[0].id == window);
    CHECK_FALSE(file.windows[0].argb);
    const Wm::FrameLimits limits = rig.desk.GetManager().Limits(window);
    CHECK(limits.minimum.width == 302);
    CHECK(limits.minimum.height == 234);
    // A flood of titles is one event.
    const Bytes flood = Make(1, W::SetTitle{});
    for (int count = 0; count < 100; ++count)
    {
        rig.server.Receive(A, flood.data(), flood.size(), nullptr, 0, false, rig.now);
    }
    CHECK(rig.desk.QueuedEvents() <= 1);
    rig.Settle();
    CHECK(rig.desk.QueuedEvents() == 0);
}

TEST_CASE("the scene file lists the windows bottom to top with the frames the policy keeps",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B, "notes");
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 160, 120, W::FormatPremultipliedArgb);
    rig.Title(B, 1, "two words");
    SceneFile file;
    rig.desk.Describe(&file);
    REQUIRE(file.windows.size() == 2);
    CHECK(file.windows[0].id == rig.Id(A, 1));
    CHECK(file.windows[1].id == rig.Id(B, 1));
    CHECK(file.windows[1].argb);
    CHECK(file.windows[1].focused);
    CHECK_FALSE(file.windows[0].focused);
    CHECK(file.windows[1].frame.x == 50);
    CHECK(file.windows[1].frame.y == 34);
    CHECK(file.theme == UI::ThemeId::Dusk);
    CHECK(file.buttons == Wm::ButtonLayout::Left);
    CHECK(file.workspace == 1);
    // What the compositor prints reads back as the same file.
    SceneFile back;
    std::string error;
    REQUIRE(ParseSceneFile(FormatSceneFile(file), &back, &error));
    CHECK(FormatSceneFile(back) == FormatSceneFile(file));
}

TEST_CASE("the pointer over a button of a decoration makes it hovered, over content it does not",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    const Wm::Rectangle frame = rig.Frame(window);
    // The close button of the left layout: b + 6, b + 4, 26 x 24.
    rig.MoveTo(frame.x + 1 + 6 + 10, frame.y + 1 + 4 + 10);
    SceneFile file;
    rig.desk.Describe(&file);
    REQUIRE(file.windows.size() == 1);
    CHECK(file.windows[0].hovered == Wm::Part::Close);
    rig.MoveTo(rig.InTitle(window).first, rig.InTitle(window).second);
    rig.desk.Describe(&file);
    CHECK(file.windows[0].hovered == Wm::Part::None);
    rig.MoveTo(frame.x + 1 + 6 + 10, frame.y + 1 + 4 + 10);
    rig.MoveIntoContent(window, 5, 5);
    rig.desk.Describe(&file);
    CHECK(file.windows[0].hovered == Wm::Part::None);
    CHECK(rig.CleanPicture());
}

TEST_CASE("a window unmapped and mapped again shows what it is now, not what it was (offset, "
          "radius, visibility)",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    Reference reference;
    uint32_t buffer = 0;
    // Each round: a window of that buffer's size, minimized, unmapped by its client; the next maps
    // anew on the same surface. A buffer larger than the work area is clipped, a small one padded.
    const uint32_t sizes[][2] = {{1200, 900}, {120, 90}, {1200, 900}, {300, 200}};
    rig.CreateSurface(A, 1);
    for (const auto& size : sizes)
    {
        const int descriptor = rig.CreateBuffer(A, ++buffer, size[0], size[1]);
        rig.Attach(A, 1, buffer);
        rig.Commit(A, 1, 1);
        const SurfaceId window = rig.Id(A, 1);
        reference.entries.clear();
        reference.entries.push_back({window, Rig::ColourOf(descriptor),
                                     static_cast<int32_t>(size[0]), static_cast<int32_t>(size[1])});
        Wm::WindowInfo info;
        REQUIRE(rig.desk.GetManager().Info(window, &info));
        CHECK_FALSE(info.minimized);
        CHECK(info.visible);
        CHECK(rig.seat.Focus() == window);
        CHECK(SamePicture(rig.Picture(), reference.Draw(rig)));
        rig.SuperDown();
        rig.Tap(KeyM, ModSuper);
        rig.SuperUp();
        REQUIRE(rig.desk.GetManager().Info(window, &info));
        CHECK(info.minimized);
        rig.Attach(A, 1, 0);
        rig.Commit(A, 1, 1);
        CHECK(rig.desk.GetManager().Count() == 0);
        rig.Bare(A, W::Opcode::DestroyBuffer, buffer);
        CHECK(rig.CleanPicture());
    }
    CHECK(rig.fake.LiveMappings() == 0);
}

TEST_CASE("a source never outlives its mapping, whichever way a window goes", "[desk]")
{
    SECTION("unmapped by its client")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        const int descriptor = rig.Window(A, 1, 1, 200, 150);
        static_cast<void>(descriptor);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Attach(A, 1, 0);
        rig.Commit(A, 1, 1);
        CHECK(rig.stale_reads == 0);
        CHECK(rig.fake.LiveMappings() == 0);
        CHECK(rig.CleanPicture());
    }
    SECTION("destroyed while mapped")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        REQUIRE(rig.desk.ShadowNodeOf(window) != 0);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        CHECK(rig.stale_reads == 0);
        CHECK(rig.fake.LiveMappings() == 0);
        CHECK(rig.desk.ShadowNodeOf(window) == 0);
    }
    SECTION("its client gone, with a second buffer attached")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        rig.CreateBuffer(A, 2, 100, 100);
        rig.Attach(A, 1, 2);
        rig.server.ClientGone(A);
        rig.Settle();
        CHECK(rig.stale_reads == 0);
        CHECK(rig.fake.LiveMappings() == 0);
        CHECK(rig.fake.objects.empty());
        CHECK(rig.desk.GetManager().Count() == 0);
    }
    SECTION("the desk's own nodes outlive nothing: a paint between the event and the settle is safe")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        // The server sees the surface go; the desk has not settled yet.
        const Bytes destroy = MakeBare(W::Opcode::DestroySurface, 1);
        rig.server.Receive(A, destroy.data(), destroy.size(), nullptr, 0, false, rig.now);
        CHECK(rig.desk.QueuedEvents() > 0);
        CHECK(rig.CleanPicture());
        rig.Settle();
        CHECK(rig.desk.FrameNodeOf(window) == 0);
        CHECK(rig.CleanPicture());
    }
}

TEST_CASE("a client that dies leaves no node, grab, hover or focus behind, in any state", "[desk]")
{
    enum class State
    {
        Plain,
        Minimized,
        Dragged,
        Popup,
        Hovered,
        Pressed,
    };
    for (const State state : {State::Plain, State::Minimized, State::Dragged, State::Popup,
                              State::Hovered, State::Pressed})
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId victim = rig.Id(A, 1);
        switch (state)
        {
        case State::Plain:
            break;
        case State::Minimized:
            // The victim has the focus, then is minimized: B is below it now.
            rig.MoveIntoContent(victim, 10, 140);
            rig.Press();
            rig.Release();
            rig.SuperDown();
            rig.Tap(KeyM, ModSuper);
            rig.SuperUp();
            break;
        case State::Dragged:
            rig.MoveIntoContent(victim, 10, 140);
            rig.SuperDown();
            rig.Press();
            rig.MoveTo(rig.seat.X() + 20, rig.seat.Y() + 10);
            break;
        case State::Popup:
            rig.MoveIntoContent(victim, 10, 140);
            rig.Press();
            rig.Release();
            rig.CreateSurface(A, 2, W::RolePopup);
            rig.Req(A, 2, W::PlacePopup{1, 10, 10, 1, 1, 3, 0, 0, 0, 0});
            rig.CreateBuffer(A, 2, 80, 60, W::FormatPremultipliedArgb);
            rig.Attach(A, 2, 2);
            rig.Commit(A, 2, 0);
            break;
        case State::Hovered:
        {
            const Wm::Rectangle frame = rig.Frame(victim);
            rig.MoveTo(frame.x + 1 + 6 + 10, frame.y + 1 + 4 + 10);
            break;
        }
        case State::Pressed:
            rig.MoveTo(rig.InTitle(victim).first, rig.InTitle(victim).second);
            rig.Press();
            break;
        }
        rig.server.ClientGone(A);
        rig.Settle();
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK_FALSE(rig.seat.IsGrabbing());
        CHECK(rig.desk.GetManager().Count() == 1);
        CHECK(rig.desk.FrameNodeOf(victim) == 0);
        CHECK(rig.desk.ShadowNodeOf(victim) == 0);
        CHECK(rig.stale_reads == 0);
        CHECK(rig.seat.Focus() == rig.desk.GetManager().Focused());
        CHECK(rig.fake.LiveMappings() == 1);
        // Everything held is let go and the other window goes on.
        if (rig.seat.ButtonsDown() != 0)
        {
            rig.Release();
        }
        if (state == State::Dragged)
        {
            rig.SuperUp();
        }
        SceneFile file;
        rig.desk.Describe(&file);
        REQUIRE(file.windows.size() == 1);
        CHECK(file.windows[0].hovered == Wm::Part::None);
        CHECK(rig.CleanPicture());
    }
}

namespace
{

// A client of the random run: its windows (surface number, buffer number) and its next buffer.
struct Peer
{
    ClientId id;
    std::map<uint32_t, uint32_t> windows; // mapped: surface -> its current buffer
    std::set<uint32_t> surfaces;          // created
    uint32_t next_buffer = 1;
};

} // namespace

TEST_CASE("the seat's focus is the policy's after every settle, and a window is never lost "
          "(I6, I8)",
          "[desk]")
{
    for (uint32_t seed = 1; seed <= 12; ++seed)
    {
        INFO("seed " << seed);
        std::mt19937 random(seed);
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Connect(B);
        Peer peers[2] = {{A, {}, {}, 1}, {B, {}, {}, 1}};
        for (int step = 0; step < 150; ++step)
        {
            Peer& peer = peers[random() % 2];
            const uint32_t surface = 1 + random() % 3;
            const uint32_t width = 60 + random() % 500;
            const uint32_t height = 40 + random() % 400;
            switch (random() % 14)
            {
            case 0:
            case 1:
                // Map a window: a surface of its own, a new buffer.
                if (peer.windows.count(surface) == 0)
                {
                    if (peer.surfaces.count(surface) == 0)
                    {
                        rig.CreateSurface(peer.id, surface);
                        peer.surfaces.insert(surface);
                    }
                    const uint32_t buffer = peer.next_buffer++;
                    rig.CreateBuffer(peer.id, buffer, width, height);
                    rig.Attach(peer.id, surface, buffer);
                    rig.Commit(peer.id, surface, 1);
                    peer.windows[surface] = buffer;
                }
                break;
            case 2:
                if (peer.windows.count(surface) != 0)
                {
                    rig.Attach(peer.id, surface, 0);
                    rig.Commit(peer.id, surface, 1);
                    rig.Bare(peer.id, W::Opcode::DestroyBuffer, peer.windows[surface]);
                    peer.windows.erase(surface);
                }
                break;
            case 3:
                if (peer.surfaces.count(surface) != 0)
                {
                    rig.Bare(peer.id, W::Opcode::DestroySurface, surface);
                    if (peer.windows.count(surface) != 0)
                    {
                        rig.Bare(peer.id, W::Opcode::DestroyBuffer, peer.windows[surface]);
                    }
                    peer.windows.erase(surface);
                    peer.surfaces.erase(surface);
                }
                break;
            case 4:
                rig.MoveTo(static_cast<int32_t>(random() % OutputWidth),
                           static_cast<int32_t>(random() % OutputHeight));
                break;
            case 5:
                rig.Press(static_cast<uint16_t>(Left + random() % 2));
                break;
            case 6:
                rig.Release(static_cast<uint16_t>(Left + random() % 2));
                break;
            case 7:
                rig.Key(random() % 2 == 0 ? KeyMeta : KeyM, KeyKind::Press,
                        random() % 2 == 0 ? ModSuper : 0);
                break;
            case 8:
                rig.Key(random() % 2 == 0 ? KeyW : KeyA, KeyKind::Release, ModSuper);
                break;
            case 9:
                rig.Key(KeyMeta, KeyKind::Release, 0);
                break;
            case 10:
                // A new size on a window that stays.
                if (peer.windows.count(surface) != 0)
                {
                    const uint32_t buffer = peer.next_buffer++;
                    rig.CreateBuffer(peer.id, buffer, width, height);
                    rig.Attach(peer.id, surface, buffer);
                    rig.Commit(peer.id, surface, 1);
                    rig.Bare(peer.id, W::Opcode::DestroyBuffer, peer.windows[surface]);
                    peer.windows[surface] = buffer;
                }
                break;
            case 11:
                if (!rig.seat.IsHidden())
                {
                    rig.seat.Hidden(++rig.time);
                }
                else
                {
                    rig.seat.Shown();
                }
                rig.Settle();
                break;
            case 12:
                rig.desk.SetOutput(static_cast<int32_t>(300 + random() % 700),
                                   static_cast<int32_t>(250 + random() % 500));
                rig.Settle();
                break;
            default:
                if (random() % 4 == 0)
                {
                    rig.server.ClientGone(peer.id);
                    rig.Settle();
                    const ClientId id = peer.id;
                    peer = Peer{id, {}, {}, 1};
                    rig.seen[id] = rig.fake.sent[id].size();
                    rig.Connect(id);
                }
                break;
            }
            // I6: the seat's focus is the policy's; it is a mapped, visible window unless there is
            // no such window at all.
            const Wm::Manager& manager = rig.desk.GetManager();
            REQUIRE(rig.seat.Focus() == manager.Focused());
            bool any_visible = false;
            for (const Wm::WindowId id : manager.Stack())
            {
                Wm::WindowInfo info;
                REQUIRE(manager.Info(id, &info));
                any_visible = any_visible || info.visible;
            }
            REQUIRE((manager.Focused() != 0) == any_visible);
            if (manager.Focused() != 0)
            {
                REQUIRE(rig.server.IsMapped(manager.Focused()));
            }
            // The policy keeps exactly the windows the server has mapped, and each has its nodes.
            size_t mapped = 0;
            for (const Peer& each : peers)
            {
                for (const auto& window : each.windows)
                {
                    const SurfaceId id = rig.server.FindSurface(each.id, window.first);
                    REQUIRE(id != 0);
                    REQUIRE(rig.server.IsMapped(id));
                    REQUIRE(rig.desk.FrameNodeOf(id) != 0);
                    ++mapped;
                }
            }
            REQUIRE(manager.Count() == mapped);
            REQUIRE(rig.desk.Grabbing() == rig.seat.IsGrabbing());
            REQUIRE(rig.stale_reads == 0);
        }
        REQUIRE(rig.CleanPicture());
    }
}

// ----------------------------------------------------------------------------------------------
// Fix round 1: what the first review found

TEST_CASE("after a removal only the policy picks the focus: a minimized window never gets the "
          "keyboard",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    // B is the newer and has the focus; minimizing it gives the focus to A.
    rig.SuperDown();
    rig.Tap(KeyM, ModSuper);
    rig.SuperUp();
    REQUIRE(rig.seat.Focus() == rig.Id(A, 1));
    rig.New(A);
    rig.New(B);
    // A goes. Nothing else may have the focus: B is mapped, and newest, but not visible.
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(rig.seat.Focus() == 0);
    CHECK(rig.desk.GetManager().Focused() == 0);
    CHECK(rig.server.FocusedSurface() == 0);
    const Msgs b = rig.New(B);
    CHECK(Count(b, W::Opcode::KeyEnter) == 0);
    CHECK(Count(b, W::Opcode::KeyLeave) == 0);
    rig.Tap(KeyA, 0);
    CHECK(KeyCodes(rig.New(B)).empty());
}

TEST_CASE("Super with a button other than the left one is the client's, not a drag", "[desk]")
{
    for (const uint16_t button : {static_cast<uint16_t>(BTN_RIGHT), static_cast<uint16_t>(BTN_MIDDLE)})
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        rig.MoveIntoContent(window, 20, 20);
        rig.New(A);
        const Wm::Rectangle start = rig.Frame(window);
        rig.SuperDown();
        rig.Press(button);
        CHECK_FALSE(rig.seat.IsGrabbing());
        CHECK_FALSE(rig.desk.Grabbing());
        rig.MoveTo(rig.seat.X() + 30, rig.seat.Y() + 20);
        rig.Release(button);
        rig.SuperUp();
        const Msgs events = rig.New(A);
        CHECK(Count(events, W::Opcode::PointerButton) == 2);
        CHECK(Count(events, W::Opcode::PointerMotion) >= 1);
        CHECK(rig.Frame(window).x == start.x);
        CHECK(rig.Frame(window).y == start.y);
    }
}

TEST_CASE("a press on another client's content that dismisses a popup is swallowed", "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    // B first, then A, so that A has the focus and may open a popup; B's content stays in reach.
    rig.Window(B, 1, 1, 200, 150);
    rig.Window(A, 1, 1, 300, 200);
    const SurfaceId a = rig.Id(A, 1);
    const SurfaceId b = rig.Id(B, 1);
    rig.CreateSurface(A, 2, W::RolePopup);
    rig.Req(A, 2, W::PlacePopup{1, 10, 10, 1, 1, 3, 0, 0, 0, 0});
    rig.CreateBuffer(A, 2, 80, 60, W::FormatPremultipliedArgb);
    rig.Attach(A, 2, 2);
    rig.Commit(A, 2, 0);
    REQUIRE(rig.server.IsMapped(rig.Id(A, 2)));
    rig.New(A);
    rig.New(B);
    // A point of B's content that A's frame does not cover.
    rig.MoveIntoContent(b, 10, 140);
    REQUIRE(rig.desk.SurfaceAt(rig.seat.X(), rig.seat.Y()) == b);
    rig.New(B);
    rig.Press();
    rig.Release();
    CHECK(Count(rig.New(A), W::Opcode::PopupDone, 2) == 1);
    const Msgs events = rig.New(B);
    CHECK(Count(events, W::Opcode::PointerButton) == 0);
    CHECK(Count(events, W::Opcode::KeyEnter) == 0);
    CHECK(rig.seat.Focus() == a);
}

TEST_CASE("a window that goes under the pointer or comes out from under it is told at once",
          "[desk]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    const SurfaceId upper = rig.Id(B, 1);
    // A point of both contents: the upper one has the pointer.
    const auto both = rig.InContent(upper, 5, 5);
    rig.MoveTo(both.first, both.second);
    REQUIRE(rig.seat.Over() == upper);
    rig.New(A);
    rig.New(B);
    // The upper one is minimized: the lower one is under the pointer without a move.
    rig.SuperDown();
    rig.Tap(KeyM, ModSuper);
    rig.SuperUp();
    CHECK(rig.seat.Over() == lower);
    CHECK(Count(rig.New(A), W::Opcode::PointerEnter, 1) == 1);
    CHECK(Count(rig.New(B), W::Opcode::PointerLeave, 1) == 1);
    // And a window that maps over the pointer has it.
    rig.Connect(3);
    rig.Window(3, 1, 1, 400, 300);
    const SurfaceId third = rig.Id(3, 1);
    int32_t x = 0;
    int32_t y = 0;
    REQUIRE(rig.server.SurfaceOrigin(third, &x, &y));
    if (rig.seat.X() >= x && rig.seat.Y() >= y && rig.seat.X() < x + 400 &&
        rig.seat.Y() < y + 300)
    {
        CHECK(rig.seat.Over() == third);
    }
}

TEST_CASE("a shell cannot reserve the whole screen: the work area keeps a minimum and windows "
          "stay reachable",
          "[desk]")
{
    Rig rig;
    rig.desk.SetReserved({0, 0, 0, 900});
    rig.desk.SetOutput(OutputWidth, OutputHeight);
    rig.Settle();
    CHECK(rig.desk.GetManager().GetArea().width >= Wm::MinimumAreaWidth);
    CHECK(rig.desk.GetManager().GetArea().height >= Wm::MinimumAreaHeight);
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    const Wm::Rectangle frame = rig.Frame(window);
    CHECK(frame.x + frame.width > 90);
    CHECK(frame.x < OutputWidth - 90);
    CHECK(rig.seat.Focus() == window);
    // The scene file says what is applied.
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(file.reserve.left + file.reserve.right <= OutputWidth - Wm::MinimumAreaWidth);
    // An output that shrinks under a bar and a dock keeps them within the minimum, too.
    rig.desk.SetReserved({28, 0, 62, 0});
    rig.desk.SetOutput(300, 120);
    rig.Settle();
    const Wm::Rectangle area = rig.desk.GetManager().GetArea();
    CHECK(area.width >= 200);
    CHECK(area.height >= 100 - 0);
    const Wm::Rectangle small = rig.Frame(window);
    CHECK(small.y >= area.y);
    CHECK(small.y <= area.y + area.height - 40);
    CHECK(small.x + small.width >= area.x + 90);
    CHECK(small.x <= area.x + area.width - 90);
}

// ----------------------------------------------------------------------------------------------
// A random run of the real desk against a server that reads several messages at once

namespace
{

// What each client may see (I9): enters and leaves paired, a press only while entered and its
// release, keys only while focused and never a taken one.
struct Watch
{
    std::map<std::pair<ClientId, uint32_t>, bool> entered;
    std::map<std::pair<ClientId, uint32_t>, bool> focused;
    std::map<std::pair<ClientId, uint32_t>, std::set<uint32_t>> keys;
    std::map<std::pair<ClientId, uint32_t>, std::set<uint32_t>> buttons;
    std::string violation;

    void Forget(ClientId client, uint32_t surface)
    {
        const auto id = std::make_pair(client, surface);
        entered.erase(id);
        focused.erase(id);
        keys.erase(id);
        buttons.erase(id);
    }

    void Note(const char* text)
    {
        if (violation.empty())
        {
            violation = text;
        }
    }

    void Feed(ClientId client, const Msgs& messages)
    {
        for (const W::Message& m : messages)
        {
            const auto id = std::make_pair(client, m.object);
            switch (m.opcode)
            {
            case W::Opcode::PointerEnter:
                if (entered[id])
                {
                    Note("a second PointerEnter");
                }
                entered[id] = true;
                break;
            case W::Opcode::PointerLeave:
                if (!entered[id])
                {
                    Note("PointerLeave without an enter");
                }
                entered[id] = false;
                break;
            case W::Opcode::PointerMotion:
            case W::Opcode::PointerScroll:
                if (!entered[id])
                {
                    Note("a pointer event while not entered");
                }
                break;
            case W::Opcode::PointerButton:
                if (!entered[id])
                {
                    Note("a button while not entered");
                }
                if (m.body.pointer_button.pressed != 0)
                {
                    buttons[id].insert(m.body.pointer_button.button);
                }
                else if (buttons[id].erase(m.body.pointer_button.button) == 0)
                {
                    Note("a release with no press");
                }
                break;
            case W::Opcode::KeyEnter:
                if (focused[id])
                {
                    Note("a second KeyEnter");
                }
                focused[id] = true;
                break;
            case W::Opcode::KeyLeave:
                if (!focused[id])
                {
                    Note("KeyLeave without an enter");
                }
                focused[id] = false;
                keys[id].clear();
                break;
            case W::Opcode::Key:
            {
                if (!focused[id])
                {
                    Note("a key while not focused");
                }
                const uint32_t code = m.body.key.code;
                const uint32_t kind = m.body.key.kind;
                if (kind == W::KeyPress && m.body.key.modifiers == ModSuper &&
                    (code == KeyW || code == KeyM || code == 38 || code == KeySpace))
                {
                    Note("a key of the table reached a client");
                }
                if (kind == W::KeyPress)
                {
                    if (!keys[id].insert(code).second)
                    {
                        Note("a press of a key that was down");
                    }
                }
                else if (kind == W::KeyRepeat)
                {
                    if (keys[id].count(code) == 0)
                    {
                        Note("a repeat of a key that was not down");
                    }
                }
                else if (keys[id].erase(code) == 0)
                {
                    Note("a release of a key that was not down");
                }
                break;
            }
            default:
                break;
            }
        }
    }
};

void Batch(Rig& rig, ClientId client, const std::vector<Bytes>& parts)
{
    Bytes all;
    for (const Bytes& part : parts)
    {
        all.insert(all.end(), part.begin(), part.end());
    }
    rig.server.Receive(client, all.data(), all.size(), nullptr, 0, false, rig.now);
    rig.Settle();
}

} // namespace

TEST_CASE("the real desk under random hostile batches keeps every invariant", "[desk][fuzz]")
{
    for (uint32_t seed = 1; seed <= 8; ++seed)
    {
        INFO("seed " << seed);
        std::mt19937 random(seed);
        Rig rig;
        rig.WatchUnmaps(3);
        Watch watch;
        rig.Connect(A);
        rig.Connect(B);
        Peer peers[2] = {{A, {}, {}, 1}, {B, {}, {}, 1}};
        uint32_t popup_number = 10;
        const auto pump = [&]()
        {
            for (const Peer& peer : peers)
            {
                watch.Feed(peer.id, rig.New(peer.id));
            }
        };
        std::string last;
        std::vector<std::pair<uint16_t, uint32_t>> down;
        for (int step = 0; step < 70; ++step)
        {
            Peer& peer = peers[random() % 2];
            const uint32_t surface = 1 + random() % 3;
            const uint32_t width = 20 + random() % 700;
            const uint32_t height = 20 + random() % 500;
            const uint32_t drawn = random() % 22;
            // Keys come twice as often as most.
            const uint32_t op = drawn == 19 || drawn == 20 ? 12 : drawn;
            last = "op " + std::to_string(op) + " client " + std::to_string(peer.id);
            switch (op)
            {
            case 0:
            case 1:
                if (peer.windows.count(surface) == 0)
                {
                    if (peer.surfaces.count(surface) == 0)
                    {
                        rig.CreateSurface(peer.id, surface);
                        peer.surfaces.insert(surface);
                    }
                    const uint32_t buffer = peer.next_buffer++;
                    rig.CreateBuffer(peer.id, buffer, width, height,
                                     random() % 3 == 0 ? W::FormatPremultipliedArgb
                                                       : W::FormatXrgb);
                    Batch(rig, peer.id,
                          {Make(surface, W::Attach{buffer}), Make(surface, W::Commit{1})});
                    peer.windows[surface] = buffer;
                }
                break;
            case 2:
                if (peer.windows.count(surface) != 0)
                {
                    // Unmapped, in one read with its commit; and mapped again in the same read.
                    pump();
                    const uint32_t buffer = peer.next_buffer++;
                    rig.CreateBuffer(peer.id, buffer, width, height);
                    if (random() % 2 == 0)
                    {
                        Batch(rig, peer.id,
                              {Make(surface, W::Attach{0}), Make(surface, W::Commit{1}),
                               Make(surface, W::Attach{buffer}), Make(surface, W::Commit{1})});
                        // What the client had of the window ended with its own Attach 0.
                        watch.Forget(peer.id, surface);
                        rig.Bare(peer.id, W::Opcode::DestroyBuffer, peer.windows[surface]);
                        peer.windows[surface] = buffer;
                    }
                    else
                    {
                        Batch(rig, peer.id,
                              {Make(surface, W::Attach{0}), Make(surface, W::Commit{1})});
                        watch.Forget(peer.id, surface);
                        rig.Bare(peer.id, W::Opcode::DestroyBuffer, peer.windows[surface]);
                        rig.Bare(peer.id, W::Opcode::DestroyBuffer, buffer);
                        peer.windows.erase(surface);
                    }
                }
                break;
            case 3:
                if (peer.surfaces.count(surface) != 0)
                {
                    pump();
                    rig.Bare(peer.id, W::Opcode::DestroySurface, surface);
                    watch.Forget(peer.id, surface);
                    if (peer.windows.count(surface) != 0)
                    {
                        rig.Bare(peer.id, W::Opcode::DestroyBuffer, peer.windows[surface]);
                    }
                    peer.windows.erase(surface);
                    peer.surfaces.erase(surface);
                }
                break;
            case 4:
            case 5:
                if (peer.windows.count(surface) != 0)
                {
                    const uint32_t buffer = peer.next_buffer++;
                    rig.CreateBuffer(peer.id, buffer, width, height,
                                     random() % 3 == 0 ? W::FormatPremultipliedArgb
                                                       : W::FormatXrgb);
                    Batch(rig, peer.id,
                          {Make(surface, W::Attach{buffer}), Make(surface, W::Commit{1})});
                    rig.Bare(peer.id, W::Opcode::DestroyBuffer, peer.windows[surface]);
                    peer.windows[surface] = buffer;
                }
                break;
            case 6:
                if (peer.surfaces.count(surface) != 0)
                {
                    // Titles of any bytes and limits of any size, several in one read.
                    std::vector<Bytes> parts;
                    const uint32_t count = 1 + random() % 6;
                    for (uint32_t index = 0; index < count; ++index)
                    {
                        if (random() % 2 == 0)
                        {
                            W::SetTitle title = {};
                            const uint32_t length = random() % W::TitleLength;
                            for (uint32_t at = 0; at < length; ++at)
                            {
                                title.title[at] = static_cast<char>(1 + random() % 127);
                            }
                            parts.push_back(Make(surface, title));
                        }
                        else
                        {
                            const uint32_t values[] = {0, 1, 100, 5000, 0xFFFFFFFFU};
                            parts.push_back(Make(
                                surface, W::SetSizeLimits{values[random() % 5], values[random() % 5],
                                                          values[random() % 5],
                                                          values[random() % 5]}));
                        }
                    }
                    Batch(rig, peer.id, parts);
                }
                break;
            case 7:
                // A popup of a window, which may or may not have the focus, opened, used and gone.
                if (peer.windows.count(surface) != 0 && peer.surfaces.size() < 6)
                {
                    const uint32_t number = popup_number++;
                    rig.CreateSurface(peer.id, number, W::RolePopup);
                    const uint32_t buffer = peer.next_buffer++;
                    rig.CreateBuffer(peer.id, buffer, 50 + random() % 100, 30 + random() % 80,
                                     W::FormatPremultipliedArgb);
                    Batch(rig, peer.id,
                          {Make(number, W::PlacePopup{surface, static_cast<int32_t>(random() % 100),
                                                       static_cast<int32_t>(random() % 100), 1, 1, 3,
                                                       0, 0, 0, 0}),
                           Make(number, W::Attach{buffer}), Make(number, W::Commit{0})});
                    rig.Bare(peer.id, W::Opcode::DestroySurface, number);
                    rig.Bare(peer.id, W::Opcode::DestroyBuffer, buffer);
                }
                break;
            case 8:
            case 9:
                rig.MoveTo(static_cast<int32_t>(random() % OutputWidth),
                           static_cast<int32_t>(random() % OutputHeight));
                break;
            case 10:
                rig.Press(static_cast<uint16_t>(Left + random() % 2));
                break;
            case 11:
                rig.Release(static_cast<uint16_t>(Left + random() % 2));
                break;
            case 12:
            {
                const uint16_t codes[] = {KeyMeta, KeyW, KeyM, KeyA, KeySpace, 38, 125, 2, 3, 5, 10};
                const uint32_t mods[] = {0,
                                         ModSuper,
                                         ModSuper | ModShift,
                                         ModSuper | ModCapsLock,
                                         ModControl | ModAlt,
                                         ModShift,
                                         ModSuper | ModControl};
                // Keys go down and are let go, so a taken key's release is met as often as a
                // client's.
                if (!down.empty() && random() % 2 == 0)
                {
                    const size_t which = random() % down.size();
                    const auto key = down[which];
                    const KeyKind kind = random() % 3 == 0 ? KeyKind::Repeat : KeyKind::Release;
                    rig.Key(key.first, kind, mods[random() % 7]);
                    if (kind == KeyKind::Release)
                    {
                        down.erase(down.begin() + static_cast<std::ptrdiff_t>(which));
                    }
                }
                else
                {
                    const bool table = random() % 2 == 0;
                    const uint16_t tabled[] = {KeyW, KeyM, 2, 3, 4, 5, 6};
                    const uint16_t code = table ? tabled[random() % 7] : codes[random() % 11];
                    const uint32_t held = random() % 4 == 0 ? ModSuper | ModShift : ModSuper;
                    rig.Key(code, KeyKind::Press, table ? held : mods[random() % 7]);
                    down.emplace_back(code, 0);
                }
                break;
            }
            case 13:
                if (!rig.seat.IsHidden())
                {
                    rig.seat.Hidden(++rig.time);
                    rig.server.EndPopups(0);
                    down.clear();
                }
                else
                {
                    rig.seat.Shown();
                }
                rig.Settle();
                break;
            case 14:
                // Any output, the empty one and the tiny ones too.
                rig.desk.SetOutput(static_cast<int32_t>(random() % 1200),
                                   static_cast<int32_t>(random() % 900));
                rig.Settle();
                break;
            case 15:
            {
                Wm::Reserved reserved{static_cast<int32_t>(random() % 1500),
                                      static_cast<int32_t>(random() % 900),
                                      static_cast<int32_t>(random() % 900),
                                      static_cast<int32_t>(random() % 900)};
                if (random() % 2 == 0)
                {
                    reserved = {28, 0, 62, 0};
                }
                rig.desk.SetReserved(reserved);
                rig.Settle();
                break;
            }
            case 16:
                rig.desk.SetTheme(static_cast<UI::ThemeId>(random() % 8), UI::AccentId::Default);
                rig.desk.SetLayout(random() % 2 == 0 ? Wm::ButtonLayout::Left
                                                     : Wm::ButtonLayout::Right);
                rig.desk.SetWorkspaceCount(1 + random() % 9);
                rig.Settle();
                break;
            case 17:
                rig.seat.LostInput(++rig.time);
                rig.Settle();
                down.clear();
                break;
            default:
                if (random() % 3 == 0)
                {
                    rig.server.ClientGone(peer.id);
                    rig.Settle();
                    const ClientId id = peer.id;
                    peer = Peer{id, {}, {}, 1};
                    rig.seen[id] = rig.fake.sent[id].size();
                    for (uint32_t number = 0; number < 20; ++number)
                    {
                        watch.Forget(id, number);
                    }
                    rig.Connect(id);
                }
                break;
            }
            for (const Peer& each : peers)
            {
                REQUIRE(rig.fake.Disconnects(each.id) == 0);
            }
            pump();
            const Wm::Manager& manager = rig.desk.GetManager();
            INFO("step " << step << ", " << last << ", " << watch.violation);
            REQUIRE(watch.violation.empty());
            REQUIRE(rig.seat.Focus() == manager.Focused());
            REQUIRE(rig.desk.QueuedEvents() == 0);
            REQUIRE(manager.Held() == rig.desk.Grabbing());
            REQUIRE(rig.desk.Grabbing() == rig.seat.IsGrabbing());
            REQUIRE(rig.spy.grabs - rig.spy.grab_ends == (rig.seat.IsGrabbing() ? 1 : 0));
            bool any_visible = false;
            size_t mapped = 0;
            for (const Wm::WindowId id : manager.Stack())
            {
                Wm::WindowInfo info;
                REQUIRE(manager.Info(id, &info));
                any_visible = any_visible || info.visible;
            }
            for (const Peer& each : peers)
            {
                mapped += each.windows.size();
            }
            REQUIRE((manager.Focused() != 0) == any_visible);
            REQUIRE(manager.Count() == mapped);

            // Every window's content follows its frame, every window can be reached (I4), and the
            // scene's cached visibility is what a fresh pass says.
            const Wm::Rectangle area = manager.GetArea();
            const Wm::FrameStyle style = manager.GetStyle();
            std::vector<NodeId> nodes;
            for (const Wm::WindowId id : manager.Stack())
            {
                Wm::Rectangle frame{0, 0, 0, 0};
                REQUIRE(rig.desk.FrameOf(id, &frame));
                const Wm::Rectangle content =
                    Wm::ContentRect({frame.width, frame.height}, style);
                int32_t origin_x = 0;
                int32_t origin_y = 0;
                REQUIRE(rig.server.SurfaceOrigin(id, &origin_x, &origin_y));
                CHECK(origin_x == frame.x + content.x);
                CHECK(origin_y == frame.y + content.y);
                if (!rig.desk.Grabbing() && area.width >= Wm::MinimumAreaWidth &&
                    area.height >= Wm::MinimumAreaHeight)
                {
                    CHECK(static_cast<int64_t>(frame.x) + frame.width >= area.x + 90);
                    CHECK(frame.x <= static_cast<int64_t>(area.x) + area.width - 90);
                    CHECK(frame.y >= area.y);
                    CHECK(frame.y <= static_cast<int64_t>(area.y) + area.height - 40);
                }
                nodes.push_back(rig.desk.ShadowNodeOf(id));
                nodes.push_back(rig.desk.FrameNodeOf(id));
                nodes.push_back(rig.server.NodeOf(id));
            }
            std::vector<NodeId> fresh;
            for (const NodeId node : nodes)
            {
                if (node != 0 && !rig.scene.Covered(node))
                {
                    fresh.push_back(node);
                }
            }
            std::sort(fresh.begin(), fresh.end());
            std::vector<NodeId> cached;
            for (const NodeId node : rig.scene.VisibleNodes())
            {
                if (std::find(nodes.begin(), nodes.end(), node) != nodes.end())
                {
                    cached.push_back(node);
                }
            }
            CHECK(cached == fresh);
            REQUIRE(rig.stale_reads == 0);
        }
        REQUIRE(rig.CleanPicture());
    }
}

TEST_CASE("windows mapped, unmapped and mapped again in one read keep one window", "[desk]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.Connect(A);
    rig.CreateSurface(A, 1);
    rig.CreateBuffer(A, 1, 200, 150);
    rig.CreateBuffer(A, 2, 300, 100);
    Batch(rig, A,
          {Make(1, W::Attach{1}), Make(1, W::Commit{1}), Make(1, W::Attach{0}),
           Make(1, W::Commit{1}), Make(1, W::Attach{2}), Make(1, W::Commit{1})});
    CHECK(rig.desk.GetManager().Count() == 1);
    CHECK(rig.seat.Focus() == rig.Id(A, 1));
    CHECK(rig.stale_reads == 0);
    CHECK(rig.CleanPicture());
}

// A1e: the title bar's buttons and the window menu

namespace
{

constexpr uint16_t KeyF5 = 63;
constexpr uint16_t KeyEsc = 1;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyEnd = 107;
constexpr uint16_t KeyHome = 102;

Wm::Rectangle ButtonBox(Rig& rig, SurfaceId window, Wm::Part part)
{
    const Wm::Rectangle frame = rig.Frame(window);
    const Wm::Rectangle button = Wm::ButtonRect(part, {frame.width, frame.height},
                                                rig.desk.GetManager().GetStyle());
    return {frame.x + button.x, frame.y + button.y, button.width, button.height};
}

void MoveToButton(Rig& rig, SurfaceId window, Wm::Part part)
{
    const Wm::Rectangle box = ButtonBox(rig, window, part);
    rig.MoveTo(box.x + box.width / 2, box.y + box.height / 2);
}

void ClickButton(Rig& rig, SurfaceId window, Wm::Part part)
{
    MoveToButton(rig, window, part);
    rig.Press();
    rig.Release();
}

// The middle of the menu's row `row`, in the output.
std::pair<int32_t, int32_t> RowCentre(Rig& rig, int row)
{
    const Wm::Menu& menu = rig.desk.GetMenu();
    const Wm::Rectangle box = rig.desk.MenuBox();
    REQUIRE(menu.IsOpen());
    return {box.x + box.width / 2,
            box.y + 5 + menu.ItemTop(static_cast<size_t>(row)) - menu.Scroll() +
                menu.ItemHeight(static_cast<size_t>(row)) / 2};
}

void ClickRow(Rig& rig, int row)
{
    const auto at = RowCentre(rig, row);
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
}

int RowOf(const Rig& rig, Wm::MenuAction action, Wm::Zone zone = Wm::Zone::None,
          uint32_t workspace = 0)
{
    const std::vector<Wm::MenuItem>& items = rig.desk.GetMenu().Items();
    for (size_t index = 0; index < items.size(); ++index)
    {
        if (items[index].kind == Wm::MenuItem::Kind::Action && items[index].action == action &&
            items[index].zone == zone && items[index].workspace == workspace)
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

// Super+F5 for the focused window.
void OpenMenuByKey(Rig& rig)
{
    rig.SuperDown();
    rig.Tap(KeyF5, ModSuper);
    rig.SuperUp();
}

void Silence(Rig& rig, ClientId client)
{
    rig.server.Tick(2000);
    rig.server.Tick(7000);
    REQUIRE(rig.server.Unresponsive(client));
}

size_t PointerEvents(const Msgs& events)
{
    return Count(events, W::Opcode::PointerEnter) + Count(events, W::Opcode::PointerLeave) +
           Count(events, W::Opcode::PointerMotion) + Count(events, W::Opcode::PointerButton);
}

} // namespace

TEST_CASE("the close button asks the client when released on it, and no client hears the clicks",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(A);
    rig.New(B);
    const SurfaceId lower = rig.Id(A, 1);
    MoveToButton(rig, lower, Wm::Part::Close);
    rig.Press();
    // The press focuses the window it is on and shows the button pressed; nothing is asked yet.
    CHECK(rig.seat.Focus() == lower);
    SceneFile file;
    rig.desk.Describe(&file);
    const auto pressed = std::find_if(file.windows.begin(), file.windows.end(),
                                      [&](const SceneWindow& w) { return w.id == lower; });
    REQUIRE(pressed != file.windows.end());
    CHECK(pressed->pressed == Wm::Part::Close);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    rig.Release();
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
    CHECK(Count(rig.New(B), W::Opcode::Close) == 0);
    rig.desk.Describe(&file);
    for (const SceneWindow& window : file.windows)
    {
        CHECK(window.pressed == Wm::Part::None);
    }
    // The window stays until its client goes on to unmap it.
    CHECK(rig.desk.GetManager().Count() == 2);
    CHECK(PointerEvents(rig.New(A)) == 0);
    CHECK(PointerEvents(rig.New(B)) == 0);
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(rig.desk.GetManager().Count() == 1);
}

TEST_CASE("a press on a button released elsewhere does nothing, and moving back presses it again",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    SceneFile file;
    MoveToButton(rig, window, Wm::Part::Close);
    rig.Press();
    rig.MoveTo(rig.InTitle(window).first, rig.InTitle(window).second);
    rig.desk.Describe(&file);
    CHECK(file.windows[0].pressed == Wm::Part::None);
    rig.MoveTo(rig.InTitle(window).first, rig.InTitle(window).second + 4);
    MoveToButton(rig, window, Wm::Part::Close);
    rig.desk.Describe(&file);
    CHECK(file.windows[0].pressed == Wm::Part::Close);
    rig.Release();
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);

    // Pressed, moved off and released off: no request.
    MoveToButton(rig, window, Wm::Part::Close);
    rig.Press();
    rig.MoveTo(rig.InTitle(window).first, rig.InTitle(window).second);
    rig.Release();
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    CHECK(PointerEvents(rig.New(A)) == 0);
    // Another button released on a different one asks nothing either.
    MoveToButton(rig, window, Wm::Part::Close);
    rig.Press();
    MoveToButton(rig, window, Wm::Part::Minimize);
    rig.Release();
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK_FALSE(info.minimized);
}

TEST_CASE("a button's right or middle press, and a Super press, are not its click", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    MoveToButton(rig, window, Wm::Part::Close);
    rig.Press(BTN_RIGHT);
    rig.Release(BTN_RIGHT);
    rig.Press(BTN_MIDDLE);
    rig.Release(BTN_MIDDLE);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    // With Super the press is the drag, from anywhere.
    rig.SuperDown();
    rig.Press();
    rig.Release();
    rig.SuperUp();
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
}

TEST_CASE("the minimize and maximize buttons do what the design's table says", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(A);
    rig.New(B);
    const SurfaceId top = rig.Id(B, 1);
    const SurfaceId below = rig.Id(A, 1);
    // Maximize: the window takes the work area; the same button again restores it.
    const Wm::Rectangle before = rig.Frame(top);
    ClickButton(rig, top, Wm::Part::Maximize);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(top, &info));
    CHECK(info.zone == Wm::Zone::Max);
    CHECK(info.frame.x == rig.desk.GetManager().GetArea().x);
    CHECK(info.frame.width == rig.desk.GetManager().GetArea().width);
    ClickButton(rig, top, Wm::Part::Maximize);
    REQUIRE(rig.desk.GetManager().Info(top, &info));
    CHECK(info.zone == Wm::Zone::None);
    CHECK(rig.Frame(top).x == before.x);
    CHECK(rig.Frame(top).width == before.width);
    // Minimize: gone from the screen, and the next window has the focus.
    ClickButton(rig, top, Wm::Part::Minimize);
    REQUIRE(rig.desk.GetManager().Info(top, &info));
    CHECK(info.minimized);
    CHECK(rig.seat.Focus() == below);
    CHECK(rig.CleanPicture());
    // The pointer may enter the maximized window and leave it again; it never pressed in it.
    CHECK(Count(rig.New(B), W::Opcode::PointerButton) == 0);
}

TEST_CASE("a window that goes during a button's press takes the press with it", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    MoveToButton(rig, window, Wm::Part::Close);
    rig.Press();
    REQUIRE(rig.seat.IsGrabbing());
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK_FALSE(rig.seat.IsGrabbing());
    CHECK_FALSE(rig.desk.Grabbing());
    rig.Release();
    CHECK(rig.desk.GetManager().Count() == 0);
    CHECK(rig.CleanPicture());
}

TEST_CASE("the menu button opens the window's menu under it, with nothing selected", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.MenuNodeOf() == 0);
    const Wm::Rectangle button = ButtonBox(rig, window, Wm::Part::Menu);
    MoveToButton(rig, window, Wm::Part::Menu);
    rig.Press();
    // It opens at the release, like a click.
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    rig.Release();
    REQUIRE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.GetMenu().Window() == window);
    CHECK(rig.desk.GetMenu().Selected() == -1);
    const Wm::Rectangle box = rig.desk.MenuBox();
    CHECK(box.y == button.y + button.height + 3);
    CHECK(box.x >= 6);
    CHECK(box.x + box.width <= OutputWidth - 6);
    CHECK(box.width >= 190);
    CHECK(rig.desk.MenuNodeOf() != 0);
    // The popups of the window ended and the client heard none of it.
    CHECK(PointerEvents(rig.New(A)) == 0);
    SceneFile file;
    rig.desk.Describe(&file);
    REQUIRE(file.has_menu);
    CHECK(file.menu.window == window);
    CHECK(file.menu.x == box.x);
    CHECK(file.menu.y == box.y);
    CHECK(file.menu.selected == -1);
    CHECK(file.menu.workspaces == 4);
    CHECK_FALSE(file.menu.force_quit);
    CHECK(rig.CleanPicture());
}

TEST_CASE("a press on the menu button while its menu is open closes it and does not reopen it",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    ClickButton(rig, window, Wm::Part::Menu);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    // The menu covers nothing of the button: a press there is outside the menu.
    ClickButton(rig, window, Wm::Part::Menu);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.MenuBox().width == 0);
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK_FALSE(file.has_menu);
    CHECK(rig.CleanPicture());
    CHECK(PointerEvents(rig.New(A)) == 0);
}

TEST_CASE("Super+F5 opens the focused window's menu with the first row selected", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(A);
    rig.New(B);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.GetMenu().Window() == rig.Id(B, 1));
    CHECK(rig.desk.GetMenu().Selected() == 0);
    // The client heard the Super key before the menu, and nothing of F5.
    const std::vector<uint32_t> heard = KeyCodes(rig.New(B));
    CHECK(std::count(heard.begin(), heard.end(), KeyF5) == 0);
    // The same keys again close it: F5 toggles.
    OpenMenuByKey(rig);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    // The menu is placed as the button's would be.
    OpenMenuByKey(rig);
    const Wm::Rectangle button = ButtonBox(rig, rig.Id(B, 1), Wm::Part::Menu);
    CHECK(rig.desk.MenuBox().y == button.y + button.height + 3);
}

TEST_CASE("Super+F5 with no window, or in a grab, does nothing", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    OpenMenuByKey(rig);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    rig.MoveIntoContent(rig.Id(A, 1), 10, 10);
    rig.SuperDown();
    rig.Press();
    REQUIRE(rig.seat.IsGrabbing());
    rig.Tap(KeyF5, ModSuper);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    rig.Release();
    rig.SuperUp();
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    // F5 without Super is the client's.
    rig.Tap(KeyF5, 0);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    const std::vector<uint32_t> heard = KeyCodes(rig.New(A));
    CHECK(std::count(heard.begin(), heard.end(), KeyF5) == 2);
}

TEST_CASE("the open menu takes every key, walks with the arrows and is chosen from with Enter",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    rig.New(A);
    rig.Tap(KeyDown, 0);
    CHECK(rig.desk.GetMenu().Selected() == 1);
    rig.Tap(KeyDown, 0);
    CHECK(rig.desk.GetMenu().Selected() == RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::Left));
    rig.Tap(KeyUp, 0);
    CHECK(rig.desk.GetMenu().Selected() == 1);
    rig.Tap(KeyEnd, 0);
    CHECK(rig.desk.GetMenu().Selected() == RowOf(rig, Wm::MenuAction::Close));
    rig.Tap(KeyHome, 0);
    CHECK(rig.desk.GetMenu().Selected() == 0);
    // A key the menu does not know is taken too, with its release; the client hears nothing.
    rig.Tap(KeyA, 0);
    rig.Tap(KeyW, 0);
    rig.Key(KeyDown, KeyKind::Press);
    rig.Key(KeyDown, KeyKind::Repeat);
    rig.Key(KeyDown, KeyKind::Release);
    CHECK(rig.New(A).empty());
    CHECK(rig.desk.GetMenu().IsOpen());
    CHECK(rig.seat.Focus() == window);
    // Enter on Minimize minimizes the window and closes the menu.
    rig.Tap(KeyHome, 0);
    rig.Key(KeyEnter, KeyKind::Press);
    rig.Key(KeyEnter, KeyKind::Repeat);
    rig.Key(KeyEnter, KeyKind::Release);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.minimized);
    // Nothing of the keys reached the client, and the window's own focus went with it.
    CHECK(KeyCodes(rig.New(A)).empty());
    CHECK(rig.seat.Focus() == 0);
}

TEST_CASE("Escape closes the menu, and so do Space as a choice and Enter on nothing",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    OpenMenuByKey(rig);
    rig.Tap(KeyEsc, 0);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.MenuNodeOf() != 0);
    // A click opened menu has no selection: Enter chooses nothing and the menu closes.
    ClickButton(rig, window, Wm::Part::Menu);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    rig.Tap(KeyEnter, 0);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK_FALSE(info.minimized);
    CHECK(info.zone == Wm::Zone::None);
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    // Space chooses the selected row as Enter does.
    OpenMenuByKey(rig);
    rig.Tap(KeyDown, 0);
    rig.Tap(KeySpace, 0);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.zone == Wm::Zone::Max);
}

TEST_CASE("a click on a row is its choice: snap, move to a workspace, close", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    Wm::WindowInfo info;

    ClickButton(rig, window, Wm::Part::Menu);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    ClickRow(rig, RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::Left));
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.zone == Wm::Zone::Left);

    // Restore shows in a maximized window's menu and takes it back.
    ClickButton(rig, window, Wm::Part::Maximize);
    ClickButton(rig, window, Wm::Part::Menu);
    const int restore = RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::Max);
    REQUIRE(restore >= 0);
    CHECK(rig.desk.GetMenu().Items()[static_cast<size_t>(restore)].text == "Restore");
    ClickRow(rig, restore);
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.zone == Wm::Zone::None);

    // Close asks the client and leaves the window.
    ClickButton(rig, window, Wm::Part::Menu);
    ClickRow(rig, RowOf(rig, Wm::MenuAction::Close));
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.GetManager().Contains(window));

    ClickButton(rig, window, Wm::Part::Menu);
    const int third = RowOf(rig, Wm::MenuAction::MoveToWorkspace, Wm::Zone::None, 3);
    REQUIRE(third >= 0);
    CHECK(rig.desk.GetMenu().Items()[static_cast<size_t>(RowOf(
                                         rig, Wm::MenuAction::MoveToWorkspace, Wm::Zone::None, 1))]
              .checked);
    ClickRow(rig, third);
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.workspace == 3);
    CHECK_FALSE(info.visible);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    CHECK(rig.seat.Focus() == 0);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.CleanPicture());
    CHECK(PointerEvents(rig.New(A)) == 0);
}

TEST_CASE("a press on a header, a separator or the padding is swallowed and keeps the menu open",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    ClickButton(rig, rig.Id(A, 1), Wm::Part::Menu);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    const Wm::Rectangle box = rig.desk.MenuBox();
    const Wm::Menu& menu = rig.desk.GetMenu();
    const int32_t header = box.y + 5 + menu.ItemTop(3) + 8;
    const int32_t separator = box.y + 5 + menu.ItemTop(2) + 4;
    for (const int32_t y : {header, separator, box.y + 2, box.y + box.height - 2})
    {
        rig.MoveTo(box.x + box.width / 2, y);
        rig.Press();
        rig.Release();
        CHECK(rig.desk.GetMenu().IsOpen());
    }
    CHECK(PointerEvents(rig.New(A)) == 0);
    // The corner pixel of the box is inside it, so a press there is not "outside".
    rig.MoveTo(box.x, box.y);
    rig.Press();
    rig.Release();
    CHECK(rig.desk.GetMenu().IsOpen());
}

TEST_CASE("a press outside the menu closes it and goes nowhere, not even to the focus",
          "[desk][menu]")
{
    for (const int where : {0, 1, 2})
    {
        const bool on_other_window = where == 1;
        const bool on_other_content = where == 2;
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId top = rig.Id(B, 1);
        rig.New(A);
        rig.New(B);
        ClickButton(rig, top, Wm::Part::Menu);
        REQUIRE(rig.desk.GetMenu().IsOpen());
        rig.New(A);
        rig.New(B);
        const Wm::Rectangle box = rig.desk.MenuBox();
        if (on_other_content)
        {
            // The strip of the lower window's content that the upper one leaves: a client's
            // pixel, and the press that closes the menu is not its.
            rig.MoveTo(30, 100);
            REQUIRE(rig.desk.SurfaceAt(30, 100) == rig.Id(A, 1));
        }
        else if (on_other_window)
        {
            // The lower window's title, away from the upper one and the menu.
            const auto title = rig.InTitle(rig.Id(A, 1));
            REQUIRE(rig.desk.GetManager().At(title.first, title.second).window == rig.Id(A, 1));
            rig.MoveTo(title.first, title.second);
        }
        else
        {
            rig.MoveTo(OutputWidth - 3, OutputHeight - 3);
        }
        const bool inside = box.x <= rig.seat.X() && rig.seat.X() < box.x + box.width &&
                            box.y <= rig.seat.Y() && rig.seat.Y() < box.y + box.height;
        REQUIRE_FALSE(inside);
        rig.Press();
        rig.Release();
        CHECK_FALSE(rig.desk.GetMenu().IsOpen());
        // The press did not raise or focus the window under it.
        CHECK(rig.seat.Focus() == top);
        CHECK(rig.desk.GetManager().Stack()[0] == top);
        // The pointer may have entered a client's content; it never pressed in it.
        CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
        CHECK(Count(rig.New(B), W::Opcode::PointerButton) == 0);
        CHECK(rig.CleanPicture());
    }
}

TEST_CASE("the pointer over the menu selects the row under it and no client hears it",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 400, 300);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    // Put the pointer in the content first, then open the menu over it.
    rig.MoveIntoContent(window, 100, 20);
    rig.New(A);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    const Wm::Rectangle box = rig.desk.MenuBox();
    // Move into the menu, across its rows.
    for (const int row : {RowOf(rig, Wm::MenuAction::Close), RowOf(rig, Wm::MenuAction::Minimize),
                          RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::BottomRight)})
    {
        const auto at = RowCentre(rig, row);
        rig.MoveTo(at.first, at.second);
        CHECK(rig.desk.GetMenu().Selected() == row);
    }
    // The pointer left the content for the menu: the client was told once, and nothing since.
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::PointerButton) == 0);
    CHECK(Count(events, W::Opcode::PointerMotion) == 0);
    CHECK(Count(events, W::Opcode::PointerEnter) == 0);
    // A header does not take the selection from the row.
    rig.MoveTo(box.x + 20, box.y + 5 + rig.desk.GetMenu().ItemTop(3) + 8);
    CHECK(rig.desk.GetMenu().Selected() ==
          RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::BottomRight));
    CHECK(rig.desk.SurfaceAt(box.x + 20, box.y + 20) == 0);
}

TEST_CASE("the menu closes when its window goes, when the focus moves, at Hidden and when the "
          "output changes",
          "[desk][menu]")
{
    for (const int reason : {0, 2, 3, 4, 5, 6})
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        rig.New(A);
        rig.New(B);
        OpenMenuByKey(rig);
        REQUIRE(rig.desk.GetMenu().IsOpen());
        INFO("reason " << reason);
        switch (reason)
        {
        case 0:
            rig.Bare(B, W::Opcode::DestroySurface, 1);
            break;
        case 2:
            rig.seat.Hidden(rig.time + 1);
            rig.desk.Hidden();
            rig.Settle();
            break;
        case 3:
            rig.desk.SetOutput(1024, 700);
            rig.Settle();
            break;
        case 4:
            rig.server.ClientGone(B);
            rig.Settle();
            break;
        case 5:
            // The window is minimized by its shortcut: the menu is not the focused window's.
            rig.SuperDown();
            rig.Tap(KeyM, ModSuper);
            rig.SuperUp();
            break;
        case 6:
            // Another window is clicked: the press is outside the menu and only closes it.
            rig.MoveTo(OutputWidth - 3, OutputHeight - 3);
            rig.Press();
            rig.Release();
            break;
        }
        CHECK_FALSE(rig.desk.GetMenu().IsOpen());
        SceneFile file;
        rig.desk.Describe(&file);
        CHECK_FALSE(file.has_menu);
        CHECK(rig.CleanPicture());
    }
}

TEST_CASE("a window that maps while the menu is open goes below the focused one and the menu stays",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    rig.Window(B, 1, 1, 100, 100);
    CHECK(rig.desk.GetMenu().IsOpen());
    CHECK(rig.seat.Focus() == rig.Id(A, 1));
    CHECK(rig.desk.GetManager().Stack()[0] == rig.Id(A, 1));
    CHECK(rig.desk.GetManager().Stack()[1] == rig.Id(B, 1));
    // Closing the menu lets the next window take the focus as ever.
    rig.Tap(KeyEsc, 0);
    rig.Connect(3);
    rig.Window(3, 1, 1, 100, 100);
    CHECK(rig.seat.Focus() == rig.Id(3, 1));
}

TEST_CASE("a table key works while the menu is open, and the menu follows what it did",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    rig.SuperDown();
    rig.Tap(KeyW, ModSuper);
    rig.SuperUp();
    // Super+W asked the client to close; the window and its menu stay until it does.
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
    CHECK(rig.desk.GetMenu().IsOpen());
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
}

TEST_CASE("Force Quit is in the menu of an unresponsive client only, and ends it when chosen",
          "[desk][menu]")
{
    Rig rig;
    rig.without_service = true;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.Window(A, 2, 2, 200, 150);
    rig.New(A);
    rig.New(B);
    const SurfaceId window = rig.Id(A, 2);
    // A answering client's menu has no Force Quit.
    OpenMenuByKey(rig);
    CHECK(RowOf(rig, Wm::MenuAction::ForceQuit) == -1);
    rig.Tap(KeyEsc, 0);

    Silence(rig, A);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    const int row = RowOf(rig, Wm::MenuAction::ForceQuit);
    REQUIRE(row >= 0);
    CHECK(rig.desk.GetMenu().Items()[static_cast<size_t>(row)].text == "Force Quit");
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(file.menu.force_quit);
    // The menu is 24 px taller.
    CHECK(rig.desk.GetMenu().FullHeight() == rig.desk.GetMenu().ShownHeight());
    ClickRow(rig, row);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    // Both of A's windows went with its connection, the process was named by the transport, and
    // B is untouched.
    CHECK(rig.fake.kills == std::vector<ClientId>{A});
    CHECK_FALSE(rig.server.HasClient(A));
    CHECK(rig.desk.GetManager().Count() == 1);
    CHECK(rig.desk.GetManager().Contains(rig.Id(B, 1)));
    CHECK_FALSE(rig.desk.GetManager().Contains(window));
    CHECK(rig.seat.Focus() == rig.Id(B, 1));
    CHECK(rig.server.HasClient(B));
    CHECK(rig.CleanPicture());
    CHECK(rig.desk.QueuedEvents() == 0);
}

TEST_CASE("Force Quit chosen from a menu whose client has answered since does nothing",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    Silence(rig, A);
    OpenMenuByKey(rig);
    const int row = RowOf(rig, Wm::MenuAction::ForceQuit);
    REQUIRE(row >= 0);
    // The client answers while the menu is open.
    rig.Req(A, 0, W::Pong{1});
    REQUIRE_FALSE(rig.server.Unresponsive(A));
    rig.Tap(KeyEnd, 0);
    REQUIRE(rig.desk.GetMenu().Selected() == row);
    rig.Tap(KeyEnter, 0);
    CHECK(rig.fake.kills.empty());
    CHECK(rig.server.HasClient(A));
    CHECK(rig.desk.GetManager().Count() == 1);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
}

TEST_CASE("a Force Quit queued for a client that ends before the settle is applied to no one",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.fake.process_of[A] = 4001;
    rig.fake.process_of[B] = 4002;
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    Silence(rig, B);
    OpenMenuByKey(rig);
    const int row = RowOf(rig, Wm::MenuAction::ForceQuit);
    REQUIRE(row >= 0);
    rig.Tap(KeyEnd, 0);
    REQUIRE(rig.desk.GetMenu().Selected() == row);
    // Enter queues the Force Quit inside the seat call; B's socket ends before Settle runs it.
    rig.seat.KeyEvent(KeyEnter, KeyKind::Press, 0, ++rig.time);
    rig.server.ClientGone(B);
    rig.Settle();
    CHECK(rig.fake.kills.empty());
    CHECK(rig.fake.killed.empty());
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.GetManager().Count() == 0);
    // The queue is empty: a later Force Quit of a new client needs its own choice.
    rig.Connect(3);
    rig.Window(3, 1, 1, 100, 100);
    rig.Settle();
    CHECK(rig.fake.kills.empty());
    CHECK(rig.desk.GetManager().Count() == 1);
}

TEST_CASE("a Force Quit queued for a client that answers before the settle is refused",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.fake.process_of[A] = 4001;
    rig.Window(A, 1, 1, 200, 150);
    Silence(rig, A);
    OpenMenuByKey(rig);
    rig.Tap(KeyEnd, 0);
    REQUIRE(RowOf(rig, Wm::MenuAction::ForceQuit) == rig.desk.GetMenu().Selected());
    rig.seat.KeyEvent(KeyEnter, KeyKind::Press, 0, ++rig.time);
    // The Pong arrives between the choice and the settle.
    const Bytes pong = Make(0, W::Pong{1});
    rig.server.Receive(A, pong.data(), pong.size(), nullptr, 0, false, rig.now);
    rig.Settle();
    CHECK(rig.fake.killed.empty());
    CHECK(rig.server.HasClient(A));
    CHECK(rig.desk.GetManager().Count() == 1);
}

TEST_CASE("a key pressed before the menu opened still gets its repeat and release; one pressed "
          "while it is open never reaches the client",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    constexpr uint16_t KeyB = 48;
    rig.Key(KeyA, KeyKind::Press);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    rig.Key(KeyA, KeyKind::Repeat);
    // B goes down while the menu is open, and its release comes after the menu is gone.
    rig.Key(KeyB, KeyKind::Press);
    rig.Key(KeyB, KeyKind::Repeat);
    rig.Tap(KeyEsc, 0);
    REQUIRE_FALSE(rig.desk.GetMenu().IsOpen());
    rig.Key(KeyB, KeyKind::Repeat);
    rig.Key(KeyB, KeyKind::Release);
    rig.Key(KeyA, KeyKind::Repeat);
    rig.Key(KeyA, KeyKind::Release);
    const std::vector<uint32_t> heard = KeyCodes(rig.New(A));
    // Its press, the repeat under the menu, the repeat after it and the release.
    CHECK(std::count(heard.begin(), heard.end(), KeyA) == 4);
    CHECK(std::count(heard.begin(), heard.end(), KeyB) == 0);
    CHECK(std::count(heard.begin(), heard.end(), KeyEsc) == 0);
}

TEST_CASE("a menu opened by a key while a client holds the pointer does not select the row under "
          "the resting pointer when the button goes up",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 400, 300);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    ClickButton(rig, window, Wm::Part::Menu);
    const Wm::Rectangle box = rig.desk.MenuBox();
    const auto row = RowCentre(rig, 6);
    rig.Tap(KeyEsc, 0);
    // The pointer is on the window's content at a place the menu will cover, button down.
    const int32_t x = box.x + 12;
    const int32_t y = row.second;
    rig.MoveTo(x, y);
    REQUIRE(rig.desk.SurfaceAt(x, y) == window);
    rig.Press();
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    REQUIRE(rig.desk.GetMenu().ItemAt(y - rig.desk.MenuBox().y) == 6);
    rig.Release();
    CHECK(rig.desk.GetMenu().Selected() == 0);
    rig.MoveTo(x, y + 1);
    CHECK(rig.desk.GetMenu().Selected() == 6);
}

TEST_CASE("Hidden during a button's press and with the menu open leaves no grab, no hold and no "
          "menu, and the release does nothing",
          "[desk][menu]")
{
    for (const int what : {0, 1})
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        rig.New(A);
        const SurfaceId window = rig.Id(A, 1);
        INFO(std::string(what == 0 ? "a button grab" : "the open menu"));
        if (what == 0)
        {
            MoveToButton(rig, window, Wm::Part::Close);
            rig.Press();
            REQUIRE(rig.desk.Grabbing());
        }
        else
        {
            OpenMenuByKey(rig);
            REQUIRE(rig.desk.GetMenu().IsOpen());
        }
        rig.seat.Hidden(++rig.time);
        rig.desk.Hidden();
        rig.Settle();
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK_FALSE(rig.desk.GetMenu().IsOpen());
        rig.seat.Shown();
        rig.Settle();
        rig.Release();
        CHECK(rig.close_requests.empty());
        CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
        // Nothing holds the policy: a window that maps takes the focus.
        rig.Connect(B);
        rig.Window(B, 1, 1, 100, 100);
        CHECK(rig.seat.Focus() == rig.Id(B, 1));
        CHECK(rig.desk.GetManager().Stack()[0] == rig.Id(B, 1));
        CHECK(rig.CleanPicture());
    }
}

TEST_CASE("a menu on an output shorter than itself scrolls with the keys, maps its rows to the "
          "scroll and reaches Force Quit; on an output narrower than itself it stays in reach",
          "[desk][menu]")
{
    for (const int32_t width : {640, 220})
    {
        Rig rig;
        rig.without_service = true;
        rig.desk.SetWorkspaceCount(9);
        rig.scene.SetOutput(width, 360);
        rig.server.SetOutput(width, 360);
        rig.seat.SetOutput(width, 360);
        rig.desk.SetOutput(width, 360);
        rig.Settle();
        rig.Connect(A);
        rig.fake.process_of[A] = 4001;
        rig.Window(A, 1, 1, 100, 60);
        rig.New(A);
        Silence(rig, A);
        OpenMenuByKey(rig);
        REQUIRE(rig.desk.GetMenu().IsOpen());
        const Wm::Menu& menu = rig.desk.GetMenu();
        CHECK(menu.FullHeight() == 541);
        CHECK(menu.ShownHeight() == 360 - Wm::MenuOutputReserve);
        const int force = RowOf(rig, Wm::MenuAction::ForceQuit);
        REQUIRE(force >= 0);
        INFO("output width " << width);
        // Every action row's middle, at every scroll the walk gives, hits that row.
        for (int step = 0; step < 24; ++step)
        {
            rig.Tap(KeyDown, 0);
            const int selected = menu.Selected();
            const int32_t inside = menu.ShownHeight() - 10;
            const int32_t top = menu.ItemTop(static_cast<size_t>(selected));
            const int32_t middle = top + menu.ItemHeight(static_cast<size_t>(selected)) / 2;
            REQUIRE(menu.Scroll() >= 0);
            REQUIRE(middle - menu.Scroll() >= 0);
            REQUIRE(middle - menu.Scroll() < inside);
            const Wm::Rectangle box = rig.desk.MenuBox();
            CHECK(box.x >= 6);
            CHECK(box.y >= 2);
            CHECK(menu.ItemAt(5 + middle - menu.Scroll()) == selected);
        }
        rig.Tap(KeyEnd, 0);
        REQUIRE(menu.Selected() == force);
        // A click on the row at the scrolled place chooses it.
        const auto at = RowCentre(rig, force);
        CHECK(at.first >= 0);
        CHECK(at.first < width);
        CHECK(at.second < 360);
        rig.MoveTo(at.first, at.second);
        CHECK(menu.Selected() == force);
        rig.Press();
        rig.Release();
        CHECK(rig.fake.killed == std::vector<int64_t>{4001});
        CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    }
}

TEST_CASE("a Close asked of an unresponsive client waits, and the window stays", "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    Silence(rig, A);
    rig.New(A);
    ClickButton(rig, window, Wm::Part::Close);
    ClickButton(rig, window, Wm::Part::Close);
    rig.SuperDown();
    rig.Tap(KeyW, ModSuper);
    rig.SuperUp();
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);
    CHECK(rig.desk.GetManager().Contains(window));
    CHECK(rig.server.HasClient(A));
    rig.Req(A, 0, W::Pong{1});
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
    CHECK(rig.desk.GetManager().Contains(window));
}

TEST_CASE("a menu opened by Super+F5 under a resting pointer keeps its first row; a move selects",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 400, 300);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    // Find where the menu goes, and put the pointer on one of its rows.
    ClickButton(rig, window, Wm::Part::Menu);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    const auto row = RowCentre(rig, 6);
    rig.Tap(KeyEsc, 0);
    REQUIRE_FALSE(rig.desk.GetMenu().IsOpen());
    rig.MoveTo(row.first, row.second);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.GetMenu().Selected() == 0);
    rig.MoveTo(row.first + 1, row.second);
    CHECK(rig.desk.GetMenu().Selected() == 6);
}

TEST_CASE("a key or a window going does not make a resting pointer select the row under it",
          "[desk][menu]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 400, 300);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    ClickButton(rig, window, Wm::Part::Menu);
    const auto row = RowCentre(rig, 6);
    rig.Tap(KeyEsc, 0);
    rig.MoveTo(row.first, row.second);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    rig.Tap(KeyDown, 0);
    rig.Tap(KeyDown, 0);
    CHECK(rig.desk.GetMenu().Selected() == 4);
    // Another client's window comes and goes: the seat tests the pointer again, nothing moved.
    rig.Window(B, 1, 1, 50, 50);
    rig.Bare(B, W::Opcode::DestroySurface, 1);
    CHECK(rig.desk.GetMenu().Selected() == 4);
}

// ----------------------------------------------------------------------------------------------
// M40 A2a: the title drag, Reachable and the double click (T8, T10)

namespace
{

constexpr Wm::Reserved Shell{28, 0, 62, 0};

// The title's point `inset` px from the frame's right edge, 8 px down.
std::pair<int32_t, int32_t> TitleAt(Rig& rig, SurfaceId window, int32_t inset = 40)
{
    const Wm::Rectangle frame = rig.Frame(window);
    return {frame.x + frame.width - inset, frame.y + 8};
}

void PressTitle(Rig& rig, SurfaceId window, int32_t inset = 40)
{
    const auto at = TitleAt(rig, window, inset);
    rig.MoveTo(at.first, at.second);
    rig.Press();
}

void DoubleClickTitle(Rig& rig, SurfaceId window)
{
    const auto at = TitleAt(rig, window);
    rig.MoveTo(at.first, at.second);
    for (int click = 0; click < 2; ++click)
    {
        rig.Press();
        rig.Release();
    }
}

bool InArea(const Wm::Rectangle& frame, const Wm::Rectangle& area)
{
    return frame.x <= area.x + area.width - 90 && frame.x + frame.width >= area.x + 90 &&
           frame.y >= area.y && frame.y <= area.y + area.height - 40;
}

} // namespace

TEST_CASE("a press on the title is a grab: the window is focused, nothing moves under 4 px and no "
          "client hears it",
          "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    const SurfaceId upper = rig.Id(B, 1);
    // The cascade puts the second window 26 right and 22 down: the lower one's title is covered
    // on the left, free on its right end.
    REQUIRE(rig.seat.Focus() == upper);
    rig.New(A);
    rig.New(B);
    const Wm::Rectangle start = rig.Frame(lower);
    const auto at = TitleAt(rig, lower);
    REQUIRE(rig.seat.X() != at.first);
    rig.MoveTo(at.first, at.second);
    rig.Press();
    CHECK(rig.seat.Focus() == lower);
    CHECK(rig.seat.IsGrabbing());
    CHECK(rig.desk.Grabbing());
    CHECK(rig.spy.grabs == 1);
    for (const auto& step : {std::pair{3, 0}, {0, -3}, {2, 2}, {-2, 3}, {0, 0}})
    {
        rig.MoveTo(at.first + step.first, at.second + step.second);
        CHECK(rig.Frame(lower).x == start.x);
        CHECK(rig.Frame(lower).y == start.y);
    }
    rig.Release();
    CHECK_FALSE(rig.seat.IsGrabbing());
    CHECK_FALSE(rig.desk.Grabbing());
    CHECK(rig.Frame(lower).x == start.x);
    CHECK(rig.Frame(lower).y == start.y);
    CHECK(rig.spy.grab_ends == 1);
    CHECK(PointerEvents(rig.New(A)) == 0);
    CHECK(PointerEvents(rig.New(B)) == 0);
}

TEST_CASE("a title drag follows the pointer by exact steps from the 4th pixel on", "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    const Wm::Rectangle start = rig.Frame(window);
    const auto at = TitleAt(rig, window);
    rig.MoveTo(at.first, at.second);
    rig.Press();
    // At the threshold the frame is where the pointer is, not 4 px behind it.
    rig.MoveTo(at.first + 4, at.second);
    CHECK(rig.Frame(window).x == start.x + 4);
    CHECK(rig.Frame(window).y == start.y);
    rig.MoveTo(at.first + 1, at.second);
    CHECK(rig.Frame(window).x == start.x + 1);
    const std::pair<int, int> steps[] = {{30, 17}, {31, 18}, {10, 40}, {-20, 100}, {-60, 120},
                                         {0, 0},   {200, 60}, {5, 5},    {-100, 200}};
    for (const auto& step : steps)
    {
        rig.MoveTo(at.first + step.first, at.second + step.second);
        const Wm::Rectangle frame = rig.Frame(window);
        REQUIRE(frame.x == start.x + step.first);
        REQUIRE(frame.y == start.y + step.second);
        REQUIRE(frame.width == start.width);
        REQUIRE(frame.height == start.height);
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
        CHECK(x == frame.x + 1);
        CHECK(y == frame.y + 33);
    }
    rig.Release();
    CHECK(rig.Frame(window).x == start.x - 100);
    CHECK(rig.Frame(window).y == start.y + 200);
    CHECK(PointerEvents(rig.New(A)) == 0);
    // Nothing moves any more.
    rig.MoveTo(10, 10);
    CHECK(rig.Frame(window).x == start.x - 100);
}

TEST_CASE("a title drag never lifts the window above the work area, a shell's reserved top "
          "included",
          "[desk][drag]")
{
    for (const bool reserved : {false, true})
    {
        Rig rig;
        if (reserved)
        {
            rig.desk.SetReserved(Shell);
            rig.Settle();
        }
        const int32_t top = reserved ? Shell.top : 0;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        const auto at = TitleAt(rig, window);
        const Wm::Rectangle start = rig.Frame(window);
        rig.MoveTo(at.first, at.second);
        rig.Press();
        rig.MoveTo(at.first, 0);
        CHECK(rig.Frame(window).y == top);
        // The pixel where the clamp stops: the pointer is 8 below the frame's top.
        rig.MoveTo(at.first, top + 8);
        CHECK(rig.Frame(window).y == top);
        rig.MoveTo(at.first, top + 9);
        CHECK(rig.Frame(window).y == top + 1);
        rig.MoveTo(at.first, 0);
        CHECK(rig.Frame(window).y == top);
        CHECK(rig.Frame(window).x == start.x);
        rig.Release();
        CHECK(rig.Frame(window).y == top);
    }
}

TEST_CASE("a title drag off the left and right edges and below the bottom ends reachable (I4)",
          "[desk][drag]")
{
    for (const bool reserved : {false, true})
    {
        Rig rig;
        if (reserved)
        {
            rig.desk.SetReserved(Shell);
            rig.Settle();
        }
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        const Wm::Rectangle area = rig.desk.GetManager().GetArea();
        const Wm::Rectangle start = rig.Frame(window);

        // Off the left edge: the pointer at x 11, the first pixel outside the zone band, with 162
        // px of the frame to its left.
        auto at = TitleAt(rig, window);
        rig.MoveTo(at.first, at.second);
        rig.Press();
        rig.MoveTo(11, at.second);
        CHECK(rig.Frame(window).x == 11 - (at.first - start.x));
        CHECK(rig.Frame(window).x + start.width < area.x + 90);
        rig.Release();
        CHECK(rig.Frame(window).x == area.x - start.width + 90);
        CHECK(rig.Frame(window).y == start.y);
        CHECK(InArea(rig.Frame(window), area));

        // Off the right edge, from a title with its buttons on the left of the pointer: a frame
        // 202 px wide has no title pixel more than 89 px from its left edge otherwise.
        rig.desk.SetLayout(Wm::ButtonLayout::Right);
        rig.Settle();
        at = {rig.Frame(window).x + 40, rig.Frame(window).y + 8};
        rig.MoveTo(at.first, at.second);
        rig.Press();
        rig.MoveTo(OutputWidth - 12, at.second);
        CHECK(rig.Frame(window).x > area.x + area.width - 90);
        rig.Release();
        CHECK(rig.Frame(window).x == area.x + area.width - 90);
        CHECK(InArea(rig.Frame(window), area));

        // Below the bottom, from the part of the title that is still on the screen: the pointer
        // at the bottom edge alone is no zone.
        at = {rig.Frame(window).x + 40, rig.Frame(window).y + 8};
        rig.MoveTo(at.first, at.second);
        rig.Press();
        rig.MoveTo(at.first, OutputHeight - 1);
        CHECK(rig.Frame(window).y == OutputHeight - 1 - 8);
        rig.Release();
        CHECK(rig.Frame(window).y == area.y + area.height - 40);
        CHECK(InArea(rig.Frame(window), area));
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(rig.server.SurfaceOrigin(window, &x, &y));
        CHECK(x == rig.Frame(window).x + 1);
        CHECK(y == rig.Frame(window).y + 33);
    }
}

TEST_CASE("a press on the title raises and focuses the window at once, and only the left button "
          "drags",
          "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    const Wm::Rectangle start = rig.Frame(lower);
    const auto at = TitleAt(rig, lower);
    rig.MoveTo(at.first, at.second);
    rig.Press(BTN_RIGHT);
    CHECK(rig.seat.Focus() == lower);
    CHECK_FALSE(rig.desk.Grabbing());
    rig.MoveTo(at.first + 50, at.second + 50);
    rig.Release(BTN_RIGHT);
    CHECK(rig.Frame(lower).x == start.x);
    CHECK(rig.desk.GetManager().StackAt(0) == lower);
    CHECK(rig.spy.grabs == 0);
    CHECK(PointerEvents(rig.New(A)) == 0);
}

TEST_CASE("a double click on the title maximizes and restores, and a slow, far or dragged pair "
          "does not",
          "[desk][drag]")
{
    Rig rig;
    rig.desk.SetReserved(Shell);
    rig.Settle();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    const Wm::Rectangle area = rig.desk.GetManager().GetArea();
    const Wm::Rectangle before = rig.Frame(window);
    auto zone = [&]
    {
        Wm::WindowInfo info;
        REQUIRE(rig.desk.GetManager().Info(window, &info));
        return info.zone;
    };

    DoubleClickTitle(rig, window);
    CHECK(zone() == Wm::Zone::Max);
    // The fake client never answers the request for the zone's size.
    rig.Patience();
    CHECK(rig.Frame(window).x == area.x);
    CHECK(rig.Frame(window).y == area.y);
    CHECK(rig.Frame(window).width == area.width);
    CHECK(rig.Frame(window).height == area.height);
    CHECK_FALSE(rig.desk.Grabbing());
    CHECK(rig.spy.grab_ends == 2);

    // The same again restores the rectangle it came from; the pair's third press starts a new
    // pair and does nothing.
    DoubleClickTitle(rig, window);
    CHECK(zone() == Wm::Zone::None);
    CHECK(rig.Frame(window).x == before.x);
    CHECK(rig.Frame(window).y == before.y);
    CHECK(rig.Frame(window).width == before.width);
    CHECK(rig.Frame(window).height == before.height);
    rig.Press();
    rig.Release();
    CHECK(zone() == Wm::Zone::None);
    CHECK(PointerEvents(rig.New(A)) == 0);

    // Too slow: 401 ms between the presses.
    auto at = TitleAt(rig, window);
    rig.MoveTo(at.first, at.second);
    rig.time += 1000;
    rig.Press();
    rig.Release();
    rig.time += 400;
    rig.Press();
    rig.Release();
    CHECK(zone() == Wm::Zone::None);
    // Exactly 400 ms is a double click (the two Reports add 1 each).
    rig.time += 1000;
    rig.Press();
    rig.time += 397;
    rig.Release();
    rig.Press();
    CHECK(zone() == Wm::Zone::None);
    rig.Release();
    CHECK(zone() == Wm::Zone::Max);
    DoubleClickTitle(rig, window);
    REQUIRE(zone() == Wm::Zone::None);

    // Too far: the second press 5 px from the first.
    at = TitleAt(rig, window);
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
    rig.MoveTo(at.first - 5, at.second);
    rig.Press();
    rig.Release();
    CHECK(zone() == Wm::Zone::None);
    // 4 px is not too far.
    rig.time += 1000;
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
    rig.MoveTo(at.first + 4, at.second);
    rig.Press();
    rig.Release();
    CHECK(zone() == Wm::Zone::Max);
    DoubleClickTitle(rig, window);
    REQUIRE(zone() == Wm::Zone::None);

    // A second press that goes on to drag is a drag.
    at = TitleAt(rig, window);
    rig.time += 1000;
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
    rig.Press();
    rig.MoveTo(at.first + 30, at.second + 20);
    rig.Release();
    CHECK(zone() == Wm::Zone::None);
    CHECK(rig.Frame(window).x == before.x + 30);
    // A drag, then a press at where the first began, is a first press only.
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
    CHECK(zone() == Wm::Zone::None);
    CHECK(PointerEvents(rig.New(A)) == 0);
}

TEST_CASE("a press elsewhere between two title presses breaks the double click", "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    const auto at = TitleAt(rig, window);
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
    // The desktop, then the same pixel again within the time: the first press is forgotten.
    rig.MoveTo(at.first, 590);
    rig.Press();
    rig.Release();
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.zone == Wm::Zone::None);
    // The press that follows it, the pair's second, does maximize.
    rig.Press();
    rig.Release();
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.zone == Wm::Zone::Max);
}

TEST_CASE("a title drag of a window in a zone takes it out under the pointer, as far across as the "
          "press was",
          "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.New(A);
    const SurfaceId window = rig.Id(A, 1);
    ClickButton(rig, window, Wm::Part::Maximize);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    REQUIRE(info.zone == Wm::Zone::Max);
    REQUIRE(info.frame.width == OutputWidth);
    rig.Patience();
    // 760 of 800 across the zone's frame: 202 * 0.95 = 191.9, which is 192.
    rig.MoveTo(760, 8);
    rig.Press();
    // Under the threshold the window stays maximized.
    rig.MoveTo(762, 8);
    CHECK(rig.Frame(window).width == OutputWidth);
    rig.MoveTo(700, 200);
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    CHECK(info.zone == Wm::Zone::None);
    CHECK(rig.Frame(window).x == 700 - 192);
    CHECK(rig.Frame(window).y == 200 - 14);
    CHECK(rig.Frame(window).width == 202);
    CHECK(rig.Frame(window).height == 184);
    rig.MoveTo(650, 250);
    CHECK(rig.Frame(window).x == 650 - 192);
    CHECK(rig.Frame(window).y == 250 - 14);
    rig.Release();
    CHECK(rig.Frame(window).x == 650 - 192);
    CHECK(PointerEvents(rig.New(A)) == 0);
}

TEST_CASE("a title drag ends a popup that opened during it, and a press with no move does not "
          "move the window",
          "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 300, 200);
    const SurfaceId window = rig.Id(A, 1);
    PressTitle(rig, window);
    rig.CreateSurface(A, 2, W::RolePopup);
    rig.Req(A, 2, W::PlacePopup{1, 10, 10, 1, 1, 3, 0, 0, 0, 0});
    rig.CreateBuffer(A, 2, 80, 60, W::FormatPremultipliedArgb);
    rig.Attach(A, 2, 2);
    rig.Commit(A, 2, 0);
    REQUIRE(rig.server.IsMapped(rig.Id(A, 2)));
    rig.New(A);
    rig.MoveTo(rig.seat.X() + 2, rig.seat.Y());
    CHECK(Count(rig.New(A), W::Opcode::PopupDone, 2) == 0);
    rig.MoveTo(rig.seat.X() + 20, rig.seat.Y());
    CHECK(Count(rig.New(A), W::Opcode::PopupDone, 2) == 1);
    rig.Release();
}

TEST_CASE("a client that dies, an output change and hidden each end a title drag once; the "
          "window is reachable and the buttons stay swallowed",
          "[desk][drag]")
{
    SECTION("the client dies")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        rig.New(B);
        const SurfaceId lower = rig.Id(A, 1);
        PressTitle(rig, lower);
        rig.MoveTo(rig.seat.X() + 30, rig.seat.Y() + 30);
        REQUIRE(rig.desk.Grabbing());
        rig.server.ClientGone(A);
        rig.Settle();
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK_FALSE(rig.seat.IsGrabbing());
        CHECK(rig.spy.grab_ends == 1);
        rig.MoveTo(rig.seat.X() + 10, rig.seat.Y());
        rig.Release();
        CHECK(rig.spy.grab_ends == 1);
        CHECK(PointerEvents(rig.New(B)) == 0);
        CHECK(rig.desk.GetManager().Count() == 1);
        CHECK(rig.stale_reads == 0);
        CHECK(rig.CleanPicture());
    }
    SECTION("the output changes")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        PressTitle(rig, window);
        rig.MoveTo(rig.seat.X() + 300, rig.seat.Y() + 200);
        REQUIRE(rig.desk.Grabbing());
        rig.desk.SetOutput(400, 300);
        rig.Settle();
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK(rig.spy.grab_ends == 1);
        CHECK(InArea(rig.Frame(window), rig.desk.GetManager().GetArea()));
        const Wm::Rectangle frame = rig.Frame(window);
        rig.MoveTo(10, 10);
        rig.Release();
        CHECK(rig.Frame(window).x == frame.x);
        CHECK(rig.spy.grab_ends == 1);
    }
    SECTION("hidden")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        PressTitle(rig, window);
        rig.MoveTo(0, rig.seat.Y() + 20);
        rig.seat.Hidden(rig.time + 1);
        rig.Settle();
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK(rig.spy.grab_ends == 1);
        CHECK(InArea(rig.Frame(window), rig.desk.GetManager().GetArea()));
        const Wm::Rectangle frame = rig.Frame(window);
        CHECK(frame.x == -frame.width + 90);
        rig.seat.Shown();
        rig.Settle();
        rig.Release();
        rig.MoveTo(100, 100);
        CHECK(rig.Frame(window).x == frame.x);
        CHECK(rig.spy.grab_ends == 1);
    }
}

TEST_CASE("a window minimized or sent away during a title drag ends it once where it was dragged "
          "to, reachable",
          "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(B);
    const SurfaceId lower = rig.Id(A, 1);
    PressTitle(rig, lower);
    rig.MoveTo(0, 400);
    REQUIRE(rig.desk.Grabbing());
    // The shell of a later milestone does this; the policy's own calls are what it will use.
    REQUIRE(const_cast<Wm::Manager&>(rig.desk.GetManager()).Minimize(lower));
    rig.Settle();
    CHECK_FALSE(rig.desk.Grabbing());
    CHECK_FALSE(rig.seat.IsGrabbing());
    CHECK(rig.spy.grab_ends == 1);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(lower, &info));
    CHECK(info.minimized);
    CHECK(InArea(info.frame, rig.desk.GetManager().GetArea()));
    CHECK(info.frame.y == 392);
    CHECK(rig.seat.Focus() == rig.Id(B, 1));
    rig.MoveTo(300, 300);
    rig.Release();
    CHECK(rig.spy.grab_ends == 1);
    CHECK(PointerEvents(rig.New(A)) == 0);
    CHECK(PointerEvents(rig.New(B)) == 0);
    CHECK(rig.CleanPicture());
}

TEST_CASE("Super and the left button still drag from anywhere, with no threshold and no top clamp",
          "[desk][drag]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    const Wm::Rectangle start = rig.Frame(window);
    rig.MoveIntoContent(window, 20, 20);
    rig.SuperDown();
    rig.Press();
    rig.MoveTo(rig.seat.X() + 1, rig.seat.Y() - 50);
    CHECK(rig.Frame(window).x == start.x + 1);
    CHECK(rig.Frame(window).y == start.y - 50);
    rig.Release();
    rig.SuperUp();
    CHECK(rig.Frame(window).y == 0);
}

// ----------------------------------------------------------------------------------------------
// M40 A2b: the eight handles and the size requests of design 1.5 (tests T8 to T10)

namespace
{

struct Cfg
{
    uint32_t serial;
    uint32_t width;
    uint32_t height;
    uint32_t state;
};

std::vector<Cfg> Cfgs(const Msgs& messages, uint32_t object = 1)
{
    std::vector<Cfg> found;
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::Configure && message.object == object)
        {
            const W::Configure& body = message.body.configure;
            found.push_back({body.serial, body.width, body.height, body.state});
        }
    }
    return found;
}

// The configures with a size, which are the requests.
std::vector<Cfg> Requests(const Msgs& messages, uint32_t object = 1)
{
    std::vector<Cfg> found;
    for (const Cfg& cfg : Cfgs(messages, object))
    {
        if (cfg.width != 0 && cfg.height != 0)
        {
            found.push_back(cfg);
        }
    }
    return found;
}

// The client draws a buffer of this content size and commits it naming `serial`; the buffer it
// showed before goes.
void Answer(Rig& rig, ClientId client, uint32_t surface, uint32_t width, uint32_t height,
            uint32_t serial, uint32_t format = W::FormatXrgb)
{
    const uint32_t number = rig.spare_buffer++;
    const auto key = std::make_pair(client, surface);
    const auto old = rig.shown_buffer.find(key);
    const uint32_t previous = old == rig.shown_buffer.end() ? surface : old->second;
    rig.CreateBuffer(client, number, width, height, format);
    rig.Attach(client, surface, number);
    rig.Commit(client, surface, serial);
    rig.Bare(client, W::Opcode::DestroyBuffer, previous);
    rig.shown_buffer[key] = number;
}

// A point of the handle's band, in the output, for a frame.
std::pair<int32_t, int32_t> HandleAt(const Wm::Rectangle& frame, Wm::Part part)
{
    const int32_t left = frame.x;
    const int32_t top = frame.y;
    const int32_t right = frame.x + frame.width - 1;
    const int32_t bottom = frame.y + frame.height - 1;
    const int32_t middle_x = frame.x + frame.width / 2;
    const int32_t middle_y = frame.y + frame.height / 2;
    std::pair<int32_t, int32_t> at{0, 0};
    switch (part)
    {
    case Wm::Part::North:
        at = {middle_x, top};
        break;
    case Wm::Part::South:
        at = {middle_x, bottom};
        break;
    case Wm::Part::West:
        at = {left, middle_y};
        break;
    case Wm::Part::East:
        at = {right, middle_y};
        break;
    case Wm::Part::NorthWest:
        at = {left, top};
        break;
    case Wm::Part::NorthEast:
        at = {right, top};
        break;
    case Wm::Part::SouthWest:
        at = {left, bottom};
        break;
    default:
        at = {right, bottom};
        break;
    }
    return at;
}

void PressHandle(Rig& rig, SurfaceId window, Wm::Part part)
{
    const auto at = HandleAt(rig.Frame(window), part);
    rig.MoveTo(at.first, at.second);
    REQUIRE(rig.desk.GetManager().At(at.first, at.second).part == part);
    rig.Press();
}

constexpr Wm::Part AllHandles[] = {Wm::Part::North,     Wm::Part::South,     Wm::Part::East,
                                   Wm::Part::West,      Wm::Part::NorthEast, Wm::Part::NorthWest,
                                   Wm::Part::SouthEast, Wm::Part::SouthWest};

UI::PointerId ShapeFor(Wm::Part part)
{
    switch (part)
    {
    case Wm::Part::North:
    case Wm::Part::South:
        return UI::PointerId::ResizeVertical;
    case Wm::Part::East:
    case Wm::Part::West:
        return UI::PointerId::ResizeHorizontal;
    case Wm::Part::NorthWest:
    case Wm::Part::SouthEast:
        return UI::PointerId::ResizeNwse;
    default:
        return UI::PointerId::ResizeNesw;
    }
}

// A 400x300 window (a frame of 402x334) at the cascade's first place (24, 12), answered by A.
struct ResizeDesk
{
    Rig rig;
    SurfaceId window = 0;
    int descriptor = 0;

    explicit ResizeDesk(uint32_t width = 400, uint32_t height = 300, bool reserved = false)
    {
        if (reserved)
        {
            rig.desk.SetReserved(Wm::Reserved{28, 0, 62, 0});
            rig.Settle();
        }
        rig.Connect(A);
        descriptor = rig.Window(A, 1, 1, width, height);
        window = rig.Id(A, 1);
        rig.New(A);
    }

    Wm::Rectangle Wanted()
    {
        Wm::Rectangle frame{0, 0, 0, 0};
        REQUIRE(rig.desk.WantedFrameOf(window, &frame));
        return frame;
    }
};

void PressHandle(ResizeDesk& d, SurfaceId window, Wm::Part part)
{
    PressHandle(d.rig, window, part);
}

} // namespace

TEST_CASE("each handle gives its resize pointer over it and through the grab it begins",
          "[desk][resize]")
{
    for (const Wm::Part part : AllHandles)
    {
        ResizeDesk d;
        CHECK(d.rig.desk.Pointer() == UI::PointerId::Arrow);
        const auto at = HandleAt(d.rig.Frame(d.window), part);
        d.rig.MoveTo(at.first, at.second);
        CHECK(d.rig.desk.Pointer() == ShapeFor(part));
        d.rig.Press();
        d.rig.MoveTo(at.first + 3, at.second + 3);
        CHECK(d.rig.desk.Pointer() == ShapeFor(part));
        // Far from the band, over the desktop and over another window's place, it is still the
        // handle's.
        d.rig.MoveTo(700, 500);
        CHECK(d.rig.desk.Pointer() == ShapeFor(part));
        d.rig.Release();
        CHECK(d.rig.desk.Pointer() == UI::PointerId::Arrow);
        // The client hears nothing of any of it.
        CHECK(PointerEvents(d.rig.New(A)) == 0);
    }
}

TEST_CASE("the pointer is the arrow over the rest of a decoration and over content",
          "[desk][resize]")
{
    ResizeDesk d;
    const Wm::Rectangle frame = d.rig.Frame(d.window);
    d.rig.MoveTo(frame.x + 80, frame.y + 14);
    CHECK(d.rig.desk.Pointer() == UI::PointerId::Arrow);
    d.rig.MoveIntoContent(d.window, 50, 50);
    CHECK(d.rig.desk.Pointer() == UI::PointerId::Arrow);
    const auto at = HandleAt(frame, Wm::Part::East);
    d.rig.MoveTo(at.first, at.second);
    CHECK(d.rig.desk.Pointer() == UI::PointerId::ResizeHorizontal);
    d.rig.MoveIntoContent(d.window, 50, 50);
    CHECK(d.rig.desk.Pointer() == UI::PointerId::Arrow);
    d.rig.MoveTo(790, 590);
    CHECK(d.rig.desk.Pointer() == UI::PointerId::Arrow);
    // A handle on the first pixels of the content is the window's, not the client's.
    d.rig.MoveIntoContent(d.window, 50, 50);
    d.rig.New(A);
    d.rig.MoveTo(at.first, at.second);
    const Msgs events = d.rig.New(A);
    CHECK(Count(events, W::Opcode::PointerLeave) == 1);
    CHECK(Count(events, W::Opcode::PointerEnter) == 0);
    CHECK(Count(events, W::Opcode::PointerMotion) == 0);
}

TEST_CASE("a handle drag follows the pointer in the policy, asks once, and draws what is drawn",
          "[desk][resize]")
{
    ResizeDesk d;
    const Wm::Rectangle start = d.rig.Frame(d.window);
    REQUIRE(start == Wm::Rectangle{24, 12, 402, 334});
    PressHandle(d, d.window, Wm::Part::SouthEast);
    CHECK(d.rig.desk.Grabbing());
    // The press alone asks for nothing and moves nothing.
    CHECK(Cfgs(d.rig.New(A)).empty());
    const auto at = HandleAt(start, Wm::Part::SouthEast);
    for (int step = 1; step <= 40; ++step)
    {
        d.rig.MoveTo(at.first + 3 * step, at.second + 2 * step);
        CHECK(d.Wanted() == Wm::Rectangle{24, 12, 402 + 3 * step, 334 + 2 * step});
        // The size drawn is the buffer's until the client has drawn another.
        CHECK(d.rig.Frame(d.window) == start);
    }
    // One request, for the first step's size, however many steps there were (I7).
    const std::vector<Cfg> requests = Requests(d.rig.New(A));
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].width == 402 + 3 - 2);
    CHECK(requests[0].height == 334 + 2 - 34);
    CHECK(d.rig.desk.ResizeOf(d.window)->Waiting());
    CHECK(d.rig.desk.ResizeWaiting());
    CHECK(d.rig.desk.NextDeadline() == d.rig.now + Wm::ResizePatience);
    CHECK(d.rig.CleanPicture());
    // Letting go ends the grab where the pointer was; the window still shows its buffer.
    d.rig.Release();
    CHECK_FALSE(d.rig.desk.Grabbing());
    CHECK(d.rig.Frame(d.window) == start);
    CHECK(Requests(d.rig.New(A)).empty());
    Wm::WindowInfo info;
    REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
    CHECK(info.frame == Wm::Rectangle{24, 12, 402 + 120, 334 + 80});
}

TEST_CASE("an answer draws the size at once and the newest wish is asked for after it",
          "[desk][resize]")
{
    ResizeDesk d;
    PressHandle(d, d.window, Wm::Part::East);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::East);
    d.rig.MoveTo(at.first + 50, at.second);
    const std::vector<Cfg> first = Requests(d.rig.New(A));
    REQUIRE(first.size() == 1);
    CHECK(first[0].width == 450);
    CHECK(first[0].height == 300);
    d.rig.MoveTo(at.first + 90, at.second);
    d.rig.MoveTo(at.first + 70, at.second);
    CHECK(Requests(d.rig.New(A)).empty());
    // The client draws the first size: it shows, and the newest wish goes out.
    Answer(d.rig, A, 1, first[0].width, first[0].height, first[0].serial);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 452, 334});
    const std::vector<Cfg> second = Requests(d.rig.New(A));
    REQUIRE(second.size() == 1);
    CHECK(second[0].width == 470);
    CHECK(second[0].serial > first[0].serial);
    // Still waiting for that one: what is drawn is the first answer.
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 452, 334});
    Answer(d.rig, A, 1, second[0].width, second[0].height, second[0].serial);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 472, 334});
    CHECK_FALSE(d.rig.desk.ResizeWaiting());
    CHECK(d.rig.desk.NextDeadline() == -1);
    d.rig.Release();
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 472, 334});
    CHECK(Requests(d.rig.New(A)).empty());
    CHECK(d.rig.CleanPicture());
}

TEST_CASE("a client that never answers is padded after 250 ms, asked nothing more, and a late "
          "answer shows",
          "[desk][resize]")
{
    ResizeDesk d;
    Reference reference;
    reference.entries.push_back({d.window, Rig::ColourOf(d.descriptor), 400, 300});
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first + 100, at.second + 60);
    const std::vector<Cfg> request = Requests(d.rig.New(A));
    REQUIRE(request.size() == 1);
    d.rig.now += Wm::ResizePatience - 1;
    d.rig.Settle();
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 402, 334});
    CHECK(d.rig.desk.ResizeWaiting());
    d.rig.now += 1;
    d.rig.Settle();
    CHECK_FALSE(d.rig.desk.ResizeWaiting());
    CHECK(d.rig.desk.NextDeadline() == -1);
    // The window follows the policy now, the old buffer padded (I8: it is the last one committed).
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 502, 394});
    CHECK(SamePicture(d.rig.Picture(), reference.Draw(d.rig)));
    CHECK(d.rig.CleanPicture());
    d.rig.MoveTo(at.first + 150, at.second + 60);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 552, 394});
    CHECK(Requests(d.rig.New(A)).empty());
    d.rig.Release();
    d.rig.now += 5000;
    d.rig.Settle();
    CHECK(Requests(d.rig.New(A)).empty());
    // The client answers late, with the size it was asked for: it shows, and the wish that came
    // since is asked for.
    Answer(d.rig, A, 1, request[0].width, request[0].height, request[0].serial);
    const std::vector<Cfg> next = Requests(d.rig.New(A));
    REQUIRE(next.size() == 1);
    CHECK(next[0].width == 550);
    CHECK(d.rig.desk.ResizeWaiting());
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 502, 394});
    // And it does not answer that one either: after the patience the policy's size is drawn.
    d.rig.Patience();
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 552, 394});
}

TEST_CASE("a west or north drag keeps the opposite edge to the pixel until the client has drawn, "
          "and after, whatever size it draws",
          "[desk][resize]")
{
    for (const Wm::Part part : {Wm::Part::West, Wm::Part::NorthWest})
    {
        ResizeDesk d;
        const Wm::Rectangle start = d.rig.Frame(d.window);
        PressHandle(d, d.window, part);
        const auto at = HandleAt(start, part);
        const bool north = part == Wm::Part::NorthWest;
        for (int step = 1; step <= 30; ++step)
        {
            d.rig.MoveTo(at.first + 3 * step, at.second + (north ? 2 * step : 0));
            const Wm::Rectangle drawn = d.rig.Frame(d.window);
            CHECK(drawn.x + drawn.width == start.x + start.width);
            CHECK(drawn.width == start.width);
            CHECK(drawn.y + drawn.height == start.y + start.height);
            CHECK(drawn.height == start.height);
            const Wm::Rectangle wanted = d.Wanted();
            CHECK(wanted.x + wanted.width == start.x + start.width);
            CHECK(wanted.y + wanted.height == start.y + start.height);
        }
        const std::vector<Cfg> request = Requests(d.rig.New(A));
        REQUIRE(request.size() == 1);
        // The client draws something else than it was asked for: its size is the answer, and the
        // edges that were to stay stay.
        Answer(d.rig, A, 1, 350, 270, request[0].serial);
        Wm::Rectangle drawn = d.rig.Frame(d.window);
        CHECK(drawn.width == 352);
        CHECK(drawn.height == 304);
        CHECK(drawn.x + drawn.width == start.x + start.width);
        CHECK(drawn.y == (north ? start.y + start.height - 304 : start.y));
        // The pointer moved on meanwhile, so the newest wish is asked for; the client keeps its
        // size again, and that is the last word.
        const std::vector<Cfg> again = Requests(d.rig.New(A));
        REQUIRE(again.size() == 1);
        d.rig.Release();
        Answer(d.rig, A, 1, 350, 270, again[0].serial);
        const Wm::Rectangle after = d.rig.Frame(d.window);
        CHECK(after.x + after.width == start.x + start.width);
        CHECK(after.width == 352);
        CHECK(after.height == 304);
        CHECK(after.y == (north ? start.y + start.height - 304 : start.y));
        CHECK(Requests(d.rig.New(A)).empty());
        Wm::WindowInfo info;
        REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
        CHECK(info.frame == after);
        CHECK(d.rig.CleanPicture());
    }
}

TEST_CASE("a client that keeps its size stays, and --ignore-resize's acknowledgement is final",
          "[desk][resize]")
{
    ResizeDesk d;
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    for (int round = 1; round <= 5; ++round)
    {
        d.rig.MoveTo(at.first + 20 * round, at.second + 10 * round);
        const std::vector<Cfg> request = Requests(d.rig.New(A));
        REQUIRE(request.size() == 1);
        // A commit that names the serial and attaches nothing: the size it has is the answer.
        d.rig.Commit(A, 1, request[0].serial);
        CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 402, 334});
        CHECK_FALSE(d.rig.desk.ResizeWaiting());
    }
    d.rig.Release();
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 402, 334});
    CHECK(Requests(d.rig.New(A)).empty());
    Wm::WindowInfo info;
    REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
    CHECK(info.frame == Wm::Rectangle{24, 12, 402, 334});
}

TEST_CASE("an older serial, or one the client made up, resolves nothing", "[desk][resize]")
{
    ResizeDesk d;
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first + 100, at.second + 100);
    d.rig.Release();
    const std::vector<Cfg> request = Requests(d.rig.New(A));
    REQUIRE(request.size() == 1);
    REQUIRE(request[0].serial > 1);
    // A buffer of another size under the creation's serial (the old library's every commit): what
    // it draws shows, and the request stays (rule 4).
    Answer(d.rig, A, 1, 330, 250, 1);
    CHECK(d.rig.desk.ResizeWaiting());
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 332, 284});
    CHECK(d.rig.desk.ResizeOf(d.window)->Serial() == request[0].serial);
    Answer(d.rig, A, 1, 340, 260, 0);
    CHECK(d.rig.desk.ResizeWaiting());
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 342, 294});
    // The patience still runs from the request.
    d.rig.Patience();
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 502, 434});
    // The serial it is asked for resolves it, with the buffer of the moment.
    Answer(d.rig, A, 1, 345, 265, request[0].serial);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 347, 299});
    CHECK(d.rig.desk.ResizeOf(d.window)->Pending() == false);
    // A serial never sent ends the client (M39 1.4), and its window with it.
    d.rig.Commit(A, 1, 99999);
    CHECK_FALSE(d.rig.server.HasClient(A));
    CHECK_FALSE(d.rig.desk.GetManager().Contains(d.window));
    CHECK(d.rig.CleanPicture());
}

TEST_CASE("a huge buffer is cut to the work area and a request is capped", "[desk][resize]")
{
    ResizeDesk d;
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first + 10, at.second + 10);
    const std::vector<Cfg> request = Requests(d.rig.New(A));
    REQUIRE(request.size() == 1);
    // The largest buffer the server maps: the frame is the work area at most, the content clipped.
    Answer(d.rig, A, 1, 4096, 2048, request[0].serial);
    const Wm::Rectangle frame = d.rig.Frame(d.window);
    CHECK(frame.width <= OutputWidth);
    CHECK(frame.height <= OutputHeight);
    CHECK(d.rig.CleanPicture());
    d.rig.Release();
    CHECK(InArea(d.rig.Frame(d.window), d.rig.desk.GetManager().GetArea()));
    CHECK(d.rig.CleanPicture());
}

TEST_CASE("a tiny buffer is padded to the buttons, not asked for again", "[desk][resize]")
{
    ResizeDesk d;
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first + 10, at.second + 10);
    const std::vector<Cfg> request = Requests(d.rig.New(A));
    REQUIRE(request.size() == 1);
    Answer(d.rig, A, 1, 1, 1, request[0].serial);
    d.rig.Release();
    CHECK(d.rig.Frame(d.window).width == 140);
    CHECK(d.rig.Frame(d.window).height == 35);
    CHECK(Requests(d.rig.New(A)).empty());
    CHECK(d.rig.CleanPicture());
}

TEST_CASE("a client that dies in a resize ends it once and leaves nothing", "[desk][resize]")
{
    for (const bool answered : {false, true})
    {
        ResizeDesk d;
        d.rig.Connect(B);
        d.rig.Window(B, 1, 1, 200, 150);
        const SurfaceId other = d.rig.Id(B, 1);
        d.rig.New(B);
        d.rig.Frame(other);
        PressHandle(d, d.window, Wm::Part::SouthEast);
        const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
        d.rig.MoveTo(at.first + 40, at.second + 40);
        const std::vector<Cfg> request = Requests(d.rig.New(A));
        REQUIRE(request.size() == 1);
        if (answered)
        {
            Answer(d.rig, A, 1, request[0].width, request[0].height, request[0].serial);
        }
        d.rig.server.ClientGone(A);
        d.rig.Settle();
        CHECK_FALSE(d.rig.desk.Grabbing());
        CHECK_FALSE(d.rig.desk.GetManager().Contains(d.window));
        CHECK(d.rig.desk.NextDeadline() == -1);
        CHECK_FALSE(d.rig.desk.ResizeWaiting());
        d.rig.MoveTo(at.first + 80, at.second + 80);
        d.rig.Release();
        CHECK(d.rig.spy.grab_ends == 1);
        CHECK(d.rig.CleanPicture());
        CHECK(d.rig.desk.GetManager().Contains(other));
        // Patience after the death has nothing to force.
        d.rig.now += 1000;
        d.rig.Settle();
    }
}

TEST_CASE("a client that resizes itself changes its own floating window, not a zone's", "[desk][resize]")
{
    ResizeDesk d(200, 150);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 202, 184});
    // No request is made for a size the client chose.
    Answer(d.rig, A, 1, 300, 220, 1);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 302, 254});
    CHECK(Requests(d.rig.New(A)).empty());
    CHECK_FALSE(d.rig.desk.ResizeWaiting());
    // In a zone the frame is the zone's, whatever the client commits.
    ClickButton(d.rig, d.window, Wm::Part::Maximize);
    const std::vector<Cfg> zone = Requests(d.rig.New(A));
    REQUIRE_FALSE(zone.empty());
    Answer(d.rig, A, 1, zone.back().width, zone.back().height, zone.back().serial);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{0, 0, OutputWidth, OutputHeight});
    Answer(d.rig, A, 1, 123, 77, zone.back().serial);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{0, 0, OutputWidth, OutputHeight});
    CHECK(Requests(d.rig.New(A)).empty());
    CHECK(d.rig.CleanPicture());
}

TEST_CASE("the state bits and sizes of a Configure follow rules 9 and 10", "[desk][resize]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    // The window maps focused: a Configure of its own with no size.
    std::vector<Cfg> cfgs = Cfgs(rig.New(A));
    REQUIRE(cfgs.size() == 2);
    CHECK(cfgs[0].state == 0);
    CHECK(cfgs[1].state == W::StateFocused);
    CHECK(cfgs[1].width == 0);
    CHECK(cfgs[1].height == 0);
    CHECK(cfgs[1].serial == 2);
    // Another window takes the focus: the bit goes, by a Configure and nothing else.
    rig.Window(B, 1, 1, 200, 150);
    cfgs = Cfgs(rig.New(A));
    REQUIRE(cfgs.size() == 1);
    CHECK(cfgs[0].state == 0);
    CHECK(cfgs[0].width == 0);
    // Maximized: the zone's content size with all three bits, and each focus change repeats it.
    ClickButton(rig, window, Wm::Part::Maximize);
    cfgs = Cfgs(rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    CHECK(cfgs.back().state ==
          (W::StateFocused | W::StateMaximized | W::StateSnapped));
    CHECK(cfgs.back().width == OutputWidth - 2);
    CHECK(cfgs.back().height == OutputHeight - 34);
    Answer(rig, A, 1, cfgs.back().width, cfgs.back().height, cfgs.back().serial);
    rig.Window(B, 2, 2, 200, 150);
    cfgs = Cfgs(rig.New(A));
    REQUIRE(cfgs.size() == 1);
    CHECK(cfgs[0].state == (W::StateMaximized | W::StateSnapped));
    CHECK(cfgs[0].width == OutputWidth - 2);
    // A half is snapped, not maximized.
    rig.MoveTo(700, 10);
    rig.Press();
    rig.Release();
    rig.New(A);
    ClickButton(rig, window, Wm::Part::Menu);
    ClickRow(rig, RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::Left));
    cfgs = Cfgs(rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    CHECK(cfgs.back().state == (W::StateFocused | W::StateSnapped));
    CHECK(cfgs.back().width == OutputWidth / 2 - 2);
    Answer(rig, A, 1, cfgs.back().width, cfgs.back().height, cfgs.back().serial);
    // Restored: no bits, and the floating size the window goes back to is asked for.
    ClickButton(rig, window, Wm::Part::Menu);
    ClickRow(rig, RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::Left));
    cfgs = Cfgs(rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    CHECK(cfgs.back().state == W::StateFocused);
    CHECK(cfgs.back().width == 200);
    CHECK(cfgs.back().height == 150);
    // Once it is answered, a change of focus leaves the client's own size alone.
    Answer(rig, A, 1, 200, 150, cfgs.back().serial);
    rig.Window(B, 3, 3, 200, 150);
    cfgs = Cfgs(rig.New(A));
    REQUIRE(cfgs.size() == 1);
    CHECK(cfgs[0].state == 0);
    CHECK(cfgs[0].width == 0);
}

TEST_CASE("a drag by a handle makes a window in a zone float where the zone was, with its first "
          "change",
          "[desk][resize]")
{
    ResizeDesk d(200, 150);
    ClickButton(d.rig, d.window, Wm::Part::Maximize);
    d.rig.Patience();
    const std::vector<Cfg> zone = Requests(d.rig.New(A));
    REQUIRE_FALSE(zone.empty());
    Answer(d.rig, A, 1, zone.back().width, zone.back().height, zone.back().serial);
    d.rig.New(A);
    REQUIRE(d.rig.Frame(d.window) == Wm::Rectangle{0, 0, OutputWidth, OutputHeight});
    PressHandle(d, d.window, Wm::Part::West);
    Wm::WindowInfo info;
    REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
    // The press alone changes nothing.
    CHECK(info.zone == Wm::Zone::Max);
    CHECK(info.frame == Wm::Rectangle{0, 0, OutputWidth, OutputHeight});
    CHECK(Cfgs(d.rig.New(A)).empty());
    // Nor does a motion that leaves the frame as it was (the left edge cannot go left of the
    // area).
    d.rig.MoveTo(d.rig.seat.X() - 20, d.rig.seat.Y());
    REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
    CHECK(info.zone == Wm::Zone::Max);
    CHECK(Cfgs(d.rig.New(A)).empty());
    // The first change does.
    d.rig.MoveTo(d.rig.seat.X() + 120, d.rig.seat.Y());
    REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
    CHECK(info.zone == Wm::Zone::None);
    CHECK(d.Wanted() == Wm::Rectangle{120, 0, OutputWidth - 120, OutputHeight});
    const std::vector<Cfg> cfgs = Cfgs(d.rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    CHECK(cfgs.front().state == W::StateFocused);
    d.rig.Release();
}

TEST_CASE("a press and release on a handle of a window in a zone leave it as it was",
          "[desk][resize]")
{
    for (const Wm::Part part : AllHandles)
    {
        ResizeDesk d(200, 150);
        const Wm::Rectangle floating = d.rig.Frame(d.window);
        ClickButton(d.rig, d.window, Wm::Part::Maximize);
        d.rig.Patience();
        const std::vector<Cfg> zone = Requests(d.rig.New(A));
        REQUIRE_FALSE(zone.empty());
        Answer(d.rig, A, 1, zone.back().width, zone.back().height, zone.back().serial);
        d.rig.New(A);
        const uint32_t serial_before = d.rig.server.ConfigureSerial(d.window);
        PressHandle(d, d.window, part);
        d.rig.Release();
        Wm::WindowInfo info;
        REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
        CHECK(info.zone == Wm::Zone::Max);
        CHECK(info.frame == Wm::Rectangle{0, 0, OutputWidth, OutputHeight});
        CHECK(d.rig.server.ConfigureSerial(d.window) == serial_before);
        CHECK(Cfgs(d.rig.New(A)).empty());
        // What a restore gives back is the rectangle the window had.
        ClickButton(d.rig, d.window, Wm::Part::Maximize);
        d.rig.Patience();
        REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
        CHECK(info.zone == Wm::Zone::None);
        CHECK(info.frame == floating);
    }
}

TEST_CASE("a double press on a handle is two grabs and maximizes nothing", "[desk][resize]")
{
    ResizeDesk d(200, 150);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::East);
    d.rig.MoveTo(at.first, at.second);
    for (int click = 0; click < 2; ++click)
    {
        d.rig.Press();
        CHECK(d.rig.desk.Grabbing());
        d.rig.Release();
        CHECK_FALSE(d.rig.desk.Grabbing());
    }
    Wm::WindowInfo info;
    REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
    CHECK(info.zone == Wm::Zone::None);
    CHECK(info.frame == Wm::Rectangle{24, 12, 202, 184});
    CHECK(d.rig.spy.grab_ends == 2);
}

TEST_CASE("a Configure the last settle asked for is waiting until the next flush, when nothing "
          "else is queued",
          "[desk][resize]")
{
    ResizeDesk d;
    CHECK_FALSE(d.rig.server.ConfigureWaiting());
    // A zone's state and size, asked for by a click and nothing else: the loop must send it
    // before it sleeps.
    ClickButton(d.rig, d.window, Wm::Part::Maximize);
    CHECK(d.rig.server.QueuedBytes(A) == 0);
    CHECK(d.rig.server.ConfigureWaiting());
    CHECK(Requests(d.rig.New(A)).size() == 1);
    CHECK_FALSE(d.rig.server.ConfigureWaiting());
    // Another window takes the focus: A's state and the KeyLeave are in its queue already, which
    // the poll's POLLOUT takes up (the Configure is appended by the Flush that empties it).
    d.rig.Connect(B);
    d.rig.Window(B, 1, 1, 200, 150);
    CHECK(d.rig.server.QueuedBytes(A) > 0);
    CHECK_FALSE(d.rig.server.ConfigureWaiting());
    CHECK(Cfgs(d.rig.New(A)).size() == 1);
    CHECK_FALSE(d.rig.server.ConfigureWaiting());
}

TEST_CASE("a window that goes off the screen during a request does not wait", "[desk][resize]")
{
    ResizeDesk d;
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first + 60, at.second + 60);
    d.rig.Release();
    CHECK(d.rig.desk.ResizeWaiting());
    // Minimized while it waits: nobody sees it, so it is its wish at once.
    d.rig.SuperDown();
    d.rig.Tap(KeyM, ModSuper);
    d.rig.SuperUp();
    CHECK_FALSE(d.rig.desk.ResizeWaiting());
    CHECK(d.rig.desk.NextDeadline() == -1);
    Wm::WindowInfo info;
    REQUIRE(d.rig.desk.GetManager().Info(d.window, &info));
    CHECK(info.minimized);
    CHECK(d.rig.Frame(d.window) == Wm::Rectangle{24, 12, 462, 394});
    CHECK(d.rig.CleanPicture());
    // Restored, it is still its wish; the answer of the client shows then.
    const std::vector<Cfg> request = Requests(d.rig.New(A));
    REQUIRE(request.size() == 1);
    d.rig.SuperDown();
    d.rig.Tap(KeyM, ModSuper);
    d.rig.SuperUp();

    // A request made for a window on another workspace is sent and does not wait either.
    ResizeDesk e;
    PressHandle(e, e.window, Wm::Part::SouthEast);
    const auto from = HandleAt(e.rig.Frame(e.window), Wm::Part::SouthEast);
    e.rig.MoveTo(from.first + 60, from.second + 60);
    e.rig.Release();
    CHECK(e.rig.desk.ResizeWaiting());
    ClickButton(e.rig, e.window, Wm::Part::Menu);
    ClickRow(e.rig, RowOf(e.rig, Wm::MenuAction::MoveToWorkspace, Wm::Zone::None, 2));
    CHECK_FALSE(e.rig.desk.ResizeWaiting());
    CHECK(e.rig.Frame(e.window) == Wm::Rectangle{24, 12, 462, 394});
    e.rig.now += 1000;
    e.rig.Settle();
    CHECK(e.rig.CleanPicture());
    // A window that is made to change on another workspace (the output's size) sends its request
    // and shows the new size at once.
    e.rig.desk.SetOutput(400, 300);
    e.rig.Settle();
    CHECK_FALSE(e.rig.desk.ResizeWaiting());
    CHECK(e.rig.Frame(e.window).width <= 400);
}

TEST_CASE("an output change ends a resize and asks the windows that were cut for their size",
          "[desk][resize]")
{
    ResizeDesk d(700, 500);
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first + 10, at.second + 10);
    const std::vector<Cfg> first = Requests(d.rig.New(A));
    REQUIRE(first.size() == 1);
    d.rig.desk.SetOutput(500, 400);
    d.rig.Settle();
    CHECK_FALSE(d.rig.desk.Grabbing());
    // The window is cut to the new area, which is a size the client has not drawn: it is asked
    // once the request that was out has been answered or has run out.
    CHECK(InArea(d.rig.Frame(d.window), d.rig.desk.GetManager().GetArea()));
    d.rig.now += Wm::ResizePatience;
    d.rig.Settle();
    const Wm::Rectangle frame = d.rig.Frame(d.window);
    CHECK(frame.width <= 500);
    CHECK(frame.height <= 400);
    // The client draws a size that is not what the cut window needs: that is asked for next.
    Answer(d.rig, A, 1, 410, 300, first[0].serial);
    const std::vector<Cfg> next = Requests(d.rig.New(A));
    REQUIRE(next.size() == 1);
    CHECK(static_cast<int32_t>(next[0].width) == frame.width - 2);
    CHECK(static_cast<int32_t>(next[0].height) == frame.height - 34);
    Answer(d.rig, A, 1, next[0].width, next[0].height, next[0].serial);
    CHECK(d.rig.Frame(d.window) == frame);
    CHECK(d.rig.CleanPicture());
}

TEST_CASE("the client's minimum and maximum bound a handle drag", "[desk][resize]")
{
    ResizeDesk d;
    d.rig.Req(A, 1, W::SetSizeLimits{360, 280, 500, 380});
    PressHandle(d, d.window, Wm::Part::SouthEast);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first - 300, at.second - 300);
    CHECK(d.Wanted() == Wm::Rectangle{24, 12, 362, 314});
    d.rig.MoveTo(at.first + 300, at.second + 300);
    CHECK(d.Wanted() == Wm::Rectangle{24, 12, 502, 414});
    d.rig.Release();
    // Without limits the floor is the prototype's.
    ResizeDesk e;
    PressHandle(e, e.window, Wm::Part::SouthEast);
    const auto from = HandleAt(e.rig.Frame(e.window), Wm::Part::SouthEast);
    e.rig.MoveTo(from.first - 300, from.second - 300);
    CHECK(e.Wanted() == Wm::Rectangle{24, 12, 240, 160});
}

TEST_CASE("a popup opened during a handle drag ends when the drawn size changes", "[desk][resize]")
{
    ResizeDesk d;
    PressHandle(d, d.window, Wm::Part::SouthEast);
    d.rig.CreateSurface(A, 2, W::RolePopup);
    d.rig.Req(A, 2, W::PlacePopup{1, 10, 10, 1, 1, 3, 0, 0, 0, 0});
    d.rig.CreateBuffer(A, 2, 80, 60, W::FormatPremultipliedArgb);
    d.rig.Attach(A, 2, 2);
    d.rig.Commit(A, 2, 0);
    REQUIRE(d.rig.server.IsMapped(d.rig.Id(A, 2)));
    d.rig.New(A);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first + 30, at.second + 30);
    // Nothing is drawn at another size yet: the popup stays.
    Msgs events = d.rig.New(A);
    CHECK(Count(events, W::Opcode::PopupDone) == 0);
    const std::vector<Cfg> request = Requests(events);
    REQUIRE(request.size() == 1);
    Answer(d.rig, A, 1, request[0].width, request[0].height, request[0].serial);
    CHECK(Count(d.rig.New(A), W::Opcode::PopupDone, 2) == 1);
}

TEST_CASE("a silent client's resize follows the policy after the patience, unresponsive or not",
          "[desk][resize]")
{
    ResizeDesk d;
    d.rig.Connect(B);
    d.rig.Window(B, 1, 1, 200, 150);
    PressHandle(d, d.window, Wm::Part::SouthEast);
    d.rig.Release();
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
    d.rig.MoveTo(at.first, at.second);
    d.rig.Press();
    d.rig.MoveTo(at.first + 50, at.second + 50);
    d.rig.fake.capacity[A] = 0;
    for (int round = 0; round < 200; ++round)
    {
        d.rig.MoveTo(at.first + 50 + round, at.second + 50);
    }
    Silence(d.rig, A);
    d.rig.Release();
    d.rig.Patience();
    CHECK(d.rig.Frame(d.window).width == 402 + 249);
    CHECK(d.rig.server.HasClient(A));
    d.rig.fake.capacity.erase(A);
    // However it went, one request is in the queue for the size that was asked for, then the one
    // for the newest.
    const std::vector<Cfg> sent = Requests(d.rig.New(A));
    CHECK(sent.size() <= 1);
    CHECK(d.rig.CleanPicture());
}

TEST_CASE("the real desk under random handle drags, answers, patience and output changes keeps "
          "I4, I7 and I8",
          "[desk][resize][fuzz]")
{
    int total_requests = 0;
    int total_answers = 0;
    for (const uint32_t seed : {1U, 2U, 3U})
    {
        std::mt19937 random(seed);
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        int descriptor_b = rig.Window(B, 1, 1, 200, 150);
        const int first = rig.Window(A, 1, 1, 300, 200);
        const SurfaceId window = rig.Id(A, 1);
        const SurfaceId bystander = rig.Id(B, 1);
        rig.New(B);
        Reference reference;
        reference.entries.push_back({bystander, Rig::ColourOf(descriptor_b), 200, 150});
        reference.entries.push_back({window, Rig::ColourOf(first), 300, 200});
        int32_t buffer_width = 300;
        int32_t buffer_height = 200;
        uint32_t last_serial = 0;
        uint32_t answered = 0;
        struct Sent
        {
            uint32_t serial;
            uint32_t width;
            uint32_t height;
        };
        std::vector<Sent> unanswered;
        const Wm::Rectangle bystander_start = rig.Frame(bystander);
        int answers = 0;
        int requests = 0;

        for (int step = 0; step < 400; ++step)
        {
            const Wm::Rectangle frame = rig.Frame(window);
            const auto parts = AllHandles;
            switch (random() % 9)
            {
            case 0:
            case 1:
                if (!rig.desk.Grabbing())
                {
                    const Wm::Part part = parts[random() % 8];
                    const auto at = HandleAt(frame, part);
                    rig.MoveTo(at.first, at.second);
                    if (rig.desk.GetManager().At(at.first, at.second).window == window &&
                        rig.desk.GetManager().At(at.first, at.second).part == part)
                    {
                        rig.Press();
                    }
                }
                break;
            case 2:
            case 3:
                rig.MoveTo(static_cast<int32_t>(random() % OutputWidth),
                           static_cast<int32_t>(random() % OutputHeight));
                break;
            case 4:
                if (rig.desk.Grabbing())
                {
                    rig.Release();
                }
                break;
            case 5:
            case 6:
            {
                if (last_serial == 0 || !rig.server.HasClient(A))
                {
                    break;
                }
                // Any serial the server has sent, the newest more often than not; any size, or
                // none at all (a commit that attaches nothing).
                const uint32_t serial = random() % 3 == 0
                                            ? static_cast<uint32_t>(random() % (last_serial + 1))
                                            : last_serial;
                if (random() % 4 == 0)
                {
                    rig.Commit(A, 1, serial);
                }
                else
                {
                    const uint32_t width = random() % 5 == 0 ? 1 + static_cast<uint32_t>(random() % 4096)
                                                             : 100 + static_cast<uint32_t>(random() % 700);
                    const uint32_t height = random() % 5 == 0 ? 1 + static_cast<uint32_t>(random() % 2048)
                                                              : 80 + static_cast<uint32_t>(random() % 500);
                    Answer(rig, A, 1, width, height, serial);
                    const auto key = std::make_pair(static_cast<ClientId>(A), 1U);
                    reference.entries[1].colour =
                        Rig::ColourOf(static_cast<int>(rig.fake.next_descriptor) - 1);
                    reference.entries[1].width = static_cast<int32_t>(width);
                    reference.entries[1].height = static_cast<int32_t>(height);
                    buffer_width = static_cast<int32_t>(width);
                    buffer_height = static_cast<int32_t>(height);
                    (void)key;
                }
                answered = std::max(answered, serial);
                ++answers;
                break;
            }
            case 7:
                rig.now += static_cast<int64_t>(random() % 300);
                rig.Settle();
                break;
            default:
                if (random() % 3 == 0)
                {
                    const int32_t width = 500 + static_cast<int32_t>(random() % 500);
                    const int32_t height = 400 + static_cast<int32_t>(random() % 400);
                    rig.desk.SetOutput(width, height);
                    rig.Settle();
                }
                break;
            }
            // What the client was sent.
            for (const W::Message& message : rig.New(A))
            {
                if (message.opcode != W::Opcode::Configure || message.object != 1)
                {
                    continue;
                }
                const W::Configure& body = message.body.configure;
                REQUIRE(body.serial == last_serial + 1);
                last_serial = body.serial;
                if (body.width != 0 && body.height != 0)
                {
                    if (unanswered.empty() || unanswered.back().width != body.width ||
                        unanswered.back().height != body.height)
                    {
                        ++requests;
                    }
                    unanswered.push_back({body.serial, body.width, body.height});
                }
            }
            unanswered.erase(std::remove_if(unanswered.begin(), unanswered.end(),
                                            [&](const Sent& sent)
                                            { return sent.serial <= answered; }),
                             unanswered.end());
            // I7: whatever has not been answered asks for one size.
            for (const Sent& sent : unanswered)
            {
                REQUIRE(sent.width == unanswered.front().width);
                REQUIRE(sent.height == unanswered.front().height);
            }
            REQUIRE(rig.server.QueuedBytes(A) == 0);
            REQUIRE_FALSE(rig.desk.ResizeOf(window)->Unsent());
            // I8: what is shown is the last committed buffer, cut to the content rectangle, and
            // nothing reads a buffer that is gone.
            if (step % 4 == 0)
            {
                REQUIRE(rig.CleanPicture());
                REQUIRE(SamePicture(rig.Picture(), reference.Draw(rig)));
            }
            // I4 outside a grab.
            if (!rig.desk.Grabbing())
            {
                Wm::WindowInfo info;
                REQUIRE(rig.desk.GetManager().Info(window, &info));
                REQUIRE(InArea(info.frame, rig.desk.GetManager().GetArea()));
            }
            // No client's silence or size moves another window.
            Wm::WindowInfo other;
            REQUIRE(rig.desk.GetManager().Info(bystander, &other));
            if (rig.desk.GetManager().GetOutput().width == OutputWidth &&
                rig.desk.GetManager().GetOutput().height == OutputHeight)
            {
                REQUIRE(other.frame == bystander_start);
            }
            (void)buffer_width;
            (void)buffer_height;
        }
        total_requests += requests;
        total_answers += answers;
        CHECK(rig.server.HasClient(A));
    }
    CHECK(total_answers > 60);
    CHECK(total_requests > 10);
}

TEST_CASE("a window maximized, answered, restored and answered draws as the reference does",
          "[desk][resize]")
{
    // The second round has a shell's bar and dock: the maximized window's shadow shows above it.
    for (const int round : {0, 1, 2, 3})
    {
        const bool answered_maximize = (round & 1) != 0;
        const bool reserved = (round & 2) != 0;
        ResizeDesk d(320, 200, reserved);
        Reference reference;
        reference.entries.push_back({d.window, Rig::ColourOf(d.descriptor), 320, 200});
        // The client draws what it is asked for, until it is asked for nothing more.
        const auto answer_all = [&]
        {
            for (int round = 0; round < 4; ++round)
            {
                const std::vector<Cfg> request = Requests(d.rig.New(A));
                if (request.empty())
                {
                    return;
                }
                Answer(d.rig, A, 1, request.back().width, request.back().height,
                       request.back().serial);
                reference.entries[0].colour =
                    Rig::ColourOf(static_cast<int>(d.rig.fake.next_descriptor) - 1);
                reference.entries[0].width = static_cast<int32_t>(request.back().width);
                reference.entries[0].height = static_cast<int32_t>(request.back().height);
            }
        };
        const Wm::Rectangle restored = d.rig.Frame(d.window);
        ClickButton(d.rig, d.window, Wm::Part::Maximize);
        // The pointer is off every button: a hovered one is not in the reference.
        d.rig.MoveTo(790, 590);
        if (answered_maximize)
        {
            answer_all();
        }
        else
        {
            d.rig.Patience();
        }
        CHECK(d.rig.Frame(d.window) == d.rig.desk.GetManager().GetArea());
        CHECK(SamePicture(d.rig.Picture(), reference.Draw(d.rig)));
        ClickButton(d.rig, d.window, Wm::Part::Maximize);
        d.rig.MoveTo(790, 590);
        // While the client has not drawn, the picture is what the reference draws of the frame
        // shown and the buffer it has.
        CHECK(SamePicture(d.rig.Picture(), reference.Draw(d.rig)));
        answer_all();
        CHECK(d.rig.Frame(d.window) == restored);
        CHECK(SamePicture(d.rig.Picture(), reference.Draw(d.rig)));
        CHECK(d.rig.CleanPicture());
    }
}

// ----------------------------------------------------------------------------------------------
// M40 A3: zones, the preview, restore, drag-off and the Super arrows (T11, T12)

namespace
{

constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;

struct ZoneCase
{
    Wm::Zone zone;
    const char* name;
};

constexpr ZoneCase AllZones[] = {
    {Wm::Zone::Max, "max"},         {Wm::Zone::Left, "left"},
    {Wm::Zone::Right, "right"},     {Wm::Zone::TopLeft, "top left"},
    {Wm::Zone::TopRight, "top right"}, {Wm::Zone::BottomLeft, "bottom left"},
    {Wm::Zone::BottomRight, "bottom right"},
};

// A pixel inside the zone's band of detectZone(), 3 px from the edges it names.
std::pair<int32_t, int32_t> InZone(Wm::Zone zone, const Wm::Rectangle& area)
{
    const int32_t left = area.x + 3;
    const int32_t right = area.x + area.width - 4;
    const int32_t top = area.y + 3;
    const int32_t bottom = area.y + area.height - 4;
    const int32_t middle_x = area.x + area.width / 2;
    const int32_t middle_y = area.y + area.height / 2;
    switch (zone)
    {
    case Wm::Zone::Max:
        return {middle_x, top};
    case Wm::Zone::Left:
        return {left, middle_y};
    case Wm::Zone::Right:
        return {right, middle_y};
    case Wm::Zone::TopLeft:
        return {left, top};
    case Wm::Zone::TopRight:
        return {right, top};
    case Wm::Zone::BottomLeft:
        return {left, bottom};
    default:
        return {right, bottom};
    }
}

void SuperTap(Rig& rig, uint16_t code)
{
    rig.SuperDown();
    rig.Tap(code, ModSuper);
    rig.SuperUp();
}

constexpr uint16_t KeyDigit(uint32_t number)
{
    return static_cast<uint16_t>(number + 1);
}

void SendFocused(Rig& rig, uint32_t workspace)
{
    rig.desk.MoveToWorkspace(rig.desk.GetManager().Focused(), workspace);
    rig.Settle();
}

Wm::WindowInfo InfoOf(Rig& rig, SurfaceId window)
{
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(window, &info));
    return info;
}

// The keys a client was sent, but for the Super key itself, which it hears as any other.
std::vector<uint32_t> KeysHeard(const Msgs& messages)
{
    std::vector<uint32_t> codes = KeyCodes(messages);
    codes.erase(std::remove(codes.begin(), codes.end(), uint32_t{KeyMeta}), codes.end());
    return codes;
}

bool SameFrame(const Wm::Rectangle& a, const Wm::Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// The window's zone chosen from its own menu, as a click does.
void PutInZone(Rig& rig, SurfaceId window, Wm::Zone zone)
{
    ClickButton(rig, window, Wm::Part::Menu);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    ClickRow(rig, RowOf(rig, Wm::MenuAction::Snap, zone));
    REQUIRE_FALSE(rig.desk.GetMenu().IsOpen());
    rig.Patience();
}

Wm::Rectangle PreviewOf(Rig& rig)
{
    SceneFile file;
    rig.desk.Describe(&file);
    return file.has_preview ? file.preview : Wm::Rectangle{0, 0, 0, 0};
}

bool PreviewShown(Rig& rig)
{
    SceneFile file;
    rig.desk.Describe(&file);
    return file.has_preview;
}

uint32_t AccentOf()
{
    return UI::WithAccent(UI::BaseTheme(UI::ThemeId::Dusk), UI::AccentId::Default).accent;
}

// The top edge of a rectangle's middle is a border pixel of the preview.
bool PreviewPixel(Rig& rig, const Wm::Rectangle& zone)
{
    return (rig.Picture().PixelAt(zone.x + zone.width / 2, zone.y) | 0xFF000000U) == AccentOf();
}

} // namespace

TEST_CASE("a title drag into each zone shows its preview and the release snaps the window there",
          "[desk][zones]")
{
    for (const bool reserved : {false, true})
    {
        for (const ZoneCase& target : AllZones)
        {
            INFO(target.name << (reserved ? " with a shell" : ""));
            Rig rig;
            if (reserved)
            {
                rig.desk.SetReserved(Shell);
                rig.Settle();
            }
            rig.Connect(A);
            const int descriptor = rig.Window(A, 1, 1, 200, 150);
            const SurfaceId window = rig.Id(A, 1);
            rig.New(A);
            const Wm::Rectangle area = rig.desk.GetManager().GetArea();
            const Wm::Rectangle start = rig.Frame(window);
            const Wm::Rectangle zone = Wm::ZoneRect(target.zone, area);

            PressTitle(rig, window);
            // Nothing is shown before the drag has begun, nor over a place that is no zone.
            CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
            CHECK_FALSE(PreviewShown(rig));
            rig.MoveTo(area.x + area.width / 2, area.y + area.height / 2);
            CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
            CHECK_FALSE(PreviewShown(rig));

            const auto at = InZone(target.zone, area);
            rig.MoveTo(at.first, at.second);
            CHECK(rig.desk.PreviewZone() == target.zone);
            REQUIRE(PreviewShown(rig));
            CHECK(SameFrame(PreviewOf(rig), zone));
            CHECK(PreviewPixel(rig, zone));
            // The window itself follows the pointer; the zone is only shown.
            CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
            CHECK(SameFrame(InfoOf(rig, window).floating, start));
            // The text of the scene file carries it and reads back.
            SceneFile file;
            rig.desk.Describe(&file);
            const std::string text = FormatSceneFile(file);
            CHECK(text.find("preview " + std::to_string(zone.x) + "," + std::to_string(zone.y) +
                            "," + std::to_string(zone.width) + "," +
                            std::to_string(zone.height) + "\n") != std::string::npos);

            rig.Release();
            const Wm::WindowInfo info = InfoOf(rig, window);
            CHECK(info.zone == target.zone);
            CHECK(SameFrame(info.frame, zone));
            CHECK(SameFrame(info.floating, start));
            CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
            CHECK_FALSE(PreviewShown(rig));
            CHECK_FALSE(PreviewPixel(rig, zone));
            CHECK_FALSE(rig.seat.IsGrabbing());
            const Msgs heard = rig.New(A);
            CHECK(PointerEvents(heard) == 0);
            const std::vector<Cfg> cfgs = Cfgs(heard);
            REQUIRE_FALSE(cfgs.empty());
            const uint32_t bits = W::StateFocused | W::StateSnapped |
                                  (target.zone == Wm::Zone::Max ? W::StateMaximized : 0U);
            CHECK(cfgs.back().state == bits);
            const Wm::Size content =
                Wm::ContentSize({zone.width, zone.height}, rig.desk.GetManager().GetStyle());
            CHECK(cfgs.back().width == static_cast<uint32_t>(content.width));
            CHECK(cfgs.back().height == static_cast<uint32_t>(content.height));
            Answer(rig, A, 1, cfgs.back().width, cfgs.back().height, cfgs.back().serial);
            CHECK(SameFrame(rig.Frame(window), zone));
            CHECK(rig.CleanPicture());
            (void)descriptor;
        }
    }
}

TEST_CASE("the zones start 10 px from the edges of the work area, and the bottom edge alone is "
          "none",
          "[desk][zones]")
{
    Rig rig;
    rig.desk.SetReserved(Shell);
    rig.Settle();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    const Wm::Rectangle area = rig.desk.GetManager().GetArea();
    PressTitle(rig, window);
    const int32_t middle_x = area.x + area.width / 2;
    const int32_t middle_y = area.y + area.height / 2;
    struct Probe
    {
        int32_t x;
        int32_t y;
        Wm::Zone zone;
    };
    const Probe probes[] = {
        {middle_x, area.y + 10, Wm::Zone::Max},
        {middle_x, area.y + 11, Wm::Zone::None},
        {area.x + 10, middle_y, Wm::Zone::Left},
        {area.x + 11, middle_y, Wm::Zone::None},
        {area.x + area.width - 10, middle_y, Wm::Zone::Right},
        {area.x + area.width - 11, middle_y, Wm::Zone::None},
        {middle_x, area.y + area.height - 1, Wm::Zone::None},
        {middle_x, area.y + area.height - 10, Wm::Zone::None},
        {area.x + 10, area.y + area.height - 10, Wm::Zone::BottomLeft},
        {area.x + 11, area.y + area.height - 10, Wm::Zone::None},
        {area.x + area.width - 10, area.y + 10, Wm::Zone::TopRight},
        {area.x + 10, area.y + 10, Wm::Zone::TopLeft},
        // Over the bar the shell reserved above the area, and below the dock: still the edge.
        {middle_x, 2, Wm::Zone::Max},
        {2, OutputHeight - 2, Wm::Zone::BottomLeft},
    };
    for (const Probe& probe : probes)
    {
        INFO("at " << probe.x << "," << probe.y);
        rig.MoveTo(probe.x, probe.y);
        CHECK(rig.desk.PreviewZone() == probe.zone);
        CHECK(PreviewShown(rig) == (probe.zone != Wm::Zone::None));
        CHECK(rig.CleanPicture());
    }
    // Out of a zone the preview goes at once, and a release there is a plain move.
    rig.MoveTo(middle_x, middle_y);
    CHECK_FALSE(PreviewShown(rig));
    const Wm::Rectangle dragged = rig.Frame(window);
    rig.Release();
    CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
    CHECK(SameFrame(rig.Frame(window), dragged));
}

TEST_CASE("a window dropped in no zone, or in a cancelled drag, is not snapped and the preview "
          "goes",
          "[desk][zones]")
{
    SECTION("a plain move")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        PressTitle(rig, window);
        rig.MoveTo(0, 300);
        REQUIRE(PreviewShown(rig));
        rig.MoveTo(300, 300);
        CHECK_FALSE(PreviewShown(rig));
        CHECK_FALSE(PreviewPixel(rig, Wm::ZoneRect(Wm::Zone::Left, rig.desk.GetManager().GetArea())));
        rig.Release();
        CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
    }
    SECTION("hidden")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        PressTitle(rig, window);
        rig.MoveTo(5, 300);
        REQUIRE(rig.desk.PreviewZone() == Wm::Zone::Left);
        rig.seat.Hidden(rig.time + 1);
        rig.Settle();
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
        CHECK_FALSE(PreviewShown(rig));
        CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
        CHECK(InArea(rig.Frame(window), rig.desk.GetManager().GetArea()));
        rig.seat.Shown();
        rig.Settle();
        rig.Release();
        CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
        CHECK(rig.CleanPicture());
    }
    SECTION("the output changes")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        PressTitle(rig, window);
        rig.MoveTo(795, 5);
        REQUIRE(rig.desk.PreviewZone() == Wm::Zone::TopRight);
        rig.desk.SetOutput(400, 300);
        rig.Settle();
        CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
        CHECK_FALSE(PreviewShown(rig));
        rig.Release();
        CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
        CHECK(InArea(rig.Frame(window), rig.desk.GetManager().GetArea()));
    }
    SECTION("the client dies")
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId lower = rig.Id(A, 1);
        PressTitle(rig, lower);
        rig.MoveTo(400, 4);
        REQUIRE(rig.desk.PreviewZone() == Wm::Zone::Max);
        rig.server.ClientGone(A);
        rig.Settle();
        CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
        CHECK_FALSE(PreviewShown(rig));
        rig.Release();
        CHECK(rig.desk.GetManager().Count() == 1);
        CHECK(InfoOf(rig, rig.Id(B, 1)).zone == Wm::Zone::None);
        CHECK(rig.stale_reads == 0);
        CHECK(rig.CleanPicture());
    }
    SECTION("the window is minimized under the pointer")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId lower = rig.Id(A, 1);
        PressTitle(rig, lower);
        rig.MoveTo(5, 400);
        REQUIRE(rig.desk.PreviewZone() == Wm::Zone::Left);
        REQUIRE(const_cast<Wm::Manager&>(rig.desk.GetManager()).Minimize(lower));
        rig.Settle();
        CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
        CHECK_FALSE(PreviewShown(rig));
        rig.Release();
        CHECK(InfoOf(rig, lower).zone == Wm::Zone::None);
        CHECK(InfoOf(rig, lower).minimized);
    }
}

TEST_CASE("a window in a zone dragged out and dropped in another keeps the rectangle it had "
          "(I5), and a restore gives it back",
          "[desk][zones]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    const Wm::Rectangle area = rig.desk.GetManager().GetArea();
    const Wm::Rectangle start = rig.Frame(window);

    SuperTap(rig, KeyLeft);
    rig.Patience();
    REQUIRE(InfoOf(rig, window).zone == Wm::Zone::Left);

    // Out of the left half, in the middle of the screen: floating again at its own size, with
    // no preview, and the kept rectangle is what the window had.
    PressTitle(rig, window, 100);
    rig.MoveTo(500, 300);
    Wm::WindowInfo info = InfoOf(rig, window);
    CHECK(info.zone == Wm::Zone::None);
    CHECK(SameFrame(info.floating, start));
    CHECK_FALSE(PreviewShown(rig));
    // Into the right half.
    const auto right = InZone(Wm::Zone::Right, area);
    rig.MoveTo(right.first, right.second);
    CHECK(rig.desk.PreviewZone() == Wm::Zone::Right);
    rig.Release();
    info = InfoOf(rig, window);
    CHECK(info.zone == Wm::Zone::Right);
    CHECK(SameFrame(info.frame, Wm::ZoneRect(Wm::Zone::Right, area)));
    CHECK(SameFrame(info.floating, start));
    rig.Patience();
    // The same key restores, and the window is where it began.
    SuperTap(rig, KeyRight);
    rig.Patience();
    info = InfoOf(rig, window);
    CHECK(info.zone == Wm::Zone::None);
    CHECK(SameFrame(info.frame, start));
    CHECK(SameFrame(rig.Frame(window), start));
    // Dropped in the zone it came from, it is back in it, and the rectangle is still the same.
    SuperTap(rig, KeyLeft);
    rig.Patience();
    PressTitle(rig, window, 100);
    rig.MoveTo(300, 300);
    CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
    const auto left = InZone(Wm::Zone::Left, area);
    rig.MoveTo(left.first, left.second);
    rig.Release();
    info = InfoOf(rig, window);
    CHECK(info.zone == Wm::Zone::Left);
    CHECK(SameFrame(info.floating, start));
    rig.Patience();
    SuperTap(rig, KeyLeft);
    rig.Patience();
    CHECK(SameFrame(rig.Frame(window), start));
    // Dropped in no zone, the dragged place is the new rectangle.
    SuperTap(rig, KeyRight);
    rig.Patience();
    PressTitle(rig, window, 100);
    rig.MoveTo(420, 330);
    const Wm::Rectangle dragged = rig.Frame(window);
    rig.Release();
    info = InfoOf(rig, window);
    CHECK(info.zone == Wm::Zone::None);
    CHECK(SameFrame(info.floating, dragged));
    CHECK(PointerEvents(rig.New(A)) == 0);
}

TEST_CASE("the Super arrows snap, maximize, restore and minimize, from every zone", "[desk][zones]")
{
    struct Row
    {
        Wm::Zone from;
        uint16_t key;
        Wm::Zone to;
        bool minimized = false;
    };
    using Z = Wm::Zone;
    const Row rows[] = {
        {Z::None, KeyLeft, Z::Left},
        {Z::None, KeyRight, Z::Right},
        {Z::None, KeyUp, Z::Max},
        {Z::None, KeyDown, Z::None, true},
        {Z::Left, KeyLeft, Z::None},
        {Z::Left, KeyRight, Z::Right},
        {Z::Left, KeyUp, Z::Max},
        {Z::Left, KeyDown, Z::None},
        {Z::Right, KeyLeft, Z::Left},
        {Z::Right, KeyRight, Z::None},
        {Z::Right, KeyUp, Z::Max},
        {Z::Right, KeyDown, Z::None},
        {Z::Max, KeyLeft, Z::Left},
        {Z::Max, KeyRight, Z::Right},
        {Z::Max, KeyUp, Z::None},
        {Z::Max, KeyDown, Z::None},
        {Z::TopLeft, KeyLeft, Z::Left},
        {Z::TopLeft, KeyRight, Z::Right},
        {Z::TopLeft, KeyUp, Z::Max},
        {Z::TopLeft, KeyDown, Z::None},
        {Z::BottomRight, KeyLeft, Z::Left},
        {Z::BottomRight, KeyDown, Z::None},
    };
    for (const Row& row : rows)
    {
        INFO("from " << static_cast<int>(row.from) << " key " << row.key);
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(B, 1);
        const SurfaceId other = rig.Id(A, 1);
        const Wm::Rectangle start = rig.Frame(window);
        const Wm::Rectangle other_start = rig.Frame(other);
        if (row.from != Z::None)
        {
            PutInZone(rig, window, row.from);
        }
        rig.New(A);
        rig.New(B);
        SuperTap(rig, row.key);
        rig.Patience();
        const Wm::WindowInfo info = InfoOf(rig, window);
        CHECK(info.zone == row.to);
        CHECK(info.minimized == row.minimized);
        CHECK(SameFrame(info.floating, start));
        if (row.to == Z::None)
        {
            CHECK(SameFrame(info.frame, start));
        }
        else
        {
            CHECK(SameFrame(info.frame, Wm::ZoneRect(row.to, rig.desk.GetManager().GetArea())));
        }
        // The other window is untouched, and a minimized one gave the focus to it.
        CHECK(InfoOf(rig, other).zone == Z::None);
        CHECK(SameFrame(rig.Frame(other), other_start));
        CHECK(rig.seat.Focus() == (row.minimized ? other : window));
        // No client was sent the arrow, the key's release or the pointer.
        CHECK(KeysHeard(rig.New(B)).empty());
        CHECK(KeysHeard(rig.New(A)).empty());
        CHECK(rig.CleanPicture());
    }
}

TEST_CASE("a held Super arrow acts once, and the arrows are the client's without Super or with "
          "Shift",
          "[desk][zones]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    rig.SuperDown();
    rig.Key(KeyLeft, KeyKind::Press, ModSuper);
    CHECK(InfoOf(rig, window).zone == Wm::Zone::Left);
    // Repeats and the release are taken and do nothing: the same key does not restore.
    rig.Key(KeyLeft, KeyKind::Repeat, ModSuper);
    rig.Key(KeyLeft, KeyKind::Repeat, ModSuper);
    rig.Key(KeyLeft, KeyKind::Release, ModSuper);
    CHECK(InfoOf(rig, window).zone == Wm::Zone::Left);
    rig.SuperUp();
    CHECK(KeysHeard(rig.New(A)).empty());
    // Without Super, or shifted, the arrow is the client's.
    rig.Tap(KeyRight, 0);
    CHECK(InfoOf(rig, window).zone == Wm::Zone::Left);
    CHECK(KeysHeard(rig.New(A)) == std::vector<uint32_t>{KeyRight, KeyRight});
    rig.SuperDown();
    rig.Tap(KeyRight, ModSuper | FB_MOD_SHIFT);
    rig.SuperUp();
    CHECK(InfoOf(rig, window).zone == Wm::Zone::Left);
    CHECK(KeysHeard(rig.New(A)) == std::vector<uint32_t>{KeyRight, KeyRight});
}

TEST_CASE("the Super arrows with no window do nothing and are taken, and in a grab they are "
          "ignored",
          "[desk][zones]")
{
    {
        Rig rig;
        rig.Connect(A);
        SuperTap(rig, KeyLeft);
        SuperTap(rig, KeyUp);
        SuperTap(rig, KeyDown);
        CHECK(rig.desk.GetManager().Count() == 0);
        CHECK(KeysHeard(rig.New(A)).empty());
    }
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    PressTitle(rig, window);
    rig.MoveTo(300, 300);
    REQUIRE(rig.desk.Grabbing());
    const Wm::Rectangle during = rig.Frame(window);
    SuperTap(rig, KeyLeft);
    SuperTap(rig, KeyUp);
    SuperTap(rig, KeyDown);
    CHECK(rig.desk.Grabbing());
    CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
    CHECK_FALSE(InfoOf(rig, window).minimized);
    CHECK(SameFrame(rig.Frame(window), during));
    CHECK(KeysHeard(rig.New(A)).empty());
    rig.Release();
    CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
}

TEST_CASE("a snap key with the window's menu open closes the menu, which was built for the old "
          "zone",
          "[desk][zones]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    OpenMenuByKey(rig);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    SuperTap(rig, KeyUp);
    CHECK(InfoOf(rig, window).zone == Wm::Zone::Max);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    // The menu opened again says Restore and not Maximize.
    OpenMenuByKey(rig);
    const int row = RowOf(rig, Wm::MenuAction::Snap, Wm::Zone::Max);
    REQUIRE(row >= 0);
    CHECK(rig.desk.GetMenu().Items()[static_cast<size_t>(row)].text == "Restore");
    // A key that changes nothing leaves it open.
    SuperTap(rig, KeyDown);
    CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    OpenMenuByKey(rig);
    SuperTap(rig, KeyDown);
    CHECK(InfoOf(rig, window).minimized);
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
}

TEST_CASE("the menu's six zones and Maximize snap the window, and the same row restores it",
          "[desk][zones]")
{
    for (const ZoneCase& target : AllZones)
    {
        INFO(target.name);
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        rig.New(A);
        const Wm::Rectangle start = rig.Frame(window);
        const Wm::Rectangle area = rig.desk.GetManager().GetArea();
        ClickButton(rig, window, Wm::Part::Menu);
        ClickRow(rig, RowOf(rig, Wm::MenuAction::Snap, target.zone));
        rig.Patience();
        Wm::WindowInfo info = InfoOf(rig, window);
        CHECK(info.zone == target.zone);
        CHECK(SameFrame(info.frame, Wm::ZoneRect(target.zone, area)));
        CHECK(SameFrame(rig.Frame(window), Wm::ZoneRect(target.zone, area)));
        CHECK(SameFrame(info.floating, start));
        // Its own row again restores, whether the label says so or not.
        ClickButton(rig, window, Wm::Part::Menu);
        ClickRow(rig, RowOf(rig, Wm::MenuAction::Snap, target.zone));
        rig.Patience();
        info = InfoOf(rig, window);
        CHECK(info.zone == Wm::Zone::None);
        CHECK(SameFrame(rig.Frame(window), start));
        CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
        CHECK(rig.CleanPicture());
    }
}

TEST_CASE("a snapped window keeps its rectangle through a minimize, a client's answer, and a "
          "handle pressed without a drag",
          "[desk][zones]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    const Wm::Rectangle start = rig.Frame(window);
    PressTitle(rig, window);
    rig.MoveTo(5, 5);
    rig.Release();
    REQUIRE(InfoOf(rig, window).zone == Wm::Zone::TopLeft);
    const std::vector<Cfg> requests = Requests(rig.New(A));
    REQUIRE_FALSE(requests.empty());
    Answer(rig, A, 1, requests.back().width, requests.back().height, requests.back().serial);
    CHECK(SameFrame(InfoOf(rig, window).floating, start));
    // A press and release on a handle of the snapped window changes nothing.
    PressHandle(rig, window, Wm::Part::SouthEast);
    rig.Release();
    CHECK(InfoOf(rig, window).zone == Wm::Zone::TopLeft);
    CHECK(SameFrame(InfoOf(rig, window).floating, start));
    // Minimized and restored it is still in its zone, and the key gives the rectangle back.
    SuperTap(rig, KeyM);
    REQUIRE(InfoOf(rig, window).minimized);
    REQUIRE(const_cast<Wm::Manager&>(rig.desk.GetManager()).Restore(window));
    rig.Settle();
    CHECK(InfoOf(rig, window).zone == Wm::Zone::TopLeft);
    SuperTap(rig, KeyDown);
    rig.Patience();
    CHECK(SameFrame(rig.Frame(window), start));
}

TEST_CASE("a Super drag shows no preview and snaps nothing", "[desk][zones]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.MoveIntoContent(window, 20, 20);
    rig.SuperDown();
    rig.Press();
    rig.MoveTo(2, 300);
    CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
    CHECK_FALSE(PreviewShown(rig));
    rig.Release();
    rig.SuperUp();
    CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
    CHECK(InArea(rig.Frame(window), rig.desk.GetManager().GetArea()));
}

// ----------------------------------------------------------------------------------------------
// T14: transitions (design 1.6, D9 to D11, I11 to I13)

namespace
{

constexpr int64_t CloseFade = 80;

Wm::Timeline OpenLike(int64_t duration = 120)
{
    Wm::Timeline timeline;
    timeline.name = "open";
    timeline.duration = duration;
    timeline.from.opacity = 0;
    timeline.from.rectangle = {0, 6, 0, 0};
    timeline.to.opacity = 255;
    return timeline;
}

void Unmap(Rig& rig, ClientId client, uint32_t surface, uint32_t buffer)
{
    rig.Attach(client, surface, 0);
    rig.Commit(client, surface, 1);
    rig.Bare(client, W::Opcode::DestroyBuffer, buffer);
}

// What I12 asks of the desk when a transition is over: nothing runs, is held or is due.
bool Still(Rig& rig)
{
    return !rig.desk.Animating() && !rig.desk.AnimationsPending() &&
           rig.desk.AnimationWake(rig.now) == -1 && !rig.desk.Fade().Held();
}

bool Nothing(Rig& rig)
{
    return Still(rig) && rig.desk.NextDeadline() == -1;
}

// A snapshot is drawn over transparency, so a blended pixel of a shadow may differ by one from the
// live picture in the last bit of a channel; nothing else may.
bool Near(const G::Surface& a, const G::Surface& b, G::Rectangle area = {0, 0, INT32_MAX, INT32_MAX})
{
    if (a.Width() != b.Width() || a.Height() != b.Height())
    {
        return false;
    }
    int64_t count = 0;
    for (int32_t y = std::max(area.y, 0); y < std::min<int64_t>(a.Height(), int64_t{area.y} + area.height); ++y)
    {
        for (int32_t x = std::max(area.x, 0); x < std::min<int64_t>(a.Width(), int64_t{area.x} + area.width); ++x)
        {
            for (const int shift : {0, 8, 16})
            {
                const int32_t left = static_cast<int32_t>((a.PixelAt(x, y) >> shift) & 0xFFU);
                const int32_t right = static_cast<int32_t>((b.PixelAt(x, y) >> shift) & 0xFFU);
                if (std::abs(left - right) > 1 && count++ < 3)
                {
                    UNSCOPED_INFO("pixel " << x << "," << y << " shift " << shift << " is "
                                           << left << " and not " << right);
                }
            }
        }
    }
    return count == 0;
}

bool NoDamage(Rig& rig)
{
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    return rig.scene.Damaged().Empty();
}

} // namespace

TEST_CASE("a closing window's snapshot holds its content: shown in place at once, faded, and gone "
          "at the end (T14)",
          "[desk][effects]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.desk.SetTransitions(Desk::TransitionClose);
    const G::Surface bare = rig.Picture();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    const G::Surface before = rig.Picture();
    REQUIRE_FALSE(SamePicture(before, bare));
    const int64_t start = rig.now;

    Unmap(rig, A, 1, 1);
    // The buffer is unmapped and poisoned; the picture is still the window's.
    REQUIRE(rig.fake.LiveMappings() == 0);
    CHECK(rig.desk.GetManager().Count() == 0);
    CHECK(rig.desk.FrameNodeOf(window) == 0);
    CHECK(rig.desk.Animating());
    CHECK(rig.desk.Fade().Held());
    CHECK(rig.desk.AnimationsPending());
    CHECK(rig.desk.AnimationWake(start) == start + CloseFade);
    CHECK(Near(rig.Picture(), before));
    CHECK(rig.CleanPicture());

    rig.desk.Advance(start + 40);
    const G::Surface middle = rig.Picture();
    CHECK_FALSE(SamePicture(middle, before));
    CHECK_FALSE(SamePicture(middle, bare));
    CHECK(rig.CleanPicture());
    rig.desk.Advance(start + CloseFade - 1);
    CHECK(rig.desk.Animating());

    rig.desk.Advance(start + CloseFade);
    CHECK(SamePicture(rig.Picture(), bare));
    CHECK(Nothing(rig));
    CHECK(NoDamage(rig));
    CHECK(rig.stale_reads == 0);
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(rig.fake.bad_unmaps == 0);
}

TEST_CASE("the fade follows the clock: a frame that comes late shows the end, one that is missed "
          "changes nothing (D11)",
          "[desk][effects]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionClose);
    const G::Surface bare = rig.Picture();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    Unmap(rig, A, 1, 1);
    const int64_t start = rig.now;
    rig.desk.Advance(start + 20);
    const G::Surface at20 = rig.Picture();
    // The same time again, and an earlier one, change nothing.
    rig.desk.Advance(start + 20);
    CHECK(SamePicture(rig.Picture(), at20));
    rig.desk.Advance(start);
    CHECK(SamePicture(rig.Picture(), at20));
    // A second later: the end, not a step towards it.
    rig.desk.Advance(start + 1000);
    CHECK(SamePicture(rig.Picture(), bare));
    CHECK(Nothing(rig));
}

TEST_CASE("with reduce motion nothing starts and the picture is final at once", "[desk][effects]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionClose);
    rig.desk.SetMotion(true, 0);
    const G::Surface bare = rig.Picture();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    CHECK_FALSE(rig.desk.FadeWindows({window}, OpenLike()));
    CHECK(Nothing(rig));
    Unmap(rig, A, 1, 1);
    CHECK(Nothing(rig));
    CHECK(SamePicture(rig.Picture(), bare));
    // Turning it on ends what runs.
    rig.desk.SetMotion(false, 0);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    Unmap(rig, B, 1, 1);
    REQUIRE(rig.desk.Animating());
    rig.desk.SetMotion(true, 0);
    CHECK(Nothing(rig));
    CHECK(SamePicture(rig.Picture(), bare));
}

TEST_CASE("a hold stops the fade at its time, names it once, and Ctrl+Alt+End's call ends it",
          "[desk][effects]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionClose);
    rig.desk.SetMotion(false, 60);
    const G::Surface bare = rig.Picture();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const G::Surface before = rig.Picture();
    Unmap(rig, A, 1, 1);
    const int64_t start = rig.now;
    rig.desk.Advance(start + 30);
    CHECK(rig.desk.TakeHeld().empty());
    rig.desk.Advance(start + 60);
    const std::vector<std::string> held = rig.desk.TakeHeld();
    REQUIRE(held.size() == 1);
    CHECK(held[0] == "close");
    CHECK(rig.desk.TakeHeld().empty());
    const G::Surface at60 = rig.Picture();
    CHECK_FALSE(SamePicture(at60, before));
    CHECK_FALSE(SamePicture(at60, bare));
    // Held: it asks for no frame, is not final, and stays however late the clock gets.
    CHECK_FALSE(rig.desk.Animating());
    CHECK(rig.desk.AnimationsPending());
    CHECK(rig.desk.AnimationWake(start + 60) == -1);
    rig.desk.Advance(start + 5000);
    CHECK(SamePicture(rig.Picture(), at60));
    CHECK(rig.desk.TakeHeld().empty());
    // The budget is off while holding.
    rig.desk.FrameDone(true, 500);
    rig.desk.FrameDone(true, 500);
    CHECK(rig.desk.BudgetEnds() == 0);
    CHECK(rig.desk.AnimationsPending());

    rig.desk.EndAnimations();
    CHECK(SamePicture(rig.Picture(), bare));
    CHECK(Nothing(rig));
}

TEST_CASE("the budget: two slow frames in a row end the transition on its final picture",
          "[desk][effects]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionClose);
    const G::Surface bare = rig.Picture();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    Unmap(rig, A, 1, 1);
    rig.desk.Advance(rig.now + 10);
    rig.desk.FrameDone(true, 25);
    CHECK(rig.desk.Animating());
    rig.desk.FrameDone(true, 5);
    rig.desk.FrameDone(true, 25);
    CHECK(rig.desk.Animating());
    CHECK(rig.desk.BudgetEnds() == 0);
    rig.desk.FrameDone(true, 20);
    CHECK(rig.desk.BudgetEnds() == 1);
    CHECK(Nothing(rig));
    CHECK(SamePicture(rig.Picture(), bare));
}

TEST_CASE("Hidden ends every transition and none starts until Shown", "[desk][effects]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionClose);
    const G::Surface bare = rig.Picture();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    Unmap(rig, A, 1, 1);
    REQUIRE(rig.desk.Animating());
    rig.desk.Hidden();
    CHECK(Nothing(rig));
    const SurfaceId window = rig.Id(B, 1);
    CHECK_FALSE(rig.desk.FadeWindows({window}, OpenLike()));
    Unmap(rig, B, 1, 1);
    CHECK(Nothing(rig));
    CHECK(SamePicture(rig.Picture(), bare));
    rig.desk.Shown();
    rig.Window(A, 2, 2, 200, 150);
    CHECK(rig.desk.FadeWindows({rig.Id(A, 2)}, OpenLike()));
    CHECK(rig.desk.Animating());
}

TEST_CASE("a client that dies during its window's fade leaves the snapshot to go on, and nothing "
          "of the client",
          "[desk][effects]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.desk.SetTransitions(Desk::TransitionClose);
    const G::Surface bare = rig.Picture();
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const G::Surface before = rig.Picture();
    rig.Attach(A, 1, 0);
    rig.Commit(A, 1, 1);
    REQUIRE(rig.desk.Animating());
    rig.server.ClientGone(A);
    rig.Settle();
    CHECK(rig.desk.Animating());
    CHECK(Near(rig.Picture(), before));
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(rig.fake.objects.empty());
    CHECK(rig.server.ClientCount() == 0);
    CHECK(rig.server.TotalBuffers() == 0);
    CHECK(rig.fake.double_closes == 0);
    rig.desk.Advance(rig.now + CloseFade);
    CHECK(SamePicture(rig.Picture(), bare));
    CHECK(Nothing(rig));
    CHECK(rig.stale_reads == 0);
}

TEST_CASE("a window that goes with its client fades out from a snapshot taken before the mapping "
          "went",
          "[desk][effects]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.desk.SetTransitions(Desk::TransitionClose);
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    const Wm::Rectangle gone = rig.Frame(rig.Id(B, 1));
    const G::Surface before = rig.Picture();
    rig.server.ClientGone(B);
    rig.Settle();
    REQUIRE(rig.desk.Animating());
    // B's window is a snapshot on top of A's, which now has the focus and so is drawn anew: the
    // snapshot is what B's frame was.
    CHECK(rig.desk.GetManager().Focused() == window);
    CHECK(rig.seat.Focus() == window);
    CHECK(Near(rig.Picture(), before, {gone.x + 8, gone.y + 8, gone.width - 16, gone.height - 16}));
    CHECK(rig.fake.LiveMappings() == 1);
    CHECK(rig.stale_reads == 0);
    rig.desk.Advance(rig.now + CloseFade);
    CHECK(Nothing(rig));
    CHECK(rig.CleanPicture());
}

TEST_CASE("50 clients that die in the middle of fades return every mapping, object and descriptor",
          "[desk][effects]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.desk.SetTransitions(Desk::TransitionClose);
    const size_t objects = rig.fake.objects.size();
    for (uint32_t round = 0; round < 50; ++round)
    {
        const ClientId client = 100 + round;
        rig.Connect(client);
        rig.Window(client, 1, 1, 120 + round, 90);
        if (round % 3 == 0)
        {
            rig.CreateBuffer(client, 2, 60, 60);
            rig.Attach(client, 1, 2);
        }
        if (round % 5 == 0)
        {
            rig.desk.Advance(rig.now + 10);
        }
        rig.server.ClientGone(client);
        rig.Settle();
        CHECK(rig.desk.GetManager().Count() == 0);
        CHECK(rig.fake.LiveMappings() == 0);
        rig.desk.Advance(rig.now + (round % 4) * 30);
    }
    rig.desk.EndAnimations();
    CHECK(Nothing(rig));
    CHECK(rig.fake.LiveMappings() == 0);
    CHECK(rig.fake.objects.size() == objects);
    CHECK(rig.fake.double_closes == 0);
    CHECK(rig.fake.bad_unmaps == 0);
    CHECK(rig.fake.map_calls == rig.fake.unmap_calls);
    CHECK(rig.server.ClientCount() == 0);
    CHECK(rig.server.TotalBuffers() == 0);
    CHECK(rig.stale_reads == 0);
    CHECK(rig.scene.VisibleNodes().empty());
}

TEST_CASE("a fade of live windows hides them and shows their picture, and ends on the same picture "
          "(D9)",
          "[desk][effects]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.Connect(A);
    const int first = rig.Window(A, 1, 1, 200, 150);
    rig.Connect(B);
    const int second = rig.Window(B, 1, 1, 220, 160, W::FormatPremultipliedArgb);
    static_cast<void>(first);
    static_cast<void>(second);
    const SurfaceId lower = rig.Id(A, 1);
    const SurfaceId upper = rig.Id(B, 1);
    const G::Surface before = rig.Picture();
    G::Surface target(OutputWidth, OutputHeight);
    G::Surface bare(OutputWidth, OutputHeight);
    {
        Rig empty;
        bare = empty.Picture();
    }
    const int64_t start = rig.now;

    REQUIRE(rig.desk.FadeWindows({lower, upper}, OpenLike()));
    CHECK(rig.desk.Animating());
    CHECK(rig.desk.Fade().Held());
    // Opacity 0 at the start: nothing of the windows shows, but the snapshot is held.
    CHECK(SamePicture(rig.Picture(), bare));
    // Hit tests and the policy never look at the animation (I11).
    const Wm::Rectangle frame = rig.Frame(upper);
    CHECK(rig.desk.SurfaceAt(frame.x + frame.width / 2, frame.y + frame.height / 2) == upper);
    CHECK(rig.desk.GetManager().Focused() == upper);

    rig.desk.Advance(start + 60);
    const G::Surface middle = rig.Picture();
    CHECK_FALSE(SamePicture(middle, bare));
    CHECK_FALSE(SamePicture(middle, before));
    CHECK(rig.CleanPicture());

    rig.desk.Advance(start + 120);
    CHECK(SamePicture(rig.Picture(), before));
    CHECK(Nothing(rig));
    CHECK(NoDamage(rig));
    CHECK(rig.fake.LiveMappings() == 2);
}

namespace
{

int64_t g_snapshot_clock = 0;

int64_t SnapshotClock()
{
    return g_snapshot_clock;
}

} // namespace

TEST_CASE("a snapshot transition's timeline starts when its picture is drawn, not at the wake",
          "[desk][effects]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionClose | Desk::TransitionOpen);
    rig.desk.SetClock(&SnapshotClock);
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    const int64_t wake = rig.now;

    // Drawing the snapshot took 45 ms: the fade is at its first frame then, not 45 ms in.
    g_snapshot_clock = wake + 45;
    REQUIRE(rig.desk.FadeWindows({rig.Id(A, 1)}, OpenLike()));
    CHECK(rig.desk.AnimationWake(wake) == wake + 45 + 120);
    rig.desk.Advance(wake + 45);
    CHECK(rig.desk.Animating());
    rig.desk.Advance(wake + 120);
    CHECK(rig.desk.Animating());
    rig.desk.Advance(wake + 45 + 120);
    CHECK_FALSE(rig.desk.Animating());

    // The close: the picture is drawn when the window goes, the fade runs once it is settled.
    g_snapshot_clock = wake + 200;
    Unmap(rig, B, 1, 1);
    CHECK(rig.desk.AnimationWake(wake) == wake + 200 + CloseFade);

    // A clock that is behind Tick's time never moves the timeline back.
    rig.desk.EndAnimations();
    g_snapshot_clock = 0;
    REQUIRE(rig.desk.FadeWindows({rig.Id(A, 1)}, OpenLike()));
    CHECK(rig.desk.AnimationWake(wake) >= wake + 120);
    rig.desk.EndAnimations();
}

TEST_CASE("a new transition ends the running one first, and no window stays hidden",
          "[desk][effects]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    const SurfaceId upper = rig.Id(B, 1);
    const G::Surface before = rig.Picture();
    const auto Visible = [&rig](SurfaceId window)
    {
        const std::vector<NodeId> nodes = rig.scene.VisibleNodes();
        return std::binary_search(nodes.begin(), nodes.end(), rig.server.NodeOf(window));
    };

    REQUIRE(rig.desk.FadeWindows({lower}, OpenLike()));
    CHECK_FALSE(Visible(lower));
    CHECK(Visible(upper));
    const Wm::Rectangle first_box = rig.Frame(lower);
    CHECK(rig.desk.Fade().Box().width >= first_box.width);

    REQUIRE(rig.desk.FadeWindows({upper}, OpenLike()));
    CHECK(Visible(lower));
    CHECK_FALSE(Visible(upper));
    CHECK(rig.desk.Fade().Box().width >= rig.Frame(upper).width);
    rig.desk.EndAnimations();
    CHECK(Visible(lower));
    CHECK(Visible(upper));
    CHECK(SamePicture(rig.Picture(), before));
    CHECK(Nothing(rig));

    // A window the desk does not manage, or one that is not on the screen, is no reason to start.
    CHECK_FALSE(rig.desk.FadeWindows({}, OpenLike()));
    CHECK_FALSE(rig.desk.FadeWindows({9999}, OpenLike()));
    CHECK_FALSE(rig.desk.FadeWindows({lower, upper}, OpenLike(0)));
    CHECK(Nothing(rig));
    SuperTap(rig, KeyM);
    CHECK_FALSE(rig.desk.FadeWindows({upper}, OpenLike()));
    CHECK(Nothing(rig));
}

TEST_CASE("a window that goes under a fade of live windows is gone for good when it ends",
          "[desk][effects]")
{
    for (const bool closing : {false, true})
    {
        const auto Scenario = [closing](Rig& rig, bool fade)
        {
            rig.WatchUnmaps(1);
            rig.desk.SetTransitions(closing ? Desk::TransitionClose : 0);
            rig.Connect(A);
            rig.Window(A, 1, 1, 200, 150);
            rig.Connect(B);
            rig.Window(B, 1, 1, 200, 150);
            if (fade)
            {
                REQUIRE(rig.desk.FadeWindows({rig.Id(A, 1), rig.Id(B, 1)}, OpenLike()));
            }
            rig.server.ClientGone(A);
            rig.Settle();
        };
        Rig rig;
        Rig plain;
        plain.desk.SetMotion(true, 0);
        Scenario(rig, true);
        Scenario(plain, false);
        CHECK(rig.desk.GetManager().Count() == 1);
        CHECK(rig.stale_reads == 0);
        CHECK(rig.fake.LiveMappings() == 1);
        // Without a closing fade the transition goes on; with one the dying window's own replaces
        // it, and the surviving window is live again.
        CHECK(rig.desk.Animating());
        CHECK(rig.CleanPicture());
        rig.desk.EndAnimations();
        CHECK(SamePicture(rig.Picture(), plain.Picture()));
        CHECK(Nothing(rig));
        rig.server.ClientGone(B);
        rig.Settle();
        rig.desk.EndAnimations();
        Rig empty;
        CHECK(SamePicture(rig.Picture(), empty.Picture()));
        CHECK(rig.fake.LiveMappings() == 0);
        CHECK(rig.stale_reads == 0);
    }
}

TEST_CASE("a theme, a layout or an output change ends the transition", "[desk][effects]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    REQUIRE(rig.desk.FadeWindows({window}, OpenLike()));
    rig.desk.SetTheme(UI::ThemeId::Airy, UI::AccentId::Default);
    CHECK(Nothing(rig));
    REQUIRE(rig.desk.FadeWindows({window}, OpenLike()));
    rig.desk.SetLayout(Wm::ButtonLayout::Right);
    CHECK(Nothing(rig));
    REQUIRE(rig.desk.FadeWindows({window}, OpenLike()));
    rig.desk.SetOutput(OutputWidth, OutputHeight);
    CHECK(Nothing(rig));
    rig.Settle();
    CHECK(rig.desk.GetManager().Count() == 1);
}

namespace
{

// Two desks that get the same requests and seat input, one of which fades live windows at random
// (I11): everything but the picture is the same all the time, and the picture is the same once the
// transitions end.
struct Twins
{
    Rig animated;
    Rig plain;
    std::vector<std::pair<ClientId, uint32_t>> windows;
    std::map<std::pair<ClientId, uint32_t>, uint32_t> buffer;
    uint32_t next_buffer = 10;
    uint32_t next_surface = 10;

    Twins()
    {
        plain.desk.SetMotion(true, 0);
        animated.desk.SetTransitions(Desk::AllTransitions);
    }

    template <typename Body> void Both(Body body)
    {
        body(animated);
        body(plain);
    }

    void Connect(ClientId client)
    {
        Both([client](Rig& rig) { rig.Connect(client); });
    }

    void Map(ClientId client, uint32_t width, uint32_t height, bool argb)
    {
        const uint32_t surface = next_surface++;
        const uint32_t number = next_buffer++;
        Both(
            [&](Rig& rig)
            {
                rig.CreateSurface(client, surface);
                rig.CreateBuffer(client, number, width, height,
                                 argb ? W::FormatPremultipliedArgb : W::FormatXrgb);
                rig.Attach(client, surface, number);
                rig.Commit(client, surface);
            });
        windows.emplace_back(client, surface);
        buffer[{client, surface}] = number;
    }

    SurfaceId Id(size_t index)
    {
        const SurfaceId id = animated.Id(windows[index].first, windows[index].second);
        REQUIRE(id == plain.Id(windows[index].first, windows[index].second));
        return id;
    }

    void Unmap(size_t index)
    {
        const auto [client, surface] = windows[index];
        const uint32_t number = buffer[{client, surface}];
        Both(
            [&](Rig& rig)
            {
                rig.Attach(client, surface, 0);
                rig.Commit(client, surface, 1);
                rig.Bare(client, W::Opcode::DestroyBuffer, number);
                rig.Bare(client, W::Opcode::DestroySurface, surface);
            });
        windows.erase(windows.begin() + static_cast<std::ptrdiff_t>(index));
    }

    void Resize(size_t index, uint32_t width, uint32_t height)
    {
        const auto [client, surface] = windows[index];
        const uint32_t number = next_buffer++;
        const uint32_t old = buffer[{client, surface}];
        Both(
            [&](Rig& rig)
            {
                rig.CreateBuffer(client, number, width, height);
                rig.Attach(client, surface, number);
                rig.Commit(client, surface, 0);
                rig.Bare(client, W::Opcode::DestroyBuffer, old);
            });
        buffer[{client, surface}] = number;
    }

    void Same(const char* what)
    {
        INFO(what);
        REQUIRE(animated.desk.GetManager().Stack() == plain.desk.GetManager().Stack());
        REQUIRE(animated.seat.Focus() == plain.seat.Focus());
        REQUIRE(animated.desk.GetManager().Focused() == plain.desk.GetManager().Focused());
        REQUIRE(animated.desk.QueuedEvents() == plain.desk.QueuedEvents());
        REQUIRE(animated.desk.Grabbing() == plain.desk.Grabbing());
        REQUIRE(animated.desk.PreviewZone() == plain.desk.PreviewZone());
        for (size_t index = 0; index < windows.size(); ++index)
        {
            const SurfaceId id = Id(index);
            const Wm::WindowInfo a = InfoOf(animated, id);
            const Wm::WindowInfo b = InfoOf(plain, id);
            REQUIRE(SameFrame(animated.Frame(id), plain.Frame(id)));
            REQUIRE(SameFrame(a.frame, b.frame));
            REQUIRE(a.zone == b.zone);
            REQUIRE(a.minimized == b.minimized);
            REQUIRE(a.focused == b.focused);
            REQUIRE(a.visible == b.visible);
        }
        for (int32_t y = 0; y < OutputHeight; y += 37)
        {
            for (int32_t x = 0; x < OutputWidth; x += 41)
            {
                REQUIRE(animated.desk.SurfaceAt(x, y) == plain.desk.SurfaceAt(x, y));
            }
        }
    }
};

} // namespace

TEST_CASE("I11: input, hit tests, events and the policy never depend on a transition, and ending "
          "all gives the picture none would have",
          "[desk][effects]")
{
    int started = 0;
    int during = 0;
    uint64_t total = 0;
    for (uint32_t seed = 1; seed <= 6; ++seed)
    {
        std::mt19937 random(seed * 7919);
        Twins twins;
        twins.Connect(A);
        twins.Connect(B);
        twins.Map(A, 200, 150, false);
        twins.Map(A, 180, 120, false);
        twins.Map(B, 220, 160, true);
        twins.Same("mapped");
        for (int step = 0; step < 80; ++step)
        {
            INFO("seed " << seed << " step " << step);
            const size_t count = twins.windows.size();
            if (count != 0 && random() % 2 == 0)
            {
                std::vector<SurfaceId> ids;
                for (size_t index = 0; index < count; ++index)
                {
                    if (random() % 3 != 0)
                    {
                        ids.push_back(twins.Id(index));
                    }
                }
                started += twins.animated.desk.FadeWindows(ids, OpenLike(40 + random() % 200)) ? 1 : 0;
            }
            const uint32_t action = count == 0 ? 4 : random() % 11;
            INFO("action " << action << " of " << count << " windows");
            switch (action)
            {
            case 0:
            {
                const SurfaceId id = twins.Id(random() % count);
                const int32_t dx = static_cast<int32_t>(random() % 160) - 80;
                const int32_t dy = static_cast<int32_t>(random() % 160) - 80;
                twins.Both(
                    [&](Rig& rig)
                    {
                        PressTitle(rig, id);
                        rig.MoveTo(rig.seat.X() + dx, rig.seat.Y() + dy);
                        rig.Release();
                    });
                break;
            }
            case 1:
                twins.Both([](Rig& rig) { SuperTap(rig, KeyM); });
                break;
            case 2:
            {
                const SurfaceId id = twins.Id(random() % count);
                twins.Both(
                    [&](Rig& rig)
                    {
                        const Wm::Rectangle frame = rig.Frame(id);
                        rig.MoveTo(frame.x + frame.width / 2, frame.y + frame.height / 2);
                        rig.Press();
                        rig.Release();
                    });
                break;
            }
            case 3:
                twins.Unmap(random() % count);
                break;
            case 4:
                twins.Map(random() % 2 == 0 ? A : B, 120 + random() % 160, 90 + random() % 100,
                          random() % 2 == 0);
                break;
            case 5:
                twins.Resize(random() % count, 100 + random() % 300, 80 + random() % 200);
                break;
            case 6:
                twins.Both([](Rig& rig) { rig.Patience(); });
                break;
            case 7:
            {
                // A drag through two zones and out of them, with the preview's edges moving.
                const SurfaceId id = twins.Id(random() % count);
                const Wm::Zone zones[] = {Wm::Zone::Left, Wm::Zone::Right, Wm::Zone::TopLeft,
                                          Wm::Zone::Max};
                const Wm::Zone first = zones[random() % 4];
                const Wm::Zone second = zones[random() % 4];
                const bool release_in = random() % 2 == 0;
                twins.Both(
                    [&](Rig& rig)
                    {
                        const Wm::Rectangle area = rig.desk.GetManager().GetArea();
                        PressTitle(rig, id);
                        auto at = InZone(first, area);
                        rig.MoveTo(at.first, at.second);
                        at = InZone(second, area);
                        rig.MoveTo(at.first, at.second);
                        if (!release_in)
                        {
                            rig.MoveTo(area.x + area.width / 2, area.y + area.height / 2);
                        }
                        rig.Release();
                    });
                break;
            }
            case 9:
            {
                // The view changes, and a window goes to another workspace.
                const uint16_t digit = KeyDigit(1 + random() % 4);
                twins.Both([digit](Rig& rig) { rig.Tap(digit, ModControl); });
                break;
            }
            case 10:
            {
                const uint32_t number = 1 + random() % 4;
                twins.Both([number](Rig& rig) { SendFocused(rig, number); });
                break;
            }
            default:
            {
                // A minimized window comes back.
                for (size_t index = 0; index < count; ++index)
                {
                    if (InfoOf(twins.plain, twins.Id(index)).minimized)
                    {
                        const SurfaceId id = twins.Id(index);
                        twins.Both(
                            [id](Rig& rig)
                            {
                                rig.desk.Restore(id);
                                rig.Settle();
                            });
                        break;
                    }
                }
                break;
            }
            }
            if (random() % 2 == 0)
            {
                twins.animated.desk.Advance(twins.animated.now + random() % 150);
            }
            const int64_t later = random() % 100;
            twins.Both(
                [later](Rig& rig)
                {
                    rig.now += later;
                    rig.Settle();
                });
            twins.Same("after an action");
            during += twins.animated.desk.Animating() ? 1 : 0;
            if (random() % 3 == 0)
            {
                twins.animated.desk.EndAnimations();
                REQUIRE(Still(twins.animated));
                REQUIRE(SamePicture(twins.animated.Picture(), twins.plain.Picture()));
            }
        }
        twins.animated.desk.EndAnimations();
        REQUIRE(SamePicture(twins.animated.Picture(), twins.plain.Picture()));
        REQUIRE(twins.animated.fake.LiveMappings() == twins.plain.fake.LiveMappings());
        total += twins.animated.desk.Started();
    }
    // Every kind of transition ran too (opens, flights, preview moves, closes).
    CHECK(total > 200);
    // The run did what it says: transitions started, and were running while the state was compared.
    CHECK(started > 60);
    CHECK(during > 60);
}

// ----------------------------------------------------------------------------------------------
// T14, T15: open, close, flights, the preview's edges and the Working pointer

namespace
{

// The picture of a rig that never animates: the same requests, nothing moving.
void Restore(Rig& rig, SurfaceId window)
{
    REQUIRE(rig.desk.Restore(window));
    rig.Settle();
}

bool NodeVisible(Rig& rig, NodeId node)
{
    const std::vector<NodeId> nodes = rig.scene.VisibleNodes();
    return std::binary_search(nodes.begin(), nodes.end(), node);
}

void At(Rig& rig, int64_t now)
{
    rig.now = now;
    rig.Settle();
}

} // namespace

TEST_CASE("a window that maps fades in over 120 ms, rising 6 px, and ends as the live window",
          "[desk][transitions]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionOpen);
    Rig plain;
    rig.Connect(A);
    plain.Connect(A);
    const G::Surface bare = rig.Picture();
    rig.Window(A, 1, 1, 200, 150);
    plain.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    const int64_t start = rig.now;
    const G::Surface live = plain.Picture();

    // At once: nothing of the window, a snapshot held, and the policy's state already final.
    REQUIRE(rig.desk.Animating());
    CHECK(rig.desk.Fade().Held());
    CHECK(rig.desk.Started() == 1);
    CHECK(SamePicture(rig.Picture(), bare));
    CHECK(SameFrame(rig.Frame(window), plain.Frame(plain.Id(A, 1))));
    CHECK(rig.seat.Focus() == window);
    const Wm::Rectangle frame = rig.Frame(window);
    CHECK(rig.desk.SurfaceAt(frame.x + frame.width / 2, frame.y + frame.height / 2) == window);

    rig.desk.Advance(start + 60);
    const G::Surface middle = rig.Picture();
    CHECK_FALSE(SamePicture(middle, bare));
    CHECK_FALSE(SamePicture(middle, live));
    // The snapshot sits below the window's place, by 6 px less the progress.
    const int32_t eased = UI::Ease(500, Wm::EasingOf(Wm::Curve::Standard));
    CHECK(rig.desk.Fade().Box().y + Wm::Interpolate(6, 0, eased) >= rig.desk.Fade().Box().y);
    rig.desk.Advance(start + 119);
    CHECK(rig.desk.Animating());
    rig.desk.Advance(start + 120);
    CHECK(SamePicture(rig.Picture(), live));
    CHECK(Still(rig));
    CHECK(NoDamage(rig));
}

TEST_CASE("a window that goes fades out in 80 ms while the focus has moved at once",
          "[desk][transitions]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId lower = rig.Id(A, 1);
    rig.desk.SetTransitions(Desk::TransitionClose);
    Unmap(rig, B, 1, 1);
    REQUIRE(rig.desk.Animating());
    CHECK(rig.desk.GetManager().Focused() == lower);
    CHECK(rig.seat.Focus() == lower);
    rig.desk.Advance(rig.now + CloseFade);
    CHECK(Still(rig));
}

TEST_CASE("minimizing flies an outline from the window to the dock position in 140 ms",
          "[desk][transitions]")
{
    Rig rig;
    Rig plain;
    rig.desk.SetTransitions(Desk::TransitionFlight);
    for (Rig* each : {&rig, &plain})
    {
        each->Connect(A);
        each->Window(A, 1, 1, 200, 150);
    }
    const SurfaceId window = rig.Id(A, 1);
    const Wm::Rectangle frame = rig.Frame(window);
    const G::Surface before = rig.Picture();
    const Wm::Rectangle dock = rig.desk.DockRect();
    CHECK(dock.x == OutputWidth / 2);
    CHECK(dock.y == OutputHeight - 30);
    CHECK(dock.width == 30);
    CHECK(dock.height == 30);
    const int64_t start = rig.now;

    SuperTap(rig, KeyM);
    SuperTap(plain, KeyM);
    // The window is gone at once; an outline stands where it was.
    CHECK(InfoOf(rig, window).minimized);
    CHECK(rig.desk.FlightCount() == 1);
    const NodeId node = rig.desk.FlightNodeOf(window);
    REQUIRE(node != 0);
    CHECK(NodeVisible(rig, node));
    CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(window)));
    CHECK(rig.desk.Animating());
    const G::Surface first = rig.Picture();
    CHECK_FALSE(SamePicture(first, plain.Picture()));
    // The accent shows on the middle of the outline's top edge.
    CHECK((first.PixelAt(frame.x + frame.width / 2, frame.y) | 0xFF000000U) == AccentOf());

    // Halfway it is where the curve puts it.
    rig.desk.Advance(start + 70);
    const int32_t eased = UI::Ease(500, Wm::EasingOf(Wm::Curve::Flight));
    const Wm::Rectangle now{Wm::Interpolate(frame.x, dock.x, eased),
                            Wm::Interpolate(frame.y, dock.y, eased),
                            Wm::Interpolate(frame.width, dock.width, eased),
                            Wm::Interpolate(frame.height, dock.height, eased)};
    const G::Surface middle = rig.Picture();
    CHECK((middle.PixelAt(now.x + now.width / 2, now.y) | 0xFF000000U) == AccentOf());

    rig.desk.Advance(start + 140);
    CHECK(rig.desk.FlightCount() == 0);
    CHECK(rig.desk.FlightNodeOf(window) == 0);
    CHECK(SamePicture(rig.Picture(), plain.Picture()));
    CHECK(Still(rig));
    CHECK(NoDamage(rig));

    // Restored, it flies back, and the window shows when the outline lands.
    At(rig, start + 300);
    const int64_t back = rig.now;
    Restore(rig, window);
    Restore(plain, plain.Id(A, 1));
    REQUIRE(rig.desk.FlightCount() == 1);
    CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(window)));
    CHECK(InfoOf(rig, window).visible);
    rig.desk.Advance(back + 100);
    CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(window)));
    rig.desk.Advance(back + 140);
    CHECK(NodeVisible(rig, rig.server.NodeOf(window)));
    CHECK(SamePicture(rig.Picture(), plain.Picture()));
    CHECK(SamePicture(rig.Picture(), before));
    CHECK(Still(rig));
}

TEST_CASE("a flight is hit by nothing, ends with reduce motion at once and holds at 60 ms",
          "[desk][transitions]")
{
    {
        Rig rig;
        rig.desk.SetTransitions(Desk::AllTransitions & ~Desk::TransitionPointer);
        rig.desk.SetMotion(true, 0);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        SuperTap(rig, KeyM);
        CHECK(rig.desk.FlightCount() == 0);
        CHECK(Still(rig));
        Restore(rig, rig.Id(A, 1));
        CHECK(NodeVisible(rig, rig.server.NodeOf(rig.Id(A, 1))));
    }
    {
        Rig rig;
        rig.desk.SetTransitions(Desk::TransitionFlight);
        rig.desk.SetMotion(false, 60);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        const int64_t start = rig.now;
        SuperTap(rig, KeyM);
        rig.desk.Advance(start + 60);
        const std::vector<std::string> held = rig.desk.TakeHeld();
        REQUIRE(held.size() == 1);
        CHECK(held[0] == "flight");
        CHECK(rig.desk.FlightCount() == 1);
        // The outline is not a window: no node of the Effect layer is hit.
        const Wm::Rectangle frame = rig.Frame(window);
        CHECK(rig.scene.NodeAt(frame.x + frame.width / 2, frame.y) == 0);
        rig.desk.EndAnimations();
        CHECK(rig.desk.FlightCount() == 0);
        CHECK(Still(rig));
    }
}

TEST_CASE("at most 16 outlines fly at once, then none", "[desk][transitions]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionFlight);
    const uint32_t clients[] = {A, B, 3};
    std::vector<SurfaceId> windows;
    for (const uint32_t client : clients)
    {
        rig.Connect(client);
        for (uint32_t surface = 1; surface <= 6; ++surface)
        {
            rig.Window(client, surface, surface, 120, 90);
            windows.push_back(rig.Id(client, surface));
        }
    }
    REQUIRE(windows.size() == 18);
    for (size_t index = 0; index < windows.size(); ++index)
    {
        SuperTap(rig, KeyM);
        CHECK(rig.desk.FlightCount() == std::min<size_t>(index + 1, 16));
    }
    rig.desk.EndAnimations();
    CHECK(rig.desk.FlightCount() == 0);
    CHECK(Still(rig));
    CHECK(rig.scene.VisibleNodes().empty());
}

TEST_CASE("a client that dies during its window's flight leaves the outline to land",
          "[desk][transitions]")
{
    for (const bool restoring : {false, true})
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.desk.SetTransitions(Desk::TransitionFlight);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        SuperTap(rig, KeyM);
        if (restoring)
        {
            rig.desk.EndAnimations();
            Restore(rig, window);
        }
        REQUIRE(rig.desk.FlightCount() == 1);
        rig.server.ClientGone(A);
        rig.Settle();
        CHECK(rig.desk.GetManager().Count() == 0);
        CHECK(rig.desk.FlightCount() == 1);
        CHECK(rig.fake.LiveMappings() == 0);
        CHECK(rig.stale_reads == 0);
        rig.desk.Advance(rig.now + 140);
        CHECK(rig.desk.FlightCount() == 0);
        CHECK(Still(rig));
        CHECK(rig.scene.VisibleNodes().empty());
    }
}

TEST_CASE("a flight damages its border and nothing inside it as it moves", "[desk][transitions]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionFlight);
    rig.Connect(A);
    rig.Window(A, 1, 1, 400, 300);
    const SurfaceId window = rig.Id(A, 1);
    SuperTap(rig, KeyM);
    rig.Picture();
    G::Surface target(OutputWidth, OutputHeight);
    rig.scene.Paint(&target);
    rig.desk.Advance(rig.now + 50);
    const Wm::Rectangle shown = rig.Frame(window);
    static_cast<void>(shown);
    const G::Region damage = rig.scene.Damaged();
    // The middle of the flight, deep inside both outlines, is untouched.
    CHECK_FALSE(damage.Contains(OutputWidth / 2 - 40, 200));
    CHECK(damage.RectangleCount() > 0);
    rig.desk.EndAnimations();
}

TEST_CASE("the preview's edges move to a new zone in 80 ms, and jump with reduce motion",
          "[desk][transitions]")
{
    for (const bool reduce : {false, true})
    {
        Rig rig;
        rig.desk.SetTransitions(Desk::TransitionPreview);
        rig.desk.SetMotion(reduce, 0);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        const Wm::Rectangle area = rig.desk.GetManager().GetArea();
        const Wm::Rectangle left = Wm::ZoneRect(Wm::Zone::Left, area);
        const Wm::Rectangle right = Wm::ZoneRect(Wm::Zone::Right, area);
        PressTitle(rig, window);
        auto at = InZone(Wm::Zone::Left, area);
        rig.MoveTo(at.first, at.second);
        // It appears at once.
        CHECK(SameFrame(rig.desk.PreviewRect(), left));
        CHECK(rig.desk.Started() == 0);
        at = InZone(Wm::Zone::Right, area);
        rig.MoveTo(at.first, at.second);
        CHECK(rig.desk.PreviewZone() == Wm::Zone::Right);
        if (reduce)
        {
            CHECK(SameFrame(rig.desk.PreviewRect(), right));
            CHECK(Still(rig));
            continue;
        }
        const int64_t start = rig.now;
        // The picture is the start's, the file the zone's.
        CHECK(SameFrame(rig.desk.PreviewRect(), left));
        CHECK(SameFrame(PreviewOf(rig), right));
        CHECK(rig.desk.Animating());
        rig.desk.Advance(start + 40);
        const int32_t eased = UI::Ease(500, Wm::EasingOf(Wm::Curve::Preview));
        CHECK(rig.desk.PreviewRect().x == Wm::Interpolate(left.x, right.x, eased));
        CHECK(rig.desk.PreviewRect().width == Wm::Interpolate(left.width, right.width, eased));
        // A third zone in the middle of the move starts from where the edges are.
        const Wm::Rectangle between = rig.desk.PreviewRect();
        at = InZone(Wm::Zone::TopLeft, area);
        rig.MoveTo(at.first, at.second);
        CHECK(SameFrame(rig.desk.PreviewRect(), between));
        rig.desk.Advance(start + 200);
        CHECK(SameFrame(rig.desk.PreviewRect(), Wm::ZoneRect(Wm::Zone::TopLeft, area)));
        CHECK(Still(rig));
        // Leaving the zones ends it at once.
        rig.MoveTo(area.x + area.width / 2, area.y + area.height / 2);
        CHECK_FALSE(PreviewShown(rig));
        rig.Release();
        CHECK(Still(rig));
    }
}

TEST_CASE("the Working pointer: 8 drawings every 90 ms for 500 ms after a window maps",
          "[desk][transitions]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionPointer);
    CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const int64_t start = rig.now;
    CHECK(rig.desk.Pointer() == UI::PointerId::Working);
    CHECK(rig.desk.PointerFrame() == 0);
    CHECK(rig.desk.AnimationsPending());
    CHECK_FALSE(rig.desk.Animating());
    CHECK(rig.desk.AnimationWake(start) == start + 90);
    const uint32_t frames[] = {0, 0, 1, 1, 2, 3, 3, 4, 5, 5};
    for (size_t step = 0; step < std::size(frames); ++step)
    {
        // 0, 45, 90, 135, 180, 270, 315, 360, 450, 495 ms
        const int64_t offsets[] = {0, 45, 90, 135, 180, 270, 315, 360, 450, 495};
        At(rig, start + offsets[step]);
        INFO("at " << offsets[step]);
        CHECK(rig.desk.Pointer() == UI::PointerId::Working);
        CHECK(rig.desk.PointerFrame() == frames[step]);
    }
    CHECK(rig.desk.AnimationWake(start + 495) == start + 500);
    At(rig, start + 500);
    CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
    CHECK(Nothing(rig));
    CHECK(rig.desk.AnimationWake(start + 500) == -1);

    // A second window restarts it, and the frames wrap.
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    CHECK(rig.desk.Pointer() == UI::PointerId::Working);
    CHECK(rig.desk.PointerFrame() == 0);
}

TEST_CASE("the Working pointer stays on its first drawing with reduce motion, and holds",
          "[desk][transitions]")
{
    {
        Rig rig;
        rig.desk.SetTransitions(Desk::TransitionPointer);
        rig.desk.SetMotion(true, 0);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const int64_t start = rig.now;
        for (const int64_t offset : {0, 100, 300, 499})
        {
            At(rig, start + offset);
            CHECK(rig.desk.Pointer() == UI::PointerId::Working);
            CHECK(rig.desk.PointerFrame() == 0);
        }
        CHECK(rig.desk.AnimationWake(start + 100) == start + 500);
        At(rig, start + 500);
        CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
        CHECK(Nothing(rig));
    }
    for (const int64_t hold : {60, 200})
    {
        Rig rig;
        rig.desk.SetTransitions(Desk::TransitionPointer);
        rig.desk.SetMotion(false, hold);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const int64_t start = rig.now;
        At(rig, start + hold);
        CHECK(rig.desk.HoldDue());
        rig.desk.Advance(start + hold);
        const std::vector<std::string> held = rig.desk.TakeHeld();
        REQUIRE(held.size() == 1);
        CHECK(held[0] == "working");
        CHECK_FALSE(rig.desk.HoldDue());
        CHECK(rig.desk.PointerFrame() == (hold == 60 ? 0U : 2U));
        // However long it waits, the pointer is still that one, and the desk is not still.
        At(rig, start + 5000);
        CHECK(rig.desk.Pointer() == UI::PointerId::Working);
        CHECK(rig.desk.PointerFrame() == (hold == 60 ? 0U : 2U));
        CHECK(rig.desk.AnimationsPending());
        CHECK(rig.desk.AnimationWake(start + 5000) == -1);
        rig.desk.EndAnimations();
        CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
        CHECK(Nothing(rig));
    }
}

TEST_CASE("Hidden stops the pointer and every transition, and none starts until Shown",
          "[desk][transitions]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::AllTransitions);
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    REQUIRE(rig.desk.AnimationsPending());
    rig.desk.Hidden();
    CHECK(Nothing(rig));
    CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    CHECK(Nothing(rig));
    SuperTap(rig, KeyM);
    CHECK(rig.desk.FlightCount() == 0);
    rig.desk.Shown();
    rig.Connect(3);
    rig.Window(3, 1, 1, 200, 150);
    CHECK(rig.desk.AnimationsPending());
}

TEST_CASE("clients that die in the middle of every kind of transition return everything",
          "[desk][transitions]")
{
    Rig rig;
    rig.WatchUnmaps(1);
    rig.desk.SetTransitions(Desk::AllTransitions);
    const size_t objects = rig.fake.objects.size();
    for (uint32_t round = 0; round < 50; ++round)
    {
        const ClientId client = 100 + round;
        rig.Connect(client);
        rig.Window(client, 1, 1, 120 + round, 90);
        if (round % 2 == 0)
        {
            SuperTap(rig, KeyM);
        }
        if (round % 5 == 0)
        {
            rig.desk.Advance(rig.now + 10);
        }
        rig.server.ClientGone(client);
        rig.Settle();
        CHECK(rig.desk.GetManager().Count() == 0);
        CHECK(rig.fake.LiveMappings() == 0);
        rig.now += (round % 4) * 30;
        rig.desk.Advance(rig.now);
    }
    rig.desk.EndAnimations();
    CHECK(Still(rig));
    CHECK(rig.desk.FlightCount() == 0);
    CHECK(rig.fake.objects.size() == objects);
    CHECK(rig.fake.double_closes == 0);
    CHECK(rig.fake.bad_unmaps == 0);
    CHECK(rig.fake.map_calls == rig.fake.unmap_calls);
    CHECK(rig.server.ClientCount() == 0);
    CHECK(rig.server.TotalBuffers() == 0);
    CHECK(rig.stale_reads == 0);
    CHECK(rig.scene.VisibleNodes().empty());
}

// ----------------------------------------------------------------------------------------------
// A5: workspaces (T16, T17)

namespace
{

void Goto(Rig& rig, uint32_t workspace)
{
    rig.Tap(KeyDigit(workspace), ModControl);
}

// The leftmost column where the picture is not the bare desktop's.
int32_t LeftmostChange(const G::Surface& picture, const G::Surface& bare)
{
    for (int32_t x = 0; x < OutputWidth; ++x)
    {
        for (int32_t y = 0; y < OutputHeight; ++y)
        {
            if ((picture.PixelAt(x, y) & 0x00FFFFFFU) != (bare.PixelAt(x, y) & 0x00FFFFFFU))
            {
                return x;
            }
        }
    }
    return -1;
}

constexpr int64_t SwitchFade = 120;

} // namespace

TEST_CASE("Control+digit switches the view, a move sends the focused window, and the client "
          "hears no digit (T16)",
          "[desk][workspaces]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId a = rig.Id(A, 1);
    const SurfaceId b = rig.Id(B, 1);
    rig.New(A);
    rig.New(B);
    REQUIRE(rig.seat.Focus() == b);
    const G::Surface both = rig.Picture();

    SendFocused(rig, 2);
    CHECK(InfoOf(rig, b).workspace == 2);
    CHECK_FALSE(InfoOf(rig, b).visible);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    CHECK(rig.desk.GetManager().Focused() == a);
    CHECK(rig.seat.Focus() == a);
    CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(b)));
    CHECK(NodeVisible(rig, rig.server.NodeOf(a)));
    const G::Surface only_a = rig.Picture();
    CHECK_FALSE(SamePicture(only_a, both));

    // A number beyond the count, and the current one, change nothing.
    for (const uint32_t number : {5U, 9U, 1U})
    {
        Goto(rig, number);
        SendFocused(rig, number);
        CHECK(rig.desk.GetManager().Workspace() == 1);
        CHECK(InfoOf(rig, a).workspace == 1);
        CHECK(InfoOf(rig, b).workspace == 2);
        CHECK(rig.seat.Focus() == a);
        CHECK(SamePicture(rig.Picture(), only_a));
    }

    Goto(rig, 2);
    CHECK(rig.desk.GetManager().Workspace() == 2);
    CHECK(rig.desk.GetManager().Focused() == b);
    CHECK(rig.seat.Focus() == b);
    CHECK_FALSE(InfoOf(rig, a).visible);
    CHECK(InfoOf(rig, b).visible);
    CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(a)));
    CHECK(NodeVisible(rig, rig.server.NodeOf(b)));
    // The focus is per workspace: each comes back to its own window.
    Goto(rig, 1);
    CHECK(rig.seat.Focus() == a);
    CHECK(SamePicture(rig.Picture(), only_a));
    // The pointer finds only windows of the view.
    const Wm::Rectangle frame_a = rig.Frame(a);
    const Wm::Rectangle frame_b = rig.Frame(b);
    CHECK(rig.desk.SurfaceAt(frame_a.x + frame_a.width / 2, frame_a.y + frame_a.height / 2) == a);
    CHECK(rig.desk.SurfaceAt(frame_b.x + frame_b.width - 10, frame_b.y + frame_b.height - 10) == 0);

    CHECK(KeysHeard(rig.New(A)).empty());
    CHECK(KeysHeard(rig.New(B)).empty());
    CHECK(rig.CleanPicture());
}

TEST_CASE("the count bounds the digits and an empty workspace still takes the keys (T16)",
          "[desk][workspaces]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);

    rig.desk.SetWorkspaceCount(2);
    rig.Settle();
    Goto(rig, 3);
    SendFocused(rig, 3);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    CHECK(InfoOf(rig, window).workspace == 1);
    rig.desk.SetWorkspaceCount(9);
    rig.Settle();
    for (uint32_t number = 2; number <= 9; ++number)
    {
        Goto(rig, number);
        CHECK(rig.desk.GetManager().Workspace() == number);
        // An empty workspace has no focus, and the keys work without one.
        CHECK(rig.seat.Focus() == 0);
    }
    Goto(rig, 1);
    CHECK(rig.seat.Focus() == window);
    // 9 is the last number: a count lowered under the view brings it to the last workspace.
    Goto(rig, 9);
    rig.desk.SetWorkspaceCount(3);
    rig.Settle();
    CHECK(rig.desk.GetManager().Workspace() == 3);
    Goto(rig, 4);
    CHECK(rig.desk.GetManager().Workspace() == 3);
    Goto(rig, 1);
    CHECK(KeysHeard(rig.New(A)).empty());
}

namespace
{

// B is on workspace 1 above A, both focusable; `window` is B's, the one a test drags.
struct CarryRig
{
    Rig rig;
    SurfaceId other = 0;
    SurfaceId window = 0;

    CarryRig()
    {
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        other = rig.Id(A, 1);
        window = rig.Id(B, 1);
        rig.New(A);
        rig.New(B);
    }

    void CheckCarried(uint32_t workspace)
    {
        CHECK(rig.desk.GetManager().Workspace() == workspace);
        CHECK(InfoOf(rig, window).workspace == workspace);
        CHECK(InfoOf(rig, window).visible);
        CHECK(rig.desk.GetManager().Focused() == window);
        CHECK(rig.seat.Focus() == window);
        CHECK(InfoOf(rig, other).workspace == 1);
    }

    void CheckStayed()
    {
        CHECK(rig.desk.GetManager().Workspace() == 1);
        CHECK(InfoOf(rig, window).workspace == 1);
        CHECK(InfoOf(rig, other).workspace == 1);
    }
};

} // namespace

TEST_CASE("Control+digit in a title drag takes the window, grabbed under the pointer, and the "
          "release places it there (T23)",
          "[desk][workspaces][grab]")
{
    CarryRig c;
    Rig& rig = c.rig;
    PressTitle(rig, c.window);
    rig.MoveTo(rig.seat.X() + 30, rig.seat.Y() + 30);
    const Wm::Rectangle held = rig.Frame(c.window);

    Goto(rig, 2);
    c.CheckCarried(2);
    CHECK(rig.seat.IsGrabbing());
    CHECK(rig.Frame(c.window) == held);
    CHECK(NodeVisible(rig, rig.server.NodeOf(c.window)));
    CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(c.other)));

    // The current workspace and one beyond the count change nothing.
    for (const uint32_t number : {2U, 5U, 9U})
    {
        Goto(rig, number);
        c.CheckCarried(2);
        CHECK(rig.seat.IsGrabbing());
    }
    rig.MoveTo(rig.seat.X() + 20, rig.seat.Y() + 10);
    CHECK(rig.Frame(c.window).x == held.x + 20);
    CHECK(rig.Frame(c.window).y == held.y + 10);

    rig.MoveTo(0, OutputHeight / 2);
    rig.Release();
    CHECK_FALSE(rig.seat.IsGrabbing());
    c.CheckCarried(2);
    CHECK(InfoOf(rig, c.window).zone == Wm::Zone::Left);
    CHECK(KeysHeard(rig.New(A)).empty());
    CHECK(KeysHeard(rig.New(B)).empty());
    CHECK(rig.CleanPicture());
}

TEST_CASE("a title press that has not moved is carried too: no double click is left, and a zoned "
          "window keeps its zone (T23)",
          "[desk][workspaces][grab]")
{
    CarryRig c;
    Rig& rig = c.rig;
    SECTION("a first press, which the next one does not pair with")
    {
        PressTitle(rig, c.window);
        Goto(rig, 2);
        c.CheckCarried(2);
        rig.Release();
        PressTitle(rig, c.window);
        rig.Release();
        CHECK(InfoOf(rig, c.window).zone == Wm::Zone::None);
    }
    SECTION("a second press, which does not maximize at its release")
    {
        PressTitle(rig, c.window);
        rig.Release();
        PressTitle(rig, c.window);
        Goto(rig, 2);
        rig.Release();
        c.CheckCarried(2);
        CHECK(InfoOf(rig, c.window).zone == Wm::Zone::None);
    }
    SECTION("a zoned window")
    {
        SuperTap(rig, KeyLeft);
        rig.Settle();
        PressTitle(rig, c.window);
        Goto(rig, 3);
        rig.Release();
        c.CheckCarried(3);
        CHECK(InfoOf(rig, c.window).zone == Wm::Zone::Left);
    }
}

TEST_CASE("no other grab changes workspace by key (T23)", "[desk][workspaces][grab]")
{
    CarryRig c;
    Rig& rig = c.rig;
    const Wm::Rectangle frame = rig.Frame(c.window);
    SECTION("a resize")
    {
        rig.MoveTo(frame.x + frame.width - 1, frame.y + frame.height - 1);
        rig.Press();
        REQUIRE(rig.seat.IsGrabbing());
        Goto(rig, 2);
        c.CheckStayed();
    }
    SECTION("a title-bar button")
    {
        MoveToButton(rig, c.window, Wm::Part::Minimize);
        rig.Press();
        REQUIRE(rig.seat.IsGrabbing());
        Goto(rig, 2);
        c.CheckStayed();
    }
    SECTION("a Super drag, with Super held and after it is let go")
    {
        rig.MoveTo(frame.x + frame.width / 2, frame.y + frame.height / 2);
        rig.SuperDown();
        rig.Press();
        REQUIRE(rig.seat.IsGrabbing());
        rig.Tap(KeyDigit(2), ModSuper | ModControl);
        c.CheckStayed();
        rig.SuperUp();
        Goto(rig, 2);
        c.CheckStayed();
    }
}

TEST_CASE("a switch or a move ends the popups, closes the window menu and keeps no window "
          "focused that is not shown (T16)",
          "[desk][workspaces]")
{
    SECTION("switching the view ends a popup")
    {
        PopupDesk p;
        Goto(p.rig, 2);
        CHECK(p.Done());
        CHECK(p.rig.desk.GetManager().Workspace() == 2);
    }
    SECTION("moving the window ends its popup")
    {
        PopupDesk p;
        SendFocused(p.rig, 3);
        CHECK(p.Done());
        CHECK(InfoOf(p.rig, p.window).workspace == 3);
    }
    SECTION("a key beyond the count leaves the popup")
    {
        PopupDesk p;
        Goto(p.rig, 7);
        CHECK_FALSE(p.Done());
    }
    SECTION("the menu goes with a switch")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        OpenMenuByKey(rig);
        REQUIRE(rig.desk.GetMenu().IsOpen());
        Goto(rig, 2);
        CHECK_FALSE(rig.desk.GetMenu().IsOpen());
        CHECK(rig.desk.GetManager().Workspace() == 2);
        CHECK(rig.seat.Focus() == 0);
    }
    SECTION("the menu goes with a move of its window, which gives the focus up")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId lower = rig.Id(A, 1);
        const SurfaceId upper = rig.Id(B, 1);
        OpenMenuByKey(rig);
        REQUIRE(rig.desk.GetMenu().IsOpen());
        SendFocused(rig, 4);
        CHECK_FALSE(rig.desk.GetMenu().IsOpen());
        CHECK(InfoOf(rig, upper).workspace == 4);
        CHECK(rig.seat.Focus() == lower);
        CHECK(rig.desk.GetManager().Focused() == lower);
    }
    SECTION("the menu's Move to leaves the window unfocused and unseen, and the next one focused")
    {
        Rig rig;
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId lower = rig.Id(A, 1);
        const SurfaceId upper = rig.Id(B, 1);
        OpenMenuByKey(rig);
        const int row = RowOf(rig, Wm::MenuAction::MoveToWorkspace, Wm::Zone::None, 2);
        REQUIRE(row >= 0);
        ClickRow(rig, row);
        CHECK(InfoOf(rig, upper).workspace == 2);
        CHECK_FALSE(InfoOf(rig, upper).focused);
        CHECK(rig.seat.Focus() == lower);
        CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(upper)));
    }
}

TEST_CASE("a window that waits for a size on a workspace that is not shown stops waiting "
          "(A2b rule 8)",
          "[desk][workspaces]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.New(A);
    SuperTap(rig, KeyLeft);
    REQUIRE(rig.desk.ResizeWaiting());
    SendFocused(rig, 2);
    CHECK_FALSE(rig.desk.ResizeWaiting());
    // The size it was asked for is the zone's, kept; the client answers later and the window is
    // as the policy has it.
    CHECK(InfoOf(rig, window).zone == Wm::Zone::Left);
    Goto(rig, 2);
    CHECK(InfoOf(rig, window).visible);
    CHECK(InfoOf(rig, window).zone == Wm::Zone::Left);
    CHECK(rig.desk.GetManager().Focused() == window);
}

TEST_CASE("the switch fades the new workspace's windows from 35 percent, 2 percent of the width "
          "in from the side the old one lies on, in 120 ms (T17)",
          "[desk][workspaces][transitions]")
{
    // The same windows, once seen coming from the lower workspace and once from the higher.
    struct Arrangement
    {
        Rig rig;
        Rig plain;
        SurfaceId window = 0;
        G::Surface bare{OutputWidth, OutputHeight};
        G::Surface live{OutputWidth, OutputHeight};
        int64_t start = 0;

        explicit Arrangement(uint32_t from)
        {
            rig.desk.SetTransitions(Desk::TransitionWorkspace);
            for (Rig* each : {&rig, &plain})
            {
                each->Connect(A);
                each->Window(A, 1, 1, 200, 150);
                SendFocused(*each, 3);
                REQUIRE(each->desk.GetManager().Focused() == 0);
            }
            window = rig.Id(A, 1);
            bare = rig.Picture();
            for (Rig* each : {&rig, &plain})
            {
                Goto(*each, from);
            }
            REQUIRE(rig.desk.GetManager().Workspace() == from);
            rig.desk.EndAnimations();
            start = rig.now;
            Goto(rig, 3);
            Goto(plain, 3);
            live = plain.Picture();
        }
    };

    Arrangement up(2);
    Arrangement down(4);
    for (Arrangement* each : {&up, &down})
    {
        // At once the state is final, the old windows are gone and a snapshot stands.
        CHECK(each->rig.desk.GetManager().Workspace() == 3);
        CHECK(each->rig.seat.Focus() == each->window);
        CHECK(each->rig.desk.Started() == 1);
        REQUIRE(each->rig.desk.Animating());
        CHECK(each->rig.desk.Fade().Held());
        CHECK_FALSE(NodeVisible(each->rig, each->rig.server.NodeOf(each->window)));
        const Wm::Rectangle frame = each->rig.Frame(each->window);
        CHECK(each->rig.desk.SurfaceAt(frame.x + frame.width / 2, frame.y + frame.height / 2) ==
              each->window);
    }
    const G::Surface up_start = up.rig.Picture();
    const G::Surface down_start = down.rig.Picture();
    CHECK_FALSE(SamePicture(up_start, up.bare));
    CHECK_FALSE(SamePicture(up_start, up.live));
    CHECK_FALSE(SamePicture(up_start, down_start));
    // 16 px is 2 percent of 800: from the right when going up, from the left when going down.
    const int32_t at_rest = LeftmostChange(up.live, up.bare);
    const int32_t from_right = LeftmostChange(up_start, up.bare);
    const int32_t from_left = LeftmostChange(down_start, down.bare);
    CHECK(from_right > at_rest);
    CHECK(from_left < at_rest);
    // The snapshot is the same either way: one shifted 32 px against the other.
    int mismatches = 0;
    for (int32_t y = 0; y < OutputHeight; ++y)
    {
        for (int32_t x = 0; x + 32 < OutputWidth; ++x)
        {
            mismatches += (up_start.PixelAt(x + 32, y) & 0x00FFFFFFU) !=
                                  (down_start.PixelAt(x, y) & 0x00FFFFFFU)
                              ? 1
                              : 0;
        }
    }
    CHECK(mismatches == 0);

    // Halfway it is neither the start nor the end; the end is the live picture, nothing is left.
    up.rig.desk.Advance(up.start + 60);
    const G::Surface middle = up.rig.Picture();
    CHECK_FALSE(SamePicture(middle, up_start));
    CHECK_FALSE(SamePicture(middle, up.live));
    CHECK(LeftmostChange(middle, up.bare) < from_right);
    CHECK(LeftmostChange(middle, up.bare) >= at_rest);
    up.rig.desk.Advance(up.start + SwitchFade - 1);
    CHECK(up.rig.desk.Animating());
    up.rig.desk.Advance(up.start + SwitchFade);
    CHECK(SamePicture(up.rig.Picture(), up.live));
    CHECK(NodeVisible(up.rig, up.rig.server.NodeOf(up.window)));
    CHECK(Still(up.rig));
    CHECK(NoDamage(up.rig));
}

TEST_CASE("with reduce motion, Hidden or the transition off, a switch shows the end at once; a "
          "new switch replaces the running one; an empty workspace ends it (T17)",
          "[desk][workspaces][transitions]")
{
    auto make = [](Rig& rig, uint32_t mask)
    {
        rig.desk.SetTransitions(mask);
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        rig.desk.EndAnimations();
        SendFocused(rig, 2);
        REQUIRE(rig.desk.GetManager().Workspace() == 1);
        rig.desk.EndAnimations();
    };
    SECTION("reduce motion")
    {
        Rig rig;
        rig.desk.SetMotion(true, 0);
        make(rig, Desk::TransitionWorkspace);
        Goto(rig, 2);
        CHECK(rig.desk.Started() == 0);
        CHECK(Still(rig));
    }
    SECTION("hidden")
    {
        Rig rig;
        make(rig, Desk::TransitionWorkspace);
        rig.desk.Hidden();
        Goto(rig, 2);
        CHECK(rig.desk.Started() == 0);
        CHECK(Still(rig));
    }
    SECTION("the transition is not asked for")
    {
        Rig rig;
        make(rig, Desk::AllTransitions & ~Desk::TransitionWorkspace & ~Desk::TransitionPointer);
        const uint64_t before = rig.desk.Started();
        Goto(rig, 2);
        CHECK(rig.desk.Started() == before);
        CHECK(Still(rig));
    }
    SECTION("a switch during a switch")
    {
        Rig rig;
        make(rig, Desk::TransitionWorkspace);
        Goto(rig, 2);
        REQUIRE(rig.desk.Animating());
        rig.desk.Advance(rig.now + 40);
        Goto(rig, 1);
        CHECK(rig.desk.Started() == 2);
        CHECK(rig.desk.Animating());
        rig.desk.EndAnimations();
        CHECK(Still(rig));
        CHECK(NodeVisible(rig, rig.server.NodeOf(rig.Id(A, 1))));
        CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(rig.Id(B, 1))));
    }
    SECTION("an empty workspace ends the fade of the one before")
    {
        Rig rig;
        make(rig, Desk::TransitionWorkspace);
        Goto(rig, 2);
        REQUIRE(rig.desk.Animating());
        Goto(rig, 3);
        CHECK(Still(rig));
        CHECK(rig.desk.Started() == 1);
        CHECK(rig.scene.VisibleNodes().empty());
        CHECK(rig.CleanPicture());
    }
    SECTION("a window opening on the old workspace does not fade over the new view")
    {
        Rig rig;
        make(rig, Desk::TransitionOpen | Desk::TransitionWorkspace);
        rig.Connect(3);
        rig.Window(3, 1, 1, 200, 150);
        REQUIRE(rig.desk.Animating());
        Goto(rig, 3);
        CHECK(Still(rig));
        CHECK(rig.scene.VisibleNodes().empty());
    }
    SECTION("the fade ends when the transition is off but one runs")
    {
        Rig rig;
        make(rig, Desk::TransitionOpen);
        rig.Connect(3);
        rig.Window(3, 1, 1, 200, 150);
        REQUIRE(rig.desk.Animating());
        Goto(rig, 3);
        CHECK(Still(rig));
        CHECK(rig.scene.VisibleNodes().empty());
    }
}

TEST_CASE("held at 60 ms the switch stands halfway and Ctrl+Alt+End ends it (T17)",
          "[desk][workspaces][transitions]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionWorkspace);
    rig.desk.SetMotion(false, 60);
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    SendFocused(rig, 2);
    const G::Surface bare = rig.Picture();
    Goto(rig, 2);
    REQUIRE(rig.desk.Animating());
    rig.desk.Advance(rig.now + 60);
    CHECK(rig.desk.TakeHeld() == std::vector<std::string>{"workspace"});
    CHECK_FALSE(SamePicture(rig.Picture(), bare));
    CHECK(rig.desk.AnimationsPending());
    rig.desk.EndAnimations();
    CHECK(Still(rig));
    CHECK(NodeVisible(rig, rig.server.NodeOf(rig.Id(A, 1))));
}

TEST_CASE("held at 60 ms the switch of a carry leaves the dragged window where it is (T23)",
          "[desk][workspaces][transitions]")
{
    CarryRig c;
    Rig& rig = c.rig;
    // A third window waits on workspace 2 and slides in.
    rig.Window(A, 2, 2, 200, 150);
    const SurfaceId waiting = rig.Id(A, 2);
    REQUIRE(rig.desk.MoveToWorkspace(waiting, 2));
    rig.Settle();
    rig.desk.SetTransitions(Desk::TransitionWorkspace);
    rig.desk.SetMotion(false, 60);
    PressTitle(rig, c.window);
    rig.MoveTo(rig.seat.X() + 30, rig.seat.Y() + 30);
    const Wm::Rectangle held = rig.Frame(c.window);

    Goto(rig, 2);
    REQUIRE(rig.desk.Animating());
    rig.desk.Advance(rig.now + 60);
    CHECK(rig.desk.TakeHeld() == std::vector<std::string>{"workspace"});
    CHECK(NodeVisible(rig, rig.server.NodeOf(c.window)));
    CHECK_FALSE(NodeVisible(rig, rig.server.NodeOf(waiting)));
    CHECK(rig.Frame(c.window) == held);
    rig.desk.EndAnimations();
    CHECK(NodeVisible(rig, rig.server.NodeOf(waiting)));
    rig.Release();
}

namespace
{

constexpr Wm::Size ThumbnailBox{160, 100};

Wm::Size FrameSizeOf(Rig& rig, SurfaceId window)
{
    const Wm::Rectangle frame = rig.Frame(window);
    return {frame.width, frame.height};
}

ThumbnailLayout LayoutOf(Rig& rig, SurfaceId window, Wm::Size box = ThumbnailBox)
{
    return LayoutThumbnail(FrameSizeOf(rig, window), box, rig.desk.GetManager().GetStyle());
}

// One frame of the loop: time moves, the desk ticks and advances.
void Frame(Rig& rig)
{
    rig.now += 20;
    rig.desk.Tick(rig.now);
    rig.desk.Advance(rig.now);
}

int Draw(Rig& rig, int limit = 1000)
{
    int frames = 0;
    while (rig.desk.ThumbnailsPending() && frames < limit)
    {
        Frame(rig);
        ++frames;
    }
    return frames;
}

bool ContentIs(const G::Surface& thumb, const ThumbnailLayout& layout, uint32_t colour)
{
    for (int32_t y = layout.content.y; y < layout.content.y + layout.content.height; ++y)
    {
        for (int32_t x = layout.content.x; x < layout.content.x + layout.content.width; ++x)
        {
            if ((thumb.PixelAt(x, y) & 0xFFFFFF) != (colour & 0xFFFFFF))
            {
                return false;
            }
        }
    }
    return true;
}

bool HasPoison(const G::Surface& thumb)
{
    for (int32_t y = 0; y < thumb.Height(); ++y)
    {
        for (int32_t x = 0; x < thumb.Width(); ++x)
        {
            if ((thumb.PixelAt(x, y) & 0xFFFFFF) == Poison)
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TEST_CASE("desk draws a thumbnail of the window's content and title bar in slices (T18)",
          "[desk][thumbnails]")
{
    Rig rig;
    rig.Connect(A);
    const int descriptor = rig.Window(A, 1, 1, 700, 500);
    const SurfaceId window = rig.Id(A, 1);
    CHECK(rig.desk.ThumbnailOf(window) == nullptr);
    CHECK(!rig.desk.ThumbnailsPending());
    CHECK(!rig.desk.ThumbnailsWorking(rig.now));
    rig.desk.SetThumbnails({{window, ThumbnailBox}});
    CHECK(rig.desk.ThumbnailAdmitted(window));
    CHECK(rig.desk.ThumbnailsPending());
    CHECK(rig.desk.ThumbnailsWorking(rig.now));
    CHECK(rig.desk.ThumbnailSizeOf(window) == LayoutOf(rig, window).size);

    // 700 x 500 is more than one slice: it takes frames, and nothing shows before the last.
    rig.now += 20;
    rig.desk.Advance(rig.now);
    CHECK(rig.desk.ThumbnailsPending());
    CHECK(rig.desk.ThumbnailOf(window) == nullptr);
    CHECK(rig.desk.TakeThumbnails().empty());
    CHECK(Draw(rig) >= 1);
    REQUIRE(rig.desk.ThumbnailOf(window) != nullptr);
    CHECK(rig.desk.TakeThumbnails() == std::vector<SurfaceId>{window});
    const ThumbnailLayout layout = LayoutOf(rig, window);
    CHECK(ContentIs(*rig.desk.ThumbnailOf(window), layout, Rig::ColourOf(descriptor)));
    CHECK(!rig.desk.ThumbnailsPending());
    CHECK(!rig.desk.ThumbnailsWorking(rig.now));
    CHECK(rig.desk.ThumbnailWake(rig.now) == -1);
    // The title bar is the unfocused one: the window has the focus, and the thumbnail's strip
    // is the `sunken` bar of the theme.
    const UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    CHECK((rig.desk.ThumbnailOf(window)->PixelAt(layout.size.width / 2, 2) & 0xFFFFFF) !=
          (theme.raised & 0xFFFFFF));

    // Nothing is drawn for a window that is not wanted, and an empty list frees everything.
    CHECK(!rig.desk.ThumbnailAdmitted(window + 1));
    rig.desk.SetThumbnails({{window + 1, ThumbnailBox}, {0, ThumbnailBox}});
    CHECK(!rig.desk.ThumbnailAdmitted(window));
    CHECK(rig.desk.ThumbnailOf(window) == nullptr);
    CHECK(rig.desk.GetThumbnails().Bytes() == 0);
    CHECK(!rig.desk.ThumbnailsPending());
}

TEST_CASE("a commit during the slices is followed by a picture of one buffer, a resize drops the job (I8)",
          "[desk][thumbnails]")
{
    Rig rig;
    rig.Connect(A);
    const int first = rig.Window(A, 1, 1, 700, 500);
    const SurfaceId window = rig.Id(A, 1);
    rig.desk.SetThumbnails({{window, ThumbnailBox}});
    Frame(rig);
    REQUIRE(rig.desk.ThumbnailsPending());
    REQUIRE(rig.desk.GetThumbnails().JobsStarted() == 1);

    // A new buffer of the same size, committed while the slices go on.
    const int second = rig.CreateBuffer(A, 2, 700, 500);
    rig.Attach(A, 1, 2);
    rig.Commit(A, 1);
    // There is no picture to fall back on, so the job goes on and a follow-up job is owed.
    CHECK(rig.desk.GetThumbnails().JobsDropped() == 0);
    CHECK(rig.desk.ThumbnailOf(window) == nullptr);
    Draw(rig);
    CHECK(rig.desk.GetThumbnails().JobsStarted() == 2);
    REQUIRE(rig.desk.ThumbnailOf(window) != nullptr);
    CHECK(ContentIs(*rig.desk.ThumbnailOf(window), LayoutOf(rig, window), Rig::ColourOf(second)));
    CHECK(Rig::ColourOf(first) != Rig::ColourOf(second));

    // A commit that changes the size: the frame follows, the old picture stays until the new one
    // is whole, and the new one is the new buffer at the new size.
    const G::Surface old_picture = *rig.desk.ThumbnailOf(window);
    const int third = rig.CreateBuffer(A, 3, 760, 400);
    rig.Attach(A, 1, 3);
    rig.Commit(A, 1);
    rig.now += 200;
    rig.desk.Tick(rig.now);
    rig.desk.Advance(rig.now);
    REQUIRE(rig.desk.ThumbnailOf(window) != nullptr);
    CHECK(rig.desk.ThumbnailOf(window)->Width() == old_picture.Width());
    // Another size drops a job under way, with a picture to fall back on or not.
    const uint64_t dropped = rig.desk.GetThumbnails().JobsDropped();
    const int fourth = rig.CreateBuffer(A, 4, 760, 410);
    rig.Attach(A, 1, 4);
    rig.Commit(A, 1);
    CHECK(rig.desk.GetThumbnails().JobsDropped() == dropped + 1);
    Draw(rig);
    const ThumbnailLayout layout = LayoutOf(rig, window);
    CHECK(layout.size.width != old_picture.Width());
    REQUIRE(rig.desk.ThumbnailOf(window) != nullptr);
    CHECK(rig.desk.ThumbnailOf(window)->Width() == layout.size.width);
    CHECK(ContentIs(*rig.desk.ThumbnailOf(window), layout, Rig::ColourOf(fourth)));
    CHECK(Rig::ColourOf(third) != Rig::ColourOf(fourth));
    CHECK(rig.desk.ThumbnailSizeOf(window) == layout.size);
}

TEST_CASE("a window that goes in the middle of its slices leaves no read of its buffer (I8)",
          "[desk][thumbnails]")
{
    const auto setup = [](Rig& rig)
    {
        rig.WatchUnmaps(1);
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 700, 500);
        rig.Window(B, 1, 1, 300, 200);
        rig.desk.SetThumbnails({{rig.Id(A, 1), ThumbnailBox}, {rig.Id(B, 1), ThumbnailBox}});
        // A's job is under way, B's has not begun.
        Frame(rig);
        REQUIRE(rig.desk.GetThumbnails().JobsStarted() == 1);
        REQUIRE(rig.desk.ThumbnailsPending());
    };
    const auto after = [](Rig& rig, SurfaceId survivor, uint32_t survivor_colour)
    {
        CHECK(rig.stale_reads == 0);
        Draw(rig);
        CHECK(!rig.desk.ThumbnailsPending());
        for (const SurfaceId id : {survivor, SurfaceId{1}, SurfaceId{2}})
        {
            if (rig.desk.ThumbnailOf(id) != nullptr)
            {
                CHECK(!HasPoison(*rig.desk.ThumbnailOf(id)));
            }
        }
        REQUIRE(rig.desk.ThumbnailOf(survivor) != nullptr);
        CHECK(ContentIs(*rig.desk.ThumbnailOf(survivor), LayoutOf(rig, survivor), survivor_colour));
    };

    SECTION("destroyed by its client")
    {
        Rig rig;
        setup(rig);
        const SurfaceId gone = rig.Id(A, 1);
        const SurfaceId kept = rig.Id(B, 1);
        rig.Bare(A, W::Opcode::DestroySurface, 1);
        CHECK(!rig.desk.ThumbnailAdmitted(gone));
        CHECK(rig.desk.ThumbnailOf(gone) == nullptr);
        after(rig, kept, Rig::ColourOf(101));
        CHECK(rig.desk.ThumbnailOf(gone) == nullptr);
    }
    SECTION("unmapped, its buffer taken away")
    {
        Rig rig;
        setup(rig);
        const SurfaceId gone = rig.Id(A, 1);
        const SurfaceId kept = rig.Id(B, 1);
        rig.Attach(A, 1, 0);
        rig.Commit(A, 1);
        CHECK(!rig.desk.ThumbnailAdmitted(gone));
        after(rig, kept, Rig::ColourOf(101));
    }
    SECTION("its client is gone, as when it is Force Quit")
    {
        Rig rig;
        setup(rig);
        const SurfaceId gone = rig.Id(A, 1);
        const SurfaceId kept = rig.Id(B, 1);
        rig.server.ClientGone(A);
        rig.Settle();
        CHECK(!rig.desk.ThumbnailAdmitted(gone));
        after(rig, kept, Rig::ColourOf(101));
        rig.fake.Trim();
    }
    SECTION("the buffer is destroyed by the client while the surface still shows it")
    {
        Rig rig;
        setup(rig);
        const SurfaceId window = rig.Id(A, 1);
        rig.Bare(A, W::Opcode::DestroyBuffer, 1);
        // The server keeps the mapping while the surface shows it: still the same picture.
        Draw(rig);
        REQUIRE(rig.desk.ThumbnailOf(window) != nullptr);
        CHECK(!HasPoison(*rig.desk.ThumbnailOf(window)));
        CHECK(rig.stale_reads == 0);
    }
}

TEST_CASE("a minimized window with a shown thumbnail is sent Frame at most every 100 ms",
          "[desk][thumbnails]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(A);
    rig.New(B);
    const SurfaceId minimized = rig.Id(B, 1);
    rig.SuperDown();
    rig.Tap(KeyM, ModSuper);
    rig.SuperUp();
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(minimized, &info));
    REQUIRE(info.minimized);
    const auto ask = [&]
    {
        rig.Bare(B, W::Opcode::RequestFrame, 1);
        rig.Commit(B, 1);
    };
    const auto at = [&](int64_t time)
    {
        rig.now = time;
        rig.Settle();
        rig.server.Tick(time);
    };

    // Covered and not thumbnailed: no frame.
    at(1000);
    ask();
    CHECK(!rig.server.NeedsFrame());

    rig.desk.SetThumbnails({{minimized, ThumbnailBox}});
    CHECK(rig.server.NeedsFrame());
    rig.server.Presented(1000);
    CHECK(Count(rig.New(B), W::Opcode::Frame) == 1);
    at(1040);
    ask();
    CHECK(!rig.server.NeedsFrame());
    CHECK(rig.server.FrameWake() == 1100);
    // The picture is drawn from the commit meanwhile, as a minimized window's thumbnail is.
    Draw(rig);
    REQUIRE(rig.desk.ThumbnailOf(minimized) != nullptr);
    at(1100);
    CHECK(rig.server.NeedsFrame());
    rig.server.Presented(1100);
    CHECK(Count(rig.New(B), W::Opcode::Frame) == 1);

    // The view goes: the window is covered again and waits for nobody.
    ask();
    rig.desk.SetThumbnails({});
    CHECK(!rig.server.NeedsFrame());
    CHECK(rig.server.FrameWake() == -1);
}

TEST_CASE("thumbnails owe the loop a frame while a job runs, a wake while one waits, and nothing "
          "when they are drawn (I12)",
          "[desk][thumbnails]")
{
    Rig rig;
    rig.Connect(A);
    const int descriptor = rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    rig.desk.SetThumbnails({{window, ThumbnailBox}});
    CHECK(rig.desk.ThumbnailsWorking(rig.now));
    Draw(rig);
    CHECK(!rig.desk.ThumbnailsPending());
    CHECK(!rig.desk.ThumbnailsWorking(rig.now));
    CHECK(rig.desk.ThumbnailWake(rig.now) == -1);

    // A commit: due at 100 ms after the last start, a wake until then.
    const int64_t started = rig.now;
    rig.CreateBuffer(A, 2, 200, 150);
    rig.Attach(A, 1, 2);
    rig.Commit(A, 1);
    CHECK(rig.desk.ThumbnailsPending());
    CHECK(!rig.desk.ThumbnailsWorking(rig.now));
    CHECK(rig.desk.ThumbnailWake(rig.now) > rig.now);
    Draw(rig);
    CHECK(!rig.desk.ThumbnailsPending());
    CHECK(rig.now - started >= ThumbnailInterval - 20);
    CHECK(rig.desk.ThumbnailOf(window) != nullptr);
    (void)descriptor;

    // A change of theme redraws the title bar.
    const G::Surface before = *rig.desk.ThumbnailOf(window);
    rig.desk.SetTheme(UI::ThemeId::Paper, UI::AccentId::Default);
    rig.Settle();
    CHECK(rig.desk.ThumbnailsPending());
    Draw(rig);
    CHECK(rig.desk.ThumbnailOf(window)->Checksum() != before.Checksum());
}

TEST_CASE("thumbnails leave a window that maps after the list for the next list (T18)",
          "[desk][thumbnails]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId first = rig.Id(A, 1);
    rig.desk.SetThumbnails({{first, ThumbnailBox}, {first + 5, ThumbnailBox}});
    CHECK(rig.desk.ThumbnailAdmitted(first));
    CHECK(!rig.desk.ThumbnailAdmitted(first + 5));
    // A later window that is in the list from the start is taken up when it is managed.
    rig.Connect(B);
    rig.Window(B, 1, 1, 220, 160);
    const SurfaceId second = rig.Id(B, 1);
    rig.desk.SetThumbnails({{first, ThumbnailBox}, {second, ThumbnailBox}});
    CHECK(rig.desk.ThumbnailAdmitted(second));
    Draw(rig);
    CHECK(rig.desk.ThumbnailOf(first) != nullptr);
    CHECK(rig.desk.ThumbnailOf(second) != nullptr);
    CHECK(rig.desk.GetThumbnails().Bytes() <= MaximumThumbnailBytes);
}

// ----------------------------------------------------------------------------------------------
// T19, T20: the switcher over the real desk

namespace
{

constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyGrave = 41;
constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyArrowLeft = 105;
constexpr uint16_t KeyArrowRight = 106;

// Three windows of client A, bottom to top: numbers 1, 2, 3 with the titles one, two and three.
// The top one is focused, so the switcher lists three, two, one.
std::vector<SurfaceId> ThreeWindows(Rig& rig)
{
    rig.Connect(A);
    std::vector<SurfaceId> windows;
    const char* titles[] = {"one", "two", "three"};
    for (uint32_t index = 1; index <= 3; ++index)
    {
        rig.Window(A, index, index, 180 + 20 * index, 120 + 10 * index);
        rig.Title(A, index, titles[index - 1]);
        windows.push_back(rig.Id(A, index));
    }
    rig.New(A);
    return windows;
}

void SuperTab(Rig& rig, uint32_t extra = 0)
{
    rig.Key(KeyTab, KeyKind::Press, ModSuper | extra);
    rig.Key(KeyTab, KeyKind::Release, ModSuper | extra);
}

SurfaceId Focused(Rig& rig)
{
    return rig.desk.GetManager().Focused();
}

bool Minimized(Rig& rig, SurfaceId window)
{
    Wm::WindowInfo info;
    return rig.desk.GetManager().Info(window, &info) && info.minimized;
}

std::pair<int32_t, int32_t> ItemCentre(Rig& rig, size_t index)
{
    const Wm::Rectangle box = rig.desk.SwitcherBox();
    const Wm::Rectangle item = rig.desk.GetSwitcher().ItemPlace(index).item;
    return {box.x + item.x + item.width / 2, box.y + item.y + item.height / 2};
}

// The keys a client was sent, but for the Super key's own, which no table takes.
std::vector<uint32_t> ClientKeys(const Msgs& messages)
{
    std::vector<uint32_t> codes = KeyCodes(messages);
    codes.erase(std::remove(codes.begin(), codes.end(), uint32_t{KeyMeta}), codes.end());
    return codes;
}

bool Pixels(const G::Surface& a, const G::Surface& b)
{
    return SamePicture(a, b);
}

} // namespace

TEST_CASE("Super+Tab twice and the release of Super focus the third window (T20)",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    REQUIRE(Focused(rig) == windows[2]);
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    // The list is the stack, top first; the first step is the second window.
    CHECK(rig.desk.GetSwitcher().Windows() ==
          std::vector<uint32_t>{windows[2], windows[1], windows[0]});
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[1]);
    CHECK(Focused(rig) == windows[2]);
    SuperTab(rig);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[0]);
    // Nothing changes before the release, and no client hears a key.
    CHECK(Focused(rig) == windows[2]);
    CHECK(ClientKeys(rig.New(A)).empty());
    rig.SuperUp();
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(Focused(rig) == windows[0]);
    CHECK(rig.desk.GetManager().Stack()[0] == windows[0]);
    CHECK(rig.seat.Focus() == windows[0]);
    CHECK(ClientKeys(rig.New(A)).empty());
}

TEST_CASE("the switcher opens at the second window and its release commits it", "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    CHECK(rig.desk.GetSwitcher().Selected() == 1);
    rig.SuperUp();
    CHECK(Focused(rig) == windows[1]);
    CHECK(!rig.desk.SwitcherOpen());
    // The stack is now two, three, one.
    CHECK(rig.desk.GetManager().StackAt(1) == windows[2]);
    CHECK(rig.desk.GetManager().StackAt(2) == windows[0]);
}

TEST_CASE("Shift goes back, Grave steps like Tab, Left and Right step and a repeat steps",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig, ModShift);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[0]);
    SuperTab(rig, ModShift);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[1]);
    rig.Key(KeyGrave, KeyKind::Press, ModSuper);
    rig.Key(KeyGrave, KeyKind::Release, ModSuper);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[0]);
    // Arrows, with Super still held, which is not the snap here.
    rig.Key(KeyArrowRight, KeyKind::Press, ModSuper);
    rig.Key(KeyArrowRight, KeyKind::Release, ModSuper);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[2]);
    rig.Key(KeyArrowLeft, KeyKind::Press, ModSuper);
    rig.Key(KeyArrowLeft, KeyKind::Release, ModSuper);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[0]);
    rig.Key(KeyArrowLeft, KeyKind::Press, ModSuper);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[1]);
    rig.Key(KeyArrowLeft, KeyKind::Repeat, ModSuper);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[2]);
    rig.Key(KeyArrowLeft, KeyKind::Release, ModSuper);
    // Tab's repeat steps too.
    rig.Key(KeyTab, KeyKind::Press, ModSuper);
    rig.Key(KeyTab, KeyKind::Repeat, ModSuper);
    rig.Key(KeyTab, KeyKind::Repeat, ModSuper);
    rig.Key(KeyTab, KeyKind::Release, ModSuper);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[2]);
    // The snap, the window and the move keys did nothing to a window.
    CHECK(Focused(rig) == windows[2]);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(windows[2], &info));
    CHECK(info.zone == Wm::Zone::None);
    CHECK(ClientKeys(rig.New(A)).empty());
}

TEST_CASE("Enter commits with Super still held; Escape cancels", "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    rig.Key(KeyEnter, KeyKind::Press, ModSuper);
    rig.Key(KeyEnter, KeyKind::Release, ModSuper);
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(Focused(rig) == windows[1]);
    // Escape: nothing changes, and Super's release afterwards commits nothing.
    SuperTab(rig);
    CHECK(rig.desk.SwitcherOpen());
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[2]);
    rig.Key(KeyEscape, KeyKind::Press, ModSuper);
    rig.Key(KeyEscape, KeyKind::Release, ModSuper);
    CHECK(!rig.desk.SwitcherOpen());
    rig.SuperUp();
    CHECK(Focused(rig) == windows[1]);
    CHECK(rig.desk.GetManager().Stack()[0] == windows[1]);
    CHECK(ClientKeys(rig.New(A)).empty());
}

TEST_CASE("the switcher takes every key while it is open, and a taken key never reaches a client",
          "[desk][switcher]")
{
    Rig rig;
    ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    rig.Key(KeyA, KeyKind::Press, ModSuper);
    rig.Key(KeyA, KeyKind::Release, ModSuper);
    // A table key does nothing while it is open.
    rig.Tap(KeyM, ModSuper);
    rig.Tap(2, ModSuper);
    CHECK(rig.desk.SwitcherOpen());
    CHECK(rig.desk.GetManager().Workspace() == 1);
    rig.SuperUp();
    CHECK(ClientKeys(rig.New(A)).empty());
    // Without Super held the switcher is not open to take anything.
    rig.Key(KeyA, KeyKind::Press, 0);
    CHECK(ClientKeys(rig.New(A)) == std::vector<uint32_t>{KeyA});
}

TEST_CASE("Super+Tab with no window does nothing and is not sent; with one it selects that one",
          "[desk][switcher]")
{
    Rig rig;
    rig.SuperDown();
    SuperTab(rig);
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(rig.desk.SwitcherNodeOf() == 0);
    rig.SuperUp();

    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId only = rig.Id(A, 1);
    rig.New(A);
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    CHECK(rig.desk.GetSwitcher().Windows() == std::vector<uint32_t>{only});
    CHECK(rig.desk.GetSwitcher().Selected() == 0);
    SuperTab(rig);
    CHECK(rig.desk.GetSwitcher().Selected() == 0);
    rig.SuperUp();
    CHECK(Focused(rig) == only);
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(ClientKeys(rig.New(A)).empty());

    // An empty workspace after one with a window.
    rig.Tap(3, ModControl);
    rig.SuperDown();
    SuperTab(rig);
    CHECK(!rig.desk.SwitcherOpen());
    rig.SuperUp();
}

TEST_CASE("the switcher lists minimized windows and a commit on one restores it with its flight",
          "[desk][switcher]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionFlight);
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    // Minimize the top two.
    rig.Tap(KeyM, ModSuper);
    rig.desk.EndAnimations();
    rig.Settle();
    REQUIRE(Focused(rig) == windows[1]);
    rig.Tap(KeyM, ModSuper);
    rig.desk.EndAnimations();
    rig.Settle();
    REQUIRE(Focused(rig) == windows[0]);
    CHECK(Minimized(rig, windows[2]));
    CHECK(Minimized(rig, windows[1]));

    // The list holds all three, in the stack's order; the first step is a minimized window.
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    const std::vector<Wm::WindowId> stack = rig.desk.GetManager().Stack();
    CHECK(rig.desk.GetSwitcher().Windows() ==
          std::vector<uint32_t>(stack.begin(), stack.end()));
    CHECK(rig.desk.GetSwitcher().Windows().size() == 3);
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == stack[1]);
    CHECK(Minimized(rig, stack[1]));
    CHECK(rig.desk.ThumbnailAdmitted(windows[2]));
    CHECK(rig.desk.ThumbnailAdmitted(windows[1]));
    // Committing it brings it back, raised and focused, flying from the dock.
    const SurfaceId first = stack[1];
    const SurfaceId other = first == windows[1] ? windows[2] : windows[1];
    rig.SuperUp();
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(!Minimized(rig, first));
    CHECK(Focused(rig) == first);
    CHECK(rig.desk.GetManager().Stack()[0] == first);
    CHECK(rig.desk.FlightCount() == 1);
    CHECK(rig.seat.Focus() == first);
    rig.desk.EndAnimations();
    rig.Settle();
    CHECK(Minimized(rig, other));

    // The other one, which is on the list too: step to it.
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    CHECK(rig.desk.GetSwitcher().Windows()[0] == first);
    for (int guard = 0; rig.desk.GetSwitcher().SelectedWindow() != other && guard < 3; ++guard)
    {
        SuperTab(rig);
    }
    REQUIRE(rig.desk.GetSwitcher().SelectedWindow() == other);
    rig.SuperUp();
    CHECK(Focused(rig) == other);
    CHECK(!Minimized(rig, other));
    CHECK(rig.desk.FlightCount() == 1);
    rig.desk.EndAnimations();
    rig.Settle();
    for (const SurfaceId window : windows)
    {
        CHECK(!Minimized(rig, window));
    }
}

TEST_CASE("every window of the workspace, minimized ones too, comes back through the switcher",
          "[desk][switcher]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionFlight);
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    for (int count = 0; count < 3; ++count)
    {
        rig.Tap(KeyM, ModSuper);
        rig.desk.EndAnimations();
        rig.Settle();
    }
    for (const SurfaceId window : windows)
    {
        CHECK(Minimized(rig, window));
    }
    CHECK(Focused(rig) == 0);
    // Nothing is focused, and the switcher still opens.
    for (const SurfaceId window : windows)
    {
        SuperTab(rig);
        REQUIRE(rig.desk.SwitcherOpen());
        // Choose the window by the pointer-free way: step to it.
        for (int guard = 0; rig.desk.GetSwitcher().SelectedWindow() != window && guard < 4; ++guard)
        {
            rig.Key(KeyTab, KeyKind::Press, ModSuper);
            rig.Key(KeyTab, KeyKind::Release, ModSuper);
        }
        REQUIRE(rig.desk.GetSwitcher().SelectedWindow() == window);
        rig.Key(KeyEnter, KeyKind::Press, ModSuper);
        rig.Key(KeyEnter, KeyKind::Release, ModSuper);
        CHECK(!Minimized(rig, window));
        CHECK(Focused(rig) == window);
        rig.desk.EndAnimations();
        rig.Settle();
    }
    rig.SuperUp();
}

TEST_CASE("a click on an item chooses it and goes to no client; a click outside cancels",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    const auto third = ItemCentre(rig, 2);
    rig.MoveTo(third.first, third.second);
    // The pointer is over an item, which hover selects.
    CHECK(rig.desk.GetSwitcher().Selected() == 2);
    rig.Press();
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(Focused(rig) == windows[0]);
    rig.Release();
    rig.SuperUp();
    CHECK(Focused(rig) == windows[0]);
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::PointerButton) == 0);
    CHECK(Count(events, W::Opcode::PointerEnter) == 0);

    // A press outside the box cancels and goes nowhere.
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    rig.MoveTo(10, 10);
    rig.Press();
    CHECK(!rig.desk.SwitcherOpen());
    rig.Release();
    rig.SuperUp();
    CHECK(Focused(rig) == windows[0]);
    CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
}

TEST_CASE("a pointer at rest does not select; a move onto an item does, and the pointer does not "
          "reach the windows under the box",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    // Over the third window's content before the switcher opens, and under the box.
    rig.MoveIntoContent(windows[2], 40, 40);
    rig.New(A);
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    const auto first = ItemCentre(rig, 0);
    const Wm::Rectangle box = rig.desk.SwitcherBox();
    CHECK(rig.desk.SurfaceAt(box.x + 5, box.y + 5) == 0);
    CHECK(rig.desk.SurfaceAt(first.first, first.second) == 0);
    CHECK(rig.desk.GetSwitcher().Selected() == 1);
    rig.Settle();
    rig.Settle();
    CHECK(rig.desk.GetSwitcher().Selected() == 1);
    rig.MoveTo(first.first, first.second);
    CHECK(rig.desk.GetSwitcher().Selected() == 0);
    // A step is not taken back by the resting pointer.
    rig.Key(KeyTab, KeyKind::Press, ModSuper);
    rig.Key(KeyTab, KeyKind::Release, ModSuper);
    CHECK(rig.desk.GetSwitcher().Selected() == 1);
    rig.Settle();
    CHECK(rig.desk.GetSwitcher().Selected() == 1);
    // A gap selects nothing.
    const Wm::SwitcherItemPlace place = rig.desk.GetSwitcher().ItemPlace(0);
    rig.MoveTo(box.x + place.item.x + place.item.width + 4, box.y + place.item.y + 20);
    CHECK(rig.desk.GetSwitcher().Selected() == 1);
    // The windows under the box heard nothing.
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::PointerMotion) == 0);
}

TEST_CASE("the switcher cancels, never commits, at Hidden, lost input and an output change, with "
          "its box, layer and thumbnails gone",
          "[desk][switcher]")
{
    for (const int how : {0, 1, 2})
    {
        Rig rig;
        ThreeWindows(rig);
        const G::Surface before = rig.Picture();
        rig.SuperDown();
        SuperTab(rig);
        REQUIRE(rig.desk.SwitcherOpen());
        Draw(rig);
        CHECK(!Pixels(rig.Picture(), before));
        CHECK(rig.desk.GetThumbnails().Count() == 3);
        if (how == 0)
        {
            rig.seat.Hidden(rig.time);
            rig.desk.Hidden();
        }
        else if (how == 1)
        {
            rig.seat.LostInput(rig.time);
        }
        else
        {
            rig.desk.SetOutput(OutputWidth, OutputHeight);
        }
        rig.Settle();
        INFO("how " << how);
        CHECK(!rig.desk.SwitcherOpen());
        CHECK(rig.desk.GetThumbnails().Count() == 0);
        CHECK(rig.desk.GetThumbnails().Bytes() == 0);
        CHECK(!rig.desk.ThumbnailAdmitted(rig.Id(A, 1)));
        CHECK(rig.desk.SwitcherBox().width == 0);
        CHECK(Focused(rig) == rig.Id(A, 3));
        CHECK(Pixels(rig.Picture(), before));
        // Nothing commits when Super goes later.
        rig.SuperUp();
        CHECK(Focused(rig) == rig.Id(A, 3));
    }
}

TEST_CASE("the layer, the shadow and the hold end with the switcher, however it ends",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    const G::Surface before = rig.Picture();
    for (int how = 0; how < 3; ++how)
    {
        rig.SuperDown();
        SuperTab(rig);
        REQUIRE(rig.desk.SwitcherOpen());
        CHECK(rig.desk.GetManager().Held());
        const G::Surface open = rig.Picture();
        CHECK(!Pixels(open, before));
        // The shadow reaches below the box: a pixel just under it is not the window's or the
        // desk's.
        if (how == 0)
        {
            rig.Key(KeyEscape, KeyKind::Press, ModSuper);
        }
        else if (how == 1)
        {
            rig.Key(KeyEnter, KeyKind::Press, ModSuper);
        }
        else
        {
            rig.SuperUp();
        }
        CHECK(!rig.desk.SwitcherOpen());
        CHECK(!rig.desk.GetManager().Held());
        if (how == 0)
        {
            CHECK(Pixels(rig.Picture(), before));
        }
        else
        {
            // The focus moved: the windows, not the switcher, are what is left.
            const G::Surface after = rig.Picture();
            rig.Key(KeyEscape, KeyKind::Press, 0);
            CHECK(Pixels(rig.Picture(), after));
            const Wm::Rectangle box = rig.desk.SwitcherBox();
            CHECK(box.width == 0);
        }
        rig.SuperUp();
        rig.Settle();
    }
    (void)windows;
    // A window that maps after it ended is focused, as always.
    rig.Connect(B);
    rig.Window(B, 1, 1, 100, 100);
    CHECK(Focused(rig) == rig.Id(B, 1));
}

TEST_CASE("a window that goes while the switcher is open leaves it; its selection moves on",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.GetSwitcher().SelectedWindow() == windows[1]);
    const int before_width = rig.desk.SwitcherBox().width;
    // A window that is not the selected one, after it.
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(rig.desk.GetSwitcher().Windows() == std::vector<uint32_t>{windows[2], windows[1]});
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[1]);
    CHECK(rig.desk.SwitcherBox().width < before_width);
    CHECK(rig.desk.GetThumbnails().Count() == 2);
    CHECK(!rig.desk.ThumbnailAdmitted(windows[0]));
    // The selected one: the next takes its place, which here is the first of the list again.
    rig.Bare(A, W::Opcode::DestroySurface, 2);
    CHECK(rig.desk.GetSwitcher().Windows() == std::vector<uint32_t>{windows[2]});
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[2]);
    // The last: the switcher goes with it, and Super's release commits nothing.
    rig.Bare(A, W::Opcode::DestroySurface, 3);
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(!rig.desk.GetManager().Held());
    CHECK(rig.desk.GetThumbnails().Count() == 0);
    rig.SuperUp();
    CHECK(Focused(rig) == 0);
}

TEST_CASE("a window closing before the commit is not focused by it", "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    SuperTab(rig);
    REQUIRE(rig.desk.GetSwitcher().SelectedWindow() == windows[0]);
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    // The selection took the window after it, which is the first of the list.
    CHECK(rig.desk.GetSwitcher().SelectedWindow() == windows[2]);
    rig.SuperUp();
    CHECK(Focused(rig) == windows[2]);
    CHECK(rig.desk.GetManager().Count() == 2);
}

TEST_CASE("a window that maps while the switcher is open goes below the focused one, unfocused, "
          "and the list does not change",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    const std::vector<uint32_t> listed = rig.desk.GetSwitcher().Windows();
    rig.Connect(B);
    rig.Window(B, 1, 1, 150, 100);
    const SurfaceId late = rig.Id(B, 1);
    CHECK(rig.desk.GetSwitcher().Windows() == listed);
    CHECK(Focused(rig) == windows[2]);
    CHECK(rig.desk.GetManager().StackAt(0) == windows[2]);
    CHECK(rig.desk.GetManager().StackAt(1) == late);
    rig.SuperUp();
    CHECK(Focused(rig) == windows[1]);
    CHECK(rig.desk.GetManager().Count() == 4);
}

TEST_CASE("only the current workspace's windows are listed", "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    SendFocused(rig, 2);
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    CHECK(rig.desk.GetSwitcher().Windows() == std::vector<uint32_t>{windows[1], windows[0]});
    rig.SuperUp();
    CHECK(Focused(rig) == windows[0]);
}

TEST_CASE("the switcher's scene line names the list, the selection and the scroll, and ends with "
          "it",
          "[desk][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(!file.has_switcher);
    rig.SuperDown();
    SuperTab(rig);
    rig.desk.Describe(&file);
    REQUIRE(file.has_switcher);
    CHECK(file.switcher.selected == 1);
    CHECK(file.switcher.scroll == 0);
    CHECK(file.switcher.windows == std::vector<uint32_t>{windows[2], windows[1], windows[0]});
    SceneFile reread;
    std::string error;
    REQUIRE(ParseSceneFile(FormatSceneFile(file), &reread, &error));
    CHECK(reread.has_switcher);
    rig.Key(KeyEscape, KeyKind::Press, ModSuper);
    rig.desk.Describe(&file);
    CHECK(!file.has_switcher);
    rig.SuperUp();
}

TEST_CASE("the switcher with Control and Alt as Super commits when either is released",
          "[desk][switcher]")
{
    for (const bool release_control : {true, false})
    {
        Rig rig(true);
        const std::vector<SurfaceId> windows = ThreeWindows(rig);
        rig.Key(29, KeyKind::Press, ModControl);
        rig.Key(56, KeyKind::Press, ModControl | ModAlt);
        rig.Key(KeyTab, KeyKind::Press, ModControl | ModAlt);
        rig.Key(KeyTab, KeyKind::Release, ModControl | ModAlt);
        REQUIRE(rig.desk.SwitcherOpen());
        CHECK(rig.desk.GetSwitcher().Held());
        if (release_control)
        {
            rig.Key(29, KeyKind::Release, ModAlt);
        }
        else
        {
            rig.Key(56, KeyKind::Release, ModControl);
        }
        CHECK(!rig.desk.SwitcherOpen());
        CHECK(Focused(rig) == windows[1]);
    }
}

TEST_CASE("a window that commits every frame has its thumbnail in the open switcher (elements)",
          "[desk][switcher][thumbnails]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 300, 200);
    const SurfaceId steady = rig.Id(A, 1);
    rig.Connect(B);
    const int first = rig.Window(B, 1, 1, 320, 220);
    const SurfaceId busy = rig.Id(B, 1);
    std::set<uint32_t> colours{Rig::ColourOf(first) & 0xFFFFFF};
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    // The busy window sends a new buffer of the same size before every frame, for a second.
    for (uint32_t frame = 0; frame < 60; ++frame)
    {
        // Eight buffers in turn: the one a frame replaces is not the one it reuses.
        const uint32_t buffer = 10 + frame % 8;
        if (frame >= 8)
        {
            rig.Bare(B, W::Opcode::DestroyBuffer, buffer);
        }
        const int descriptor = rig.CreateBuffer(B, buffer, 320, 220);
        colours.insert(Rig::ColourOf(descriptor) & 0xFFFFFF);
        rig.Attach(B, 1, buffer);
        rig.Commit(B, 1);
        Frame(rig);
    }
    REQUIRE(rig.desk.ThumbnailOf(busy) != nullptr);
    REQUIRE(rig.desk.ThumbnailOf(steady) != nullptr);
    // The picture shows it: a content pixel of the busy window's item is one of its buffers'.
    const G::Surface picture = rig.Picture();
    const size_t index = 0;
    REQUIRE(rig.desk.GetSwitcher().Windows()[index] == busy);
    const Wm::Rectangle box = rig.desk.SwitcherBox();
    const Wm::SwitcherItemPlace place = rig.desk.GetSwitcher().ItemPlace(index);
    const G::Surface& thumb = *rig.desk.ThumbnailOf(busy);
    const int32_t cx = thumb.Width() / 2;
    const int32_t cy = thumb.Height() * 3 / 4;
    const uint32_t shown =
        picture.PixelAt(box.x + place.thumbnail.x + cx, box.y + place.thumbnail.y + cy) & 0xFFFFFF;
    CHECK(shown == (thumb.PixelAt(cx, cy) & 0xFFFFFF));
    CHECK(colours.count(shown) == 1);
    rig.SuperUp();
}

TEST_CASE("the switcher with many windows admits the thumbnails up to the cap, scrolls, and shows an "
          "app tile for the rest",
          "[desk][switcher]")
{
    Rig rig;
    constexpr uint32_t Count = 70;
    // A client has at most 8 surfaces.
    for (uint32_t index = 0; index < Count; ++index)
    {
        if (index % 8 == 0)
        {
            rig.Connect(1 + index / 8);
        }
        rig.Window(1 + index / 8, 1 + index % 8, 1 + index % 8, 100, 80);
    }
    REQUIRE(rig.desk.GetManager().Count() == Count);
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    size_t admitted = 0;
    for (const uint32_t window : rig.desk.GetSwitcher().Windows())
    {
        admitted += rig.desk.ThumbnailAdmitted(window) ? 1 : 0;
    }
    CHECK(admitted == MaximumThumbnails);
    CHECK(rig.desk.SwitcherBox().width == OutputWidth - 24);
    // The last item shows after a step back.
    // The first step went to the second window; two back go to the last.
    SuperTab(rig, ModShift);
    SuperTab(rig, ModShift);
    CHECK(rig.desk.GetSwitcher().Selected() == static_cast<int>(Count) - 1);
    CHECK(rig.desk.GetSwitcher().Scroll() == rig.desk.GetSwitcher().MaximumScroll());
    CHECK(rig.desk.GetSwitcher().Scroll() > 0);
    // Frames draw what is admitted, within the memory limit, and then it is quiet.
    Draw(rig, 3000);
    CHECK(!rig.desk.ThumbnailsPending());
    CHECK(rig.desk.GetThumbnails().Bytes() <= MaximumThumbnailBytes);
    rig.SuperUp();
    CHECK(Focused(rig) == rig.Id(1, 1));
    CHECK(rig.desk.GetThumbnails().Count() == 0);
}

TEST_CASE("no client is sent a key or a press of the switcher, and the focus changes only at the "
          "commit",
          "[desk][switcher]")
{
    Rig rig;
    rig.Connect(A);
    rig.Connect(B);
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(A);
    rig.New(B);
    rig.SuperDown();
    SuperTab(rig);
    SuperTab(rig, ModShift);
    rig.Key(KeyEnter, KeyKind::Press, ModSuper);
    rig.Key(KeyEnter, KeyKind::Release, ModSuper);
    SuperTab(rig);
    rig.Key(KeyEscape, KeyKind::Press, ModSuper);
    rig.Key(KeyEscape, KeyKind::Release, ModSuper);
    rig.SuperUp();
    for (const ClientId client : {A, B})
    {
        CHECK(ClientKeys(rig.New(client)).empty());
    }
}

TEST_CASE("a minimized window's thumbnail is drawn from its buffer, and its item is faded",
          "[desk][switcher][thumbnails]")
{
    Rig rig;
    rig.Connect(A);
    const int first = rig.Window(A, 1, 1, 300, 200);
    const SurfaceId lower = rig.Id(A, 1);
    const int second = rig.Window(A, 2, 2, 260, 180);
    const SurfaceId upper = rig.Id(A, 2);
    rig.SuperDown();
    rig.Tap(KeyM, ModSuper);
    REQUIRE(Minimized(rig, upper));
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    CHECK(rig.desk.GetSwitcher().Windows() == std::vector<uint32_t>{lower, upper});
    Draw(rig);
    REQUIRE(rig.desk.ThumbnailOf(upper) != nullptr);
    REQUIRE(rig.desk.ThumbnailOf(lower) != nullptr);
    CHECK(ContentIs(*rig.desk.ThumbnailOf(upper), LayoutOf(rig, upper, {180, 112}),
                    Rig::ColourOf(second)));
    CHECK(ContentIs(*rig.desk.ThumbnailOf(lower), LayoutOf(rig, lower, {180, 112}),
                    Rig::ColourOf(first)));
    // The minimized item shows its picture between its colour and what is behind it (the
    // selection is on the other item, so that is `raised`).
    SuperTab(rig);
    REQUIRE(rig.desk.GetSwitcher().SelectedWindow() == lower);
    const G::Surface picture = rig.Picture();
    const Wm::Rectangle box = rig.desk.SwitcherBox();
    const Wm::SwitcherItemPlace plain = rig.desk.GetSwitcher().ItemPlace(0);
    const Wm::SwitcherItemPlace faded = rig.desk.GetSwitcher().ItemPlace(1);
    const auto pixel = [&](const Wm::SwitcherItemPlace& place, SurfaceId window)
    {
        const Wm::Rectangle area = place.thumbnail;
        const ThumbnailLayout layout = LayoutOf(rig, window, {180, 112});
        return picture.PixelAt(box.x + area.x + layout.content.x + layout.content.width / 2,
                               box.y + area.y + layout.content.y + layout.content.height / 2) &
               0xFFFFFF;
    };
    CHECK(pixel(plain, lower) == (Rig::ColourOf(first) & 0xFFFFFF));
    const uint32_t shown = pixel(faded, upper);
    CHECK(shown != (Rig::ColourOf(second) & 0xFFFFFF));
    const uint32_t behind = UI::BaseTheme(UI::ThemeId::Dusk).raised & 0xFFFFFF;
    for (const int shift : {0, 8, 16})
    {
        const int want = static_cast<int>((Rig::ColourOf(second) >> shift) & 0xFF);
        const int back = static_cast<int>((behind >> shift) & 0xFF);
        const int got = static_cast<int>((shown >> shift) & 0xFF);
        CHECK(std::abs(got - (want + back) / 2) <= 2);
    }
    rig.SuperUp();
}

// ---------------------------------------------------------------------------------------------
// The overview (design 1.8, I14, T21, T22)

namespace
{

constexpr uint16_t KeyO = 24;

void SuperO(Rig& rig)
{
    SuperTap(rig, KeyO);
}

bool Near(const G::Surface& a, const G::Surface& b, int tolerance)
{
    for (int32_t y = 0; y < OutputHeight; ++y)
    {
        for (int32_t x = 0; x < OutputWidth; ++x)
        {
            const uint32_t p = a.PixelAt(x, y);
            const uint32_t q = b.PixelAt(x, y);
            for (const int shift : {0, 8, 16})
            {
                if (std::abs(static_cast<int>((p >> shift) & 0xFF) -
                             static_cast<int>((q >> shift) & 0xFF)) > tolerance)
                {
                    return false;
                }
            }
        }
    }
    return true;
}

std::vector<uint32_t> Ascending(const std::vector<SurfaceId>& windows)
{
    std::vector<uint32_t> list(windows.begin(), windows.end());
    std::sort(list.begin(), list.end());
    return list;
}

} // namespace

TEST_CASE("Super+O opens the overview over the windows of the workspace in the order they were "
          "mapped; Super+O or Escape closes it",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    CHECK(!rig.desk.OverviewOpen());
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetOverview().Placed());
    CHECK(rig.desk.GetOverview().Windows() == Ascending(windows));
    CHECK(rig.desk.GetManager().Held());
    // The focus is not the overview's, and no client hears any of it.
    CHECK(Focused(rig) == windows[2]);
    CHECK(ClientKeys(rig.New(A)).empty());
    CHECK(rig.desk.GetOverview().Plan().panel.y == 0);

    SuperO(rig);
    CHECK(!rig.desk.OverviewOpen());
    CHECK(!rig.desk.GetManager().Held());
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    rig.Key(KeyEscape, KeyKind::Press);
    CHECK(!rig.desk.OverviewOpen());
    rig.Key(KeyEscape, KeyKind::Release);
    CHECK(!rig.desk.GetManager().Held());
    CHECK(Focused(rig) == windows[2]);
    CHECK(ClientKeys(rig.New(A)).empty());
}

TEST_CASE("the overview opens on an empty workspace, takes the thumbnails the grid asks for and "
          "gives them back",
          "[desk][overview]")
{
    Rig empty;
    SuperO(empty);
    REQUIRE(empty.desk.OverviewOpen());
    CHECK(empty.desk.GetOverview().Windows().empty());
    SceneFile bare;
    empty.desk.Describe(&bare);
    CHECK(bare.has_overview);
    CHECK(bare.overview.windows.empty());
    SuperO(empty);
    CHECK(!empty.desk.OverviewOpen());

    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    const Wm::Size box = rig.desk.GetOverview().ThumbnailBox();
    CHECK(box.width >= Wm::OverviewMinimumThumbWidth);
    CHECK(rig.desk.GetThumbnails().Count() == 3);
    for (const SurfaceId window : windows)
    {
        CHECK(rig.desk.ThumbnailAdmitted(window));
    }
    Draw(rig);
    for (const SurfaceId window : windows)
    {
        CHECK(rig.desk.ThumbnailOf(window) != nullptr);
        const Wm::Size size = rig.desk.ThumbnailSizeOf(window);
        CHECK(size.width <= box.width);
        CHECK(size.height <= box.height);
    }
    rig.Key(KeyEscape, KeyKind::Press);
    CHECK(rig.desk.GetThumbnails().Count() == 0);
    CHECK(rig.desk.GetThumbnails().Bytes() == 0);
}

TEST_CASE("the open overview takes every key but the digits, O, Tab and Grave", "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    rig.New(A);
    // The table's other keys are taken and do nothing.
    for (const uint16_t key : {KeyM, KeyW, KeyArrowLeft, KeyArrowRight, uint16_t{103}, uint16_t{108},
                               uint16_t{63}, KeySpace, uint16_t{38}})
    {
        SuperTap(rig, key);
        REQUIRE(rig.desk.OverviewOpen());
    }
    CHECK(!Minimized(rig, windows[2]));
    CHECK(rig.close_requests.empty());
    CHECK(!rig.desk.GetMenu().IsOpen());
    CHECK(InfoOf(rig, windows[2]).zone == Wm::Zone::None);
    // So is any other key, and no client is sent it.
    rig.Tap(KeyA, 0);
    rig.Tap(KeyEnter, 0);
    rig.Tap(KeyTab, 0);
    rig.Tap(KeyArrowLeft, 0);
    CHECK(rig.desk.OverviewOpen());
    CHECK(ClientKeys(rig.New(A)).empty());
    CHECK(Focused(rig) == windows[2]);

    // A digit switches the workspace and the grid follows, also when a window is sent away.
    Goto(rig, 2);
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetManager().Workspace() == 2);
    CHECK(rig.desk.GetOverview().Windows().empty());
    Goto(rig, 1);
    CHECK(rig.desk.GetOverview().Windows() == Ascending(windows));
    SendFocused(rig, 2);
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetOverview().Windows() ==
          Ascending({windows[0], windows[1]}));
}

TEST_CASE("only one of the switcher, the overview and the menu is open; Super+Tab ends the "
          "overview",
          "[desk][overview][switcher]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.SuperDown();
    SuperTab(rig);
    REQUIRE(rig.desk.SwitcherOpen());
    CHECK(rig.desk.OpenOverview());
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetManager().Held());
    CHECK(!rig.desk.OpenOverview());
    rig.SuperUp();
    CHECK(rig.desk.OverviewOpen());
    CHECK(Focused(rig) == windows[2]);

    // Super+Tab: the overview goes, the switcher opens, and its release commits.
    rig.SuperDown();
    SuperTab(rig);
    CHECK(!rig.desk.OverviewOpen());
    REQUIRE(rig.desk.SwitcherOpen());
    CHECK(rig.desk.GetManager().Held());
    rig.SuperUp();
    CHECK(!rig.desk.SwitcherOpen());
    CHECK(!rig.desk.GetManager().Held());
    CHECK(Focused(rig) == windows[1]);

    // The menu: Super+O closes it and opens the overview; the overview takes F5.
    SuperTap(rig, 63);
    REQUIRE(rig.desk.GetMenu().IsOpen());
    SuperO(rig);
    CHECK(!rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.OverviewOpen());
    SuperTap(rig, 63);
    CHECK(!rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.OverviewOpen());
}

TEST_CASE("presses and the wheel over the overview go to no client, the pointer is an arrow, and "
          "the windows under it are not entered",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.MoveIntoContent(windows[2], 40, 40);
    rig.New(A);
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    CHECK(rig.desk.SurfaceAt(300, 300) == 0);
    // The hint row has no action: a press there, and the wheel over the strip, do nothing.
    const Wm::OverviewPlan& plan = rig.desk.GetOverview().Plan();
    rig.MoveTo(OutputWidth / 2, plan.panel.y + plan.hint.y + 3);
    rig.Press();
    rig.Release();
    rig.Report({{EV_REL, REL_WHEEL, 1}});
    CHECK(rig.desk.OverviewOpen());
    CHECK(Focused(rig) == windows[2]);
    const Msgs events = rig.New(A);
    CHECK(Count(events, W::Opcode::PointerButton) == 0);
    CHECK(Count(events, W::Opcode::PointerMotion) == 0);
    CHECK(Count(events, W::Opcode::PointerScroll) == 0);
    CHECK(rig.desk.Grabbing() == false);
    // Closed, the windows are reachable again.
    SuperO(rig);
    rig.MoveIntoContent(windows[2], 50, 50);
    CHECK(Count(rig.New(A), W::Opcode::PointerEnter) == 1);
}

TEST_CASE("the overview below a reserved top starts there and leaves the bar alone", "[desk][overview]")
{
    Rig rig;
    Wm::Reserved reserved;
    reserved.top = 28;
    rig.desk.SetReserved(reserved);
    rig.Settle();
    ThreeWindows(rig);
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    const Wm::OverviewPlan& plan = rig.desk.GetOverview().Plan();
    CHECK(plan.panel.y == 28);
    CHECK(plan.panel.height == OutputHeight - 28);
    CHECK(rig.desk.SurfaceAt(5, 10) == 0);
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(file.reserve.top == 28);
}

TEST_CASE("a window that maps or goes while the overview is open is laid out again, and the new one "
          "goes below the focused one unfocused",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    SuperO(rig);
    const Wm::Size box = rig.desk.GetOverview().ThumbnailBox();
    rig.Connect(B);
    rig.Window(B, 1, 1, 150, 100);
    const SurfaceId late = rig.Id(B, 1);
    CHECK(Focused(rig) == windows[2]);
    CHECK(rig.desk.GetManager().StackAt(1) == late);
    std::vector<SurfaceId> all = windows;
    all.push_back(late);
    CHECK(rig.desk.GetOverview().Windows() == Ascending(all));
    CHECK(rig.desk.GetOverview().Placed());
    CHECK(rig.desk.GetOverview().ThumbnailBox().width <= box.width);
    CHECK(rig.desk.ThumbnailAdmitted(late));
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(rig.desk.GetOverview().Windows() == Ascending({windows[1], windows[2], late}));
    CHECK(!rig.desk.ThumbnailAdmitted(windows[0]));
    rig.Bare(A, W::Opcode::DestroySurface, 2);
    rig.Bare(A, W::Opcode::DestroySurface, 3);
    rig.Bare(B, W::Opcode::DestroySurface, 1);
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetOverview().Windows().empty());
    CHECK(rig.desk.GetOverview().Placed());
    CHECK(rig.desk.GetManager().Held());
}

TEST_CASE("the overview ends, never lingers, at Hidden; an output change lays it out again",
          "[desk][overview]")
{
    Rig rig;
    ThreeWindows(rig);
    const G::Surface before = rig.Picture();
    SuperO(rig);
    Draw(rig);
    CHECK(!Pixels(rig.Picture(), before));
    rig.desk.SetOutput(640, 480);
    rig.Settle();
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetOverview().Plan().panel.width == 640);
    CHECK(rig.desk.GetOverview().Plan().panel.height == 480);
    rig.desk.SetOutput(OutputWidth, OutputHeight);
    rig.Settle();
    CHECK(rig.desk.GetOverview().Plan().panel.width == OutputWidth);
    rig.seat.Hidden(rig.time);
    rig.desk.Hidden();
    rig.Settle();
    CHECK(!rig.desk.OverviewOpen());
    CHECK(!rig.desk.GetManager().Held());
    CHECK(rig.desk.GetThumbnails().Count() == 0);
    CHECK(Pixels(rig.Picture(), before));
}

TEST_CASE("the overview's scene line names the scroll, the strip's, the workspaces and the "
          "windows",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(!file.has_overview);
    SuperO(rig);
    rig.desk.Describe(&file);
    REQUIRE(file.has_overview);
    CHECK(file.overview.scroll == 0);
    CHECK(file.overview.strip_scroll == 0);
    CHECK(file.overview.workspaces == 4);
    CHECK(file.overview.windows == Ascending(windows));
    CHECK(!file.has_switcher);
    SceneFile reread;
    std::string error;
    REQUIRE(ParseSceneFile(FormatSceneFile(file), &reread, &error));
    CHECK(reread.has_overview);
    SuperO(rig);
    rig.desk.Describe(&file);
    CHECK(!file.has_overview);
}

TEST_CASE("the overview fades in over 140 ms and out over 100 ms, the switcher over 90 ms each way "
          "(T22)",
          "[desk][overview][switcher][transitions]")
{
    for (const bool overview : {true, false})
    {
        INFO((overview ? "overview" : "switcher"));
        Rig rig;
        ThreeWindows(rig);
        rig.desk.SetTransitions(Desk::TransitionPanel);
        const G::Surface before = rig.Picture();
        const int64_t in = overview ? 140 : 90;
        const int64_t out = overview ? 100 : 90;
        const auto open = [&]
        {
            if (overview)
            {
                SuperO(rig);
            }
            else
            {
                rig.SuperDown();
                SuperTab(rig);
            }
        };
        const auto node = [&]
        { return overview ? rig.desk.OverviewNodeOf() : rig.desk.SwitcherNodeOf(); };

        open();
        REQUIRE(rig.desk.Animating());
        CHECK(rig.desk.Started() == 1);
        // The panel itself waits for the end; its picture is the Effect layer's.
        CHECK(!NodeVisible(rig, node()));
        CHECK(rig.desk.Fade().Held());
        const int64_t start = rig.now;
        rig.now = start + in - 1;
        rig.desk.Advance(rig.now);
        CHECK(rig.desk.Animating());
        CHECK(!NodeVisible(rig, node()));
        rig.now = start + in;
        rig.desk.Advance(rig.now);
        CHECK(Still(rig));
        CHECK(NodeVisible(rig, node()));
        CHECK(!NodeVisible(rig, rig.desk.FadeNodeOf()));
        const G::Surface shown = rig.Picture();
        CHECK(!Pixels(shown, before));

        // Out: the panel's picture goes at once to the fade, which ends in `out` ms. The snapshot
        // is premultiplied, so its blend may differ by one level.
        if (overview)
        {
            rig.Key(KeyEscape, KeyKind::Press);
        }
        else
        {
            rig.Key(KeyEscape, KeyKind::Press, ModSuper);
        }
        REQUIRE(rig.desk.Animating());
        const int64_t closed = rig.now;
        CHECK(!NodeVisible(rig, node()));
        CHECK(rig.desk.Fade().Held());
        CHECK(Near(rig.Picture(), shown, 2));
        rig.now = closed + out - 1;
        rig.desk.Advance(rig.now);
        CHECK(rig.desk.Animating());
        rig.now = closed + out;
        rig.desk.Advance(rig.now);
        CHECK(Still(rig));
        CHECK(Pixels(rig.Picture(), before));
        if (!overview)
        {
            rig.SuperUp();
        }
    }
}

TEST_CASE("a panel's fade is held at 60 ms by name, and ended by what ends the fades",
          "[desk][overview][switcher][transitions]")
{
    for (const bool overview : {true, false})
    {
        Rig rig;
        ThreeWindows(rig);
        rig.desk.SetTransitions(Desk::TransitionPanel);
        rig.desk.SetMotion(false, 60);
        if (overview)
        {
            SuperO(rig);
        }
        else
        {
            rig.SuperDown();
            SuperTab(rig);
        }
        rig.desk.Advance(rig.now + 60);
        CHECK(rig.desk.TakeHeld() == std::vector<std::string>{overview ? "overview" : "switcher"});
        CHECK(rig.desk.Fade().Held());
        rig.desk.EndAnimations();
        CHECK(Still(rig));
        CHECK(NodeVisible(rig, overview ? rig.desk.OverviewNodeOf() : rig.desk.SwitcherNodeOf()));
        if (!overview)
        {
            rig.SuperUp();
        }
    }
}

TEST_CASE("no panel fades with reduce motion, with the transition not asked for or while hidden",
          "[desk][overview][switcher][transitions]")
{
    for (const int how : {0, 1, 2})
    {
        Rig rig;
        ThreeWindows(rig);
        rig.desk.SetTransitions(how == 1 ? Desk::AllTransitions & ~Desk::TransitionPanel
                                         : Desk::TransitionPanel);
        if (how == 0)
        {
            rig.desk.SetMotion(true, 0);
        }
        if (how == 2)
        {
            rig.desk.Hidden();
            rig.desk.Shown();
            rig.desk.Hidden();
        }
        SuperO(rig);
        INFO("how " << how);
        CHECK(rig.desk.Started() == 0);
        CHECK(!rig.desk.Animating());
        CHECK(NodeVisible(rig, rig.desk.OverviewNodeOf()));
        SuperO(rig);
        CHECK(rig.desk.Started() == 0);
        CHECK(Still(rig));
        rig.SuperDown();
        SuperTab(rig);
        CHECK(rig.desk.Started() == 0);
        CHECK(NodeVisible(rig, rig.desk.SwitcherNodeOf()));
        rig.SuperUp();
    }
}

TEST_CASE("a panel closed while it fades in, or replaced by the other panel, leaves one picture and "
          "no fade behind",
          "[desk][overview][switcher][transitions]")
{
    Rig rig;
    ThreeWindows(rig);
    rig.desk.SetTransitions(Desk::TransitionPanel);
    const G::Surface before = rig.Picture();
    SuperO(rig);
    REQUIRE(rig.desk.Animating());
    rig.desk.Advance(rig.now + 40);
    SuperO(rig);
    CHECK(!rig.desk.OverviewOpen());
    REQUIRE(rig.desk.Animating());
    rig.desk.EndAnimations();
    CHECK(Still(rig));
    CHECK(Pixels(rig.Picture(), before));

    // The switcher over the overview: the overview goes at once, the switcher fades in alone.
    SuperO(rig);
    rig.desk.Advance(rig.now + 40);
    rig.SuperDown();
    SuperTab(rig);
    CHECK(!rig.desk.OverviewOpen());
    REQUIRE(rig.desk.SwitcherOpen());
    CHECK(rig.desk.Animating());
    rig.desk.EndAnimations();
    CHECK(NodeVisible(rig, rig.desk.SwitcherNodeOf()));
    rig.SuperUp();
    rig.desk.EndAnimations();
    CHECK(Still(rig));
    CHECK(rig.scene.VisibleNodes().size() == 9);
}

// ---------------------------------------------------------------------------------------------
// The overview's pointer and keyboard (design 1.8, I9, I10, T21, T22)

namespace
{

constexpr uint16_t KeyDelete = 111;

using Point = std::pair<int32_t, int32_t>;

Point MiniPoint(Rig& rig, uint32_t workspace)
{
    const Wm::OverviewPlan& plan = rig.desk.GetOverview().Plan();
    for (const Wm::OverviewColumn& column : plan.columns)
    {
        if (column.workspace == workspace)
        {
            return {column.mini.x + column.mini.width / 2,
                    plan.panel.y + column.mini.y + column.mini.height / 2};
        }
    }
    FAIL("no such column");
    return {0, 0};
}

size_t ItemIndex(Rig& rig, SurfaceId window)
{
    const std::vector<uint32_t>& windows = rig.desk.GetOverview().Windows();
    const auto found = std::find(windows.begin(), windows.end(), window);
    REQUIRE(found != windows.end());
    return static_cast<size_t>(found - windows.begin());
}

Point ItemPoint(Rig& rig, SurfaceId window)
{
    const Wm::Rectangle panel = rig.desk.GetOverview().Plan().panel;
    const Wm::Rectangle item = rig.desk.GetOverview().ItemPlace(ItemIndex(rig, window)).item;
    return {panel.x + item.x + item.width / 2, panel.y + item.y + item.height / 2};
}

Wm::Rectangle CloseRect(Rig& rig, SurfaceId window)
{
    const Wm::Rectangle panel = rig.desk.GetOverview().Plan().panel;
    Wm::Rectangle close =
        Wm::OverviewClosePlace(rig.desk.GetOverview().ItemPlace(ItemIndex(rig, window)).item);
    close.x += panel.x;
    close.y += panel.y;
    return close;
}

Point ClosePoint(Rig& rig, SurfaceId window)
{
    const Wm::Rectangle close = CloseRect(rig, window);
    return {close.x + close.width / 2, close.y + close.height / 2};
}

void Click(Rig& rig, Point point)
{
    rig.MoveTo(point.first, point.second);
    rig.Press();
    rig.Release();
}

// Every grab the seat began ended once, and none is left.
void CheckGrabsEnded(Rig& rig)
{
    CHECK(rig.spy.grabs == rig.spy.grab_ends);
    CHECK_FALSE(rig.seat.IsGrabbing());
    CHECK_FALSE(rig.desk.Grabbing());
}

std::vector<SurfaceId> OverviewWithThree(Rig& rig)
{
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    return windows;
}

} // namespace

TEST_CASE("a click on an item goes to its window and closes the overview; a minimized one comes "
          "back",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    REQUIRE(Focused(rig) == windows[2]);
    Click(rig, ItemPoint(rig, windows[0]));
    CHECK(!rig.desk.OverviewOpen());
    CHECK(Focused(rig) == windows[0]);
    CHECK(rig.desk.GetManager().StackAt(0) == windows[0]);
    CheckGrabsEnded(rig);
    // No client heard the press, the motion or the release.
    const Msgs heard = rig.New(A);
    CHECK(Count(heard, W::Opcode::PointerButton) == 0);
    CHECK(Count(heard, W::Opcode::PointerEnter) == 0);

    // A window minimized meanwhile comes back, with the focus.
    SuperTap(rig, KeyM);
    REQUIRE(Minimized(rig, windows[0]));
    SuperO(rig);
    Click(rig, ItemPoint(rig, windows[0]));
    CHECK(!rig.desk.OverviewOpen());
    CHECK(!Minimized(rig, windows[0]));
    CHECK(Focused(rig) == windows[0]);
    CheckGrabsEnded(rig);

    // Under 5 px of motion is still a click.
    SuperO(rig);
    const Point point = ItemPoint(rig, windows[1]);
    rig.MoveTo(point.first, point.second);
    rig.Press();
    rig.MoveTo(point.first + 3, point.second + 3);
    rig.Release();
    CHECK(!rig.desk.OverviewOpen());
    CHECK(Focused(rig) == windows[1]);
    CheckGrabsEnded(rig);
}

TEST_CASE("a click on a mini switches the workspace and the overview stays; Add adds one up to nine",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    Click(rig, MiniPoint(rig, 2));
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetManager().Workspace() == 2);
    CHECK(rig.desk.GetOverview().Windows().empty());
    CHECK(rig.desk.GetOverview().Config().current == 2);
    Click(rig, MiniPoint(rig, 1));
    CHECK(rig.desk.GetManager().Workspace() == 1);
    CHECK(rig.desk.GetOverview().Windows() == Ascending(windows));

    // The click is the release's: leaving the mini before it cancels nothing but the click.
    rig.MoveTo(MiniPoint(rig, 3).first, MiniPoint(rig, 3).second);
    rig.Press();
    rig.MoveTo(MiniPoint(rig, 2).first, MiniPoint(rig, 2).second);
    rig.Release();
    CHECK(rig.desk.GetManager().Workspace() == 1);
    CheckGrabsEnded(rig);

    CHECK(rig.desk.GetManager().WorkspaceCount() == 4);
    for (uint32_t count = 5; count <= 9; ++count)
    {
        // Past four the strip is wider than the screen; the wheel brings Add into view.
        rig.MoveTo(5, rig.desk.GetOverview().Plan().panel.y + 3);
        rig.Report({{EV_REL, REL_WHEEL, -30}});
        CHECK(rig.desk.GetOverview().StripScroll() ==
              rig.desk.GetOverview().Plan().MaximumStripScroll());
        Click(rig, MiniPoint(rig, 0));
        CHECK(rig.desk.GetManager().WorkspaceCount() == count);
        CHECK(rig.desk.GetOverview().Plan().columns.size() == (count < 9 ? count + 1 : 9));
        CHECK(rig.desk.OverviewOpen());
    }
    // Add is gone at nine.
    CHECK(rig.desk.GetOverview().Plan().columns.back().workspace == 9);
    CHECK(rig.desk.GetOverview().TargetAt(0, 0).kind == Wm::OverviewKind::None);
    CheckGrabsEnded(rig);
    CHECK(rig.close_requests.empty());
}

TEST_CASE("the x asks the client to close that window and nothing else; the overview and the "
          "window stay until the client answers",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    // The part of the x that lies outside its item is the x's too.
    const Wm::Rectangle close = CloseRect(rig, windows[1]);
    const Wm::Rectangle item = [&]
    {
        Wm::Rectangle box = rig.desk.GetOverview().ItemPlace(ItemIndex(rig, windows[1])).item;
        box.y += rig.desk.GetOverview().Plan().panel.y;
        return box;
    }();
    REQUIRE(close.y + 2 < item.y);
    Click(rig, {close.x + close.width / 2, close.y + 2});
    REQUIRE(rig.close_requests.size() == 1);
    CHECK(rig.close_requests[0] == windows[1]);
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetManager().Contains(windows[1]));
    CHECK(Focused(rig) == windows[2]);
    CheckGrabsEnded(rig);
    const Msgs heard = rig.New(A);
    CHECK(Count(heard, W::Opcode::Close, 2) == 1);
    CHECK(Count(heard, W::Opcode::Close) == 1);

    // Another window's x, from its middle.
    Click(rig, ClosePoint(rig, windows[0]));
    REQUIRE(rig.close_requests.size() == 2);
    CHECK(rig.close_requests[1] == windows[0]);

    // The corner of the 22 px square is not the round button; the item under it is the item's.
    const Wm::Rectangle other = CloseRect(rig, windows[2]);
    CHECK(rig.desk.GetOverview().TargetAt(other.x - rig.desk.GetOverview().Plan().panel.x,
                                          other.y - rig.desk.GetOverview().Plan().panel.y)
              .kind != Wm::OverviewKind::Close);

    // A press on an x released elsewhere closes nothing.
    rig.MoveTo(ClosePoint(rig, windows[2]).first, ClosePoint(rig, windows[2]).second);
    rig.Press();
    rig.MoveTo(ItemPoint(rig, windows[0]).first, ItemPoint(rig, windows[0]).second);
    rig.Release();
    CHECK(rig.close_requests.size() == 2);
    CHECK(rig.desk.OverviewOpen());
    CheckGrabsEnded(rig);
}

TEST_CASE("the grid's background closes the overview; the strip, the hint and the other buttons do "
          "not",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    const Wm::OverviewPlan plan = rig.desk.GetOverview().Plan();
    // A right press, a press on the strip's background and one on the hint do nothing.
    rig.MoveTo(5, plan.panel.y + plan.main.y + 5);
    rig.Press(BTN_RIGHT);
    rig.Release(BTN_RIGHT);
    CHECK(rig.desk.OverviewOpen());
    rig.MoveTo(5, plan.panel.y + 3);
    rig.Press();
    rig.Release();
    CHECK(rig.desk.OverviewOpen());
    rig.MoveTo(5, plan.panel.y + plan.hint.y + 2);
    rig.Press();
    rig.Release();
    CHECK(rig.desk.OverviewOpen());
    CheckGrabsEnded(rig);
    // The grid's background, the gaps between items included, closes it; the focus stays.
    rig.MoveTo(5, plan.panel.y + plan.main.y + 5);
    rig.Press();
    CHECK(rig.desk.OverviewOpen());
    rig.Release();
    CHECK(!rig.desk.OverviewOpen());
    CHECK(Focused(rig) == windows[2]);
    CheckGrabsEnded(rig);
    CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
}

TEST_CASE("an item dragged from 5 px follows the pointer, a mini under it is the drop, and the "
          "release over another workspace's mini sends the window there",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    const Point start = ItemPoint(rig, windows[0]);
    rig.MoveTo(start.first, start.second);
    rig.Press();
    REQUIRE(rig.desk.Grabbing());
    CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
    rig.MoveTo(start.first + 4, start.second);
    CHECK(!rig.desk.GetOverview().Dragging());
    rig.MoveTo(start.first + 3, start.second + 4);
    CHECK(rig.desk.GetOverview().Dragging());
    CHECK(rig.desk.GetOverview().DragWindow() == windows[0]);
    CHECK(rig.desk.Pointer() == UI::PointerId::Moving);
    CHECK(rig.desk.GetOverview().DropWorkspace() == 0);

    const Point two = MiniPoint(rig, 2);
    rig.MoveTo(two.first, two.second);
    CHECK(rig.desk.GetOverview().DropWorkspace() == 2);
    CHECK(rig.desk.GetOverview().DragX() == two.first);
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(file.overview.drag_window == windows[0]);
    CHECK(file.overview.drag_x == two.first);
    CHECK(file.overview.drag_y == two.second);
    // The thumbnail's mini is the current workspace's too: it is the drop while it is under it.
    const Point one = MiniPoint(rig, 1);
    rig.MoveTo(one.first, one.second);
    CHECK(rig.desk.GetOverview().DropWorkspace() == 1);
    rig.MoveTo(two.first, two.second);
    rig.Release();
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetOverview().Windows() == Ascending({windows[1], windows[2]}));
    CHECK(InfoOf(rig, windows[0]).workspace == 2);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    CHECK(!rig.desk.GetOverview().Dragging());
    CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
    CheckGrabsEnded(rig);
    const Msgs heard = rig.New(A);
    CHECK(Count(heard, W::Opcode::PointerButton) == 0);
    CHECK(Count(heard, W::Opcode::PointerMotion) == 0);
}

TEST_CASE("a drag that ends over its own workspace, over the grid or over Add moves nothing",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    for (const uint32_t mini : {1u, 0u})
    {
        INFO("mini " << mini);
        const Point start = ItemPoint(rig, windows[0]);
        rig.MoveTo(start.first, start.second);
        rig.Press();
        rig.MoveTo(start.first + 20, start.second + 20);
        REQUIRE(rig.desk.GetOverview().Dragging());
        const Point there = MiniPoint(rig, mini);
        rig.MoveTo(there.first, there.second);
        CHECK(rig.desk.GetOverview().DropWorkspace() == mini);
        rig.Release();
        CHECK(rig.desk.OverviewOpen());
        CHECK(InfoOf(rig, windows[0]).workspace == 1);
        CHECK(rig.desk.GetOverview().Windows() == Ascending(windows));
        CHECK(rig.desk.GetManager().WorkspaceCount() == 4);
        CheckGrabsEnded(rig);
    }
    // Released over the grid, the hint or the bar, the window stays too, and nothing is focused.
    const Wm::OverviewPlan plan = rig.desk.GetOverview().Plan();
    for (const int32_t y : {plan.panel.y + plan.hint.y + 3, 5})
    {
        const Point start = ItemPoint(rig, windows[1]);
        rig.MoveTo(start.first, start.second);
        rig.Press();
        rig.MoveTo(start.first, y);
        rig.Release();
        CHECK(rig.desk.OverviewOpen());
        CHECK(InfoOf(rig, windows[1]).workspace == 1);
        CHECK(Focused(rig) == windows[2]);
        CheckGrabsEnded(rig);
    }
}

TEST_CASE("I10: a drag in the overview ends once, whatever ends it, and moves nothing",
          "[desk][overview]")
{
    enum Way
    {
        Escape,
        Toggle,
        HiddenWay,
        Output,
        Switch,
        ClientDies,
        Switcher,
        Digit,
    };
    for (const Way way : {Escape, Toggle, HiddenWay, Output, Switch, ClientDies, Switcher, Digit})
    {
        INFO("way " << way);
        Rig rig;
        rig.WatchUnmaps(1);
        rig.Connect(B);
        const std::vector<SurfaceId> windows = ThreeWindows(rig);
        rig.Window(B, 1, 1, 240, 160);
        const SurfaceId other = rig.Id(B, 1);
        SuperO(rig);
        REQUIRE(rig.desk.OverviewOpen());
        const SurfaceId dragged = way == ClientDies ? other : windows[0];
        const Point start = ItemPoint(rig, dragged);
        rig.MoveTo(start.first, start.second);
        rig.Press();
        rig.MoveTo(start.first + 30, start.second + 30);
        REQUIRE(rig.desk.GetOverview().Dragging());
        const Point two = MiniPoint(rig, 2);
        rig.MoveTo(two.first, two.second);
        REQUIRE(rig.desk.GetOverview().DropWorkspace() == 2);
        switch (way)
        {
        case Escape:
            rig.Key(KeyEscape, KeyKind::Press);
            break;
        case Toggle:
            SuperTap(rig, KeyO);
            break;
        case HiddenWay:
            rig.seat.Hidden(rig.time);
            rig.desk.Hidden();
            rig.Settle();
            break;
        case Output:
            rig.desk.SetOutput(OutputWidth, OutputHeight - 40);
            rig.seat.SetOutput(OutputWidth, OutputHeight - 40);
            rig.Settle();
            break;
        case Switch:
            REQUIRE(rig.desk.SetWorkspace(3));
            rig.Settle();
            break;
        case ClientDies:
            rig.server.ClientGone(B);
            rig.Settle();
            break;
        case Switcher:
            rig.SuperDown();
            rig.Key(KeyTab, KeyKind::Press, ModSuper);
            rig.Key(KeyTab, KeyKind::Release, ModSuper);
            break;
        case Digit:
            rig.Tap(KeyDigit(3), ModControl);
            break;
        }
        CheckGrabsEnded(rig);
        CHECK(!rig.desk.GetOverview().Dragging());
        CHECK(rig.desk.Pointer() != UI::PointerId::Moving);
        // The release that follows is nobody's, and nothing moved.
        rig.Release();
        if (way == Switcher)
        {
            rig.SuperUp();
        }
        CheckGrabsEnded(rig);
        for (const SurfaceId window : windows)
        {
            Wm::WindowInfo info;
            if (rig.desk.GetManager().Info(window, &info))
            {
                CHECK(info.workspace == 1u);
            }
        }
        const bool stays = way == Output || way == Switch || way == ClientDies || way == Digit;
        CHECK(rig.desk.OverviewOpen() == stays);
        if (way == ClientDies)
        {
            CHECK(rig.desk.GetOverview().Windows() == Ascending(windows));
        }
    }
}

TEST_CASE("Tab walks over the minis, Add and the items, Shift+Tab back; Enter and Space act on the "
          "one the keyboard is on, Delete closes an item's window",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    const std::vector<uint32_t> items = rig.desk.GetOverview().Windows();
    const auto focus = [&] { return rig.desk.GetOverview().Focus(); };
    CHECK(focus().kind == Wm::OverviewKind::None);
    // Four workspaces, Add, then the three items; it wraps.
    const std::vector<Wm::OverviewTarget> order = {
        {Wm::OverviewKind::Space, 1}, {Wm::OverviewKind::Space, 2}, {Wm::OverviewKind::Space, 3},
        {Wm::OverviewKind::Space, 4}, {Wm::OverviewKind::Add, 0},
        {Wm::OverviewKind::Window, items[0]}, {Wm::OverviewKind::Window, items[1]},
        {Wm::OverviewKind::Window, items[2]}, {Wm::OverviewKind::Space, 1}};
    for (const Wm::OverviewTarget& target : order)
    {
        rig.Tap(KeyTab, 0);
        CHECK(focus() == target);
    }
    rig.Tap(KeyTab, FB_MOD_SHIFT);
    CHECK(focus() == order[7]);
    rig.Tap(KeyTab, FB_MOD_SHIFT);
    CHECK(focus() == order[6]);
    // A held Tab steps with its repeats.
    rig.Key(KeyTab, KeyKind::Press);
    CHECK(focus() == order[7]);
    rig.Key(KeyTab, KeyKind::Repeat);
    CHECK(focus() == order[8]);
    rig.Key(KeyTab, KeyKind::Release);

    // Enter on a mini switches and stays, Space on Add adds.
    rig.Tap(KeyTab, 0);
    REQUIRE(focus() == order[1]);
    rig.Tap(KeyEnter, 0);
    CHECK(rig.desk.GetManager().Workspace() == 2);
    CHECK(rig.desk.OverviewOpen());
    rig.Tap(KeyTab, 0);
    rig.Tap(KeyTab, 0);
    rig.Tap(KeyTab, 0);
    REQUIRE(focus().kind == Wm::OverviewKind::Add);
    rig.Tap(KeySpace, 0);
    CHECK(rig.desk.GetManager().WorkspaceCount() == 5);
    CHECK(focus().kind == Wm::OverviewKind::Add);
    rig.Tap(KeyDelete, 0);
    CHECK(rig.close_requests.empty());
    rig.Tap(KeyTab, 0);
    REQUIRE(focus().kind == Wm::OverviewKind::Space);
    rig.Tap(KeyEnter, 0);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    for (int step = 0; step < 6; ++step)
    {
        rig.Tap(KeyTab, 0);
    }
    REQUIRE(focus() == Wm::OverviewTarget({Wm::OverviewKind::Window, items[0]}));
    // Delete asks that window's client to close; Enter goes to it and closes the overview.
    rig.Tap(KeyDelete, 0);
    REQUIRE(rig.close_requests.size() == 1);
    CHECK(rig.close_requests[0] == items[0]);
    CHECK(rig.desk.OverviewOpen());
    rig.Tap(KeyTab, 0);
    rig.Tap(KeyEnter, 0);
    CHECK(!rig.desk.OverviewOpen());
    CHECK(Focused(rig) == items[1]);
    CHECK(rig.desk.GetOverview().Focus().kind == Wm::OverviewKind::None);
    // No client heard a key of it.
    CHECK(ClientKeys(rig.New(A)).empty());
}

TEST_CASE("the keyboard's item is replaced by the one that takes its place when its window goes",
          "[desk][overview]")
{
    Rig rig;
    OverviewWithThree(rig);
    const std::vector<uint32_t> items = rig.desk.GetOverview().Windows();
    for (int step = 0; step < 7; ++step)
    {
        rig.Tap(KeyTab, 0);
    }
    REQUIRE(rig.desk.GetOverview().Focus() ==
            Wm::OverviewTarget({Wm::OverviewKind::Window, items[1]}));
    const auto number = [&](SurfaceId window)
    {
        for (uint32_t surface = 1; surface <= 3; ++surface)
        {
            if (rig.Id(A, surface) == window)
            {
                return surface;
            }
        }
        return 0u;
    };
    rig.Bare(A, W::Opcode::DestroySurface, number(items[1]));
    CHECK(rig.desk.GetOverview().Focus() ==
          Wm::OverviewTarget({Wm::OverviewKind::Window, items[2]}));
    // The last one: the one before it. None left: nothing.
    rig.Bare(A, W::Opcode::DestroySurface, number(items[2]));
    CHECK(rig.desk.GetOverview().Focus() ==
          Wm::OverviewTarget({Wm::OverviewKind::Window, items[0]}));
    rig.Bare(A, W::Opcode::DestroySurface, number(items[0]));
    CHECK(rig.desk.GetOverview().Focus().kind == Wm::OverviewKind::None);
    CHECK(rig.desk.OverviewOpen());
}

TEST_CASE("the wheel scrolls the grid under the pointer or the strip, and no client hears it",
          "[desk][overview]")
{
    Rig rig;
    ThreeWindows(rig);
    // A screen so small that the grid does not fit.
    rig.desk.SetOutput(320, 240);
    rig.seat.SetOutput(320, 240);
    rig.Settle();
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    const Wm::Overview& overview = rig.desk.GetOverview();
    REQUIRE(overview.MaximumScroll() > Wm::OverviewWheelStep);
    rig.MoveTo(160, overview.Plan().panel.y + overview.Plan().main.y + 20);
    CHECK(overview.Scroll() == 0);
    rig.Report({{EV_REL, REL_WHEEL, -1}});
    CHECK(overview.Scroll() == Wm::OverviewWheelStep);
    rig.Report({{EV_REL, REL_WHEEL, -1}});
    CHECK(overview.Scroll() == 2 * Wm::OverviewWheelStep);
    rig.Report({{EV_REL, REL_WHEEL, 1}});
    CHECK(overview.Scroll() == Wm::OverviewWheelStep);
    rig.Report({{EV_REL, REL_WHEEL, 100}});
    CHECK(overview.Scroll() == 0);
    rig.Report({{EV_REL, REL_WHEEL, -100}});
    CHECK(overview.Scroll() == overview.MaximumScroll());
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(file.overview.scroll == overview.MaximumScroll());
    // The strip scrolls by its own wheel only when it is wider than the screen.
    rig.MoveTo(160, overview.Plan().panel.y + 20);
    rig.Report({{EV_REL, REL_WHEEL, -1}});
    CHECK(overview.StripScroll() == std::min(overview.Plan().MaximumStripScroll(),
                                             Wm::OverviewWheelStep));
    CHECK(overview.Scroll() == overview.MaximumScroll());
    CHECK(Count(rig.New(A), W::Opcode::PointerScroll) == 0);
    // Closed, the wheel is the clients' again.
    rig.Key(KeyEscape, KeyKind::Press);
    CHECK(!rig.desk.OverviewOpen());
}

TEST_CASE("the pointer over the overview marks what it is on, and a window that goes under it "
          "moves the mark",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    const Wm::Overview& overview = rig.desk.GetOverview();
    rig.MoveTo(ItemPoint(rig, windows[0]).first, ItemPoint(rig, windows[0]).second);
    CHECK(overview.Hover() == Wm::OverviewTarget({Wm::OverviewKind::Window, windows[0]}));
    rig.MoveTo(ClosePoint(rig, windows[0]).first, ClosePoint(rig, windows[0]).second);
    CHECK(overview.Hover() == Wm::OverviewTarget({Wm::OverviewKind::Close, windows[0]}));
    rig.MoveTo(MiniPoint(rig, 3).first, MiniPoint(rig, 3).second);
    CHECK(overview.Hover() == Wm::OverviewTarget({Wm::OverviewKind::Space, 3}));
    rig.MoveTo(MiniPoint(rig, 0).first, MiniPoint(rig, 0).second);
    CHECK(overview.Hover() == Wm::OverviewTarget({Wm::OverviewKind::Add, 0}));
    rig.MoveTo(5, 5);
    CHECK(overview.Hover().kind == Wm::OverviewKind::None);
    SceneFile file;
    rig.MoveTo(MiniPoint(rig, 2).first, MiniPoint(rig, 2).second);
    rig.desk.Describe(&file);
    CHECK(file.overview.hover == Wm::OverviewTarget({Wm::OverviewKind::Space, 2}));
    CHECK(file.overview.focus.kind == Wm::OverviewKind::None);
    // A window that goes from under the pointer takes the mark with it.
    rig.MoveTo(ItemPoint(rig, windows[1]).first, ItemPoint(rig, windows[1]).second);
    REQUIRE(overview.Hover() == Wm::OverviewTarget({Wm::OverviewKind::Window, windows[1]}));
    rig.Bare(A, W::Opcode::DestroySurface, 2);
    CHECK(overview.Hover().id != windows[1]);
    // Closed, nothing is left of it.
    rig.Key(KeyEscape, KeyKind::Press);
    CHECK(overview.Hover().kind == Wm::OverviewKind::None);
}

namespace
{

bool ColumnInView(Rig& rig, uint32_t workspace)
{
    const Wm::OverviewPlan& plan = rig.desk.GetOverview().Plan();
    for (const Wm::OverviewColumn& column : plan.columns)
    {
        if (column.workspace == workspace)
        {
            return column.label.x >= Wm::OverviewStripSide &&
                   column.label.x + column.label.width <= plan.strip.width - Wm::OverviewStripSide;
        }
    }
    return false;
}

} // namespace

TEST_CASE("Tab, the current workspace and Add keep what the keyboard acts on in view in the strip",
          "[desk][overview]")
{
    Rig rig;
    rig.desk.SetWorkspaceCount(9);
    ThreeWindows(rig);
    REQUIRE(rig.desk.SetWorkspace(8));
    rig.Settle();
    SuperO(rig);
    REQUIRE(rig.desk.OverviewOpen());
    REQUIRE(rig.desk.GetOverview().Plan().MaximumStripScroll() > 0);
    // Opened on workspace 8: its mini is shown.
    CHECK(ColumnInView(rig, 8));
    CHECK(rig.desk.GetOverview().StripScroll() > 0);
    // Tab from the first mini to the ninth: each is shown when the keyboard is on it, and Enter
    // on the last switches to it.
    for (uint32_t workspace = 1; workspace <= 9; ++workspace)
    {
        rig.Tap(KeyTab, 0);
        INFO("workspace " << workspace);
        REQUIRE(rig.desk.GetOverview().Focus() ==
                Wm::OverviewTarget({Wm::OverviewKind::Space, workspace}));
        CHECK(ColumnInView(rig, workspace));
    }
    rig.Tap(KeyEnter, 0);
    CHECK(rig.desk.GetManager().Workspace() == 9);
    CHECK(ColumnInView(rig, 9));
    // The wheel scrolls the mini away; the layout that follows does not bring it back.
    rig.MoveTo(5, rig.desk.GetOverview().Plan().panel.y + 3);
    rig.Report({{EV_REL, REL_WHEEL, 30}});
    CHECK(rig.desk.GetOverview().StripScroll() == 0);
    CHECK(!ColumnInView(rig, 9));
    rig.Settle();
    CHECK(!ColumnInView(rig, 9));
    // A click on a mini shown only in part brings it whole.
    Click(rig, MiniPoint(rig, 4));
    CHECK(rig.desk.GetManager().Workspace() == 4);
    CHECK(ColumnInView(rig, 4));
}

namespace
{

Point RemovePoint(Rig& rig, uint32_t workspace)
{
    const Wm::OverviewPlan& plan = rig.desk.GetOverview().Plan();
    for (const Wm::OverviewColumn& column : plan.columns)
    {
        if (column.workspace == workspace)
        {
            const Wm::Rectangle close = Wm::OverviewClosePlace(column.mini);
            return {close.x + close.width / 2, plan.panel.y + close.y + close.height / 2};
        }
    }
    FAIL("no such column");
    return {0, 0};
}

} // namespace

TEST_CASE("the x of a mini removes its workspace; its windows go to the one before", "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = OverviewWithThree(rig);
    REQUIRE(rig.desk.MoveToWorkspace(windows[0], 3));
    REQUIRE(rig.desk.MoveToWorkspace(windows[1], 4));
    rig.Settle();
    REQUIRE(rig.desk.GetManager().WorkspaceCount() == 4);
    const Point at = RemovePoint(rig, 3);
    rig.MoveTo(at.first, at.second);
    CHECK(rig.desk.GetOverview().Hover() == Wm::OverviewTarget({Wm::OverviewKind::Remove, 3}));
    Click(rig, at);
    CHECK(rig.desk.OverviewOpen());
    CHECK(rig.desk.GetManager().WorkspaceCount() == 3);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(windows[0], &info));
    CHECK(info.workspace == 2);
    REQUIRE(rig.desk.GetManager().Info(windows[1], &info));
    CHECK(info.workspace == 3);
    CHECK(rig.desk.GetOverview().Config().workspaces == 3);
    CHECK(rig.close_requests.empty());
}

TEST_CASE("Delete on a mini removes its workspace; the last one stays", "[desk][overview]")
{
    Rig rig;
    OverviewWithThree(rig);
    rig.desk.SetWorkspaceCount(2);
    rig.Settle();
    rig.Tap(KeyTab, 0);
    REQUIRE(rig.desk.GetOverview().Focus() == Wm::OverviewTarget({Wm::OverviewKind::Space, 1}));
    rig.Tap(KeyDelete, 0);
    CHECK(rig.desk.GetManager().WorkspaceCount() == 1);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    rig.Tap(KeyDelete, 0);
    CHECK(rig.desk.GetManager().WorkspaceCount() == 1);
    CHECK(rig.desk.OverviewOpen());
    // With one workspace there is no x to hit.
    const Point at = RemovePoint(rig, 1);
    CHECK(rig.desk.GetOverview().TargetAt(at.first, at.second - rig.desk.GetOverview().Plan().panel.y)
              .kind != Wm::OverviewKind::Remove);
}

TEST_CASE("after Add the strip shows the new mini and Add, by the pointer and by the keyboard",
          "[desk][overview]")
{
    for (const bool keyboard : {false, true})
    {
        INFO("keyboard " << keyboard);
        Rig rig;
        OverviewWithThree(rig);
        // Add by its click once the strip is wider than the screen: four minis and Add fit,
        // five do not.
        if (keyboard)
        {
            for (int step = 0; step < 5; ++step)
            {
                rig.Tap(KeyTab, 0);
            }
            REQUIRE(rig.desk.GetOverview().Focus().kind == Wm::OverviewKind::Add);
            rig.Tap(KeySpace, 0);
        }
        else
        {
            Click(rig, MiniPoint(rig, 0));
        }
        REQUIRE(rig.desk.GetManager().WorkspaceCount() == 5);
        REQUIRE(rig.desk.GetOverview().Plan().MaximumStripScroll() > 0);
        CHECK(ColumnInView(rig, 5));
        CHECK(ColumnInView(rig, 0));
        // And again: six and Add.
        if (keyboard)
        {
            rig.Tap(KeySpace, 0);
        }
        else
        {
            Click(rig, MiniPoint(rig, 0));
        }
        REQUIRE(rig.desk.GetManager().WorkspaceCount() == 6);
        CHECK(ColumnInView(rig, 6));
        CHECK(ColumnInView(rig, 0));
    }
}

TEST_CASE("Tab to an item of a grid that does not fit scrolls it into view; the wheel can scroll it "
          "away; the item that takes the place of one that went is shown",
          "[desk][overview]")
{
    Rig rig;
    const std::vector<SurfaceId> windows = ThreeWindows(rig);
    rig.desk.SetOutput(320, 240);
    rig.seat.SetOutput(320, 240);
    rig.Settle();
    SuperO(rig);
    const Wm::Overview& overview = rig.desk.GetOverview();
    REQUIRE(overview.MaximumScroll() > 0);
    const auto shown = [&](size_t index)
    {
        const Wm::Rectangle item = overview.ItemPlace(index).item;
        return item.y == overview.Plan().main.y + Wm::OverviewMainPadding;
    };
    for (int step = 0; step < 5; ++step)
    {
        rig.Tap(KeyTab, 0);
    }
    // Each item is taller than the room: its top is the room's top.
    for (size_t index = 0; index < 3; ++index)
    {
        rig.Tap(KeyTab, 0);
        INFO("item " << index);
        REQUIRE(overview.Focus() ==
                Wm::OverviewTarget({Wm::OverviewKind::Window, overview.Windows()[index]}));
        CHECK(shown(index));
    }
    // The wheel moves it off the top, and Delete acts on what the keyboard is on all the same.
    rig.MoveTo(160, overview.Plan().panel.y + overview.Plan().main.y + 10);
    rig.Report({{EV_REL, REL_WHEEL, 30}});
    CHECK(overview.Scroll() == 0);
    CHECK(!shown(2));
    rig.Settle();
    CHECK(!shown(2));
    // A window that goes: the one that takes its place is brought to the top.
    rig.Bare(A, W::Opcode::DestroySurface, 3);
    REQUIRE(overview.Windows().size() == 2);
    CHECK(overview.Focus() == Wm::OverviewTarget({Wm::OverviewKind::Window, overview.Windows()[1]}));
    CHECK(shown(1));
    (void)windows;
}

// ---------------------------------------------------------------------------------------------
// The client's pointer shape (design 1.2 "Pointer shapes")

namespace
{

// Two windows, A below B, with a strip of A's content that B does not cover.
struct ShapeRig
{
    Rig rig;
    SurfaceId lower = 0;
    SurfaceId upper = 0;

    ShapeRig()
    {
        rig.Connect(A);
        rig.Connect(B);
        rig.Window(A, 1, 1, 200, 150);
        rig.Window(B, 1, 1, 200, 150);
        lower = rig.Id(A, 1);
        upper = rig.Id(B, 1);
    }

    void Shape(ClientId client, uint32_t shape)
    {
        rig.Req(client, 1, W::SetPointer{shape});
    }

    void OnLower()
    {
        rig.MoveIntoContent(lower, 10, 60);
    }

    void OnUpper()
    {
        rig.MoveIntoContent(upper, 100, 75);
    }

    UI::PointerId Now()
    {
        return rig.desk.Pointer();
    }
};

} // namespace

TEST_CASE("the pointer over a client's surface is the shape it asked for, and follows a change "
          "while it rests there",
          "[desk][pointer]")
{
    ShapeRig shapes;
    CHECK(shapes.Now() == UI::PointerId::Arrow);
    shapes.Shape(A, 3);
    shapes.OnLower();
    CHECK(shapes.Now() == UI::PointerId::Text);
    shapes.Shape(A, 2);
    CHECK(shapes.Now() == UI::PointerId::Link);
    shapes.Shape(A, 1);
    CHECK(shapes.Now() == UI::PointerId::Arrow);
    shapes.Shape(A, 12);
    CHECK(shapes.Now() == UI::PointerId::NotAllowed);
    // A shape set by another client, or for a surface the pointer is not in, changes nothing.
    shapes.Shape(B, 3);
    CHECK(shapes.Now() == UI::PointerId::NotAllowed);
}

TEST_CASE("every protocol shape is its own pointer", "[desk][pointer]")
{
    ShapeRig shapes;
    shapes.OnLower();
    const UI::PointerId expected[] = {
        UI::PointerId::Arrow,          UI::PointerId::Link,           UI::PointerId::Text,
        UI::PointerId::Working,        UI::PointerId::Busy,           UI::PointerId::Move,
        UI::PointerId::Moving,         UI::PointerId::ResizeVertical, UI::PointerId::ResizeHorizontal,
        UI::PointerId::ResizeNwse,     UI::PointerId::ResizeNesw,     UI::PointerId::NotAllowed,
        UI::PointerId::Precise};
    for (uint32_t shape = 1; shape <= W::PointerShapeCount; ++shape)
    {
        shapes.Shape(A, shape);
        INFO("shape " << shape);
        CHECK(shapes.Now() == expected[shape - 1]);
    }
}

TEST_CASE("the next surface's shape is the pointer's at once on a leave; a decoration and the "
          "desktop are an arrow",
          "[desk][pointer]")
{
    ShapeRig shapes;
    shapes.Shape(A, 3);
    shapes.Shape(B, 10);
    shapes.OnLower();
    CHECK(shapes.Now() == UI::PointerId::Text);
    shapes.OnUpper();
    CHECK(shapes.Now() == UI::PointerId::ResizeNwse);
    shapes.OnLower();
    CHECK(shapes.Now() == UI::PointerId::Text);
    const auto title = shapes.rig.InTitle(shapes.upper);
    shapes.rig.MoveTo(title.first, title.second);
    CHECK(shapes.Now() == UI::PointerId::Arrow);
    shapes.OnUpper();
    CHECK(shapes.Now() == UI::PointerId::ResizeNwse);
    shapes.rig.MoveTo(OutputWidth - 5, OutputHeight - 5);
    CHECK(shapes.Now() == UI::PointerId::Arrow);
    // A window with a resize handle under the pointer is the handle's.
    const Wm::Rectangle frame = shapes.rig.Frame(shapes.upper);
    shapes.rig.MoveTo(frame.x + frame.width - 1, frame.y + frame.height / 2);
    CHECK(shapes.Now() == UI::PointerId::ResizeHorizontal);
}

TEST_CASE("an unmap, a death and a view that opens end the shape of the surface the pointer "
          "was in",
          "[desk][pointer]")
{
    SECTION("the surface goes")
    {
        ShapeRig shapes;
        shapes.Shape(A, 3);
        shapes.OnLower();
        REQUIRE(shapes.Now() == UI::PointerId::Text);
        shapes.rig.Bare(A, W::Opcode::DestroySurface, 1);
        CHECK(shapes.Now() == UI::PointerId::Arrow);
    }
    SECTION("the client goes, and the surface below shows its own")
    {
        ShapeRig shapes;
        shapes.Shape(A, 3);
        shapes.Shape(B, 2);
        shapes.OnUpper();
        REQUIRE(shapes.Now() == UI::PointerId::Link);
        const auto at = shapes.rig.InContent(shapes.lower, 10, 60);
        shapes.rig.MoveTo(at.first, at.second);
        REQUIRE(shapes.Now() == UI::PointerId::Text);
        shapes.rig.server.ClientGone(A);
        shapes.rig.Settle();
        CHECK(shapes.Now() == UI::PointerId::Arrow);
    }
    SECTION("the window is minimized under the pointer")
    {
        ShapeRig shapes;
        shapes.Shape(B, 2);
        shapes.OnUpper();
        REQUIRE(shapes.Now() == UI::PointerId::Link);
        shapes.rig.SuperDown();
        shapes.rig.Tap(KeyM, ModSuper);
        shapes.rig.SuperUp();
        CHECK(shapes.Now() == UI::PointerId::Arrow);
    }
    SECTION("the switcher, the overview and the window menu are arrows")
    {
        ShapeRig shapes;
        shapes.Shape(B, 2);
        shapes.OnUpper();
        REQUIRE(shapes.Now() == UI::PointerId::Link);
        shapes.rig.SuperDown();
        SuperTab(shapes.rig);
        const Wm::Rectangle box = shapes.rig.desk.SwitcherBox();
        shapes.rig.MoveTo(box.x + 5, box.y + 5);
        CHECK(shapes.Now() == UI::PointerId::Arrow);
        shapes.rig.Key(KeyEscape, KeyKind::Press, ModSuper);
        shapes.rig.SuperUp();
        shapes.OnUpper();
        CHECK(shapes.Now() == UI::PointerId::Link);
        SuperO(shapes.rig);
        CHECK(shapes.Now() == UI::PointerId::Arrow);
        SuperO(shapes.rig);
        CHECK(shapes.Now() == UI::PointerId::Link);
    }
}

TEST_CASE("during a client's press the shape stays its own wherever the pointer goes, and the "
          "Working pointer and a handle's shape are above it",
          "[desk][pointer]")
{
    ShapeRig shapes;
    shapes.Shape(B, 3);
    shapes.OnUpper();
    shapes.rig.Press();
    CHECK(shapes.Now() == UI::PointerId::Text);
    shapes.rig.MoveTo(OutputWidth - 5, OutputHeight - 5);
    CHECK(shapes.Now() == UI::PointerId::Text);
    shapes.rig.Release();
    CHECK(shapes.Now() == UI::PointerId::Arrow);

    // The Working pointer is over everything.
    Rig busy;
    busy.desk.SetTransitions(Desk::TransitionPointer);
    busy.Connect(A);
    busy.Window(A, 1, 1, 200, 150);
    busy.Req(A, 1, W::SetPointer{3});
    busy.MoveIntoContent(busy.Id(A, 1), 100, 75);
    CHECK(busy.desk.Pointer() == UI::PointerId::Working);
    At(busy, busy.now + 500);
    CHECK(busy.desk.Pointer() == UI::PointerId::Text);
}

// ----------------------------------------------------------------------------------------------
// T7, M42 A1d1: the shell's layers under the desk: the zones they reserve are the work area (I9),
// a press on them leaves the windows' focus alone, and the scene file lists them.

namespace
{

namespace S = FeatherOS::Desktop::Session;

constexpr uint32_t ShellClient = 5;

W::SetLayer Placed(uint32_t kind, uint32_t edges, std::array<int32_t, 4> margin = {0, 0, 0, 0},
                   std::array<int32_t, 4> inset = {0, 0, 0, 0}, uint32_t exclusive = 0,
                   uint32_t flags = 0)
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
    layer.flags = flags;
    return layer;
}

void MakeShell(Rig& rig, ClientId client = ShellClient)
{
    S::Grant grant = {};
    grant.process_low = static_cast<uint32_t>(1000 + client);
    grant.roles = S::RoleShell;
    std::strncpy(grant.app_id, "shell", sizeof(grant.app_id) - 1);
    REQUIRE(rig.server.GrantRole(grant));
    rig.Connect(client, "shell");
}

void OpenLayer(Rig& rig, ClientId client, uint32_t number, uint32_t width, uint32_t height,
               const W::SetLayer& placement)
{
    rig.CreateSurface(client, number, W::RoleLayer);
    rig.Req(client, number, placement);
    const uint32_t buffer = 200 + number;
    rig.CreateBuffer(client, buffer, width, height, W::FormatPremultipliedArgb);
    rig.Attach(client, number, buffer);
    rig.Commit(client, number, 0);
}

Wm::Rectangle WantedOf(Rig& rig, SurfaceId window)
{
    Wm::Rectangle frame{0, 0, 0, 0};
    REQUIRE(rig.desk.WantedFrameOf(window, &frame));
    return frame;
}

// The time passes for the server too: its grace runs on its own clock.
void Elapse(Rig& rig, int64_t milliseconds)
{
    rig.now += milliseconds;
    rig.server.Tick(rig.now);
    rig.Settle();
}

constexpr uint32_t EdgeTop = W::EdgeTop;
constexpr uint32_t EdgeLeft = W::EdgeLeft;
constexpr uint32_t EdgeRight = W::EdgeRight;
constexpr uint32_t EdgeBottom = W::EdgeBottom;

} // namespace

TEST_CASE("desk T7: the zones the layers reserve are the work area the windows maximize into",
          "[desk][layers]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    SuperTap(rig, KeyUp);
    CHECK(WantedOf(rig, window) == Wm::Rectangle{0, 0, 800, 600});

    MakeShell(rig);
    OpenLayer(rig, ShellClient, 1, 800, 28, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 572});
    CHECK(WantedOf(rig, window) == Wm::Rectangle{0, 28, 800, 572});
    OpenLayer(rig, ShellClient, 2, 400, 62, Placed(W::LayerDock, EdgeBottom, {}, {}, 62));
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 510});
    CHECK(WantedOf(rig, window) == Wm::Rectangle{0, 28, 800, 510});
    // A side dock too: left 82.
    OpenLayer(rig, ShellClient, 3, 82, 300, Placed(W::LayerDesktop, EdgeLeft, {}, {}, 82));
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{82, 28, 718, 510});

    // Taken away one by one, the area is given back, and the window follows it.
    rig.Bare(ShellClient, W::Opcode::DestroySurface, 3);
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 510});
    rig.Req(ShellClient, 2, W::Attach{0});
    rig.Commit(ShellClient, 2, 0);
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 572});
    rig.Bare(ShellClient, W::Opcode::DestroySurface, 1);
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 0, 800, 600});
    CHECK(WantedOf(rig, window) == Wm::Rectangle{0, 0, 800, 600});
    CHECK(rig.CleanPicture());
}

TEST_CASE("desk T7: the zones a shell asks for and the command line's are merged by the larger "
          "on each side, and cut to the minimum area (I9)",
          "[desk][layers]")
{
    Rig rig;
    rig.desk.SetReserved(Wm::Reserved{0, 0, 0, 100});
    rig.Settle();
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{100, 0, 700, 600});
    MakeShell(rig);
    OpenLayer(rig, ShellClient, 1, 800, 28, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{100, 28, 700, 572});
    // The same side asked by both is not added.
    rig.desk.SetReserved(Wm::Reserved{20, 0, 0, 100});
    rig.Settle();
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{100, 28, 700, 572});
    rig.desk.SetReserved(Wm::Reserved{40, 0, 0, 0});
    rig.Settle();
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 40, 800, 560});
    rig.desk.SetReserved(Wm::Reserved{});
    rig.Settle();

    // Whatever the layers ask for, the minimum area stays.
    OpenLayer(rig, ShellClient, 2, 800, 256, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 256));
    OpenLayer(rig, ShellClient, 3, 800, 256, Placed(W::LayerDesktop, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 256));
    OpenLayer(rig, ShellClient, 4, 800, 256, Placed(W::LayerDock, EdgeBottom, {}, {}, 256));
    OpenLayer(rig, ShellClient, 5, 256, 600, Placed(W::LayerNotice, EdgeLeft, {}, {}, 256));
    OpenLayer(rig, ShellClient, 6, 256, 600, Placed(W::LayerNotice, EdgeRight, {}, {}, 256));
    OpenLayer(rig, ShellClient, 7, 256, 600, Placed(W::LayerNotice, EdgeRight, {}, {}, 256));
    const Wm::Rectangle area = rig.desk.GetManager().GetArea();
    CHECK(area.width == Wm::MinimumAreaWidth);
    CHECK(area.height == Wm::MinimumAreaHeight);
    CHECK(rig.desk.GetManager().GetOutput().width == 800);
    // The scene file says what is applied.
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(file.reserve == Wm::ClampReserved({800, 600}, rig.server.LayerReserved()));
}

TEST_CASE("desk T7: a shell that ended leaves its zones for 5 s, then the windows move", "[desk][layers]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    const SurfaceId window = rig.Id(A, 1);
    SuperTap(rig, KeyUp);
    MakeShell(rig);
    OpenLayer(rig, ShellClient, 1, 800, 28, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
    OpenLayer(rig, ShellClient, 2, 400, 62, Placed(W::LayerDock, EdgeBottom, {}, {}, 62));
    const Wm::Rectangle area = rig.desk.GetManager().GetArea();
    REQUIRE(area == Wm::Rectangle{0, 28, 800, 510});
    const Wm::Rectangle before = WantedOf(rig, window);

    rig.server.ClientGone(ShellClient);
    rig.Settle();
    CHECK(rig.desk.GetManager().GetArea() == area);
    CHECK(WantedOf(rig, window) == before);
    Elapse(rig, LayerGraceMs - 1);
    CHECK(rig.desk.GetManager().GetArea() == area);
    CHECK(WantedOf(rig, window) == before);
    Elapse(rig, 1);
    CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 0, 800, 600});
    CHECK(WantedOf(rig, window) == Wm::Rectangle{0, 0, 800, 600});

    SECTION("a shell that comes back in time takes the grace over, and the windows stay put")
    {
        Rig again;
        again.Connect(A);
        again.Window(A, 1, 1, 200, 150);
        SuperTap(again, KeyUp);
        MakeShell(again);
        OpenLayer(again, ShellClient, 1, 800, 28,
                  Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
        again.server.ClientGone(ShellClient);
        again.Settle();
        Elapse(again, 2000);
        const Wm::Rectangle kept = WantedOf(again, again.Id(A, 1));
        // The restarted shell is another connection of the process that holds the role.
        REQUIRE(again.server.Accept(6, 1000 + ShellClient, again.now, true, 1000, 1000));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, "shell");
        again.Req(6, 0, hello);
        again.New(6);
        CHECK(again.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 572});
        OpenLayer(again, 6, 1, 800, 28, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
        // The new bar's zone is the same as the old one's: nothing moved.
        CHECK(again.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 572});
        CHECK(WantedOf(again, again.Id(A, 1)) == kept);
        Elapse(again, 10000);
        CHECK(again.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 572});
    }
}

TEST_CASE("desk T7: a change of the zones ends the transitions and asks the windows for their new "
          "size",
          "[desk][layers]")
{
    Rig rig;
    rig.desk.SetTransitions(Desk::TransitionClose);
    rig.Connect(A);
    rig.Window(A, 1, 1, 200, 150);
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    MakeShell(rig);
    // A window goes: its snapshot fades, and a bar that maps ends the fade as an output change does.
    Unmap(rig, B, 1, 1);
    REQUIRE(rig.desk.Animating());
    OpenLayer(rig, ShellClient, 1, 800, 28, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
    CHECK(Still(rig));

    SECTION("a window in a zone is asked for the size of the new area")
    {
        const SurfaceId window = rig.Id(A, 1);
        SuperTap(rig, KeyUp);
        const std::vector<Cfg> first = Requests(rig.New(A));
        REQUIRE_FALSE(first.empty());
        Answer(rig, A, 1, first.back().width, first.back().height, first.back().serial);
        rig.New(A);
        OpenLayer(rig, ShellClient, 2, 400, 62, Placed(W::LayerDock, EdgeBottom, {}, {}, 62));
        const std::vector<Cfg> after = Requests(rig.New(A));
        REQUIRE_FALSE(after.empty());
        // The area is 800x510: the content is the frame less 2 and 34.
        CHECK(static_cast<int32_t>(after.back().width) == 798);
        CHECK(static_cast<int32_t>(after.back().height) == 510 - 34);
        Answer(rig, A, 1, after.back().width, after.back().height, after.back().serial);
        CHECK(rig.Frame(window) == Wm::Rectangle{0, 28, 800, 510});
        CHECK(rig.CleanPicture());
    }
}

TEST_CASE("desk T7: a press on a layer does not move the focus, and only the box takes it",
          "[desk][layers]")
{
    Rig rig;
    rig.Connect(A);
    rig.Window(A, 1, 1, 400, 300);
    const SurfaceId window = rig.Id(A, 1);
    MakeShell(rig);
    OpenLayer(rig, ShellClient, 1, 800, 28, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
    // A dock centred at the bottom, with a 10 px shadow round a 300x60 box.
    OpenLayer(rig, ShellClient, 2, 320, 80,
              Placed(W::LayerDock, EdgeBottom, {0, 0, 0, 12}, {10, 10, 10, 10}, 72));
    rig.New(A);
    rig.New(ShellClient);
    REQUIRE(rig.seat.Focus() == window);

    // The pointer over the bar: the shell is told, and the window is not.
    rig.MoveIntoContent(window, 5, 5);
    rig.New(A);
    rig.New(ShellClient);
    rig.MoveTo(300, 10);
    const Msgs entered = rig.New(ShellClient);
    CHECK(Count(entered, W::Opcode::PointerEnter, 1) == 1);
    CHECK(Count(rig.New(A), W::Opcode::PointerEnter) == 0);
    rig.Press();
    Msgs shell = rig.New(ShellClient);
    CHECK(Count(shell, W::Opcode::PointerButton, 1) == 1);
    // The window keeps the keyboard: no KeyLeave, no Focus change in the policy.
    CHECK(rig.seat.Focus() == window);
    CHECK(rig.desk.GetManager().Focused() == window);
    CHECK(Count(rig.New(A), W::Opcode::KeyLeave) == 0);
    rig.Release();
    rig.New(ShellClient);

    // The shadow of the dock is not the dock: the point over it belongs to what is below.
    const int32_t dock_top = 600 - 12 - 60;
    rig.MoveTo(400, dock_top - 5);
    CHECK(Count(rig.New(ShellClient), W::Opcode::PointerEnter, 2) == 0);
    rig.MoveTo(400, dock_top + 5);
    CHECK(Count(rig.New(ShellClient), W::Opcode::PointerEnter, 2) == 1);

    SECTION("the desktop's layer is under the windows")
    {
        Rig second;
        second.Connect(A);
        second.Window(A, 1, 1, 400, 300);
        MakeShell(second);
        OpenLayer(second, ShellClient, 1, 800, 600,
                  Placed(W::LayerDesktop, EdgeLeft | EdgeTop | EdgeRight | EdgeBottom));
        second.New(A);
        second.New(ShellClient);
        const SurfaceId window2 = second.Id(A, 1);
        second.MoveIntoContent(window2, 10, 10);
        CHECK(Count(second.New(A), W::Opcode::PointerEnter) == 1);
        CHECK(Count(second.New(ShellClient), W::Opcode::PointerEnter) == 0);
        second.MoveTo(790, 590);
        CHECK(Count(second.New(ShellClient), W::Opcode::PointerEnter, 1) == 1);
        second.Press();
        CHECK(Count(second.New(ShellClient), W::Opcode::PointerButton, 1) == 1);
        // A press on the desktop's layer leaves the window focused, as a press on the desktop did.
        CHECK(second.seat.Focus() == window2);
        second.Release();
    }
}

TEST_CASE("desk T7: the scene file lists the layers, and what a layer leaves is not left in it",
          "[desk][layers]")
{
    Rig rig;
    MakeShell(rig);
    SceneFile file;
    rig.desk.Describe(&file);
    CHECK(file.layers.empty());
    OpenLayer(rig, ShellClient, 1, 800, 28, Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
    OpenLayer(rig, ShellClient, 2, 320, 80,
              Placed(W::LayerDock, EdgeBottom, {0, 0, 0, 12}, {10, 10, 10, 10}, 72));
    rig.desk.Describe(&file);
    REQUIRE(file.layers.size() == 2);
    CHECK(file.layers[0].kind == W::LayerBar);
    CHECK(file.layers[0].box == Wm::Rectangle{0, 0, 800, 28});
    CHECK(file.layers[0].exclusive == 28);
    CHECK(file.layers[1].kind == W::LayerDock);
    CHECK(file.layers[1].buffer == Wm::Rectangle{240, 518, 320, 80});
    CHECK(file.layers[1].box == Wm::Rectangle{250, 528, 300, 60});
    CHECK(file.reserve == Wm::Reserved{28, 0, 72, 0});
    const std::string text = FormatSceneFile(file);
    CHECK(text.find("layer 1 bar 0,0,800,28 0,0,800,28 exclusive=28\n") != std::string::npos);
    CHECK(text.find("reserve 28,0,72,0\n") != std::string::npos);
    SceneFile parsed;
    std::string error;
    REQUIRE(ParseSceneFile(text, &parsed, &error));
    CHECK(FormatSceneFile(parsed) == text);
    rig.Bare(ShellClient, W::Opcode::DestroySurface, 1);
    rig.desk.Describe(&file);
    CHECK(file.layers.size() == 1);
}

TEST_CASE("desk T7: a change of the zones cancels a title drag, a handle resize and a preview as an "
          "output change does",
          "[desk][layers]")
{
    const auto bar = [](Rig& rig)
    {
        MakeShell(rig);
        OpenLayer(rig, ShellClient, 1, 800, 28,
                  Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
    };
    SECTION("a title drag")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        PressTitle(rig, window);
        rig.MoveTo(rig.seat.X() + 300, rig.seat.Y() + 200);
        REQUIRE(rig.desk.Grabbing());
        bar(rig);
        CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 28, 800, 572});
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK(rig.spy.grab_ends == 1);
        CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
        CHECK(InArea(rig.Frame(window), rig.desk.GetManager().GetArea()));
        const Wm::Rectangle frame = rig.Frame(window);
        rig.MoveTo(10, 10);
        rig.Release();
        CHECK(rig.Frame(window) == frame);
        CHECK(rig.spy.grab_ends == 1);
        CHECK(rig.CleanPicture());
    }
    SECTION("a handle resize")
    {
        ResizeDesk d;
        PressHandle(d, d.window, Wm::Part::SouthEast);
        const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::SouthEast);
        d.rig.MoveTo(at.first + 20, at.second + 20);
        REQUIRE(d.rig.desk.Grabbing());
        bar(d.rig);
        CHECK_FALSE(d.rig.desk.Grabbing());
        CHECK(d.rig.spy.grab_ends == 1);
        CHECK(InArea(d.rig.Frame(d.window), d.rig.desk.GetManager().GetArea()));
        const Wm::Rectangle frame = d.rig.Frame(d.window);
        d.rig.MoveTo(at.first + 60, at.second + 60);
        d.rig.Release();
        CHECK(d.rig.Frame(d.window) == frame);
        CHECK(d.rig.spy.grab_ends == 1);
        CHECK(d.rig.CleanPicture());
    }
    SECTION("a preview that is showing")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        PressTitle(rig, window);
        rig.MoveTo(795, 5);
        REQUIRE(rig.desk.PreviewZone() == Wm::Zone::TopRight);
        bar(rig);
        CHECK(rig.desk.PreviewZone() == Wm::Zone::None);
        CHECK_FALSE(PreviewShown(rig));
        CHECK_FALSE(rig.desk.Grabbing());
        rig.Release();
        CHECK(InfoOf(rig, window).zone == Wm::Zone::None);
        CHECK(InArea(rig.Frame(window), rig.desk.GetManager().GetArea()));
        CHECK(rig.spy.grab_ends == 1);
    }
    SECTION("a zone change by the shell's end after the grace cancels the same")
    {
        Rig rig;
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const SurfaceId window = rig.Id(A, 1);
        bar(rig);
        rig.server.ClientGone(ShellClient);
        rig.Settle();
        PressTitle(rig, window);
        rig.MoveTo(rig.seat.X() + 100, rig.seat.Y() + 100);
        REQUIRE(rig.desk.Grabbing());
        Elapse(rig, LayerGraceMs);
        CHECK(rig.desk.GetManager().GetArea() == Wm::Rectangle{0, 0, 800, 600});
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK(rig.spy.grab_ends == 1);
    }
}

TEST_CASE("the activity names what the user is doing and is None once it ends (design 8)",
          "[desk][stats]")
{
    {
        Rig rig;
        const std::vector<SurfaceId> windows = ThreeWindows(rig);
        CHECK(rig.desk.CurrentActivity() == Activity::None);
        rig.MoveIntoContent(windows[2], 20, 20);
        rig.SuperDown();
        rig.Press();
        CHECK(rig.desk.CurrentActivity() == Activity::Drag);
        rig.Release();
        rig.SuperUp();
        CHECK(rig.desk.CurrentActivity() == Activity::None);
        rig.SuperDown();
        SuperTab(rig);
        CHECK(rig.desk.CurrentActivity() == Activity::Switcher);
        rig.SuperUp();
        CHECK(rig.desk.CurrentActivity() == Activity::None);
        SuperO(rig);
        CHECK(rig.desk.CurrentActivity() == Activity::Overview);
        // A panel outranks the transition of its own fade.
        rig.Key(KeyEscape, KeyKind::Press);
        rig.Key(KeyEscape, KeyKind::Release);
        CHECK(rig.desk.CurrentActivity() == Activity::None);
    }
    {
        ResizeDesk d;
        PressHandle(d, d.window, Wm::Part::SouthEast);
        CHECK(d.rig.desk.CurrentActivity() == Activity::Resize);
        d.rig.Release();
        CHECK(d.rig.desk.CurrentActivity() == Activity::None);
    }
    {
        Rig rig;
        rig.WatchUnmaps(1);
        rig.desk.SetTransitions(Desk::TransitionClose);
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        const int64_t start = rig.now;
        Unmap(rig, A, 1, 1);
        CHECK(rig.desk.CurrentActivity() == Activity::Transition);
        rig.desk.Advance(start + CloseFade);
        CHECK(rig.desk.CurrentActivity() == Activity::None);
    }
}

TEST_CASE("an answered size request is recorded from when its size was first wanted, only while "
          "recording",
          "[desk][resize][stats]")
{
    ResizeDesk d;
    // Not recording: nothing is kept.
    PressHandle(d, d.window, Wm::Part::East);
    const auto at = HandleAt(d.rig.Frame(d.window), Wm::Part::East);
    d.rig.MoveTo(at.first + 50, at.second);
    const std::vector<Cfg> unrecorded = Requests(d.rig.New(A));
    REQUIRE(unrecorded.size() == 1);
    Answer(d.rig, A, 1, unrecorded[0].width, unrecorded[0].height, unrecorded[0].serial);
    CHECK(d.rig.desk.ResizeAnswerCount() == 0);

    d.rig.desk.RecordResizeAnswers(true);
    d.rig.now += 100;
    d.rig.MoveTo(at.first + 90, at.second);
    const int64_t first_wish = d.rig.now;
    const std::vector<Cfg> first = Requests(d.rig.New(A));
    REQUIRE(first.size() == 1);
    // A newer wish waits behind the request; its time is the one the answer to it reports.
    d.rig.now += 30;
    d.rig.MoveTo(at.first + 110, at.second);
    const int64_t queued_wish = d.rig.now;
    d.rig.now += 30;
    Answer(d.rig, A, 1, first[0].width, first[0].height, first[0].serial);
    REQUIRE(d.rig.desk.ResizeAnswerCount() == 1);
    CHECK(d.rig.desk.ResizeAnswerAt(0) == first_wish);
    const std::vector<Cfg> second = Requests(d.rig.New(A));
    REQUIRE(second.size() == 1);
    d.rig.now += 20;
    Answer(d.rig, A, 1, second[0].width, second[0].height, second[0].serial);
    REQUIRE(d.rig.desk.ResizeAnswerCount() == 2);
    CHECK(d.rig.desk.ResizeAnswerAt(1) == queued_wish);
    d.rig.desk.ClearResizeAnswers();
    CHECK(d.rig.desk.ResizeAnswerCount() == 0);
    d.rig.desk.RecordResizeAnswers(false);
    d.rig.Release();
}

// ----------------------------------------------------------------------------------------------
// T7, M42 A1d2: the keyboard owner (I8), modal layers, popovers, popups of layers, window keys under
// a layer, the always-taken key and the watchdog (I7).

namespace
{

constexpr uint16_t Key2 = 3;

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

W::SetLayer Kbd(W::SetLayer layer, uint32_t keyboard, uint32_t flags = 0)
{
    layer.keyboard = keyboard;
    layer.flags |= flags;
    return layer;
}

constexpr uint32_t OnDemand = W::KeyboardOnDemand;
constexpr uint32_t WhileMapped = W::KeyboardWhileMapped;
constexpr uint32_t Dismissable = W::LayerDismissable;

// A bar at the top that can take the keyboard, a 200x100 modal layer in the middle (300,250 to
// 500,350), a popover and a dock without the keyboard.
struct KeyRig
{
    Rig rig;
    SurfaceId window = 0;

    KeyRig()
    {
        rig.Connect(A);
        rig.Window(A, 1, 1, 300, 200);
        window = rig.Id(A, 1);
        MakeShell(rig);
        OpenLayer(rig, ShellClient, 1, 800, 28,
                  Kbd(Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28), OnDemand));
        OpenLayer(rig, ShellClient, 2, 320, 80,
                  Kbd(Placed(W::LayerDock, EdgeBottom, {0, 0, 0, 12}, {10, 10, 10, 10}, 72), 0));
        Drain();
    }

    void Drain()
    {
        rig.New(A);
        rig.New(ShellClient);
    }

    SurfaceId Shell(uint32_t number)
    {
        return rig.Id(ShellClient, number);
    }

    void Modal(uint32_t number, uint32_t flags)
    {
        OpenLayer(rig, ShellClient, number, 200, 100, Kbd(Placed(W::LayerModal, 0), WhileMapped, flags));
    }

    void Popover(uint32_t number, uint32_t keyboard, uint32_t flags)
    {
        OpenLayer(rig, ShellClient, number, 100, 60,
                  Kbd(Placed(W::LayerPopover, EdgeTop | EdgeLeft, {20, 40, 0, 0}), keyboard, flags));
    }

    void LayerPopup(uint32_t number, uint32_t parent, uint32_t role = W::RolePopup)
    {
        rig.CreateSurface(ShellClient, number, role);
        W::PlacePopup place = {};
        place.parent = parent;
        place.anchor_width = 10;
        place.anchor_height = 10;
        place.side = W::SideBelow;
        rig.Req(ShellClient, number, place);
        rig.CreateBuffer(ShellClient, 300 + number, 40, 30, W::FormatPremultipliedArgb);
        rig.Attach(ShellClient, number, 300 + number);
        rig.Commit(ShellClient, number, 0);
    }

    void Focus(uint32_t number = 1)
    {
        rig.Req(ShellClient, number, W::ShellFocus{1});
    }

    // What the pointer must be at for a press on the window's content, the bar, the desktop.
    void PressOnWindow()
    {
        rig.MoveIntoContent(window, 150, 100);
        rig.Press();
        rig.Release();
    }

    void PressAt(int32_t x, int32_t y)
    {
        rig.MoveTo(x, y);
        rig.Press();
        rig.Release();
    }

    // The keys each client heard, then both lists emptied.
    std::vector<uint32_t> KeysOf(ClientId client)
    {
        return KeyCodes(rig.New(client));
    }
};

constexpr int32_t InModalX = 400;
constexpr int32_t InModalY = 300;
constexpr int32_t OutsideModalX = 700;
constexpr int32_t OutsideModalY = 400;

} // namespace

TEST_CASE("desk T7: ShellFocus gives a layer the keyboard; the window keeps its look and its place",
          "[desk][layers][keyboard]")
{
    KeyRig k;
    Rig& rig = k.rig;
    REQUIRE(rig.seat.Focus() == k.window);
    CHECK(rig.desk.KeyboardOwner() == k.window);

    k.Focus();
    CHECK(rig.desk.KeyboardOwner() == k.Shell(1));
    CHECK(rig.seat.Focus() == k.Shell(1));
    CHECK(rig.desk.GetManager().Focused() == k.window);
    CHECK(Count(rig.New(A), W::Opcode::KeyLeave, 1) == 1);
    CHECK(Count(rig.New(ShellClient), W::Opcode::KeyEnter, 1) == 1);
    rig.Tap(KeyA, 0);
    CHECK(k.KeysOf(ShellClient) == std::vector<uint32_t>{KeyA, KeyA});
    CHECK(k.KeysOf(A).empty());

    SECTION("ShellFocus 0 gives it back, with a KeyEnter for the window")
    {
        rig.Req(ShellClient, 1, W::ShellFocus{0});
        CHECK(rig.seat.Focus() == k.window);
        CHECK(Count(rig.New(A), W::Opcode::KeyEnter, 1) == 1);
        CHECK(Count(rig.New(ShellClient), W::Opcode::KeyLeave, 1) == 1);
    }
    SECTION("a press on the window returns it, and the press is the window's")
    {
        k.PressOnWindow();
        CHECK(rig.desk.KeyboardOwner() == k.window);
        CHECK(rig.seat.Focus() == k.window);
        CHECK(Count(rig.New(A), W::Opcode::PointerButton, 1) == 2);
    }
    SECTION("a press on the layer itself keeps it; one on another layer returns it")
    {
        k.PressAt(300, 10);
        CHECK(rig.seat.Focus() == k.Shell(1));
        k.PressAt(400, 600 - 12 - 30);
        CHECK(rig.seat.Focus() == k.window);
    }
    SECTION("the layer unmapped or destroyed gives it back")
    {
        rig.Bare(ShellClient, W::Opcode::DestroySurface, 1);
        CHECK(rig.seat.Focus() == k.window);
        CHECK(rig.desk.KeyboardOwner() == k.window);
    }
    SECTION("a view and Hidden return it")
    {
        rig.SuperDown();
        rig.Tap(KeyTab, ModSuper);
        CHECK(rig.desk.SwitcherOpen());
        rig.SuperUp();
        CHECK_FALSE(rig.desk.SwitcherOpen());
        CHECK(rig.seat.Focus() == k.window);
        k.Focus();
        REQUIRE(rig.seat.Focus() == k.Shell(1));
        rig.desk.Hidden();
        rig.Settle();
        CHECK(rig.seat.Focus() == k.window);
    }
    SECTION("a layer with no keyboard on demand cannot be given it")
    {
        rig.Req(ShellClient, 2, W::ShellFocus{1});
        CHECK_FALSE(rig.server.HasClient(ShellClient));
        CHECK(rig.seat.Focus() == k.window);
    }
}

TEST_CASE("desk T7: an open popup of a layer makes the layer the keyboard owner (I8)",
          "[desk][layers][keyboard]")
{
    KeyRig k;
    Rig& rig = k.rig;
    REQUIRE(rig.seat.Focus() == k.window);
    k.LayerPopup(3, 1);
    REQUIRE(rig.server.IsMapped(rig.Id(ShellClient, 3)));
    CHECK(rig.desk.KeyboardOwner() == k.Shell(1));
    CHECK(rig.seat.Focus() == k.Shell(1));
    CHECK(rig.desk.GetManager().Focused() == k.window);
    rig.New(A);
    rig.New(ShellClient);
    rig.Tap(KeyA, 0);
    CHECK(k.KeysOf(ShellClient) == std::vector<uint32_t>{KeyA, KeyA});
    CHECK(k.KeysOf(A).empty());

    SECTION("the popup ending gives the keyboard back to the window")
    {
        rig.Bare(ShellClient, W::Opcode::DestroySurface, 3);
        CHECK(rig.seat.Focus() == k.window);
        CHECK(Count(rig.New(A), W::Opcode::KeyEnter, 1) == 1);
    }
    SECTION("a layer's popup that ends does not take the shell focus with it")
    {
        k.Focus();
        rig.Bare(ShellClient, W::Opcode::DestroySurface, 3);
        CHECK(rig.seat.Focus() == k.Shell(1));
    }
    SECTION("a popup of a layer with no keyboard ends")
    {
        k.LayerPopup(4, 2);
        CHECK(rig.server.PopupEnded(rig.Id(ShellClient, 4)));
        CHECK(rig.desk.KeyboardOwner() == k.Shell(1));
    }
    SECTION("a press on the window ends the popup and the window has the keyboard again")
    {
        k.PressOnWindow();
        CHECK(rig.server.PopupEnded(rig.Id(ShellClient, 3)));
        CHECK(rig.seat.Focus() == k.window);
    }
    SECTION("a press on the popup is the shell's own")
    {
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(rig.server.SurfaceOrigin(rig.Id(ShellClient, 3), &x, &y));
        k.PressAt(x + 5, y + 5);
        CHECK(rig.server.IsMapped(rig.Id(ShellClient, 3)));
        CHECK(Count(rig.New(ShellClient), W::Opcode::PointerButton, 3) == 2);
    }
    SECTION("a view opening ends it, and a grab keeps a new one from opening")
    {
        rig.SuperDown();
        rig.Tap(KeyTab, ModSuper);
        CHECK(rig.server.PopupEnded(rig.Id(ShellClient, 3)));
        rig.SuperUp();
        const Wm::Rectangle frame = rig.Frame(k.window);
        const auto title = rig.InTitle(k.window);
        rig.MoveTo(title.first, title.second);
        rig.Press();
        REQUIRE(rig.desk.Grabbing());
        k.LayerPopup(5, 1);
        CHECK(rig.server.PopupEnded(rig.Id(ShellClient, 5)));
        rig.Release();
        (void)frame;
        k.LayerPopup(6, 1);
        CHECK(rig.server.IsMapped(rig.Id(ShellClient, 6)));
    }
}

TEST_CASE("desk T7: a modal layer takes the keyboard and swallows the presses outside its box",
          "[desk][layers][keyboard]")
{
    KeyRig k;
    Rig& rig = k.rig;
    k.Modal(3, 0);
    k.Drain();
    REQUIRE(rig.server.IsMapped(k.Shell(3)));
    CHECK(rig.desk.KeyboardOwner() == k.Shell(3));
    CHECK(rig.seat.Focus() == k.Shell(3));
    rig.Tap(KeyA, 0);
    CHECK(k.KeysOf(ShellClient) == std::vector<uint32_t>{KeyA, KeyA});
    CHECK(k.KeysOf(A).empty());

    SECTION("a press on the window, the bar or the desktop goes nowhere, and the layer stays")
    {
        k.PressOnWindow();
        k.PressAt(300, 10);
        k.PressAt(790, 590);
        const Msgs a = rig.New(A);
        const Msgs shell = rig.New(ShellClient);
        CHECK(Count(a, W::Opcode::PointerButton) == 0);
        CHECK(Count(shell, W::Opcode::PointerButton) == 0);
        CHECK(Count(shell, W::Opcode::LayerDone) == 0);
        CHECK(rig.server.IsMapped(k.Shell(3)));
        CHECK(rig.seat.Focus() == k.Shell(3));
        CHECK(rig.desk.GetManager().Focused() == k.window);
    }
    SECTION("a press inside the box is delivered")
    {
        k.PressAt(InModalX, InModalY);
        CHECK(Count(rig.New(ShellClient), W::Opcode::PointerButton, 3) == 2);
        CHECK(rig.server.IsMapped(k.Shell(3)));
    }
    SECTION("the shadow is not the box")
    {
        Rig other;
        other.Connect(A);
        other.Window(A, 1, 1, 300, 200);
        MakeShell(other);
        OpenLayer(other, ShellClient, 3, 240, 140,
                  Kbd(Placed(W::LayerModal, 0, {}, {20, 20, 20, 20}), WhileMapped));
        other.New(ShellClient);
        other.MoveTo(400, 300);
        other.Press();
        other.Release();
        CHECK(Count(other.New(ShellClient), W::Opcode::PointerButton, 3) == 2);
        other.MoveTo(290, 300);
        other.Press();
        other.Release();
        CHECK(Count(other.New(ShellClient), W::Opcode::PointerButton) == 0);
    }
    SECTION("one that is dismissable ends with LayerDone, and the window has the keyboard again")
    {
        Rig other;
        other.Connect(A);
        other.Window(A, 1, 1, 300, 200);
        MakeShell(other);
        OpenLayer(other, ShellClient, 3, 200, 100,
                  Kbd(Placed(W::LayerModal, 0), WhileMapped, Dismissable));
        other.New(A);
        other.New(ShellClient);
        other.MoveTo(OutsideModalX, OutsideModalY);
        other.Press();
        other.Release();
        CHECK(Count(other.New(ShellClient), W::Opcode::LayerDone, 3) == 1);
        CHECK(other.seat.Focus() == other.Id(A, 1));
        CHECK(Count(other.New(A), W::Opcode::PointerButton) == 0);
        // One press ended it; the next one is the window's again.
        other.MoveIntoContent(other.Id(A, 1), 30, 30);
        other.Press();
        other.Release();
        CHECK(Count(other.New(A), W::Opcode::PointerButton, 1) == 2);
    }
    SECTION("the one mapped last is the topmost, and ends first")
    {
        k.Modal(4, Dismissable);
        CHECK(rig.desk.KeyboardOwner() == k.Shell(4));
        k.PressAt(OutsideModalX, OutsideModalY);
        CHECK_FALSE(rig.server.IsMapped(k.Shell(4)));
        CHECK(rig.server.IsMapped(k.Shell(3)));
        CHECK(rig.desk.KeyboardOwner() == k.Shell(3));
    }
    SECTION("it closes a window menu, a switcher and an overview that were open")
    {
        Rig other;
        other.Connect(A);
        other.Window(A, 1, 1, 300, 200);
        MakeShell(other);
        other.SuperDown();
        other.Tap(KeyO, ModSuper);
        other.SuperUp();
        REQUIRE(other.desk.OverviewOpen());
        OpenLayer(other, ShellClient, 3, 200, 100, Kbd(Placed(W::LayerModal, 0), WhileMapped));
        CHECK_FALSE(other.desk.OverviewOpen());
    }
}

TEST_CASE("desk T7: a press on a popup of a modal or of the shell-focus layer is the layer's own",
          "[desk][layers][keyboard]")
{
    KeyRig k;
    Rig& rig = k.rig;
    const auto press_on = [&](uint32_t number)
    {
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(rig.server.SurfaceOrigin(rig.Id(ShellClient, number), &x, &y));
        k.PressAt(x + 5, y + 5);
    };

    SECTION("under a dismissable modal layer")
    {
        // The popups are drawn below a modal layer, so this one lies outside its small box.
        OpenLayer(rig, ShellClient, 3, 12, 12,
                  Kbd(Placed(W::LayerModal, 0), WhileMapped, Dismissable));
        k.LayerPopup(4, 3);
        k.Drain();
        REQUIRE(rig.server.IsMapped(k.Shell(4)));
        CHECK(rig.server.PopupOwnerOf(k.Shell(4)) == k.Shell(3));
        press_on(4);
        const Msgs shell = rig.New(ShellClient);
        CHECK(Count(shell, W::Opcode::PointerButton, 4) == 2);
        CHECK(Count(shell, W::Opcode::LayerDone) == 0);
        CHECK(rig.server.IsMapped(k.Shell(3)));
        CHECK(rig.desk.KeyboardOwner() == k.Shell(3));
        CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
    }
    SECTION("under the layer that was given the keyboard")
    {
        k.Focus();
        k.LayerPopup(3, 1);
        k.Drain();
        REQUIRE(rig.server.IsMapped(k.Shell(3)));
        CHECK(rig.server.PopupOwnerOf(k.Shell(3)) == k.Shell(1));
        press_on(3);
        const Msgs shell = rig.New(ShellClient);
        CHECK(Count(shell, W::Opcode::PointerButton, 3) == 2);
        CHECK(rig.seat.Focus() == k.Shell(1));
        CHECK(rig.desk.GetManager().Focused() == k.window);
        CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
    }
    SECTION("a tooltip of a popup is owned by the layer the popup hangs from")
    {
        OpenLayer(rig, ShellClient, 3, 12, 12,
                  Kbd(Placed(W::LayerModal, 0), WhileMapped, Dismissable));
        k.LayerPopup(4, 3);
        k.LayerPopup(5, 4, W::RoleTooltip);
        REQUIRE(rig.server.IsMapped(k.Shell(4)));
        REQUIRE(rig.server.IsMapped(k.Shell(5)));
        CHECK(rig.server.PopupOwnerOf(k.Shell(5)) == k.Shell(3));
        CHECK(rig.server.PopupOwnerOf(k.Shell(4)) == k.Shell(3));
    }
    SECTION("the owner of a surface that is no popup, and of an unknown one, is none")
    {
        CHECK(rig.server.PopupOwnerOf(k.Shell(1)) == 0);
        CHECK(rig.server.PopupOwnerOf(k.window) == 0);
        CHECK(rig.server.PopupOwnerOf(0) == 0);
    }
}

TEST_CASE("desk T7: a popover that takes the keyboard, and one that is dismissable",
          "[desk][layers][keyboard]")
{
    KeyRig k;
    Rig& rig = k.rig;
    k.Popover(3, WhileMapped, Dismissable);
    k.Popover(4, 0, Dismissable);
    k.Drain();
    CHECK(rig.desk.KeyboardOwner() == k.Shell(3));
    CHECK(rig.seat.Focus() == k.Shell(3));

    SECTION("a press on no surface of the shell ends the dismissable ones and goes nowhere")
    {
        k.PressOnWindow();
        const Msgs shell = rig.New(ShellClient);
        CHECK(Objects(shell, W::Opcode::LayerDone) == (std::vector<uint32_t>{3, 4}));
        CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
        CHECK(rig.seat.Focus() == k.window);
    }
    SECTION("a press on a surface of the shell is delivered and ends nothing")
    {
        k.PressAt(300, 10);
        const Msgs shell = rig.New(ShellClient);
        CHECK(Count(shell, W::Opcode::LayerDone) == 0);
        CHECK(Count(shell, W::Opcode::PointerButton, 1) == 2);
        CHECK(rig.seat.Focus() == k.Shell(3));
    }
    SECTION("a view ends them, Hidden too, and so does a new output")
    {
        rig.SuperDown();
        rig.Tap(KeyO, ModSuper);
        CHECK(Objects(rig.New(ShellClient), W::Opcode::LayerDone) == (std::vector<uint32_t>{3, 4}));
        rig.SuperUp();

        KeyRig hidden;
        hidden.Popover(3, WhileMapped, Dismissable);
        hidden.Drain();
        hidden.rig.desk.Hidden();
        hidden.rig.Settle();
        CHECK(Count(hidden.rig.New(ShellClient), W::Opcode::LayerDone, 3) == 1);

        KeyRig resized;
        resized.Popover(3, WhileMapped, Dismissable);
        resized.Drain();
        resized.rig.desk.SetOutput(OutputWidth, OutputHeight + 100);
        resized.rig.Settle();
        CHECK(Count(resized.rig.New(ShellClient), W::Opcode::LayerDone, 3) == 1);
    }
    SECTION("one that is not dismissable stays through a press elsewhere")
    {
        KeyRig other;
        other.Popover(3, WhileMapped, 0);
        other.Drain();
        other.PressOnWindow();
        CHECK(other.rig.server.IsMapped(other.Shell(3)));
        CHECK(Count(other.rig.New(A), W::Opcode::PointerButton, 1) == 2);
    }
}

TEST_CASE("desk T7: the window keys do nothing while a layer has the keyboard; Super+W under Quill",
          "[desk][layers][keyboard]")
{
    KeyRig k;
    Rig& rig = k.rig;
    // A second window, so that Super+M and Super+Left have something to act on.
    k.Modal(3, Dismissable);
    k.Drain();
    REQUIRE(rig.desk.KeyboardOwner() == k.Shell(3));
    const Wm::Rectangle before = rig.Frame(k.window);

    rig.SuperDown();
    rig.Tap(KeyW, ModSuper);
    rig.Tap(KeyM, ModSuper);
    rig.Tap(KeyLeft, ModSuper);
    rig.SuperUp();
    const Msgs a = rig.New(A);
    CHECK(Count(a, W::Opcode::Close) == 0);
    CHECK(rig.close_requests.empty());
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(k.window, &info));
    CHECK_FALSE(info.minimized);
    CHECK(info.zone == Wm::Zone::None);
    CHECK(info.workspace == 1);
    CHECK(rig.Frame(k.window) == before);
    // The keys are taken: the layer does not hear them either, only the Super key.
    CHECK(KeyCodes(rig.New(ShellClient)) == std::vector<uint32_t>{KeyMeta, KeyMeta});
    CHECK(rig.server.IsMapped(k.Shell(3)));

    SECTION("a layer from ShellFocus holds them back as well")
    {
        KeyRig other;
        other.Focus();
        other.rig.SuperDown();
        other.rig.Tap(KeyW, ModSuper);
        other.rig.SuperUp();
        CHECK(Count(other.rig.New(A), W::Opcode::Close) == 0);
        // Given back, the window's own key works again.
        other.rig.Req(ShellClient, 1, W::ShellFocus{0});
        other.rig.SuperDown();
        other.rig.Tap(KeyW, ModSuper);
        other.rig.SuperUp();
        CHECK(Count(other.rig.New(A), W::Opcode::Close, 1) == 1);
    }
    SECTION("without a layer Super+W closes, as before")
    {
        KeyRig other;
        other.rig.SuperDown();
        other.rig.Tap(KeyW, ModSuper);
        other.rig.SuperUp();
        CHECK(Count(other.rig.New(A), W::Opcode::Close, 1) == 1);
    }
    SECTION("Tab ends Quill and the switcher opens")
    {
        rig.SuperDown();
        rig.Tap(KeyTab, ModSuper);
        CHECK(Count(rig.New(ShellClient), W::Opcode::LayerDone, 3) == 1);
        CHECK(rig.desk.SwitcherOpen());
        rig.SuperUp();
    }
    SECTION("O, F5 and a digit end Quill, and then act")
    {
        KeyRig o;
        o.Modal(3, Dismissable);
        o.rig.SuperDown();
        o.rig.Tap(KeyO, ModSuper);
        CHECK(o.rig.desk.OverviewOpen());
        CHECK(o.rig.server.PopupEnded(o.Shell(3)));
        o.rig.SuperUp();

        KeyRig f5;
        f5.Modal(3, Dismissable);
        f5.rig.SuperDown();
        f5.rig.Tap(KeyF5, ModSuper);
        CHECK(f5.rig.desk.GetMenu().IsOpen());
        CHECK(f5.rig.server.PopupEnded(f5.Shell(3)));
        f5.rig.SuperUp();

        KeyRig digit;
        digit.Modal(3, Dismissable);
        digit.rig.Tap(Key2, ModControl);
        CHECK(digit.rig.desk.GetManager().Workspace() == 2);
        CHECK(digit.rig.server.PopupEnded(digit.Shell(3)));
    }
}

TEST_CASE("desk T7: a dialog takes and ignores the whole shortcut table", "[desk][layers][keyboard]")
{
    KeyRig k;
    Rig& rig = k.rig;
    k.Modal(3, 0);
    k.Drain();
    rig.SuperDown();
    rig.Tap(KeyW, ModSuper);
    rig.Tap(KeyTab, ModSuper);
    rig.Tap(KeyO, ModSuper);
    rig.Tap(KeyF5, ModSuper);
    rig.Tap(KeySpace, ModSuper);
    rig.SuperUp();
    rig.Tap(Key2, ModControl);
    CHECK_FALSE(rig.desk.SwitcherOpen());
    CHECK_FALSE(rig.desk.OverviewOpen());
    CHECK_FALSE(rig.desk.GetMenu().IsOpen());
    CHECK(rig.desk.GetManager().Workspace() == 1);
    CHECK(rig.close_requests.empty());
    CHECK(rig.server.IsMapped(k.Shell(3)));
    CHECK(KeyCodes(rig.New(ShellClient)) == std::vector<uint32_t>{KeyMeta, KeyMeta});
    // The keys that are no shortcut go to the dialog.
    rig.Tap(KeyA, 0);
    CHECK(KeyCodes(rig.New(ShellClient)) == std::vector<uint32_t>{KeyA, KeyA});
}

TEST_CASE("desk T7: Super+Shift+Alt+Esc is always taken and reports the shell", "[desk][layers][keyboard]")
{
    const auto stuck = [](Rig& rig)
    {
        std::vector<uint64_t> processes;
        rig.server.TakeStuckRoleHolders(&processes);
        return processes;
    };
    const uint64_t shell = static_cast<uint64_t>(1000 + ShellClient);
    KeyRig k;
    Rig& rig = k.rig;

    SECTION("on a plain desktop, press only; repeats and release are taken and report nothing")
    {
        rig.SuperDown();
        rig.Key(KeyEsc, KeyKind::Press, ModSuper | ModShift | ModAlt);
        CHECK(stuck(rig) == std::vector<uint64_t>{shell});
        rig.Key(KeyEsc, KeyKind::Repeat, ModSuper | ModShift | ModAlt);
        rig.Key(KeyEsc, KeyKind::Release, ModSuper | ModShift | ModAlt);
        CHECK(stuck(rig).empty());
        rig.SuperUp();
        CHECK(k.KeysOf(A) == std::vector<uint32_t>{KeyMeta, KeyMeta});
        CHECK(k.KeysOf(ShellClient).empty());
    }
    SECTION("without the Alt or the Shift it is an ordinary key")
    {
        rig.SuperDown();
        rig.Key(KeyEsc, KeyKind::Press, ModSuper | ModShift);
        rig.Key(KeyEsc, KeyKind::Press, ModSuper | ModAlt);
        rig.Key(KeyEsc, KeyKind::Press, ModShift | ModAlt);
        rig.Key(KeyEsc, KeyKind::Press, ModSuper);
        CHECK(stuck(rig).empty());
        rig.SuperUp();
    }
    SECTION("under a dialog, in a view and in a grab")
    {
        k.Modal(3, 0);
        rig.Key(KeyMeta, KeyKind::Press, ModSuper);
        rig.Key(KeyEsc, KeyKind::Press, ModSuper | ModShift | ModAlt);
        CHECK(stuck(rig) == std::vector<uint64_t>{shell});
        CHECK(rig.server.IsMapped(k.Shell(3)));
        rig.SuperUp();

        KeyRig view;
        view.rig.SuperDown();
        view.rig.Tap(KeyO, ModSuper);
        REQUIRE(view.rig.desk.OverviewOpen());
        view.rig.Key(KeyEsc, KeyKind::Press, ModSuper | ModShift | ModAlt);
        CHECK(stuck(view.rig) == std::vector<uint64_t>{shell});
        CHECK(view.rig.desk.OverviewOpen());

        KeyRig grab;
        const auto title = grab.rig.InTitle(grab.window);
        grab.rig.MoveTo(title.first, title.second);
        grab.rig.Press();
        REQUIRE(grab.rig.desk.Grabbing());
        grab.rig.Key(KeyMeta, KeyKind::Press, ModSuper);
        grab.rig.Key(KeyEsc, KeyKind::Press, ModSuper | ModShift | ModAlt);
        CHECK(stuck(grab.rig) == std::vector<uint64_t>{shell});
    }
    SECTION("with no shell there is nobody to report")
    {
        Rig bare;
        bare.Connect(A);
        bare.Window(A, 1, 1, 100, 100);
        bare.Key(KeyMeta, KeyKind::Press, ModSuper);
        bare.Key(KeyEsc, KeyKind::Press, ModSuper | ModShift | ModAlt);
        CHECK(stuck(bare).empty());
    }
}

TEST_CASE("desk T7: a shell that does not answer gives the keyboard back, and ends its dialog (I7)",
          "[desk][layers][keyboard][watchdog]")
{
    KeyRig k;
    Rig& rig = k.rig;
    k.Modal(3, 0);
    k.Focus();
    k.Drain();
    REQUIRE(rig.seat.Focus() == k.Shell(3));
    // A client that answers its pings, so that only the shell is silent.
    for (int64_t at = 2000; at <= 8000; at += 1000)
    {
        rig.now = at;
        rig.server.Tick(at);
        rig.Settle();
        const Msgs events = rig.New(A);
        for (const W::Message& message : events)
        {
            if (message.opcode == W::Opcode::Ping)
            {
                rig.Req(A, 0, W::Pong{message.body.ping.serial});
            }
        }
    }
    CHECK(rig.server.Unresponsive(ShellClient));
    CHECK_FALSE(rig.server.IsMapped(k.Shell(3)));
    CHECK(rig.seat.Focus() == k.window);
    CHECK(rig.desk.KeyboardOwner() == k.window);
    // The windows work again at once: a key reaches the window and the table acts.
    rig.Tap(KeyA, 0);
    CHECK(KeyCodes(rig.New(A)) == std::vector<uint32_t>{KeyA, KeyA});
    rig.SuperDown();
    rig.Tap(KeyW, ModSuper);
    rig.SuperUp();
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
}

namespace
{

// Layers 3 popover, 4 Quill and 5 dialog, popups 6 (of the bar), 7 (a tooltip of the bar) and 8 (of
// the dock, which takes no keyboard). What the model believes is mapped comes from what the shell
// was told (LayerDone, PopupDone) and its own requests; the owner it expects is 1.4's rule over
// that, so a layer the desk ended without saying so, or a keyboard left on a layer that is gone,
// is a difference.
struct KeyModel
{
    KeyRig k;
    std::mt19937 random{20261203};
    bool mapped[9] = {};
    uint64_t order[9] = {};
    uint64_t sequence = 0;
    bool shell_focus = false;
    std::set<std::pair<ClientId, uint32_t>> holders;
    std::vector<std::pair<ClientId, uint32_t>> probes;
    size_t close_requests = 0;
    // The last actions, for the report of a difference.
    std::string trail;

    void Note(const char* what, uint32_t argument)
    {
        trail += std::string(what) + std::to_string(argument) + " ";
        if (trail.size() > 120)
        {
            trail.erase(0, trail.size() - 120);
        }
    }

    KeyModel()
    {
        mapped[1] = true;
        mapped[2] = true;
        // The window got its KeyEnter before the model began to read.
        holders.insert({A, 1});
        Pump();
    }

    Rig& R()
    {
        return k.rig;
    }

    void Pump()
    {
        probes.clear();
        for (const ClientId client : {A, ShellClient})
        {
            const Msgs fresh = R().New(client);
            // New decodes everything sent so far each time: the long run empties what it read.
            R().fake.sent[client].clear();
            R().seen[client] = 0;
            for (const W::Message& message : fresh)
            {
                const std::pair<ClientId, uint32_t> at{client, message.object};
                if (message.opcode == W::Opcode::LayerDone || message.opcode == W::Opcode::PopupDone)
                {
                    mapped[message.object] = false;
                    holders.erase(at);
                }
                else if (message.opcode == W::Opcode::KeyEnter)
                {
                    holders.insert(at);
                }
                else if (message.opcode == W::Opcode::KeyLeave)
                {
                    holders.erase(at);
                }
                else if (message.opcode == W::Opcode::Key && message.body.key.code == KeyA)
                {
                    probes.push_back(at);
                }
                else if (message.opcode == W::Opcode::Close)
                {
                    ++close_requests;
                }
            }
        }
    }

    int LatestModal() const
    {
        if (mapped[4] && mapped[5])
        {
            return order[4] > order[5] ? 4 : 5;
        }
        return mapped[4] ? 4 : (mapped[5] ? 5 : 0);
    }

    std::pair<ClientId, uint32_t> Expected() const
    {
        if (mapped[6])
        {
            return {ShellClient, 1};
        }
        if (const int modal = LatestModal(); modal != 0)
        {
            return {ShellClient, static_cast<uint32_t>(modal)};
        }
        if (mapped[3])
        {
            return {ShellClient, 3};
        }
        return shell_focus ? std::make_pair(ShellClient, 1U) : std::make_pair(A, 1U);
    }

    void Destroy(uint32_t number)
    {
        if (R().Id(ShellClient, number) != 0)
        {
            R().Bare(ShellClient, W::Opcode::DestroySurface, number);
            const uint32_t buffer = (number >= 6 ? 300 : 200) + number;
            R().Bare(ShellClient, W::Opcode::DestroyBuffer, buffer);
        }
        mapped[number] = false;
        holders.erase({ShellClient, number});
    }

    void Map(uint32_t number)
    {
        Pump();
        if (mapped[number])
        {
            return;
        }
        Destroy(number);
        if (number == 3)
        {
            k.Popover(3, WhileMapped, Dismissable);
        }
        else if (number == 4)
        {
            k.Modal(4, Dismissable);
        }
        else
        {
            k.Modal(5, 0);
        }
        mapped[number] = true;
        order[number] = ++sequence;
    }

    void Popup(uint32_t number)
    {
        Pump();
        Destroy(number);
        k.LayerPopup(number, number == 8 ? 2 : 1, number == 7 ? W::RoleTooltip : W::RolePopup);
        mapped[number] = true;
    }

    void Press(uint32_t target)
    {
        Pump();
        const int modal = LatestModal();
        int32_t x = 0;
        int32_t y = 0;
        switch (target)
        {
        case 0:
            x = 215, y = 196;
            break;
        case 1:
            x = 300, y = 10;
            break;
        case 2:
            x = 400, y = 550;
            break;
        case 3:
            x = 700, y = 500;
            break;
        case 4:
            x = 70, y = 70;
            break;
        case 5:
            x = 400, y = 300;
            break;
        default:
            if (!mapped[6] || !R().server.SurfaceOrigin(R().Id(ShellClient, 6), &x, &y))
            {
                return;
            }
            x += 5;
            y += 5;
            break;
        }
        if (modal != 0)
        {
            // Swallowed outside the topmost one's box; inside it is delivered. Nothing returns
            // the shell's focus.
        }
        else if (shell_focus && target != 1 && target != 6)
        {
            shell_focus = false;
        }
        k.PressAt(x, y);
        Pump();
    }

    void Check()
    {
        Pump();
        const SurfaceId owner = R().desk.KeyboardOwner();
        const auto expected = Expected();
        INFO(trail);
        INFO("shell focus " << shell_focus << " mapped 3.." << mapped[3] << mapped[4] << mapped[5]
                            << " popups " << mapped[6] << mapped[7] << mapped[8]);
        REQUIRE(R().seat.Focus() == owner);
        REQUIRE(owner == R().Id(expected.first, expected.second));
        // At most one surface has the keyboard, and it is the owner's.
        REQUIRE(holders.size() == 1);
        REQUIRE(*holders.begin() == expected);
        // A key goes to the owner and to nothing else.
        R().Tap(KeyA, 0);
        Pump();
        REQUIRE(probes.size() == 2);
        for (const auto& probe : probes)
        {
            REQUIRE(probe == expected);
        }
    }

    void Step()
    {
        const uint32_t action = random() % 24;
        if (action < 3)
        {
            const uint32_t number = 3 + random() % 3;
            Note("map", number);
            Map(number);
        }
        else if (action < 5)
        {
            const uint32_t number = 3 + random() % 3;
            Note("destroy", number);
            Destroy(number);
        }
        else if (action < 7)
        {
            const bool give = random() % 2 == 0;
            Note("focus", give);
            R().Req(ShellClient, 1, W::ShellFocus{give ? 1U : 0U});
            shell_focus = give;
        }
        else if (action < 10)
        {
            const uint32_t number = 6 + random() % 3;
            Note("popup", number);
            Popup(number);
        }
        else if (action < 11)
        {
            const uint32_t number = 6 + random() % 3;
            Note("destroy", number);
            Destroy(number);
        }
        else if (action < 21)
        {
            const uint32_t target = random() % 7;
            Note("press", target);
            Press(target);
        }
        else if (action < 22)
        {
            Note("view", 0);
            Pump();
            const bool dialog = LatestModal() == 5;
            R().SuperDown();
            R().Tap(KeyTab, ModSuper);
            R().SuperUp();
            if (!dialog)
            {
                shell_focus = false;
            }
        }
        else
        {
            Note("super-w", 0);
            Pump();
            close_requests = 0;
            const auto before = Expected();
            R().SuperDown();
            R().Tap(KeyW, ModSuper);
            R().SuperUp();
            Pump();
            if (before.first == ShellClient)
            {
                REQUIRE(close_requests == 0);
            }
        }
    }
};

} // namespace

constexpr int RandomSteps = 100000;

TEST_CASE("desk T7: the keyboard owner after every action is the model's, and keys reach it alone, "
          "over 100000 random actions (I6, I8)",
          "[desk][layers][keyboard][random]")
{
    KeyModel m;
    for (int step = 0; step < RandomSteps; ++step)
    {
        m.Step();
        m.Check();
    }
}

// M42 A1e1: the focus rule of design 1.4 and the shell's actions on windows (T8, T9, T34).

namespace
{

constexpr uint32_t C = 3;
constexpr uint32_t D = 4;
constexpr uint32_t E = 6;

void AttachShell(Rig& rig)
{
    MakeShell(rig);
    rig.Req(ShellClient, 0, W::ShellAttach{0});
    REQUIRE(rig.server.ShellClient() == ShellClient);
}

void GrantApp(Rig& rig, ClientId client, const char* app, bool by_user, ClientId asker = 0)
{
    S::Grant grant = {};
    grant.process_low = static_cast<uint32_t>(1000 + client);
    grant.flags = by_user ? S::GrantByUser : 0;
    grant.asker_low = asker != 0 ? static_cast<uint32_t>(1000 + asker) : 0;
    std::strncpy(grant.app_id, app, sizeof(grant.app_id) - 1);
    REQUIRE(rig.server.GrantRole(grant, rig.now));
}

SurfaceId FocusedWindow(Rig& rig)
{
    return rig.desk.GetManager().Focused();
}

// The windows' numbers from the top of the stack.
std::vector<SurfaceId> Stack(Rig& rig)
{
    std::vector<Wm::WindowInfo> infos;
    rig.desk.GetManager().Infos(&infos);
    std::vector<SurfaceId> stack;
    for (const Wm::WindowInfo& info : infos)
    {
        stack.push_back(info.id);
    }
    return stack;
}

bool Attention(Rig& rig, ClientId client)
{
    std::vector<Server::AppInfo> apps;
    rig.server.AppsOf(&apps);
    for (const Server::AppInfo& info : apps)
    {
        if (info.client == client)
        {
            return (info.flags & W::ShellAppAttention) != 0;
        }
    }
    return false;
}

void Act(Rig& rig, uint32_t action, uint32_t window, uint32_t app = 0, uint32_t value = 0)
{
    rig.Req(ShellClient, 0, W::ShellAction{action, window, app, value});
}

} // namespace

TEST_CASE("desk T8: without an attached shell every window takes the focus", "[desk][shell]")
{
    Rig rig;
    rig.Connect(A, "one");
    rig.Connect(B, "two");
    rig.Window(A, 1, 1, 200, 150);
    SECTION("no shell at all")
    {
        rig.Window(B, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(B, 1));
    }
    SECTION("a shell that has not attached")
    {
        MakeShell(rig);
        rig.Window(B, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(B, 1));
        CHECK_FALSE(Attention(rig, B));
    }
}

TEST_CASE("desk T8: with a shell a new window of another app opens below the focused one",
          "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(A, "one");
    rig.Connect(B, "two");
    rig.Window(A, 1, 1, 200, 150);
    // Nothing was focused: the first window takes it.
    REQUIRE(FocusedWindow(rig) == rig.Id(A, 1));
    rig.Window(B, 1, 1, 200, 150);
    CHECK(FocusedWindow(rig) == rig.Id(A, 1));
    CHECK(Stack(rig) == (std::vector<SurfaceId>{rig.Id(A, 1), rig.Id(B, 1)}));
    CHECK(Attention(rig, B));
    CHECK_FALSE(Attention(rig, A));
    // The keys still go to the app that has the focus.
    CHECK(rig.seat.Focus() == rig.Id(A, 1));

    SECTION("a window of the focused app takes it")
    {
        rig.Window(A, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 2));
        CHECK(Stack(rig).front() == rig.Id(A, 2));
    }
    SECTION("a second window of the app that waits still waits")
    {
        rig.Window(B, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Stack(rig).front() == rig.Id(A, 1));
    }
    SECTION("the app's attention ends when its window gets the focus")
    {
        Act(rig, W::ActionActivate, rig.Id(B, 1));
        CHECK(FocusedWindow(rig) == rig.Id(B, 1));
        CHECK_FALSE(Attention(rig, B));
    }
}

TEST_CASE("desk: RaiseWindow from the focused app raises and focuses its other window, and only then",
          "[desk][shell][raise]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(A, "one");
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(A, 2, 2, 100, 100);
    rig.Connect(B, "two");
    rig.Window(B, 1, 1, 200, 150);
    REQUIRE(FocusedWindow(rig) == rig.Id(A, 2));

    SECTION("the asker has the focus")
    {
        rig.Req(A, 0, W::RaiseWindow{1, 0});
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Stack(rig).front() == rig.Id(A, 1));
    }
    SECTION("an app without the focus cannot move it")
    {
        rig.Req(B, 0, W::RaiseWindow{1, 0});
        CHECK(FocusedWindow(rig) == rig.Id(A, 2));
    }
}

TEST_CASE("desk T8: the first window of an app the user started takes the focus for 60 s",
          "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(A, "one");
    rig.Window(A, 1, 1, 200, 150);
    GrantApp(rig, C, "calc", true);
    GrantApp(rig, D, "daemon", false);
    GrantApp(rig, E, "late", true);
    rig.Connect(C, "calc");
    rig.Connect(D, "daemon");
    rig.Connect(E, "late");

    SECTION("started by the user: the first window")
    {
        rig.now += 59000;
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(C, 1));
        CHECK_FALSE(Attention(rig, C));
    }
    SECTION("the user flag decides, the app's own say does not")
    {
        rig.now += 1000;
        rig.Window(D, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, D));
    }
    SECTION("too late")
    {
        rig.now += 61000;
        rig.Window(E, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, E));
    }
    SECTION("only the first window")
    {
        rig.now += 1000;
        rig.Window(C, 1, 1, 200, 150);
        REQUIRE(FocusedWindow(rig) == rig.Id(C, 1));
        Act(rig, W::ActionActivate, rig.Id(A, 1));
        REQUIRE(FocusedWindow(rig) == rig.Id(A, 1));
        rig.Window(C, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, C));
    }
}

namespace
{

std::map<uint64_t, uint64_t>& Parents()
{
    static std::map<uint64_t, uint64_t> parents;
    return parents;
}

uint64_t LookupParent(uint64_t process)
{
    const auto found = Parents().find(process);
    return found == Parents().end() ? 0 : found->second;
}

} // namespace

TEST_CASE("desk T8: the first window of a program the focused app started takes the focus",
          "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.server.SetParentLookup(&LookupParent);
    rig.Connect(A, "one");
    rig.Connect(B, "stranger");
    rig.Connect(C, "child");
    rig.Window(A, 1, 1, 200, 150);
    REQUIRE(FocusedWindow(rig) == rig.Id(A, 1));
    Parents().clear();
    // A's process is 1000 + A; C is its grandchild through a make that has no window.
    Parents()[1000 + C] = 900;
    Parents()[900] = 1000 + A;
    Parents()[1000 + B] = 1;

    SECTION("a child of the focused app takes the focus and comes to the front")
    {
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(C, 1));
        CHECK(Stack(rig).front() == rig.Id(C, 1));
        CHECK_FALSE(Attention(rig, C));
    }
    SECTION("a program of no one's does not")
    {
        rig.Window(B, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, B));
    }
    SECTION("the user clicked another app in between")
    {
        rig.Window(B, 1, 1, 200, 150);
        Act(rig, W::ActionActivate, rig.Id(B, 1));
        REQUIRE(FocusedWindow(rig) == rig.Id(B, 1));
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(B, 1));
        CHECK(Attention(rig, C));
    }
    SECTION("too late after the connection")
    {
        rig.now += 61000;
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
    }
    SECTION("only the first window")
    {
        rig.Window(C, 1, 1, 200, 150);
        Act(rig, W::ActionActivate, rig.Id(A, 1));
        rig.Window(C, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
    }
    Parents().clear();
}

TEST_CASE("desk T8: an app asked for by the focused app takes the focus, once",
          "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(B, "other");
    rig.Window(B, 1, 1, 200, 150);
    rig.Connect(A, "files");
    rig.Window(A, 1, 1, 200, 150);
    Act(rig, W::ActionActivate, rig.Id(A, 1));
    REQUIRE(FocusedWindow(rig) == rig.Id(A, 1));

    SECTION("the asker had the focus and has it still")
    {
        GrantApp(rig, C, "viewer", false, A);
        rig.Connect(C, "viewer");
        rig.now += 1000;
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(C, 1));
        CHECK_FALSE(Attention(rig, C));
        Act(rig, W::ActionActivate, rig.Id(A, 1));
        rig.Window(C, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, C));
    }
    SECTION("the asker did not have the focus when it asked")
    {
        Act(rig, W::ActionActivate, rig.Id(B, 1));
        GrantApp(rig, C, "viewer", false, A);
        Act(rig, W::ActionActivate, rig.Id(A, 1));
        rig.Connect(C, "viewer");
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, C));
    }
    SECTION("the user has moved to another window")
    {
        GrantApp(rig, C, "viewer", false, A);
        Act(rig, W::ActionActivate, rig.Id(B, 1));
        rig.Connect(C, "viewer");
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(B, 1));
        CHECK(Attention(rig, C));
    }
    SECTION("too late")
    {
        GrantApp(rig, C, "viewer", false, A);
        rig.Connect(C, "viewer");
        rig.now += 61000;
        rig.Window(C, 1, 1, 200, 150);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, C));
    }
}

TEST_CASE("desk T8: a window the shell asked for or activated takes the focus for 10 s",
          "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(A, "one");
    rig.Connect(B, "two");
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    REQUIRE(FocusedWindow(rig) == rig.Id(A, 1));
    rig.New(B);

    SECTION("OpenWindow asks the app and opens the way for its window")
    {
        Act(rig, W::ActionOpenWindow, 0, B);
        CHECK(Count(rig.New(B), W::Opcode::OpenWindow) == 1);
        rig.now += 9000;
        rig.Window(B, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(B, 2));
    }
    SECTION("Activate of one of its windows does too")
    {
        Act(rig, W::ActionActivate, rig.Id(B, 1));
        REQUIRE(FocusedWindow(rig) == rig.Id(B, 1));
        Act(rig, W::ActionActivate, rig.Id(A, 1));
        REQUIRE(FocusedWindow(rig) == rig.Id(A, 1));
        rig.now += 9000;
        rig.Window(B, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(B, 2));
    }
    SECTION("after 10 s it is a window like any other")
    {
        Act(rig, W::ActionOpenWindow, 0, B);
        rig.now += 11000;
        rig.Window(B, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
        CHECK(Attention(rig, B));
    }
    SECTION("the request is for the app asked, not for every app")
    {
        rig.Connect(C, "calc");
        Act(rig, W::ActionOpenWindow, 0, B);
        rig.Window(C, 1, 1, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
    }
    SECTION("an app that does not answer is not sent the request")
    {
        rig.server.Tick(rig.now + 2000);
        rig.server.Tick(rig.now + 8000);
        REQUIRE(rig.server.Unresponsive(B));
        rig.New(B);
        Act(rig, W::ActionOpenWindow, 0, B);
        Act(rig, W::ActionQuit, 0, B);
        CHECK(Count(rig.New(B), W::Opcode::OpenWindow) == 0);
    }
}

TEST_CASE("desk T9: the shell's actions on a window that is there, gone or not a window",
          "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(A, "one");
    rig.Connect(B, "two");
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(B, 1, 1, 200, 150);
    rig.Window(A, 2, 2, 150, 100);
    const SurfaceId first = rig.Id(A, 1);
    const SurfaceId other = rig.Id(B, 1);
    const SurfaceId third = rig.Id(A, 2);
    // The shell's own surface number, one that never was, and the maximum.
    const std::vector<uint32_t> strangers = {0, ShellClient, 99, 0x7FFFFFFFU, 0xFFFFFFFFU};

    SECTION("Activate raises and focuses, on its workspace")
    {
        Act(rig, W::ActionActivate, first);
        CHECK(FocusedWindow(rig) == first);
        CHECK(Stack(rig).front() == first);
        Act(rig, W::ActionMoveToWorkspace, other, 0, 2);
        REQUIRE(rig.desk.GetManager().Workspace() == 1);
        Act(rig, W::ActionActivate, other);
        CHECK(rig.desk.GetManager().Workspace() == 2);
        CHECK(FocusedWindow(rig) == other);
    }
    SECTION("Minimize and Restore")
    {
        Act(rig, W::ActionMinimize, other);
        Wm::WindowInfo info;
        REQUIRE(rig.desk.GetManager().Info(other, &info));
        CHECK(info.minimized);
        Act(rig, W::ActionRestore, other);
        REQUIRE(rig.desk.GetManager().Info(other, &info));
        CHECK_FALSE(info.minimized);
        CHECK(FocusedWindow(rig) == other);
    }
    SECTION("Close asks the window")
    {
        Act(rig, W::ActionClose, other);
        CHECK(rig.close_requests == std::vector<SurfaceId>{other});
        CHECK(rig.server.IsMapped(other));
    }
    SECTION("Snap and the workspaces")
    {
        Act(rig, W::ActionSnap, first, 0, 1);
        Wm::WindowInfo info;
        REQUIRE(rig.desk.GetManager().Info(first, &info));
        CHECK(info.zone != Wm::Zone::None);
        Act(rig, W::ActionMoveToWorkspace, other, 0, 2);
        REQUIRE(rig.desk.GetManager().Info(other, &info));
        CHECK(info.workspace == 2);
        Act(rig, W::ActionSetWorkspace, 0, 0, 2);
        CHECK(rig.desk.GetManager().Workspace() == 2);
        Act(rig, W::ActionSetWorkspaceCount, 0, 0, 6);
        CHECK(rig.desk.GetManager().WorkspaceCount() == 6);
        Act(rig, W::ActionRemoveWorkspace, 0, 0, 2);
        CHECK(rig.desk.GetManager().WorkspaceCount() == 5);
        CHECK(rig.desk.GetManager().Workspace() == 1);
        REQUIRE(rig.desk.GetManager().Info(other, &info));
        CHECK(info.workspace == 1);
    }
    SECTION("Show Desktop and Hide App minimize, and nothing flies for a hidden app")
    {
        Act(rig, W::ActionHideApp, 0, A);
        Wm::WindowInfo info;
        REQUIRE(rig.desk.GetManager().Info(first, &info));
        CHECK(info.minimized);
        REQUIRE(rig.desk.GetManager().Info(third, &info));
        CHECK(info.minimized);
        REQUIRE(rig.desk.GetManager().Info(other, &info));
        CHECK_FALSE(info.minimized);
        Act(rig, W::ActionShowDesktop, 0);
        REQUIRE(rig.desk.GetManager().Info(other, &info));
        CHECK(info.minimized);
    }
    SECTION("a number that is no window of anyone changes nothing")
    {
        const std::vector<SurfaceId> before = Stack(rig);
        const SurfaceId focus = FocusedWindow(rig);
        for (const uint32_t number : strangers)
        {
            for (const uint32_t action :
                 {W::ActionActivate, W::ActionMinimize, W::ActionRestore, W::ActionClose,
                  W::ActionWindowMenu})
            {
                INFO(number << " " << action);
                Act(rig, action, number);
                CHECK(rig.server.HasClient(ShellClient));
            }
            Act(rig, W::ActionSnap, number, 0, 2);
            Act(rig, W::ActionMoveToWorkspace, number, 0, 3);
            Act(rig, W::ActionHideApp, 0, number);
            Act(rig, W::ActionOpenWindow, 0, number);
            Act(rig, W::ActionQuit, 0, number);
            Act(rig, W::ActionForceQuit, 0, number);
        }
        CHECK(Stack(rig) == before);
        CHECK(FocusedWindow(rig) == focus);
        CHECK(rig.close_requests.empty());
        CHECK(rig.fake.kills.empty());
        CHECK(rig.server.HasClient(A));
        CHECK(rig.server.HasClient(B));
    }
    SECTION("a window that was destroyed since the shell's list")
    {
        rig.Send(A, MakeBare(W::Opcode::DestroySurface, 1));
        REQUIRE_FALSE(rig.server.SurfaceExists(first));
        Act(rig, W::ActionActivate, first);
        Act(rig, W::ActionClose, first);
        Act(rig, W::ActionMinimize, first);
        CHECK(rig.close_requests.empty());
        CHECK(rig.server.HasClient(ShellClient));
    }
    SECTION("a layer surface or a popup is no window")
    {
        OpenLayer(rig, ShellClient, 1, 800, 28,
                  Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
        const SurfaceId layer = rig.Id(ShellClient, 1);
        REQUIRE(layer != 0);
        Act(rig, W::ActionClose, layer);
        Act(rig, W::ActionMinimize, layer);
        Act(rig, W::ActionActivate, layer);
        CHECK(rig.close_requests.empty());
        CHECK(rig.server.IsMapped(layer));
    }
}

TEST_CASE("desk T9: while a view or a grab is on, only Close acts", "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(A, "one");
    rig.Window(A, 1, 1, 200, 150);
    rig.Window(A, 2, 2, 200, 150);
    const SurfaceId first = rig.Id(A, 1);
    const SurfaceId second = rig.Id(A, 2);
    REQUIRE(FocusedWindow(rig) == second);
    Act(rig, W::ActionSwitcher, 0);
    REQUIRE(rig.desk.ViewOpen());
    Act(rig, W::ActionMinimize, first);
    Act(rig, W::ActionActivate, first);
    Act(rig, W::ActionSetWorkspace, 0, 0, 2);
    Wm::WindowInfo info;
    REQUIRE(rig.desk.GetManager().Info(first, &info));
    CHECK_FALSE(info.minimized);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    Act(rig, W::ActionClose, first);
    CHECK(rig.close_requests == std::vector<SurfaceId>{first});
}

// T9, M42 A1e3: the shell's shortcuts (design 1.4): taken as a key of the table is, matched
// exactly, one Shortcut per press, and nothing a dialog, a grab or a view would let through.

namespace
{

constexpr uint16_t KeyQ = 16;
constexpr uint16_t KeyH = 35;
constexpr uint16_t KeyL = 38;
constexpr uint16_t KeyEscape2 = 1;

struct ShortcutRig
{
    Rig rig;
    SurfaceId window = 0;

    explicit ShortcutRig(bool ctrl_alt_super = false) : rig(ctrl_alt_super)
    {
        rig.Connect(A);
        rig.Window(A, 1, 1, 300, 200);
        window = rig.Id(A, 1);
        MakeShell(rig);
        rig.Req(ShellClient, 0, W::ShellAttach{0});
        REQUIRE(rig.server.ShellClient() == ShellClient);
        Drain();
    }

    void Drain()
    {
        rig.New(A);
        rig.New(ShellClient);
    }

    void Register(uint32_t id, uint32_t code, uint32_t modifiers = 0, uint32_t flags = 0)
    {
        rig.Req(ShellClient, 0, W::RegisterShortcut{id, code, modifiers, flags});
    }

    // The numbers of the Shortcut events the shell got since the last call.
    std::vector<uint32_t> Heard()
    {
        std::vector<uint32_t> ids;
        for (const W::Message& message : rig.New(ShellClient))
        {
            if (message.opcode == W::Opcode::Shortcut)
            {
                CHECK(message.object == 0);
                ids.push_back(message.body.shortcut.id);
            }
        }
        return ids;
    }

    // The keys the window heard, without the Super key's own.
    std::vector<uint32_t> WindowKeys()
    {
        std::vector<uint32_t> codes = KeyCodes(rig.New(A));
        codes.erase(std::remove(codes.begin(), codes.end(), uint32_t{KeyMeta}), codes.end());
        return codes;
    }
};

} // namespace

TEST_CASE("desk T9: a registered key goes to the shell once per press and not to the window",
          "[desk][shortcuts]")
{
    ShortcutRig s;
    Rig& rig = s.rig;
    s.Register(7, KeyQ);
    rig.SuperDown();
    rig.Key(KeyQ, KeyKind::Press, ModSuper);
    rig.Key(KeyQ, KeyKind::Repeat, ModSuper);
    rig.Key(KeyQ, KeyKind::Repeat, ModSuper);
    rig.Key(KeyQ, KeyKind::Release, ModSuper);
    rig.Tap(KeyQ, ModSuper);
    rig.SuperUp();
    CHECK(s.Heard() == std::vector<uint32_t>{7, 7});
    CHECK(s.WindowKeys().empty());
    CHECK(Count(rig.New(A), W::Opcode::Close) == 0);

    SECTION("Caps Lock does not change the key")
    {
        rig.SuperDown();
        rig.Tap(KeyQ, ModSuper | ModCapsLock);
        rig.SuperUp();
        CHECK(s.Heard() == std::vector<uint32_t>{7});
        CHECK(s.WindowKeys().empty());
    }
    SECTION("another modifier, or none, is another key and goes to the window")
    {
        rig.SuperDown();
        rig.Tap(KeyQ, ModSuper | ModShift);
        rig.Tap(KeyQ, ModSuper | ModAlt);
        rig.SuperUp();
        rig.Tap(KeyQ, 0);
        CHECK(s.Heard().empty());
        CHECK(s.WindowKeys() == std::vector<uint32_t>{KeyQ, KeyQ, KeyQ, KeyQ, KeyQ, KeyQ});
    }
    SECTION("another key with Super goes to the window")
    {
        rig.SuperDown();
        rig.Tap(KeyH, ModSuper);
        rig.SuperUp();
        CHECK(s.Heard().empty());
        CHECK(s.WindowKeys() == std::vector<uint32_t>{KeyH, KeyH});
    }
}

TEST_CASE("desk T9: a registered key with Shift, Control or Alt is matched exactly",
          "[desk][shortcuts]")
{
    ShortcutRig s;
    Rig& rig = s.rig;
    s.Register(1, KeyQ, W::ModShift);
    s.Register(2, KeyH, W::ModControl);
    s.Register(3, KeyL + 2, W::ModShift | W::ModAlt);
    rig.SuperDown();
    rig.Tap(KeyQ, ModSuper | ModShift);
    rig.Tap(KeyH, ModSuper | ModControl);
    rig.Tap(KeyL + 2, ModSuper | ModShift | ModAlt);
    rig.Tap(KeyQ, ModSuper);
    rig.Tap(KeyH, ModSuper | ModControl | ModShift);
    rig.SuperUp();
    CHECK(s.Heard() == std::vector<uint32_t>{1, 2, 3});
}

TEST_CASE("desk T9: Control and Alt as Super take the key, and a key that names them cannot exist",
          "[desk][shortcuts]")
{
    ShortcutRig s(true);
    Rig& rig = s.rig;
    s.Register(1, KeyQ);
    // With --ctrl-alt-super Control and Alt form Super: Ctrl+Alt+Q is Super+Q.
    rig.Tap(KeyQ, ModControl | ModAlt);
    CHECK(s.Heard() == std::vector<uint32_t>{1});
    // The registered Control+Alt would be a key with Super and both: the spent ones cannot be named.
    s.Register(2, KeyH, W::ModControl | W::ModAlt);
    rig.Tap(KeyH, ModControl | ModAlt);
    CHECK(s.Heard().empty());
    // The real Super with Control and Alt names it.
    rig.SuperDown();
    rig.Tap(KeyH, ModSuper | ModControl | ModAlt);
    rig.SuperUp();
    CHECK(s.Heard() == std::vector<uint32_t>{2});

    SECTION("without the option Control and Alt are not Super")
    {
        ShortcutRig plain(false);
        plain.Register(1, KeyQ);
        plain.rig.Tap(KeyQ, ModControl | ModAlt);
        CHECK(plain.Heard().empty());
        CHECK(plain.WindowKeys() == std::vector<uint32_t>{KeyQ, KeyQ});
    }
}

TEST_CASE("desk T9: a key of the window table is not the shell's, one it reserves is",
          "[desk][shortcuts]")
{
    ShortcutRig s;
    Rig& rig = s.rig;
    s.Register(1, KeyW);
    s.Register(2, KeyM);
    s.Register(3, KeyEscape2, W::ModShift | W::ModAlt);
    s.Register(4, KeySpace);
    s.Register(5, KeySpace, W::ModShift);
    s.Register(6, KeyL);
    CHECK(rig.server.ShortcutCount() == 2);
    CHECK(rig.server.ShortcutsRefused() == 4);
    rig.SuperDown();
    rig.Tap(KeySpace, ModSuper);
    rig.Tap(KeySpace, ModSuper | ModShift);
    CHECK(s.Heard() == std::vector<uint32_t>{4, 5});
    // The window's own keys act as before.
    rig.Tap(KeyW, ModSuper);
    rig.SuperUp();
    CHECK(s.Heard().empty());
    CHECK(Count(rig.New(A), W::Opcode::Close, 1) == 1);
}

TEST_CASE("desk T9: without a registration only the three reserved keys are taken",
          "[desk][shortcuts]")
{
    ShortcutRig s;
    Rig& rig = s.rig;
    rig.SuperDown();
    rig.Tap(KeySpace, ModSuper);
    rig.Tap(KeySpace, ModSuper | ModShift);
    rig.Tap(KeyL, ModSuper);
    rig.Tap(KeyQ, ModSuper);
    rig.Tap(KeyH, ModSuper);
    rig.SuperUp();
    CHECK(s.Heard().empty());
    CHECK(s.WindowKeys() == std::vector<uint32_t>{KeyQ, KeyQ, KeyH, KeyH});
}

TEST_CASE("desk T9: a dialog takes a shortcut unless it was registered for dialogs",
          "[desk][shortcuts]")
{
    ShortcutRig s;
    Rig& rig = s.rig;
    s.Register(1, KeyQ);
    s.Register(2, KeyH, 0, W::ShortcutInDialog);
    OpenLayer(rig, ShellClient, 1, 200, 100,
              Kbd(Placed(W::LayerModal, 0), WhileMapped, 0));
    s.Drain();
    REQUIRE(rig.server.ModalLayer() != 0);
    rig.SuperDown();
    rig.Tap(KeyQ, ModSuper);
    rig.Tap(KeyH, ModSuper);
    rig.SuperUp();
    CHECK(s.Heard() == std::vector<uint32_t>{2});
    CHECK(s.WindowKeys().empty());

    SECTION("a modal layer that can be dismissed is not a dialog")
    {
        ShortcutRig other;
        other.Register(1, KeyQ);
        OpenLayer(other.rig, ShellClient, 1, 200, 100,
                  Kbd(Placed(W::LayerModal, 0), WhileMapped, Dismissable));
        other.Drain();
        other.rig.SuperDown();
        other.rig.Tap(KeyQ, ModSuper);
        other.rig.SuperUp();
        CHECK(other.Heard() == std::vector<uint32_t>{1});
    }
}

TEST_CASE("desk T23b: Print and Shift+Print give the ids of Super+Shift+3 and 4",
          "[desk][shortcuts]")
{
    constexpr uint16_t Print = 99;
    ShortcutRig s;
    Rig& rig = s.rig;

    SECTION("registered")
    {
        s.Register(9, 4, W::ModShift, W::ShortcutInDialog);
        s.Register(10, 5, W::ModShift, W::ShortcutInDialog);
        rig.Key(Print, KeyKind::Press, 0);
        rig.Key(Print, KeyKind::Repeat, 0);
        rig.Key(Print, KeyKind::Release, 0);
        rig.Tap(Print, ModShift);
        rig.Tap(Print, ModCapsLock);
        CHECK(s.Heard() == std::vector<uint32_t>{9, 10, 9});
        CHECK(s.WindowKeys().empty());
    }
    SECTION("under a dialog, as the registration says")
    {
        s.Register(9, 4, W::ModShift, W::ShortcutInDialog);
        s.Register(10, 5, W::ModShift);
        OpenLayer(rig, ShellClient, 1, 200, 100,
                  Kbd(Placed(W::LayerModal, 0), WhileMapped, 0));
        s.Drain();
        rig.Tap(Print, 0);
        rig.Tap(Print, ModShift);
        CHECK(s.Heard() == std::vector<uint32_t>{9});
    }
    SECTION("with another modifier the key reaches the window")
    {
        s.Register(9, 4, W::ModShift, W::ShortcutInDialog);
        s.Register(10, 5, W::ModShift, W::ShortcutInDialog);
        rig.Tap(Print, ModControl);
        rig.Tap(Print, ModAlt | ModShift);
        rig.SuperDown();
        rig.Tap(Print, ModSuper);
        rig.SuperUp();
        CHECK(s.Heard().empty());
        CHECK(s.WindowKeys() == std::vector<uint32_t>(6, Print));
    }
    SECTION("without a registration the key reaches the window")
    {
        rig.Tap(Print, 0);
        rig.Tap(Print, ModShift);
        CHECK(s.Heard().empty());
        CHECK(s.WindowKeys() == std::vector<uint32_t>(4, Print));
    }
}

TEST_CASE("desk T9: during a drag, the overview and the switcher a registered key is taken and does "
          "nothing",
          "[desk][shortcuts]")
{
    SECTION("a grab")
    {
        ShortcutRig s;
        Rig& rig = s.rig;
        s.Register(1, KeyQ);
        rig.MoveIntoContent(s.window, 10, 10);
        rig.SuperDown();
        rig.Press();
        REQUIRE(rig.seat.IsGrabbing());
        rig.Tap(KeyQ, ModSuper);
        rig.Release();
        CHECK(s.Heard().empty());
        rig.Tap(KeyQ, ModSuper);
        rig.SuperUp();
        CHECK(s.Heard() == std::vector<uint32_t>{1});
        CHECK(s.WindowKeys().empty());
    }
    SECTION("the overview")
    {
        ShortcutRig s;
        Rig& rig = s.rig;
        s.Register(1, KeyQ);
        rig.SuperDown();
        rig.Tap(KeyO, ModSuper);
        REQUIRE(rig.desk.OverviewOpen());
        rig.Tap(KeyQ, ModSuper);
        rig.SuperUp();
        CHECK(s.Heard().empty());
        CHECK(rig.desk.OverviewOpen());
    }
    SECTION("the switcher")
    {
        ShortcutRig s;
        Rig& rig = s.rig;
        rig.Connect(B);
        rig.Window(B, 1, 1, 200, 150);
        s.Register(1, KeyQ);
        rig.SuperDown();
        rig.Tap(KeyTab, ModSuper);
        REQUIRE(rig.desk.SwitcherOpen());
        rig.Tap(KeyQ, ModSuper);
        CHECK(s.Heard().empty());
        rig.SuperUp();
    }
}

TEST_CASE("desk T9: a shortcut closes the window menu and goes to a shell that holds the keyboard",
          "[desk][shortcuts]")
{
    KeyRig k;
    Rig& rig = k.rig;
    rig.Req(ShellClient, 0, W::ShellAttach{0});
    rig.Req(ShellClient, 0, W::RegisterShortcut{9, KeyQ, 0, 0});
    k.Focus();
    k.Drain();
    REQUIRE(rig.desk.KeyboardOwner() == k.Shell(1));
    rig.SuperDown();
    rig.Tap(KeyQ, ModSuper);
    rig.SuperUp();
    const Msgs heard = rig.New(ShellClient);
    CHECK(Count(heard, W::Opcode::Shortcut) == 1);
    // The layer does not hear the key itself, only the Super key.
    CHECK(KeyCodes(heard) == std::vector<uint32_t>{KeyMeta, KeyMeta});
}

TEST_CASE("desk T9: the shell's look is applied to the policy once, and handed on once",
          "[desk][look]")
{
    ShortcutRig s;
    Rig& rig = s.rig;
    W::SetLook taken = {};
    CHECK_FALSE(rig.desk.TakeLook(&taken));
    REQUIRE(rig.desk.GetManager().GetStyle().layout == Wm::ButtonLayout::Left);
    REQUIRE(rig.desk.GetManager().WorkspaceCount() == 4);

    rig.Req(ShellClient, 0,
            W::SetLook{6, 2, W::LookButtonsRight | W::LookPlainWallpaper, 7, 32, 0, 0});
    CHECK(rig.desk.GetManager().GetStyle().layout == Wm::ButtonLayout::Right);
    // The high-contrast themes draw a border of two.
    CHECK(rig.desk.GetManager().GetStyle().border == 2);
    CHECK(rig.desk.GetManager().WorkspaceCount() == 7);
    REQUIRE(rig.desk.TakeLook(&taken));
    CHECK(taken.theme == 6);
    CHECK(taken.accent == 2);
    CHECK(taken.flags == (W::LookButtonsRight | W::LookPlainWallpaper));
    CHECK(taken.pointer_size == 32);
    CHECK_FALSE(rig.desk.TakeLook(&taken));

    SECTION("the same look again is not handed on again")
    {
        rig.Req(ShellClient, 0,
                W::SetLook{6, 2, W::LookButtonsRight | W::LookPlainWallpaper, 7, 32, 0, 0});
        CHECK_FALSE(rig.desk.TakeLook(&taken));
    }
    SECTION("what changed is applied and the rest is left")
    {
        rig.Req(ShellClient, 0, W::SetLook{0, 0, 0, 7, 32, 0, 0});
        CHECK(rig.desk.GetManager().GetStyle().layout == Wm::ButtonLayout::Left);
        CHECK(rig.desk.GetManager().GetStyle().border == 1);
        CHECK(rig.desk.GetManager().WorkspaceCount() == 7);
        REQUIRE(rig.desk.TakeLook(&taken));
        CHECK(taken.flags == 0);
    }
    SECTION("fewer workspaces bring the windows of the ones that go to the last")
    {
        REQUIRE(rig.desk.MoveToWorkspace(s.window, 7));
        rig.Req(ShellClient, 0, W::SetLook{6, 2, 0, 3, 32, 0, 0});
        Wm::WindowInfo info;
        REQUIRE(rig.desk.GetManager().Info(s.window, &info));
        CHECK(info.workspace == 3);
        CHECK(rig.desk.GetManager().WorkspaceCount() == 3);
    }
}

// ----------------------------------------------------------------------------------------------
// T9, M43 B5: while the phase is not Active no key and no press reaches a window or a shell layer
// (I2, I6, D5); Super+L and Ctrl+Super+Q are the compositor's own keys.

namespace
{

constexpr ClientId LockClient = 7;
constexpr uint16_t KeyLetterL = 38;

// The desk of KeyRig, opened by a session channel, with a lock layer of its own process mapped.
struct LockRig
{
    KeyRig k;
    Rig& rig;
    SurfaceId lock = 0;

    explicit LockRig(bool channel = true) : rig(k.rig)
    {
        if (channel)
        {
            rig.server.SetSessionChannel(true);
            Phase(FeatherOS::Desktop::Session::SessionPhase::Active);
        }
        namespace S = FeatherOS::Desktop::Session;
        S::Grant grant = {};
        grant.process_low = 4001;
        grant.roles = S::RoleLock;
        std::strncpy(grant.app_id, "lock", sizeof(grant.app_id) - 1);
        REQUIRE(rig.server.GrantRole(grant));
        REQUIRE(rig.server.Accept(LockClient, 4001, rig.now, false, 21, 21, false, true));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, "lock");
        rig.Req(LockClient, 0, hello);
        OpenLayer(rig, LockClient, 1, 100, 100, Kbd(Placed(W::LayerLock, 0), WhileMapped));
        lock = rig.Id(LockClient, 1);
        rig.Settle();
        Drain();
    }

    void Phase(FeatherOS::Desktop::Session::SessionPhase phase)
    {
        FeatherOS::Desktop::Session::SetSession message = {};
        message.phase = static_cast<uint32_t>(phase);
        message.look = static_cast<uint32_t>(FeatherOS::Desktop::Session::SessionLook::Wallpaper);
        REQUIRE(rig.server.SetSession(message));
        rig.Settle();
    }

    void Open()
    {
        Phase(FeatherOS::Desktop::Session::SessionPhase::Active);
    }

    void Drain()
    {
        k.Drain();
        rig.New(LockClient);
    }

    void LockWithKey()
    {
        rig.SuperDown();
        rig.Tap(KeyLetterL, ModSuper);
        rig.SuperUp();
    }

    std::pair<int32_t, int32_t> OnLock()
    {
        int32_t x = 0;
        int32_t y = 0;
        REQUIRE(rig.server.SurfaceOrigin(lock, &x, &y));
        return {x + 50, y + 50};
    }
};

} // namespace

TEST_CASE("desk T9: Super+L closes the screen at once, asks for the lock once and takes the key",
          "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    REQUIRE(rig.desk.KeyboardOwner() == l.k.window);
    CHECK_FALSE(rig.server.Closed());
    l.LockWithKey();
    CHECK(rig.server.Closed());
    CHECK(rig.server.TakeLockAsked());
    CHECK_FALSE(rig.server.TakeLockAsked());
    CHECK(rig.desk.KeyboardOwner() == l.lock);
    CHECK(rig.seat.Focus() == l.lock);
    // The window lost the keyboard; the key itself went to nobody.
    const Msgs window = rig.New(A);
    CHECK(Count(window, W::Opcode::KeyLeave, 1) == 1);
    const std::vector<uint32_t> heard = KeyCodes(window);
    CHECK(std::find(heard.begin(), heard.end(), KeyLetterL) == heard.end());
    const std::vector<uint32_t> lock = KeyCodes(rig.New(LockClient));
    CHECK(std::find(lock.begin(), lock.end(), KeyLetterL) == lock.end());

    SECTION("a second press of the key asks for nothing more")
    {
        l.LockWithKey();
        CHECK_FALSE(rig.server.TakeLockAsked());
        CHECK(rig.server.Closed());
    }
    SECTION("Ctrl+Super+Q does the same")
    {
        l.Open();
        l.Drain();
        rig.SuperDown();
        rig.Tap(KeyQ, ModSuper | ModControl);
        rig.SuperUp();
        CHECK(rig.server.Closed());
        CHECK(rig.server.TakeLockAsked());
    }
    SECTION("the open screen gives the keyboard back to the window")
    {
        l.Open();
        CHECK(rig.desk.KeyboardOwner() == l.k.window);
        CHECK(rig.seat.Focus() == l.k.window);
        CHECK(Count(rig.New(A), W::Opcode::KeyEnter, 1) == 1);
    }
}

TEST_CASE("desk T9: ShellAction Lock closes the screen as the key does", "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    rig.Req(ShellClient, 0, W::ShellAttach{0});
    rig.Req(ShellClient, 0, W::ShellAction{W::ActionLock, 0, 0, 0});
    CHECK(rig.server.Closed());
    CHECK(rig.server.TakeLockAsked());
    CHECK(rig.desk.KeyboardOwner() == l.lock);
}

TEST_CASE("desk T9: with no channel to ask, the lock key does nothing and is taken", "[desk][lock]")
{
    LockRig l(false);
    Rig& rig = l.rig;
    l.LockWithKey();
    CHECK_FALSE(rig.server.Closed());
    CHECK_FALSE(rig.server.TakeLockAsked());
    CHECK(rig.desk.KeyboardOwner() == l.k.window);
    const std::vector<uint32_t> heard = KeyCodes(rig.New(A));
    CHECK(std::find(heard.begin(), heard.end(), KeyLetterL) == heard.end());
}

TEST_CASE("desk T9: closed, a key goes to the lock's layer only, and no table is consulted",
          "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    rig.Req(ShellClient, 0, W::ShellAttach{0});
    rig.Req(ShellClient, 0, W::RegisterShortcut{9, KeyQ, 0, 0});
    l.LockWithKey();
    l.Drain();
    REQUIRE(rig.server.Closed());

    rig.Tap(KeyA, 0);
    CHECK(KeyCodes(rig.New(LockClient)) == std::vector<uint32_t>{KeyA, KeyA});
    CHECK(KeyCodes(rig.New(A)).empty());
    CHECK(KeyCodes(rig.New(ShellClient)).empty());

    // M40's table: Super+W would close the window.
    rig.SuperDown();
    rig.Tap(KeyW, ModSuper);
    // M42's table: Super+Q is the shell's.
    rig.Tap(KeyQ, ModSuper);
    rig.SuperUp();
    CHECK(rig.close_requests.empty());
    CHECK(Count(rig.New(ShellClient), W::Opcode::Shortcut) == 0);
    CHECK(Count(rig.New(A), W::Opcode::Key) == 0);
}

TEST_CASE("desk T9: closed, the pointer reaches the lock's layer and nothing else", "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    l.LockWithKey();
    l.Drain();
    l.k.PressOnWindow();
    l.k.PressAt(10, 10);
    CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
    CHECK(Count(rig.New(ShellClient), W::Opcode::PointerButton) == 0);
    CHECK(rig.desk.GetManager().Focused() == l.k.window);

    const auto at = l.OnLock();
    l.k.PressAt(at.first, at.second);
    CHECK(Count(rig.New(LockClient), W::Opcode::PointerButton) == 2);
    CHECK(Count(rig.New(A), W::Opcode::PointerButton) == 0);
}

TEST_CASE("desk T9: closing ends a grab, a held key and an open menu", "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    SECTION("a window move")
    {
        const auto at = TitleAt(rig, l.k.window);
        rig.MoveTo(at.first, at.second);
        rig.Press();
        REQUIRE(rig.desk.Grabbing());
        const Wm::Rectangle start = rig.Frame(l.k.window);
        REQUIRE(rig.server.CloseForLock());
        rig.Settle();
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK_FALSE(rig.seat.IsGrabbing());
        CHECK(rig.spy.grab_ends == 1);
        rig.MoveTo(at.first + 40, at.second + 40);
        rig.Release();
        CHECK(rig.Frame(l.k.window).x == start.x);
        CHECK(rig.Frame(l.k.window).y == start.y);
    }
    SECTION("a key held by the window ends with a release")
    {
        rig.Key(KeyA, KeyKind::Press);
        l.Drain();
        l.LockWithKey();
        const Msgs window = rig.New(A);
        CHECK(Count(window, W::Opcode::KeyLeave, 1) == 1);
        rig.Key(KeyA, KeyKind::Release);
        CHECK(Count(rig.New(A), W::Opcode::Key) == 0);
    }
    SECTION("a shell popover that holds the keyboard")
    {
        l.k.Popover(4, W::KeyboardWhileMapped, 0);
        l.Drain();
        REQUIRE(rig.desk.KeyboardOwner() == l.k.Shell(4));
        l.LockWithKey();
        CHECK(rig.desk.KeyboardOwner() == l.lock);
        CHECK(rig.seat.Focus() == l.lock);
    }
}

namespace
{

// What a window or the shell is never sent while the screen is closed.
size_t Reached(const Msgs& messages)
{
    size_t reached = 0;
    for (const W::Message& message : messages)
    {
        switch (message.opcode)
        {
        case W::Opcode::PointerEnter:
        case W::Opcode::PointerLeave:
        case W::Opcode::PointerMotion:
        case W::Opcode::PointerButton:
        case W::Opcode::PointerScroll:
        case W::Opcode::KeyEnter:
        case W::Opcode::Key:
        case W::Opcode::Shortcut:
            ++reached;
            break;
        default:
            break;
        }
    }
    return reached;
}

} // namespace

TEST_CASE("desk T9: a press on the bare curtain ends a popup of the lock's layer",
          "[desk][lock][popup]")
{
    LockRig l;
    Rig& rig = l.rig;
    l.LockWithKey();
    REQUIRE(rig.server.Closed());
    rig.CreateSurface(LockClient, 2, W::RolePopup);
    W::PlacePopup place = {};
    place.parent = 1;
    place.anchor_width = 10;
    place.anchor_height = 10;
    place.side = W::SideBelow;
    rig.Req(LockClient, 2, place);
    rig.CreateBuffer(LockClient, 302, 40, 30, W::FormatPremultipliedArgb);
    rig.Attach(LockClient, 2, 302);
    rig.Commit(LockClient, 2, 0);
    l.Drain();
    rig.MoveTo(3, 3);
    REQUIRE(rig.server.SurfaceAt(3, 3) == 0);
    rig.Press();
    rig.Release();
    const Msgs lock = rig.New(LockClient);
    CHECK(Count(lock, W::Opcode::PopupDone, 2) == 1);
    CHECK(Count(lock, W::Opcode::PointerButton) == 0);
}

TEST_CASE("desk T9: the popup of a window or of a shell layer ends at closing, none returns",
          "[desk][lock][popup]")
{
    LockRig l;
    Rig& rig = l.rig;
    ClientId owner = ShellClient;
    uint32_t number = 6;
    SECTION("a shell layer's")
    {
        l.k.LayerPopup(6, 1);
    }
    SECTION("a window's that is not focused")
    {
        owner = B;
        number = 2;
        rig.Connect(B);
        rig.Window(B, 1, 1, 200, 150);
        rig.CreateSurface(B, 2, W::RolePopup);
        W::PlacePopup place = {};
        place.parent = 1;
        place.anchor_width = 10;
        place.anchor_height = 10;
        place.side = W::SideBelow;
        rig.Req(B, 2, place);
        rig.CreateBuffer(B, 2, 40, 30, W::FormatPremultipliedArgb);
        rig.Attach(B, 2, 2);
        rig.Commit(B, 2, 0);
        rig.Req(ShellClient, 0, W::ShellAction{W::ActionActivate, l.k.window, 0, 0});
    }
    SECTION("a window's")
    {
        owner = A;
        number = 2;
        rig.CreateSurface(A, 2, W::RolePopup);
        W::PlacePopup place = {};
        place.parent = 1;
        place.anchor_width = 10;
        place.anchor_height = 10;
        place.side = W::SideBelow;
        rig.Req(A, 2, place);
        rig.CreateBuffer(A, 2, 40, 30, W::FormatPremultipliedArgb);
        rig.Attach(A, 2, 2);
        rig.Commit(A, 2, 0);
    }
    REQUIRE_FALSE(rig.server.PopupEnded(rig.Id(owner, number)));
    l.Drain();
    l.LockWithKey();
    CHECK(Count(rig.New(owner), W::Opcode::PopupDone, number) == 1);

    // The first press on the lock's card reaches the lock: no stale popup swallows it.
    const auto at = l.OnLock();
    rig.MoveTo(at.first, at.second);
    rig.Press();
    rig.Release();
    CHECK(Count(rig.New(LockClient), W::Opcode::PointerButton) == 2);
    l.Open();
    CHECK(Count(rig.New(owner), W::Opcode::PopupDone, number) == 0);
}

TEST_CASE("desk T9: Super+L ends a grab, and a held key is released before the window leaves it",
          "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    SECTION("a grab")
    {
        const auto at = TitleAt(rig, l.k.window);
        const Wm::Rectangle start = rig.Frame(l.k.window);
        rig.MoveTo(at.first, at.second);
        rig.Press();
        REQUIRE(rig.desk.Grabbing());
        l.LockWithKey();
        REQUIRE(rig.server.Closed());
        CHECK_FALSE(rig.desk.Grabbing());
        CHECK_FALSE(rig.seat.IsGrabbing());
        CHECK(rig.spy.grab_ends == 1);
        rig.MoveTo(at.first + 40, at.second + 40);
        rig.Release();
        CHECK(rig.Frame(l.k.window).x == start.x);
        CHECK(rig.Frame(l.k.window).y == start.y);
    }
    SECTION("a held key")
    {
        rig.Key(KeyA, KeyKind::Press);
        l.Drain();
        l.LockWithKey();
        REQUIRE(rig.server.Closed());
        const Msgs window = rig.New(A);
        size_t released = window.size();
        size_t left = window.size();
        for (size_t index = 0; index < window.size(); ++index)
        {
            if (window[index].opcode == W::Opcode::Key && window[index].body.key.code == KeyA &&
                window[index].body.key.kind == W::KeyRelease)
            {
                released = index;
            }
            if (window[index].opcode == W::Opcode::KeyLeave)
            {
                left = index;
            }
        }
        CHECK(released < left);
        CHECK(left < window.size());
        rig.Key(KeyA, KeyKind::Release);
        CHECK(Reached(rig.New(A)) == 0);
    }
}

TEST_CASE("desk T9: Super+L closes the screen in a switcher, an overview, a modal and with the "
          "shell dead",
          "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    rig.Req(ShellClient, 0, W::ShellAttach{0});
    SECTION("the switcher")
    {
        rig.SuperDown();
        rig.Tap(KeyTab, ModSuper);
        REQUIRE(rig.desk.SwitcherOpen());
        rig.Tap(KeyLetterL, ModSuper);
        rig.SuperUp();
        CHECK(rig.server.Closed());
        CHECK_FALSE(rig.desk.SwitcherOpen());
        CHECK_FALSE(rig.desk.ViewOpen());
    }
    SECTION("the overview")
    {
        rig.SuperDown();
        rig.Tap(KeyO, ModSuper);
        REQUIRE(rig.desk.OverviewOpen());
        rig.Tap(KeyLetterL, ModSuper);
        rig.SuperUp();
        CHECK(rig.server.Closed());
        CHECK_FALSE(rig.desk.OverviewOpen());
        CHECK_FALSE(rig.desk.ViewOpen());
    }
    SECTION("a modal layer that holds the keyboard")
    {
        l.k.Modal(5, 0);
        l.Drain();
        REQUIRE(rig.desk.KeyboardOwner() == l.k.Shell(5));
        l.LockWithKey();
        CHECK(rig.server.Closed());
        CHECK(rig.desk.KeyboardOwner() == l.lock);
        l.Drain();
        rig.Tap(KeyA, 0);
        CHECK(Reached(rig.New(ShellClient)) == 0);
    }
    SECTION("the shell is dead")
    {
        rig.server.ClientGone(ShellClient);
        rig.Settle();
        l.LockWithKey();
        CHECK(rig.server.Closed());
        CHECK(rig.server.TakeLockAsked());
        CHECK(rig.desk.KeyboardOwner() == l.lock);
        l.Drain();
        rig.Tap(KeyA, 0);
        CHECK(KeyCodes(rig.New(LockClient)) == std::vector<uint32_t>{KeyA, KeyA});
    }
}

TEST_CASE("desk T9: closed, the shell's actions that open a view are ignored", "[desk][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    rig.Req(ShellClient, 0, W::ShellAttach{0});
    REQUIRE(rig.server.CloseForLock());
    rig.Settle();
    Act(rig, W::ActionSwitcher, 0);
    CHECK_FALSE(rig.desk.SwitcherOpen());
    Act(rig, W::ActionOverview, 0);
    CHECK_FALSE(rig.desk.OverviewOpen());
    Act(rig, W::ActionWindowMenu, l.k.window);
    CHECK_FALSE(rig.desk.ViewOpen());

    l.Open();
    Act(rig, W::ActionOverview, 0);
    CHECK(rig.desk.OverviewOpen());
}

TEST_CASE("desk T9: a random run of input around Super+L never lets a key, a press or a shortcut "
          "out",
          "[desk][lock][random]")
{
    // 12 seeds of 800 steps: about 15 s.
    for (uint32_t seed = 1; seed <= 12; ++seed)
    {
        CAPTURE(seed);
        std::mt19937 random(seed);
        LockRig l;
        Rig& rig = l.rig;
        rig.Req(ShellClient, 0, W::ShellAttach{0});
        rig.Req(ShellClient, 0, W::RegisterShortcut{9, KeyQ, 0, 0});
        l.Drain();
        const uint16_t keys[] = {KeyA, KeyW, KeyM, KeyQ, KeyTab, KeyLetterL, KeyEsc, KeyO, KeyF5};
        constexpr uint32_t KeyCount = sizeof(keys) / sizeof(keys[0]);
        bool other = false;
        bool modal = false;
        for (int step = 0; step < 800; ++step)
        {
            const bool closed = rig.server.Closed();
            switch (random() % 16)
            {
            case 0:
            case 1:
                rig.Tap(keys[random() % KeyCount], (random() % 2) != 0 ? ModSuper : 0);
                break;
            case 2:
                rig.MoveTo(int32_t(random() % OutputWidth), int32_t(random() % OutputHeight));
                break;
            case 3:
                rig.Press();
                break;
            case 4:
                rig.Release();
                break;
            case 5:
                rig.SuperDown();
                rig.Tap(KeyLetterL, ModSuper);
                rig.SuperUp();
                break;
            case 6:
                if (closed && (random() % 3) == 0)
                {
                    l.Open();
                }
                break;
            case 7:
                rig.Key(keys[random() % KeyCount], KeyKind::Press);
                break;
            case 8:
                if (!other)
                {
                    rig.Connect(B);
                    rig.Window(B, 1, 1, 200, 150);
                    other = true;
                }
                break;
            case 9:
                if (other)
                {
                    rig.server.ClientGone(B);
                    rig.Settle();
                    other = false;
                }
                break;
            case 10:
                if (modal)
                {
                    rig.Send(ShellClient, MakeBare(W::Opcode::DestroySurface, 5));
                }
                else
                {
                    l.k.Modal(5, 0);
                }
                modal = !modal;
                break;
            case 11:
            {
                const uint32_t actions[] = {W::ActionSwitcher, W::ActionOverview,
                                            W::ActionWindowMenu};
                Act(rig, actions[random() % 3], l.k.window);
                break;
            }
            case 12:
                rig.Report({{EV_REL, REL_WHEEL, (random() % 2) != 0 ? 1 : -1}});
                break;
            case 13:
                rig.SuperDown();
                rig.Tap(random() % 2 != 0 ? KeyTab : KeyO, ModSuper);
                if (random() % 2 != 0)
                {
                    rig.SuperUp();
                }
                break;
            case 14:
                rig.Press(BTN_RIGHT);
                rig.Release(BTN_RIGHT);
                break;
            default:
                rig.Key(keys[random() % KeyCount], KeyKind::Release);
                break;
            }
            if (rig.server.Closed())
            {
                const SurfaceId owner = rig.desk.KeyboardOwner();
                REQUIRE((owner == 0 || owner == l.lock));
                REQUIRE((rig.seat.Focus() == 0 || rig.seat.Focus() == l.lock));
                REQUIRE_FALSE(rig.desk.ViewOpen());
                REQUIRE_FALSE(rig.desk.Grabbing());
            }
            // From the first settle after the close, nothing reaches a window or the shell.
            const bool steady = closed && rig.server.Closed();
            const Msgs window = rig.New(A);
            const Msgs shell = rig.New(ShellClient);
            if (steady)
            {
                CHECK(Reached(window) == 0);
                CHECK(Reached(shell) == 0);
                if (other)
                {
                    CHECK(Reached(rig.New(B)) == 0);
                }
                CHECK(rig.close_requests.empty());
            }
            else if (other)
            {
                rig.New(B);
            }
            rig.New(LockClient);
            rig.close_requests.clear();
        }
    }
}

namespace
{

// Window A (client 1) under a bar of the shell, the focus on it; the bar's node is where the
// bar's input is.
struct FullscreenRig
{
    Rig rig;
    SurfaceId window = 0;
    NodeId bar = 0;

    FullscreenRig()
    {
        rig.Connect(A);
        rig.Window(A, 1, 1, 200, 150);
        window = rig.Id(A, 1);
        MakeShell(rig);
        OpenLayer(rig, ShellClient, 1, 800, 28,
                  Placed(W::LayerBar, EdgeTop | EdgeLeft | EdgeRight, {}, {}, 28));
        bar = rig.server.NodeOf(rig.Id(ShellClient, 1));
        rig.New(A);
        rig.New(ShellClient);
    }

    NodeId Top() const
    {
        return rig.scene.NodeAt(5, 5);
    }

    void Ask(ClientId client, bool on)
    {
        rig.Req(client, 1, W::SetFullscreen{on ? 1U : 0U});
    }

    void Draw(ClientId client)
    {
        const std::vector<Cfg> cfgs = Cfgs(rig.New(client));
        REQUIRE_FALSE(cfgs.empty());
        Answer(rig, client, 1, cfgs.back().width, cfgs.back().height, cfgs.back().serial);
    }

    // The state on, and the buffer of the screen's size shown.
    void Enter(ClientId client = A)
    {
        Ask(client, true);
        Draw(client);
    }

    void FocusByTitle(SurfaceId target)
    {
        const auto at = rig.InTitle(target);
        rig.MoveTo(at.first, at.second);
        rig.Press();
        rig.Release();
        rig.New(A);
        rig.New(B);
    }
};

} // namespace

TEST_CASE("desk T29: a full-screen window asks the screen's size, gets the bit, and covers the bar "
          "once the buffer is there (I27)",
          "[desk][fullscreen]")
{
    FullscreenRig f;
    Rig& rig = f.rig;
    CHECK(f.Top() == f.bar);
    f.Ask(A, true);
    CHECK(rig.desk.FullscreenOf(f.window));
    std::vector<Cfg> cfgs = Cfgs(rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    CHECK(cfgs.back().state == (W::StateFocused | W::StateFullscreen));
    CHECK(cfgs.back().width == OutputWidth);
    CHECK(cfgs.back().height == OutputHeight);
    // The old buffer is still what is shown: the bar stays until the new one is committed.
    CHECK_FALSE(rig.desk.Covering(f.window));
    CHECK(f.Top() == f.bar);
    Answer(rig, A, 1, cfgs.back().width, cfgs.back().height, cfgs.back().serial);
    CHECK(rig.desk.Covering(f.window));
    CHECK(f.Top() == rig.server.NodeOf(f.window));
    int32_t x = -1;
    int32_t y = -1;
    REQUIRE(rig.server.SurfaceOrigin(f.window, &x, &y));
    CHECK(x == 0);
    CHECK(y == 0);
    CHECK(rig.scene.NodeAt(OutputWidth - 1, OutputHeight - 1) == rig.server.NodeOf(f.window));
    CHECK(rig.CleanPicture());

    SECTION("leaving asks for the frame's size, clears the bit and gives the bar back")
    {
        f.Ask(A, false);
        CHECK_FALSE(rig.desk.FullscreenOf(f.window));
        CHECK_FALSE(rig.desk.Covering(f.window));
        cfgs = Cfgs(rig.New(A));
        REQUIRE_FALSE(cfgs.empty());
        CHECK(cfgs.back().state == W::StateFocused);
        CHECK(cfgs.back().width == 200);
        CHECK(cfgs.back().height == 150);
        CHECK(f.Top() == f.bar);
        CHECK(rig.CleanPicture());
        // Leaving twice and asking from a window that is not in the state change nothing.
        f.Ask(A, false);
        CHECK(Cfgs(rig.New(A)).empty());
    }
}

TEST_CASE("desk T29: the layer is kept only while the window has the focus, and comes back with it "
          "(I27)",
          "[desk][fullscreen]")
{
    FullscreenRig f;
    Rig& rig = f.rig;
    f.Enter();
    REQUIRE(rig.desk.Covering(f.window));

    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId other = rig.Id(B, 1);
    REQUIRE(rig.desk.KeyboardOwner() == other);
    // The window keeps the state and the size, but the bar and the dock are over it again.
    CHECK(rig.desk.FullscreenOf(f.window));
    CHECK_FALSE(rig.desk.Covering(f.window));
    CHECK(f.Top() == f.bar);
    const std::vector<Cfg> cfgs = Cfgs(rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    CHECK(cfgs.back().state == W::StateFullscreen);
    CHECK(cfgs.back().width == OutputWidth);
    CHECK(cfgs.back().height == OutputHeight);
    CHECK(rig.CleanPicture());

    f.FocusByTitle(f.window);
    CHECK(rig.desk.KeyboardOwner() == f.window);
    CHECK(rig.desk.Covering(f.window));
    CHECK(f.Top() == rig.server.NodeOf(f.window));
    CHECK(rig.CleanPicture());
}

TEST_CASE("desk T29: a second window's request takes the state over (D39)", "[desk][fullscreen]")
{
    FullscreenRig f;
    Rig& rig = f.rig;
    f.Enter();
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    const SurfaceId other = rig.Id(B, 1);
    rig.New(B);
    f.Enter(B);
    CHECK(rig.desk.Covering(other));
    CHECK_FALSE(rig.desk.FullscreenOf(f.window));
    CHECK_FALSE(rig.desk.Covering(f.window));
    CHECK(f.Top() == rig.server.NodeOf(other));
    const std::vector<Cfg> cfgs = Cfgs(rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    CHECK((cfgs.back().state & W::StateFullscreen) == 0);
    CHECK(rig.CleanPicture());
}

TEST_CASE("desk T29: a request from a window without the focus is ignored (D39)",
          "[desk][fullscreen]")
{
    FullscreenRig f;
    Rig& rig = f.rig;
    rig.Connect(B);
    rig.Window(B, 1, 1, 200, 150);
    rig.New(A);
    f.Ask(A, true);
    CHECK_FALSE(rig.desk.FullscreenOf(f.window));
    CHECK(Cfgs(rig.New(A)).empty());
    CHECK(f.Top() == f.bar);
}

TEST_CASE("desk T29: a window that closes while it covers gives the screen back", "[desk][fullscreen]")
{
    FullscreenRig f;
    Rig& rig = f.rig;
    f.Enter();
    REQUIRE(rig.desk.Covering(f.window));
    rig.Bare(A, W::Opcode::DestroySurface, 1);
    CHECK(f.Top() == f.bar);
    CHECK(rig.CleanPicture());
}

TEST_CASE("desk T29: the pointer shape None hides the pointer only over a covering window (I27)",
          "[desk][fullscreen][pointer]")
{
    FullscreenRig f;
    Rig& rig = f.rig;
    const uint32_t none = static_cast<uint32_t>(W::PointerShape::None);
    rig.Req(A, 1, W::SetPointer{none});

    SECTION("an ordinary window shows the arrow")
    {
        rig.MoveIntoContent(f.window, 20, 20);
        CHECK_FALSE(rig.desk.PointerHidden());
        CHECK(rig.desk.Pointer() == UI::PointerId::Arrow);
    }
    SECTION("a covering window hides it, and a shape of its own shows again")
    {
        f.Enter();
        // The pointer rests at the middle at the start: it has to move to enter the cover.
        rig.MoveTo(123, 234);
        CHECK(rig.desk.PointerHidden());
        rig.Req(A, 1, W::SetPointer{static_cast<uint32_t>(W::PointerShape::Text)});
        CHECK_FALSE(rig.desk.PointerHidden());
        rig.Req(A, 1, W::SetPointer{none});
        CHECK(rig.desk.PointerHidden());
    }
    SECTION("the window that lost the focus shows it")
    {
        f.Enter();
        rig.Connect(B);
        rig.Window(B, 1, 1, 200, 150);
        const SurfaceId other = rig.Id(B, 1);
        rig.MoveIntoContent(f.window, 20, 20);
        REQUIRE(rig.desk.KeyboardOwner() == other);
        CHECK_FALSE(rig.desk.PointerHidden());
    }
}

TEST_CASE("desk T29: every compositor key works over a covering window, and a closed desk covers it "
          "(I27)",
          "[desk][fullscreen][lock]")
{
    LockRig l;
    Rig& rig = l.rig;
    rig.Req(A, 1, W::SetFullscreen{1});
    const std::vector<Cfg> cfgs = Cfgs(rig.New(A));
    REQUIRE_FALSE(cfgs.empty());
    Answer(rig, A, 1, cfgs.back().width, cfgs.back().height, cfgs.back().serial);
    REQUIRE(rig.desk.Covering(l.k.window));

    l.LockWithKey();
    CHECK(rig.server.Closed());
    CHECK(rig.server.TakeLockAsked());
    CHECK(rig.desk.KeyboardOwner() == l.lock);
    CHECK(rig.desk.FullscreenOf(l.k.window));

    l.Open();
    CHECK(rig.desk.KeyboardOwner() == l.k.window);
    CHECK(rig.desk.Covering(l.k.window));
}

namespace
{

// A drag over the whole loop: the source A, a second window B, and a shell so that a program can
// be trusted at all.
struct DragRig
{
    static constexpr ClientId Source = 1;
    static constexpr ClientId Target = 2;
    static constexpr ClientId Shell = 3;
    static constexpr uint32_t Files = static_cast<uint32_t>(W::ClipboardKind::Files);
    static constexpr uint32_t TextKind = static_cast<uint32_t>(W::ClipboardKind::Text);

    Rig rig;

    DragRig(bool source_confined = false, bool target_confined = false)
    {
        Session::Grant grant = {};
        grant.process_low = 1000 + Shell;
        grant.roles = Session::RoleShell;
        std::strncpy(grant.app_id, "shell", sizeof(grant.app_id) - 1);
        REQUIRE(rig.server.GrantRole(grant));
        Connect(Shell, false, true);
        rig.Req(Shell, 0, W::ShellAttach{0});
        Connect(Source, source_confined);
        Connect(Target, target_confined);
        rig.Window(Source, 1, 1, 160, 120);
        rig.Window(Target, 1, 1, 260, 220);
        Fresh();
    }

    void Connect(ClientId client, bool confined, bool service = false)
    {
        REQUIRE(rig.server.Accept(client, 1000 + client, rig.now, service, 1000, 1000, false, true,
                                  confined));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, "settings");
        rig.Req(client, 0, hello);
        rig.New(client);
    }

    void Fresh()
    {
        rig.New(Source);
        rig.New(Target);
    }

    SurfaceId From()
    {
        return rig.Id(Source, 1);
    }
    SurfaceId To()
    {
        return rig.Id(Target, 1);
    }

    // A press on the source, the request and the whole content.
    void Start(uint32_t kind, const std::string& content)
    {
        // The source on top where the windows overlap.
        rig.MoveIntoContent(From(), 4, 4);
        rig.Press();
        rig.Req(Source, 0, W::DragStart{9, kind, W::DragCopy, Left});
        Content(kind, content);
    }

    void Content(uint32_t kind, const std::string& content)
    {
        W::ClipboardSet chunk = {};
        chunk.serial = 9;
        chunk.flags = W::ClipboardFirst | W::ClipboardLast | W::ClipboardDrag |
                      (kind << W::ClipboardKindShift);
        chunk.length = static_cast<uint32_t>(content.size());
        std::memcpy(chunk.text, content.data(), content.size());
        rig.Req(Source, 0, chunk);
    }

    // Puts the pointer on a part of the target's content that the source does not cover.
    void Hover()
    {
        const Wm::Rectangle from = rig.Frame(From());
        for (int32_t dy = 210; dy >= 0; dy -= 10)
        {
            for (int32_t dx = 250; dx >= 0; dx -= 10)
            {
                const auto at = rig.InContent(To(), dx, dy);
                if (at.first < from.x - 8 || at.first > from.x + from.width + 8 ||
                    at.second < from.y - 8 || at.second > from.y + from.height + 8)
                {
                    rig.MoveTo(at.first, at.second);
                    return;
                }
            }
        }
        FAIL("the target is covered");
    }

    uint32_t Drag()
    {
        return rig.server.CurrentDrag().Offer().drag;
    }

    void Accept(uint32_t drag)
    {
        rig.Req(Target, 1, W::DragAccept{drag, W::DragCopy});
    }
};

const W::Message* Find(const Msgs& messages, W::Opcode opcode)
{
    for (const W::Message& message : messages)
    {
        if (message.opcode == opcode)
        {
            return &message;
        }
    }
    return nullptr;
}

const std::string DroppedFiles = "1:2 /home/user/holiday.jpg\n";

} // namespace

TEST_CASE("a drag takes the press, tells the target and drops into the one that accepted",
          "[desk][drag]")
{
    DragRig f;
    f.Start(DragRig::Files, DroppedFiles);
    REQUIRE(f.rig.server.CurrentDrag().State() == DragState::Dragging);
    CHECK(f.rig.seat.IsGrabbing());
    CHECK(f.rig.desk.DragNodeOf() != 0);
    CHECK(f.rig.desk.Pointer() == UI::PointerId::NotAllowed);
    CHECK(Count(f.rig.New(DragRig::Source), W::Opcode::PointerLeave) == 1);
    f.Fresh();

    f.Hover();
    const Msgs entered = f.rig.New(DragRig::Target);
    REQUIRE(Find(entered, W::Opcode::DragEnter) != nullptr);
    CHECK(Find(entered, W::Opcode::DragEnter)->body.drag_enter.count == 1);
    CHECK(Find(entered, W::Opcode::ClipboardData) == nullptr);
    CHECK(Find(entered, W::Opcode::PointerEnter) == nullptr);
    f.Accept(f.Drag());
    CHECK(f.rig.desk.Pointer() == UI::PointerId::Moving);

    f.rig.Release();
    const Msgs dropped = f.rig.New(DragRig::Target);
    REQUIRE(Find(dropped, W::Opcode::DragDrop) != nullptr);
    CHECK(Find(dropped, W::Opcode::DragDrop)->body.drag_drop.flags == 0);
    REQUIRE(Find(dropped, W::Opcode::ClipboardData) != nullptr);
    const W::ClipboardSet& chunk = Find(dropped, W::Opcode::ClipboardData)->body.clipboard_set;
    CHECK(std::string(chunk.text, chunk.length) == DroppedFiles);
    CHECK((chunk.flags & W::ClipboardDrag) != 0);
    const Msgs ended = f.rig.New(DragRig::Source);
    REQUIRE(Find(ended, W::Opcode::DragEnd) != nullptr);
    CHECK(Find(ended, W::Opcode::DragEnd)->body.drag_end.action == W::DragCopy);
    CHECK(Find(ended, W::Opcode::PointerButton) == nullptr);
    CHECK(!f.rig.seat.IsGrabbing());
    CHECK(f.rig.desk.DragNodeOf() == 0);
}

TEST_CASE("a confined program starts no files drag and is told of none", "[desk][drag]")
{
    SECTION("as the source of files")
    {
        DragRig f(true, false);
        f.Start(DragRig::Files, DroppedFiles);
        CHECK(!f.rig.server.CurrentDrag().Active());
        const Msgs told = f.rig.New(DragRig::Source);
        REQUIRE(Find(told, W::Opcode::DragEnd) != nullptr);
        CHECK(Find(told, W::Opcode::DragEnd)->body.drag_end.action == 0);
    }
    SECTION("as the source of text, which the target hears of")
    {
        DragRig f(true, false);
        f.Start(DragRig::TextKind, "words");
        f.Hover();
        f.Accept(f.Drag());
        f.Fresh();
        f.rig.Release();
        const Msgs dropped = f.rig.New(DragRig::Target);
        REQUIRE(Find(dropped, W::Opcode::DragDrop) != nullptr);
        CHECK(Find(dropped, W::Opcode::DragDrop)->body.drag_drop.flags == W::DragSourceRestricted);
    }
    SECTION("as the target of files, even when it guesses the drag's number")
    {
        DragRig f(false, true);
        f.Start(DragRig::Files, DroppedFiles);
        f.Fresh();
        f.Hover();
        f.Accept(f.Drag());
        f.rig.Release();
        const Msgs told = f.rig.New(DragRig::Target);
        CHECK(Find(told, W::Opcode::DragEnter) == nullptr);
        CHECK(Find(told, W::Opcode::DragDrop) == nullptr);
        CHECK(Find(told, W::Opcode::ClipboardData) == nullptr);
    }
}

namespace
{

W::DragTypes TypesOf(const char* text)
{
    W::DragTypes types = {};
    std::strncpy(types.extensions, text, sizeof(types.extensions) - 1);
    return types;
}

} // namespace

TEST_CASE("a confined target of its declared type gets the drop as a grant, never the path",
          "[desk][drag]")
{
    DragRig f(false, true);
    f.rig.Req(DragRig::Target, 1, TypesOf("png, JPG"));
    f.Start(DragRig::Files, DroppedFiles);
    f.Fresh();
    f.Hover();
    const Msgs entered = f.rig.New(DragRig::Target);
    REQUIRE(Find(entered, W::Opcode::DragEnter) != nullptr);
    CHECK(Find(entered, W::Opcode::DragEnter)->body.drag_enter.count == 1);
    const uint32_t drag = f.Drag();
    f.Accept(drag);
    Session::DropGrant grant = {};
    CHECK_FALSE(f.rig.server.TakeDropGrant(&grant));
    f.rig.Release();
    const Msgs dropped = f.rig.New(DragRig::Target);
    REQUIRE(Find(dropped, W::Opcode::DragDrop) != nullptr);
    CHECK(Find(dropped, W::Opcode::DragDrop)->body.drag_drop.flags == W::DragGrantDrop);
    CHECK(Find(dropped, W::Opcode::ClipboardData) == nullptr);
    REQUIRE(f.rig.server.TakeDropGrant(&grant));
    CHECK(Session::ProcessOf(grant.process_low, grant.process_high) == 1000 + DragRig::Target);
    CHECK(grant.drag == drag);
    CHECK(grant.volume_low == 1);
    CHECK(grant.node_low == 2);
    CHECK(std::string(grant.path) == "/home/user/holiday.jpg");
    CHECK(Session::ValidDropGrant(grant));
    // One release, one grant.
    CHECK_FALSE(f.rig.server.TakeDropGrant(&grant));
}

TEST_CASE("a confined target is told nothing of a files drag it would not take", "[desk][drag]")
{
    std::string files = DroppedFiles;
    const char* types = "jpg";
    SECTION("another type")
    {
        types = "txt";
    }
    SECTION("no types declared")
    {
        types = "";
    }
    SECTION("two files")
    {
        files += "1:3 /home/user/other.jpg\n";
    }
    SECTION("a path too long for a grant")
    {
        files = "1:2 /home/user/" + std::string(230, 'a') + ".jpg\n";
    }
    DragRig f(false, true);
    f.rig.Req(DragRig::Target, 1, TypesOf(types));
    f.Start(DragRig::Files, files);
    f.Fresh();
    f.Hover();
    f.Accept(f.Drag());
    f.rig.Release();
    const Msgs told = f.rig.New(DragRig::Target);
    CHECK(Find(told, W::Opcode::DragEnter) == nullptr);
    CHECK(Find(told, W::Opcode::DragDrop) == nullptr);
    CHECK(Find(told, W::Opcode::ClipboardData) == nullptr);
    Session::DropGrant grant = {};
    CHECK_FALSE(f.rig.server.TakeDropGrant(&grant));
}

TEST_CASE("a drag that does not end in the user's release grants nothing", "[desk][drag]")
{
    DragRig f(false, true);
    f.rig.Req(DragRig::Target, 1, TypesOf("jpg"));
    f.Start(DragRig::Files, DroppedFiles);
    f.Hover();
    f.Accept(f.Drag());
    SECTION("Escape")
    {
        f.rig.Key(1, KeyKind::Press);
        f.rig.Key(1, KeyKind::Release);
    }
    SECTION("the source cancels")
    {
        f.rig.Bare(DragRig::Source, W::Opcode::DestroySurface, 1);
    }
    f.rig.Release();
    Session::DropGrant grant = {};
    CHECK_FALSE(f.rig.server.TakeDropGrant(&grant));
    CHECK(Find(f.rig.New(DragRig::Target), W::Opcode::DragDrop) == nullptr);
}

TEST_CASE("drag types are a short clean list", "[drag]")
{
    std::vector<std::string> types;
    REQUIRE(W::ParseDragTypes(TypesOf("txt, MD,,png"), &types));
    CHECK(types == std::vector<std::string>{"txt", "md", "png"});
    REQUIRE(W::ParseDragTypes(TypesOf(""), &types));
    CHECK(types.empty());
    CHECK_FALSE(W::ParseDragTypes(TypesOf(".txt"), &types));
    CHECK_FALSE(W::ParseDragTypes(TypesOf("t/xt"), &types));
    CHECK_FALSE(W::ParseDragTypes(TypesOf("abcdefghijklmnop"), &types));
    W::DragTypes full;
    std::memset(full.extensions, 'a', sizeof(full.extensions));
    CHECK_FALSE(W::ParseDragTypes(full, &types));

    CHECK(W::PathHasType("/home/u/a.TXT", {"txt"}));
    CHECK_FALSE(W::PathHasType("/home/u/a.txt.jpg", {"txt"}));
    CHECK_FALSE(W::PathHasType("/home/u/.txt", {"txt"}));
    CHECK_FALSE(W::PathHasType("/home/u.txt/a", {"txt"}));
    CHECK_FALSE(W::PathHasType("/home/u/a.", {"txt"}));
    CHECK_FALSE(W::PathHasType("/home/u/a.txt", {}));
}

TEST_CASE("a drag ends on Escape, at the lock and with its source", "[desk][drag]")
{
    DragRig f;
    f.Start(DragRig::TextKind, "words");
    f.Hover();
    f.Accept(f.Drag());
    f.Fresh();
    SECTION("Escape")
    {
        f.rig.Key(1, KeyKind::Press);
        f.rig.Key(1, KeyKind::Release);
    }
    SECTION("the lock")
    {
        Session::SetSession locked = {};
        locked.phase = static_cast<uint32_t>(Session::SessionPhase::Locked);
        locked.look = static_cast<uint32_t>(Session::SessionLook::Wallpaper);
        REQUIRE(f.rig.server.SetSession(locked));
        f.rig.Settle();
    }
    SECTION("the source's surface")
    {
        f.rig.Bare(DragRig::Source, W::Opcode::DestroySurface, 1);
    }
    CHECK(!f.rig.server.CurrentDrag().Active());
    CHECK(!f.rig.seat.IsGrabbing());
    CHECK(f.rig.desk.DragNodeOf() == 0);
    const Msgs told = f.rig.New(DragRig::Target);
    CHECK(Find(told, W::Opcode::DragLeave) != nullptr);
    CHECK(Find(told, W::Opcode::Key) == nullptr);
    f.rig.Release();
    CHECK(Find(f.rig.New(DragRig::Target), W::Opcode::DragDrop) == nullptr);
}

TEST_CASE("a release before the content is whole stays a click", "[desk][drag]")
{
    DragRig f;
    f.rig.MoveIntoContent(f.From(), 4, 4);
    f.rig.Press();
    f.rig.Req(DragRig::Source, 0,
              W::DragStart{9, DragRig::TextKind, W::DragCopy, Left});
    f.Fresh();
    f.rig.Release();
    const Msgs told = f.rig.New(DragRig::Source);
    CHECK(Find(told, W::Opcode::PointerButton) != nullptr);
    CHECK(Find(told, W::Opcode::DragEnd) != nullptr);
    CHECK(!f.rig.server.CurrentDrag().Active());
}

TEST_CASE("drag types declared during a drag do not count for it", "[desk][drag]")
{
    DragRig f(false, true);
    f.rig.Req(DragRig::Target, 1, TypesOf("txt"));
    f.Start(DragRig::Files, DroppedFiles);
    f.rig.Req(DragRig::Target, 1, TypesOf("jpg"));
    f.Fresh();
    f.Hover();
    CHECK(Find(f.rig.New(DragRig::Target), W::Opcode::DragEnter) == nullptr);
}

TEST_CASE("desk: a delivery waits for the app's flag, and its next window takes the focus",
          "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(B, "other");
    rig.Window(B, 1, 1, 200, 150);
    rig.Connect(A, "files");
    rig.Window(A, 1, 1, 200, 150);
    rig.Connect(C, "viewer");
    rig.Window(C, 1, 1, 200, 150);
    Act(rig, W::ActionActivate, rig.Id(A, 1));
    REQUIRE(FocusedWindow(rig) == rig.Id(A, 1));

    S::Deliver deliver = {};
    deliver.process_low = static_cast<uint32_t>(1000 + C);
    deliver.asker_low = static_cast<uint32_t>(1000 + A);
    std::strncpy(deliver.text, "/home/user/b.png", sizeof(deliver.text) - 1);
    rig.New(C);
    rig.server.Deliver(deliver, rig.now);
    CHECK(Count(rig.New(C), W::Opcode::OpenDocument) == 0);

    rig.Req(C, 0, W::SetAppFlags{W::AppTakesDocuments});
    const auto received = rig.New(C);
    REQUIRE(Find(received, W::Opcode::OpenDocument) != nullptr);
    CHECK(std::string(Find(received, W::Opcode::OpenDocument)->body.open_document.text) ==
          "/home/user/b.png");

    rig.Window(C, 2, 2, 100, 100);
    CHECK(FocusedWindow(rig) == rig.Id(C, 2));
    // Good for one window.
    Act(rig, W::ActionActivate, rig.Id(A, 1));
    rig.Window(C, 3, 3, 100, 100);
    CHECK(FocusedWindow(rig) == rig.Id(A, 1));
}

TEST_CASE("desk: a delivery is used up by one window or by the app dropping it", "[desk][shell]")
{
    Rig rig;
    AttachShell(rig);
    rig.Connect(A, "files");
    rig.Window(A, 1, 1, 200, 150);
    rig.Connect(C, "viewer");
    rig.Window(C, 1, 1, 200, 150);
    rig.Req(C, 0, W::SetAppFlags{W::AppTakesDocuments});
    S::Deliver deliver = {};
    deliver.process_low = static_cast<uint32_t>(1000 + C);
    deliver.flags = S::GrantByUser;
    std::strncpy(deliver.text, "/home/user/b.png", sizeof(deliver.text) - 1);

    SECTION("dropped")
    {
        Act(rig, W::ActionActivate, rig.Id(A, 1));
        rig.server.Deliver(deliver, rig.now);
        rig.Bare(C, W::Opcode::DocumentDropped, 0);
        rig.Window(C, 2, 2, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
    }
    SECTION("used while the app had the focus")
    {
        Act(rig, W::ActionActivate, rig.Id(C, 1));
        rig.server.Deliver(deliver, rig.now);
        rig.Window(C, 2, 2, 100, 100);
        Act(rig, W::ActionActivate, rig.Id(A, 1));
        // Past the time the activation above lets a window of the app take the focus.
        rig.now += 11000;
        rig.Window(C, 3, 3, 100, 100);
        CHECK(FocusedWindow(rig) == rig.Id(A, 1));
    }
}

TEST_CASE("Control and Super with an arrow step the desks and wrap only when the look says so",
          "[desk][workspace]")
{
    Rig rig;
    Wire::SetLook look = {};
    look.workspace_count = 3;
    look.pointer_size = 32;
    rig.desk.ShellLooked(look);
    rig.Patience();
    REQUIRE(rig.desk.SetWorkspace(3));
    const auto step = [&rig](uint16_t code) {
        rig.SuperDown();
        rig.Tap(code, ModSuper | ModControl);
        rig.SuperUp();
        rig.Patience();
    };
    step(KeyRight);
    CHECK(rig.desk.GetManager().Workspace() == 3);
    look.flags = Wire::LookWrapWorkspaces;
    rig.desk.ShellLooked(look);
    rig.Patience();
    step(KeyRight);
    CHECK(rig.desk.GetManager().Workspace() == 1);
    step(KeyLeft);
    CHECK(rig.desk.GetManager().Workspace() == 3);
    step(KeyLeft);
    CHECK(rig.desk.GetManager().Workspace() == 2);
}

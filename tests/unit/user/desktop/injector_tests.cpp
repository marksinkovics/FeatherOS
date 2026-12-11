#include <catch2/catch_test_macros.hpp>

#include "fake_transport.h"
#include "libc/include/featheros/framebuffer.h"
#include "libc/include/featheros/input.h"
#include "user/desktop/compositor/desk.h"
#include "user/desktop/compositor/injector.h"
#include "user/desktop/compositor/round.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/shell_link.h"
#include "user/desktop/compositor/stage.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/graphics/surface.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <random>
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

constexpr int32_t Width = 640;
constexpr int32_t Height = 480;

std::string Say(const char* call, std::initializer_list<int64_t> values)
{
    std::string line = call;
    for (const int64_t value : values)
    {
        line += ' ' + std::to_string(value);
    }
    return line;
}

// Records every SeatHost call, the times apart, and passes it on to `next` if there is one.
class Recorder final : public SeatHost
{
public:
    SeatHost* next = nullptr;
    std::vector<std::string> calls;
    std::vector<uint32_t> times;

    SurfaceId SurfaceAt(int32_t x, int32_t y) override
    {
        return next != nullptr ? next->SurfaceAt(x, y) : 7;
    }
    bool SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) override
    {
        if (next != nullptr)
        {
            return next->SurfaceOrigin(surface, x, y);
        }
        *x = 0;
        *y = 0;
        return true;
    }
    void PointerEnter(SurfaceId surface, int32_t x, int32_t y) override
    {
        calls.push_back(Say("enter", {surface, x, y}));
        if (next != nullptr)
        {
            next->PointerEnter(surface, x, y);
        }
    }
    void PointerLeave(SurfaceId surface) override
    {
        calls.push_back(Say("leave", {surface}));
        if (next != nullptr)
        {
            next->PointerLeave(surface);
        }
    }
    void PointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time) override
    {
        calls.push_back(Say("motion", {surface, x, y}));
        times.push_back(time);
        if (next != nullptr)
        {
            next->PointerMotion(surface, x, y, time);
        }
    }
    void PointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time,
                       uint32_t modifiers) override
    {
        calls.push_back(Say("button", {surface, button, pressed, modifiers}));
        times.push_back(time);
        if (next != nullptr)
        {
            next->PointerButton(surface, button, pressed, time, modifiers);
        }
    }
    void PointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                       uint32_t time) override
    {
        calls.push_back(Say("scroll", {surface, horizontal, vertical}));
        times.push_back(time);
        if (next != nullptr)
        {
            next->PointerScroll(surface, horizontal, vertical, time);
        }
    }
    void Wheel(int32_t x, int32_t y, int32_t horizontal, int32_t vertical, uint32_t time) override
    {
        calls.push_back(Say("wheel", {x, y, horizontal, vertical}));
        times.push_back(time);
        if (next != nullptr)
        {
            next->Wheel(x, y, horizontal, vertical, time);
        }
    }
    void KeyEnter(SurfaceId surface, uint32_t modifiers) override
    {
        calls.push_back(Say("keyenter", {surface, modifiers}));
        if (next != nullptr)
        {
            next->KeyEnter(surface, modifiers);
        }
    }
    void KeyLeave(SurfaceId surface) override
    {
        calls.push_back(Say("keyleave", {surface}));
        if (next != nullptr)
        {
            next->KeyLeave(surface);
        }
    }
    void Key(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
             uint32_t time) override
    {
        calls.push_back(Say("key", {surface, code, static_cast<int64_t>(kind), modifiers}));
        times.push_back(time);
        if (next != nullptr)
        {
            next->Key(surface, code, kind, modifiers, time);
        }
    }
    PressResult Press(int32_t x, int32_t y, uint32_t button, uint32_t modifiers,
                      uint32_t time) override
    {
        calls.push_back(Say("press", {x, y, button, modifiers}));
        times.push_back(time);
        if (next != nullptr)
        {
            return next->Press(x, y, button, modifiers, time);
        }
        // A press right of the middle grabs, so a drag goes through the grab calls too.
        PressResult result = {};
        result.action = x > Width / 2 ? PressAction::Grab : PressAction::Deliver;
        result.focus = 7;
        return result;
    }
    void GrabMotion(int32_t x, int32_t y, uint32_t time) override
    {
        calls.push_back(Say("grabmotion", {x, y}));
        times.push_back(time);
        if (next != nullptr)
        {
            next->GrabMotion(x, y, time);
        }
    }
    void GrabEnd(bool cancelled, uint32_t time) override
    {
        calls.push_back(Say("grabend", {cancelled}));
        times.push_back(time);
        if (next != nullptr)
        {
            next->GrabEnd(cancelled, time);
        }
    }
    void Hover(int32_t x, int32_t y) override
    {
        calls.push_back(Say("hover", {x, y}));
        if (next != nullptr)
        {
            next->Hover(x, y);
        }
    }
    bool TakeKey(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t time) override
    {
        calls.push_back(Say("take", {code, static_cast<int64_t>(kind), modifiers}));
        times.push_back(time);
        return next != nullptr && next->TakeKey(code, kind, modifiers, time);
    }
    void ModifiersChanged(uint32_t modifiers, bool super_held) override
    {
        calls.push_back(Say("modifiers", {modifiers, super_held}));
        if (next != nullptr)
        {
            next->ModifiersChanged(modifiers, super_held);
        }
    }
    void InputReset() override
    {
        calls.push_back("reset");
        if (next != nullptr)
        {
            next->InputReset();
        }
    }
};

// The records Scene::Report gives the seat for one report of the tablet.
void Report(Seat& seat, int32_t x, int32_t y, std::initializer_list<std::pair<int, bool>> buttons,
            int32_t wheel = 0)
{
    seat.MouseRecord(EV_ABS, ABS_X, PixelToAbsolute(x, Width), 0);
    seat.MouseRecord(EV_ABS, ABS_Y, PixelToAbsolute(y, Height), 0);
    for (const auto& [button, pressed] : buttons)
    {
        seat.MouseRecord(EV_KEY, static_cast<uint16_t>(button), pressed ? 1 : 0, 0);
    }
    if (wheel != 0)
    {
        seat.MouseRecord(EV_REL, REL_WHEEL, wheel, 0);
    }
    seat.MouseRecord(EV_SYN, SYN_REPORT, 0, 0);
}

void InjectAt(Injector& injector, Seat& seat, int32_t x, int32_t y, uint32_t buttons,
            int32_t wheel = 0, uint32_t time = 0)
{
    REQUIRE(injector.Queue(W::InjectPointer{1, x, y, buttons, wheel, 0}));
    injector.Apply(seat, time, Width, Height);
}

void Inject(Injector& injector, Seat& seat, uint32_t code, bool pressed, uint32_t time = 0)
{
    REQUIRE(injector.Queue(W::InjectKey{1, code, pressed ? 1U : 0U}));
    injector.Apply(seat, time, Width, Height);
}

} // namespace

TEST_CASE("injector T13: every pixel comes back from the tablet's range", "[desktop][inject]")
{
    std::vector<int32_t> sides = {1, 2, 3, 640, 1366, 1920, 2560, 3840, 16384};
    std::mt19937 random(13);
    for (int count = 0; count < 200; ++count)
    {
        sides.push_back(1 + static_cast<int32_t>(random() % 16383));
    }
    for (const int32_t side : sides)
    {
        int32_t wrong = 0;
        for (int32_t pixel = 0; pixel < side; ++pixel)
        {
            wrong += MapAbsolute(PixelToAbsolute(pixel, side), side) == pixel ? 0 : 1;
        }
        CAPTURE(side);
        CHECK(wrong == 0);
    }
    CHECK(PixelToAbsolute(-5, 640) == 0);
    CHECK(PixelToAbsolute(9000, 640) == 32767);
}

TEST_CASE("injector T15: injected input makes the seat calls a device makes", "[desktop][inject]")
{
    Recorder device;
    Recorder injected;
    Seat real(&device, false);
    Seat fake(&injected, false);
    real.SetOutput(Width, Height);
    fake.SetOutput(Width, Height);
    real.SetFocus(7);
    fake.SetFocus(7);
    Injector injector;

    // A chord.
    real.KeyEvent(KEY_LEFTCTRL, KeyKind::Press, ModControl, 0);
    real.KeyEvent(KEY_C, KeyKind::Press, ModControl, 0);
    real.KeyEvent(KEY_C, KeyKind::Release, ModControl, 0);
    real.KeyEvent(KEY_LEFTCTRL, KeyKind::Release, 0, 0);
    Inject(injector, fake, KEY_LEFTCTRL, true, 40);
    Inject(injector, fake, KEY_C, true, 40);
    Inject(injector, fake, KEY_C, false, 40);
    Inject(injector, fake, KEY_LEFTCTRL, false, 40);
    // A click.
    Report(real, 10, 20, {});
    Report(real, 10, 20, {{BTN_LEFT, true}});
    Report(real, 10, 20, {{BTN_LEFT, false}});
    InjectAt(injector, fake, 10, 20, 0, 0, 40);
    InjectAt(injector, fake, 10, 20, 1, 0, 40);
    InjectAt(injector, fake, 10, 20, 0, 0, 40);
    // A drag that grabs, with a second button inside it.
    Report(real, 600, 100, {{BTN_LEFT, true}});
    Report(real, 500, 200, {{BTN_RIGHT, true}});
    Report(real, 400, 300, {{BTN_LEFT, false}, {BTN_RIGHT, false}});
    InjectAt(injector, fake, 600, 100, 1, 0, 40);
    InjectAt(injector, fake, 500, 200, 3, 0, 40);
    InjectAt(injector, fake, 400, 300, 0, 0, 40);
    // A scroll.
    Report(real, 100, 100, {}, -3);
    InjectAt(injector, fake, 100, 100, 0, -3, 40);

    CHECK(injected.calls == device.calls);
    CHECK_FALSE(injector.Holding());
    for (const char* kind : {"key ", "button ", "grabmotion ", "grabend 0", "scroll "})
    {
        CAPTURE(kind);
        CHECK(std::any_of(injected.calls.begin(), injected.calls.end(),
                          [kind](const std::string& call) { return call.rfind(kind, 0) == 0; }));
    }
    REQUIRE_FALSE(injected.times.empty());
    CHECK(std::all_of(injected.times.begin(), injected.times.end(),
                      [](uint32_t time) { return time == 40; }));
}

TEST_CASE("injector T17: modifiers follow the held keys", "[desktop][inject]")
{
    Recorder host;
    Seat seat(&host, false);
    seat.SetOutput(Width, Height);
    seat.SetFocus(7);
    Injector injector;
    Inject(injector, seat, KEY_LEFTMETA, true);
    // As the kernel: a modifier's own press has its bit already.
    CHECK(seat.Modifiers() == ModSuper);
    Inject(injector, seat, KEY_RIGHTSHIFT, true);
    CHECK(seat.Modifiers() == (ModSuper | ModShift));
    host.calls.clear();
    Inject(injector, seat, KEY_3, true);
    const std::string three =
        Say("key", {7, KEY_3, static_cast<int64_t>(KeyKind::Press), ModSuper | ModShift});
    CHECK(std::count(host.calls.begin(), host.calls.end(), three) == 1);
    Inject(injector, seat, KEY_3, false);
    Inject(injector, seat, KEY_LEFTSHIFT, true);
    Inject(injector, seat, KEY_RIGHTSHIFT, false);
    CHECK(seat.Modifiers() == (ModSuper | ModShift));
    Inject(injector, seat, KEY_LEFTSHIFT, false);
    CHECK(seat.Modifiers() == ModSuper);
    Inject(injector, seat, KEY_LEFTMETA, false);
    CHECK(seat.Modifiers() == 0);
    for (const uint32_t code : {KEY_LEFTCTRL, KEY_RIGHTCTRL, KEY_LEFTALT, KEY_RIGHTALT})
    {
        Inject(injector, seat, code, true);
    }
    CHECK(seat.Modifiers() == (ModControl | ModAlt));

    host.calls.clear();
    Inject(injector, seat, KEY_A, false);
    CHECK(host.calls.empty());
}

TEST_CASE("injector: a press of a held key is dropped, never a repeat", "[desktop][inject]")
{
    Recorder host;
    Seat seat(&host, false);
    seat.SetOutput(Width, Height);
    seat.SetFocus(7);
    Injector injector;
    Inject(injector, seat, KEY_A, true);
    host.calls.clear();
    REQUIRE(injector.Queue(W::InjectKey{9, KEY_A, 1}));
    CHECK(injector.Apply(seat, 0, Width, Height) == 9);
    CHECK(host.calls.empty());
    // One release still frees it.
    Inject(injector, seat, KEY_A, false);
    CHECK_FALSE(injector.Holding());
}

namespace
{

constexpr ClientId App = 1;
constexpr ClientId Tester = 90;
constexpr int64_t TesterProcess = 4001;

class Host final : public RoundHost
{
public:
    int64_t real = 1000;
    G::Surface target{Width, Height};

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
        return true;
    }
    bool MayPresent() override
    {
        return true;
    }
    bool ApplyNextInput() override
    {
        return false;
    }
    void ReadClient(ClientId, int64_t) override {}
};

// A compositor with one window, and the Tester.
struct Rig
{
    FakeTransport fake;
    Stage stage;
    Server server;
    Desk desk;
    ShellLink link;
    Recorder seat_host;
    Seat seat;
    Host host;
    Round round;
    std::map<ClientId, W::Decoder> decoders;
    std::map<ClientId, size_t> consumed;

    Rig()
        : server(&fake, &stage.GetScene()), desk(&server, &stage.GetScene()), link(&server, &desk),
          seat(&seat_host, false), round(&host, &stage, &server, &desk, &link, &seat, 1)
    {
        seat_host.next = &desk;
        server.SetCurtain(&stage.GetCurtain());
        stage.SetOutput(Width, Height);
        stage.SetTheme(UI::ThemeId::Dusk, UI::AccentId::Default);
        seat.SetOutput(Width, Height);
        desk.SetTheme(UI::ThemeId::Dusk, UI::AccentId::Default);
        desk.SetLayout(Wm::ButtonLayout::Left);
        desk.SetReserved({});
        desk.SetWorkspaceCount(1);
        desk.SetMotion(true, 0);
        desk.SetOutput(Width, Height);
        server.SetOutput(Width, Height);
        server.SetTheme(static_cast<uint32_t>(UI::ThemeId::Dusk), 0, 0);
        server.SetClientLimits(0, W::MaxClients);
        S::Grant grant = {};
        grant.process_low = static_cast<uint32_t>(TesterProcess);
        grant.roles = S::RoleTester;
        std::strncpy(grant.app_id, "tester", sizeof(grant.app_id) - 1);
        REQUIRE(server.GrantRole(grant));
        round.Tick(host.real);
        Join(Tester, TesterProcess);
        Join(App, 100);
        Req(App, 1, W::CreateSurface{W::RoleWindow});
        const int descriptor = fake.Open(uint64_t{300} * 200 * 4);
        Req(App, 2, W::CreateBuffer{300, 200, W::FormatXrgb}, {descriptor});
        Req(App, 1, W::Attach{2});
        Req(App, 1, W::Commit{1});
        Wake();
        New(App);
        New(Tester);
    }

    template <typename Body>
    void Req(ClientId client, uint32_t object, const Body& body, const std::vector<int>& fds = {})
    {
        uint8_t bytes[W::MaxMessageSize];
        const size_t size = W::Encode(object, body, bytes, sizeof(bytes));
        server.Receive(client, bytes, size, fds.data(), fds.size(), false, host.real);
        round.Settle();
    }

    void Join(ClientId client, int64_t process)
    {
        REQUIRE(server.Accept(client, process, host.real, true, 1000, 1000, false, true));
        W::Hello hello = {};
        hello.magic = W::Magic;
        hello.version = W::Version;
        W::CopyString(hello.app_id, W::AppIdLength, "test");
        Req(client, 0, hello);
    }

    // One turn of the compositor's loop with no device input.
    void Wake()
    {
        round.Tick(host.real);
        round.ApplyInput();
        round.Finish({}, host.real);
    }

    std::vector<W::Message> New(ClientId client)
    {
        server.Flush();
        const auto decoder = decoders.try_emplace(client, W::Direction::Events).first;
        const auto& bytes = fake.sent[client];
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
        return messages;
    }

    std::vector<W::Injected> Answers(ClientId client = Tester)
    {
        std::vector<W::Injected> answers;
        for (const W::Message& message : New(client))
        {
            if (message.opcode == W::Opcode::Injected)
            {
                answers.push_back(message.body.injected);
            }
        }
        return answers;
    }

    // Screen coordinates of a point of the window.
    std::pair<int32_t, int32_t> InWindow(int32_t x, int32_t y)
    {
        const SurfaceId window = server.FindSurface(App, 1);
        int32_t left = 0;
        int32_t top = 0;
        REQUIRE(server.SurfaceOrigin(window, &left, &top));
        return {left + x, top + y};
    }
};

size_t Count(const std::vector<std::string>& calls, const std::string& wanted)
{
    return static_cast<size_t>(std::count(calls.begin(), calls.end(), wanted));
}

std::vector<W::Key> KeysOf(const std::vector<W::Message>& messages)
{
    std::vector<W::Key> keys;
    for (const W::Message& message : messages)
    {
        if (message.opcode == W::Opcode::Key)
        {
            keys.push_back(message.body.key);
        }
    }
    return keys;
}

} // namespace

TEST_CASE("injector T16: the Tester's end releases what it holds", "[desktop][inject]")
{
    SECTION("a title-bar grab ends with the button's release")
    {
        Rig rig;
        const auto [x, y] = rig.InWindow(150, -10);
        rig.Req(Tester, 0, W::InjectKey{1, KEY_LEFTSHIFT, 1});
        rig.Req(Tester, 0, W::InjectPointer{2, x, y, 1, 0, 0});
        rig.Wake();
        REQUIRE(rig.seat.IsGrabbing());
        REQUIRE(rig.Answers().size() == 2);
        const std::vector<W::Key> pressed = KeysOf(rig.New(App));
        rig.seat_host.calls.clear();

        rig.server.ClientGone(Tester);
        rig.round.Settle();
        CHECK(Count(rig.seat_host.calls, "grabend 0") == 1);
        CHECK_FALSE(rig.seat.IsGrabbing());
        CHECK(rig.seat.ButtonsDown() == 0);
        CHECK(rig.seat.Modifiers() == 0);
        const std::vector<W::Key> keys = KeysOf(rig.New(App));
        REQUIRE(keys.size() == 1);
        CHECK(keys[0].code == KEY_LEFTSHIFT);
        CHECK(keys[0].kind == static_cast<uint32_t>(KeyKind::Release));
    }
    SECTION("a press in the window")
    {
        Rig rig;
        const auto [x, y] = rig.InWindow(150, 100);
        rig.Req(Tester, 0, W::InjectPointer{1, x, y, 1, 0, 0});
        rig.Wake();
        rig.New(App);
        // What waits in the queue is dropped with the connection.
        rig.Req(Tester, 0, W::InjectPointer{2, x, y, 3, 0, 0});
        rig.seat_host.calls.clear();
        rig.server.ClientGone(Tester);
        rig.Wake();
        uint32_t releases = 0;
        for (const W::Message& message : rig.New(App))
        {
            if (message.opcode == W::Opcode::PointerButton)
            {
                CHECK(message.body.pointer_button.button == BTN_LEFT);
                CHECK(message.body.pointer_button.pressed == 0);
                ++releases;
            }
        }
        CHECK(releases == 1);
        CHECK(rig.seat.ButtonsDown() == 0);
    }
    SECTION("a revoked role releases and drops the queue")
    {
        Rig rig;
        rig.Req(Tester, 0, W::InjectKey{1, KEY_LEFTSHIFT, 1});
        rig.Wake();
        rig.Req(Tester, 0, W::InjectKey{2, KEY_A, 1});
        rig.server.RevokeRole(TesterProcess);
        rig.New(App);
        rig.Wake();
        const std::vector<W::Key> keys = KeysOf(rig.New(App));
        REQUIRE(keys.size() == 1);
        CHECK(keys[0].code == KEY_LEFTSHIFT);
        CHECK(rig.seat.Modifiers() == 0);
    }
}

TEST_CASE("injector T18: a wake applies sixteen injections", "[desktop][inject]")
{
    Rig rig;
    for (uint32_t serial = 1; serial <= 40; ++serial)
    {
        rig.Req(Tester, 0, W::InjectKey{serial, KEY_A, serial % 2});
    }
    uint32_t next = 1;
    for (const uint32_t expected : {16U, 16U, 8U, 0U})
    {
        CHECK((rig.round.Timeout(rig.host.real * 1000) == 0) == (expected != 0));
        rig.Wake();
        const std::vector<W::Injected> answers = rig.Answers();
        REQUIRE(answers.size() == expected);
        for (const W::Injected& answer : answers)
        {
            CHECK(answer.serial == next++);
            CHECK(answer.status == W::InjectDone);
        }
    }
}

TEST_CASE("injector: a hidden output drops the input and says so", "[desktop][inject]")
{
    Rig rig;
    rig.seat.Hidden(0);
    rig.New(App);
    rig.Req(Tester, 0, W::InjectKey{1, KEY_A, 1});
    rig.Wake();
    const std::vector<W::Injected> answers = rig.Answers();
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].status == W::InjectHidden);
    CHECK(KeysOf(rig.New(App)).empty());
}

TEST_CASE("injector: an Advance waits for the injections before it", "[desktop][inject]")
{
    Rig rig;
    rig.Req(Tester, 0, W::Advance{1, 0});
    rig.Wake();
    rig.New(Tester);
    for (uint32_t serial = 1; serial <= 20; ++serial)
    {
        rig.Req(Tester, 0, W::InjectKey{serial, KEY_A, serial % 2});
    }
    rig.Req(Tester, 0, W::Advance{2, 500});
    std::vector<W::Opcode> order;
    for (int wake = 0; wake < 8; ++wake)
    {
        rig.Wake();
        for (const W::Message& message : rig.New(Tester))
        {
            if (message.opcode == W::Opcode::Injected || message.opcode == W::Opcode::Advanced)
            {
                order.push_back(message.opcode);
            }
        }
    }
    REQUIRE(order.size() == 21);
    CHECK(order.back() == W::Opcode::Advanced);
}

TEST_CASE("injector: a queue kept full does not hold an Advance", "[desktop][inject]")
{
    Rig rig;
    uint32_t serial = 0;
    const auto inject = [&rig, &serial](uint32_t count)
    {
        for (uint32_t index = 0; index < count; ++index)
        {
            ++serial;
            rig.Req(Tester, 0, W::InjectKey{serial, KEY_A, serial % 2});
        }
    };
    inject(20);
    rig.Req(Tester, 0, W::Advance{1, 100});
    uint32_t answered_at = 0;
    for (uint32_t wake = 1; wake <= 8 && answered_at == 0; ++wake)
    {
        inject(16);
        rig.Wake();
        for (const W::Message& message : rig.New(Tester))
        {
            if (message.opcode == W::Opcode::Advanced)
            {
                CHECK(message.body.advanced.status == W::AdvanceDone);
                answered_at = wake;
            }
        }
        CHECK(rig.server.InjectionPending());
    }
    // The twenty before it take two wakes.
    CHECK(answered_at >= 2);
}

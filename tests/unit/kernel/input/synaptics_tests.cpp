#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/synaptics.h"

#include <cstdint>
#include <string>

namespace
{

namespace Synaptics = FeatherOS::Arch::X86_64::Synaptics;

struct Frame
{
    int x = 3000;
    int y = 3000;
    int z = 50;
    int w = 5;
    bool click = false;
    // Extended buttons: the bits of bytes 4 and 5.
    bool extended = false;
    uint8_t even = 0;
    uint8_t odd = 0;
};

class Pad
{
public:
    explicit Pad(bool clickpad = true)
    {
        Synaptics::Config config;
        config.clickpad = clickpad;
        config.pass_through = true;
        config.extended_buttons = 4;
        pad.Reset(config);
    }

    // Sends one packet 12 ms after the last and adds up what it reports.
    void Send(const uint8_t (&bytes)[6])
    {
        time += 12;
        for (const uint8_t byte : bytes)
        {
            Synaptics::Output output{};
            if (pad.Feed(byte, time, &output))
            {
                ++packets;
                dx += output.dx;
                dy += output.dy;
                moved_with.append(output.dx != 0 || output.dy != 0 ? Names(output.buttons) : "");
                wheel += output.wheel;
                pan += output.pan;
                Apply(output);
            }
        }
    }

    // The button changes as the keyboard driver submits them: "L+ L- " and so on.
    void Apply(const Synaptics::Output& output)
    {
        if (output.release_first)
        {
            Set(output.buttons & ~Synaptics::LeftButton);
        }
        Set(output.buttons);
        if (output.click != 0)
        {
            Set(output.buttons | output.click);
            Set(output.buttons);
        }
    }

    void Set(int next)
    {
        for (int bit = 0; bit < 3; ++bit)
        {
            if (((next ^ buttons) >> bit & 1) != 0)
            {
                events += "LRM"[bit];
                events += (next >> bit & 1) != 0 ? "+ " : "- ";
            }
        }
        buttons = next;
    }

    static std::string Names(int held)
    {
        return (held & Synaptics::LeftButton) != 0 ? "L" : ".";
    }

    // Time passing with no packet, ticking as the kernel does.
    void Wait(int ms)
    {
        for (int passed = 0; passed < ms; passed += 10)
        {
            time += 10;
            Synaptics::Output output{};
            if (pad.Tick(time, &output))
            {
                Apply(output);
            }
        }
    }

    void Tap(const Frame& frame = Frame{})
    {
        Send(frame, 4);
        Lift();
    }

    void Send(const Frame& frame, int repeat = 1)
    {
        const int w = frame.w;
        const bool toggled = frame.click;
        uint8_t bytes[6];
        bytes[0] = static_cast<uint8_t>(0x80 | ((w & 0x0C) << 2) | ((w & 0x02) << 1));
        bytes[1] = static_cast<uint8_t>(((frame.y >> 4) & 0xF0) | ((frame.x >> 8) & 0x0F));
        bytes[2] = static_cast<uint8_t>(frame.z);
        bytes[3] = static_cast<uint8_t>(0xC0 | ((frame.y >> 7) & 0x20) | ((frame.x >> 8) & 0x10) |
                                        ((w & 0x01) << 2) | (toggled ? 1 : 0) |
                                        (frame.extended ? 2 : 0));
        bytes[4] = static_cast<uint8_t>(frame.x);
        bytes[5] = static_cast<uint8_t>(frame.y);
        if (frame.extended)
        {
            bytes[4] = static_cast<uint8_t>((bytes[4] & ~0x03) | frame.even);
            bytes[5] = static_cast<uint8_t>((bytes[5] & ~0x03) | frame.odd);
        }
        for (int index = 0; index < repeat; ++index)
        {
            Send(bytes);
        }
    }

    // Moves the finger or fingers in steps, ending at (x, y).
    void Drag(Frame& frame, int x, int y, int steps = 20)
    {
        const int from_x = frame.x;
        const int from_y = frame.y;
        for (int step = 1; step <= steps; ++step)
        {
            frame.x = from_x + (x - from_x) * step / steps;
            frame.y = from_y + (y - from_y) * step / steps;
            Send(frame);
        }
    }

    void Lift()
    {
        Frame up;
        up.x = 1;
        up.y = 1;
        up.z = 0;
        up.w = 4;
        Send(up);
    }

    Synaptics::Touchpad pad;
    uint32_t time = 1000;
    int packets = 0;
    int dx = 0;
    int dy = 0;
    int wheel = 0;
    int pan = 0;
    int buttons = 0;
    std::string events;
    // For each packet that moved the pointer, whether the left button was down.
    std::string moved_with;
};

} // namespace

TEST_CASE("Synaptics queries of the T480 pad give an absolute mode configuration", "[synaptics]")
{
    Synaptics::Queries queries;
    queries.identity[0] = 0x10;
    queries.identity[1] = 0x47;
    queries.identity[2] = 0x18;
    queries.capabilities[0] = 0xF0;
    queries.capabilities[1] = 0x16;
    queries.capabilities[2] = 0xA3;
    CHECK(Synaptics::SupportsAbsolute(queries));
    CHECK(Synaptics::ExtendedQueries(queries) == 7);
    queries.resolution[0] = 44;
    queries.resolution[1] = 0x80;
    queries.resolution[2] = 66;
    queries.extended[1] = 0x20;
    queries.continued[0] = 0x12;
    queries.continued[1] = 0x20;
    queries.max_dimensions[0] = 5676 >> 5;
    queries.max_dimensions[1] = static_cast<uint8_t>((((4758 >> 1) & 0x0F) << 4) |
                                                     ((5676 >> 1) & 0x0F));
    queries.max_dimensions[2] = 4758 >> 5;
    CHECK(Synaptics::HasMaxDimensions(queries));
    CHECK(Synaptics::HasMinDimensions(queries));
    const Synaptics::Config config = Synaptics::MakeConfig(queries);
    CHECK(config.clickpad);
    CHECK(config.pass_through);
    CHECK(config.extended_buttons == 2);
    CHECK(config.x_resolution == 44);
    CHECK(config.y_resolution == 66);
    CHECK(config.x_max == 5676);
    CHECK(config.y_max == 4758);
    CHECK(config.x_min == 1472);

    queries.capabilities[2] = 0x81;
    CHECK_FALSE(Synaptics::SupportsAbsolute(queries));
}

TEST_CASE("Synaptics one finger moves the pointer, down being positive", "[synaptics]")
{
    Pad pad;
    Frame finger;
    pad.Send(finger, 3);
    CHECK(pad.dx == 0);
    // 10 mm right and 5 mm up at 0.5 mm a packet.
    pad.Drag(finger, 3400, 3200);
    CHECK(pad.dx >= 70);
    CHECK(pad.dx <= 130);
    CHECK(pad.dy <= -30);
    CHECK(pad.dy >= -65);
    CHECK(pad.wheel == 0);
    pad.Lift();
    CHECK(pad.events.empty());
}

TEST_CASE("Synaptics a trembling finger stays put", "[synaptics]")
{
    Pad pad;
    Frame finger;
    pad.Send(finger, 3);
    for (int index = 0; index < 40; ++index)
    {
        finger.x = 3000 + (index % 2) * 3;
        finger.y = 3000 - (index % 2) * 3;
        pad.Send(finger);
    }
    CHECK(pad.dx == 0);
    CHECK(pad.dy == 0);
}

TEST_CASE("Synaptics fingers landing, lifting and changing count do not jump", "[synaptics]")
{
    Pad pad;
    Frame finger;
    pad.Send(finger, 5);
    Frame second = finger;
    second.x = 4500;
    second.y = 2000;
    second.w = 0;
    pad.Send(second, 5);
    finger.x = 2000;
    pad.Send(finger, 5);
    pad.Lift();
    finger.x = 5000;
    pad.Send(finger, 5);
    // One report far from the last at the same count.
    finger.x = 1800;
    pad.Send(finger, 3);
    CHECK(pad.dx == 0);
    CHECK(pad.dy == 0);
    CHECK(pad.wheel == 0);
    CHECK(pad.pan == 0);
}

TEST_CASE("Synaptics two fingers scroll with the sign of a wheel", "[synaptics]")
{
    Pad pad;
    Frame fingers;
    fingers.w = 0;
    pad.Send(fingers, 3);
    // 20 mm up and a little sideways: the wheel turns up only.
    pad.Drag(fingers, 3100, 3800, 40);
    CHECK(pad.wheel >= 3);
    CHECK(pad.wheel <= 4);
    CHECK(pad.pan == 0);
    pad.wheel = 0;
    pad.Drag(fingers, 3100, 3000, 40);
    CHECK(pad.wheel <= -3);
    CHECK(pad.dx == 0);
    CHECK(pad.dy == 0);
    pad.Lift();
    CHECK(pad.events.empty());
}

TEST_CASE("Synaptics two fingers scroll sideways", "[synaptics]")
{
    Pad pad;
    Frame fingers;
    fingers.w = 0;
    pad.Send(fingers, 3);
    pad.Drag(fingers, 2100, 3050, 40);
    CHECK(pad.pan <= -3);
    CHECK(pad.wheel == 0);
}

TEST_CASE("Synaptics the finger left after a scroll holds the pointer at first", "[synaptics]")
{
    Pad pad;
    Frame finger;
    finger.w = 0;
    pad.Send(finger, 3);
    finger.w = 5;
    pad.Send(finger, 3);
    pad.Drag(finger, 3050, 3050);
    CHECK(pad.dx == 0);
    pad.Drag(finger, 3400, 3050);
    CHECK(pad.dx > 0);
}

TEST_CASE("Synaptics a short still touch is a tap, let go without another packet",
          "[synaptics]")
{
    Pad pad;
    pad.Tap();
    CHECK(pad.events == "L+ ");
    pad.Wait(180);
    CHECK(pad.events == "L+ ");
    pad.Wait(30);
    CHECK(pad.events == "L+ L- ");
    // The zero packets that follow do not tap again.
    pad.Lift();
    pad.Wait(500);
    CHECK(pad.events == "L+ L- ");
}

TEST_CASE("Synaptics a long, moving, wide or three-finger touch is no tap", "[synaptics]")
{
    Pad pad;
    Frame finger;
    pad.Send(finger, 30);
    pad.Lift();

    pad.Send(finger, 2);
    pad.Drag(finger, 3300, 3000, 5);
    pad.Lift();

    finger.w = 1;
    pad.Tap(finger);

    finger.w = 15;
    pad.Tap(finger);
    pad.Wait(500);
    CHECK(pad.events.empty());
}

TEST_CASE("Synaptics tap then touch and move drags until the lift", "[synaptics]")
{
    Pad pad;
    pad.Tap();
    pad.Wait(100);
    Frame finger;
    pad.Send(finger, 3);
    pad.Drag(finger, 3600, 3000, 30);
    pad.Wait(1000);
    CHECK(pad.events == "L+ ");
    CHECK(pad.dx > 0);
    CHECK(pad.moved_with.find('.') == std::string::npos);
    pad.Lift();
    CHECK(pad.events == "L+ L- ");
    pad.Wait(500);
    CHECK(pad.events == "L+ L- ");
}

TEST_CASE("Synaptics two taps are two clicks and the pointer stays", "[synaptics]")
{
    Pad pad;
    pad.Tap();
    pad.Wait(100);
    Frame finger;
    pad.Send(finger, 3);
    finger.x += 40;
    pad.Send(finger, 3);
    pad.Lift();
    CHECK(pad.events == "L+ L- L+ L- ");
    CHECK(pad.dx == 0);
    pad.Wait(500);
    CHECK(pad.events == "L+ L- L+ L- ");
}

TEST_CASE("Synaptics a touch long after a tap does not drag", "[synaptics]")
{
    Pad pad;
    pad.Tap();
    // No tick in between: the next packet itself finds the tap expired.
    pad.time += 400;
    Frame finger;
    pad.Send(finger, 3);
    pad.Drag(finger, 3600, 3000);
    pad.Lift();
    CHECK(pad.events == "L+ L- ");
    CHECK(pad.dx > 0);
    CHECK(pad.moved_with.find('L') == std::string::npos);
}

TEST_CASE("Synaptics two fingers or a palm after a tap let go of it at once", "[synaptics]")
{
    Pad pad;
    pad.Tap();
    Frame fingers;
    pad.Send(fingers);
    fingers.w = 0;
    pad.Send(fingers, 3);
    CHECK(pad.events == "L+ L- ");
    pad.Drag(fingers, 3000, 3600, 30);
    pad.Lift();
    CHECK(pad.events == "L+ L- ");
    CHECK(pad.wheel > 0);

    Pad palm;
    palm.Tap();
    Frame wide;
    wide.w = 15;
    palm.Send(wide);
    CHECK(palm.events == "L+ L- ");
}

TEST_CASE("Synaptics a button or the TrackPoint ends a tap's button first", "[synaptics]")
{
    Pad pad;
    pad.Tap();
    Frame finger;
    pad.Send(finger, 2);
    finger.click = true;
    pad.Send(finger);
    CHECK(pad.events == "L+ L- L+ ");
    finger.click = false;
    pad.Send(finger);
    pad.Lift();
    CHECK(pad.events == "L+ L- L+ L- ");

    Pad stick;
    stick.Tap();
    const uint8_t moved[6] = {0x84, 0x08, 0x00, 0xC4, 0x05, 0x03};
    stick.Send(moved);
    CHECK(stick.events == "L+ L- ");
    CHECK(stick.moved_with == ".");
}

TEST_CASE("Synaptics a two-finger tap is a right click", "[synaptics]")
{
    Frame one;
    Frame two;
    two.w = 0;
    two.x = 3050;

    Pad together;
    together.Tap(two);
    CHECK(together.events == "R+ R- ");

    // One finger lands and leaves first, and the position reported jumps between them.
    Pad staggered;
    Frame other = one;
    other.x = 4500;
    other.y = 2000;
    staggered.Send(one);
    staggered.Send(two, 4);
    staggered.Send(other, 2);
    staggered.Lift();
    CHECK(staggered.events == "R+ R- ");
    staggered.Wait(500);
    CHECK(staggered.events == "R+ R- ");
    CHECK(staggered.dx == 0);
}

TEST_CASE("Synaptics two fingers that scroll, rest or move first do not click", "[synaptics]")
{
    Frame fingers;
    fingers.w = 0;

    Pad flick;
    flick.Send(fingers, 2);
    flick.Drag(fingers, 3000, 3200, 5);
    flick.Lift();

    Pad scroll_then_one;
    fingers.y = 3000;
    scroll_then_one.Send(fingers, 2);
    scroll_then_one.Drag(fingers, 3000, 3600, 6);
    fingers.w = 5;
    scroll_then_one.Send(fingers);
    scroll_then_one.Lift();

    Pad rest;
    fingers.w = 0;
    rest.Send(fingers, 30);
    rest.Lift();

    Pad moved_first;
    Frame finger;
    moved_first.Send(finger);
    moved_first.Drag(finger, 3300, 3000, 5);
    finger.w = 0;
    moved_first.Send(finger, 2);
    moved_first.Lift();

    for (Pad* pad : {&flick, &scroll_then_one, &rest, &moved_first})
    {
        pad->Wait(500);
        CHECK(pad->events.empty());
    }
}

TEST_CASE("Synaptics clickpad: a two-finger click is the right button", "[synaptics]")
{
    Pad pad;
    Frame fingers;
    fingers.w = 0;
    pad.Send(fingers, 3);
    fingers.click = true;
    pad.Send(fingers);
    CHECK(pad.events == "R+ ");
    // The second finger leaving does not change the button.
    fingers.w = 5;
    pad.Send(fingers, 3);
    CHECK(pad.events == "R+ ");
    fingers.click = false;
    pad.Send(fingers);
    pad.Lift();
    pad.Wait(500);
    CHECK(pad.events == "R+ R- ");

    // A second finger arriving on a held click leaves it the left button.
    Pad held;
    Frame finger;
    finger.click = true;
    held.Send(finger, 2);
    finger.w = 0;
    held.Send(finger, 2);
    CHECK(held.events == "L+ ");

    // Not on a pad with real buttons.
    Pad buttons(false);
    Frame plain;
    plain.w = 0;
    plain.click = true;
    buttons.Send(plain);
    CHECK(buttons.events.find('R') == std::string::npos);
}

TEST_CASE("Synaptics clickpad: the bottom right is the right button", "[synaptics]")
{
    Pad pad;
    Frame finger;
    finger.x = 4500;
    finger.y = 1600;
    pad.Send(finger, 3);
    finger.click = true;
    pad.Send(finger);
    CHECK(pad.buttons == Synaptics::RightButton);
    // The button stays what it was while it is held.
    pad.Drag(finger, 2000, 3000);
    CHECK(pad.buttons == Synaptics::RightButton);
    finger.click = false;
    pad.Send(finger);
    CHECK(pad.buttons == 0);
    pad.Lift();
    CHECK(pad.events == "R+ R- ");

    finger.x = 2000;
    finger.y = 1600;
    finger.click = true;
    pad.Send(finger);
    CHECK(pad.buttons == Synaptics::LeftButton);
    finger.click = false;
    pad.Send(finger);

    finger.x = 4500;
    finger.y = 3500;
    finger.click = true;
    pad.Send(finger);
    CHECK(pad.buttons == Synaptics::LeftButton);
}

TEST_CASE("Synaptics clickpad: pressing shifts the finger but not the pointer", "[synaptics]")
{
    Pad pad;
    Frame finger;
    pad.Send(finger, 3);
    finger.click = true;
    pad.Send(finger);
    pad.Drag(finger, 3040, 2960, 4);
    CHECK(pad.dx == 0);
    CHECK(pad.dy == 0);
    pad.Drag(finger, 3600, 2960);
    CHECK(pad.dx > 0);
    CHECK(pad.buttons == Synaptics::LeftButton);
}

TEST_CASE("Synaptics extended buttons carry the TrackPoint's three", "[synaptics]")
{
    Pad pad;
    Frame idle;
    idle.z = 0;
    idle.w = 4;
    idle.extended = true;
    idle.even = 0x01;
    pad.Send(idle);
    CHECK(pad.buttons == Synaptics::LeftButton);
    idle.even = 0;
    idle.odd = 0x01;
    pad.Send(idle);
    CHECK(pad.buttons == Synaptics::RightButton);
    idle.even = 0x02;
    idle.odd = 0;
    pad.Send(idle);
    CHECK(pad.buttons == Synaptics::MiddleButton);
    idle.extended = false;
    pad.Send(idle);
    CHECK(pad.buttons == 0);
}

TEST_CASE("Synaptics pass-through packets move and click for the TrackPoint", "[synaptics]")
{
    Pad pad;
    const uint8_t moved[6] = {0x84, 0x09, 0x00, 0xC4, 0x05, 0x03};
    pad.Send(moved);
    CHECK(pad.dx == 5);
    CHECK(pad.dy == -3);
    CHECK(pad.buttons == Synaptics::LeftButton);
    // A touch on the pad leaves the TrackPoint's button down.
    pad.Send(Frame{});
    CHECK(pad.buttons == Synaptics::LeftButton);
    const uint8_t middle[6] = {0x84, 0x0C, 0x00, 0xC4, 0x00, 0x00};
    pad.Send(middle);
    CHECK(pad.buttons == Synaptics::MiddleButton);
    const uint8_t acknowledge[6] = {0x84, 0xFA, 0x00, 0xC4, 0x00, 0x00};
    pad.Send(acknowledge);
    CHECK(pad.buttons == Synaptics::MiddleButton);
    const uint8_t released[6] = {0x84, 0x08, 0x00, 0xC4, 0x00, 0x00};
    pad.Send(released);
    CHECK(pad.buttons == 0);
}

TEST_CASE("Synaptics packets resynchronise after lost and stray bytes", "[synaptics]")
{
    Pad pad;
    Synaptics::Output output{};
    // The tail of a packet whose head was lost.
    for (const uint8_t byte : {0x3B, 0x32, 0xC5, 0xB8})
    {
        CHECK_FALSE(pad.pad.Feed(static_cast<uint8_t>(byte), pad.time, &output));
    }
    pad.Send(Frame{}, 3);
    CHECK(pad.packets >= 2);

    // A packet cut short is forgotten after a pause.
    CHECK_FALSE(pad.pad.Feed(0x80, pad.time, &output));
    CHECK_FALSE(pad.pad.Feed(0xBB, pad.time, &output));
    pad.time += 500;
    pad.packets = 0;
    pad.Send(Frame{});
    CHECK(pad.packets == 1);
}

#include <catch2/catch_test_macros.hpp>

#include "libc/include/featheros/framebuffer.h"
#include "libc/include/featheros/input.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/wire/messages.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <utility>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;

static_assert(ModShift == FB_MOD_SHIFT && ModControl == FB_MOD_CONTROL && ModAlt == FB_MOD_ALT &&
              ModCapsLock == FB_MOD_CAPS_LOCK && ModSuper == FB_MOD_SUPER);
static_assert(static_cast<uint32_t>(KeyKind::Release) == FB_EVENT_RELEASE &&
              static_cast<uint32_t>(KeyKind::Press) == FB_EVENT_PRESS &&
              static_cast<uint32_t>(KeyKind::Repeat) == FB_EVENT_REPEAT);
static_assert(static_cast<uint32_t>(KeyKind::Release) == Wire::KeyRelease &&
              static_cast<uint32_t>(KeyKind::Press) == Wire::KeyPress &&
              static_cast<uint32_t>(KeyKind::Repeat) == Wire::KeyRepeat);

namespace
{

using Log = std::vector<std::string>;

template <typename... Parts> std::string L(const Parts&... parts)
{
    std::ostringstream stream;
    const char* separator = "";
    ((stream << separator << parts, separator = " "), ...);
    return stream.str();
}

constexpr uint16_t Left = BTN_LEFT;
constexpr uint16_t Right = BTN_RIGHT;
constexpr uint16_t Middle = BTN_MIDDLE;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyB = 48;
constexpr uint16_t KeyMeta = 125;

// Plays the compositor's part: a stack of rectangles for the hit test, a log of what the seat
// told it, and a check of the rules every surface's event stream must keep (I9).
class FakeHost final : public SeatHost
{
public:
    struct Rect
    {
        SurfaceId id;
        int32_t x;
        int32_t y;
        int32_t width;
        int32_t height;
    };

    struct Held
    {
        std::set<uint32_t> buttons;
        std::set<uint32_t> keys;
        bool entered = false;
        bool key_entered = false;
    };

    std::vector<Rect> surfaces; // topmost first
    Log log;
    Log violations;
    std::map<SurfaceId, Held> held;
    std::vector<uint32_t> times;
    const Seat* seat = nullptr;
    bool taking_grab = false;

    void Add(SurfaceId id, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        surfaces.insert(surfaces.begin(), {id, x, y, width, height});
    }

    Rect* Find(SurfaceId id)
    {
        for (Rect& rect : surfaces)
        {
            if (rect.id == id)
            {
                return &rect;
            }
        }
        return nullptr;
    }

    void Erase(SurfaceId id)
    {
        surfaces.erase(std::remove_if(surfaces.begin(), surfaces.end(),
                                      [id](const Rect& rect) { return rect.id == id; }),
                       surfaces.end());
        held.erase(id);
    }

    Log Take()
    {
        Log taken;
        taken.swap(log);
        return taken;
    }

    bool NothingHeld() const
    {
        for (const auto& entry : held)
        {
            if (!entry.second.buttons.empty() || !entry.second.keys.empty())
            {
                return false;
            }
        }
        return true;
    }

    SurfaceId SurfaceAt(int32_t x, int32_t y) override
    {
        for (const Rect& rect : surfaces)
        {
            if (x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height)
            {
                return rect.id;
            }
        }
        return 0;
    }

    bool SurfaceOrigin(SurfaceId surface, int32_t* x, int32_t* y) override
    {
        const Rect* rect = Find(surface);
        if (rect == nullptr)
        {
            return false;
        }
        *x = rect->x;
        *y = rect->y;
        return true;
    }

    void PointerEnter(SurfaceId surface, int32_t x, int32_t y) override
    {
        Alive(surface, "enter");
        Held& state = held[surface];
        if (state.entered)
        {
            Violation("enter of an entered surface");
        }
        state.entered = true;
        log.push_back(L("enter", surface, x, y));
    }

    void PointerLeave(SurfaceId surface) override
    {
        Alive(surface, "leave");
        Held& state = held[surface];
        if (!state.entered)
        {
            Violation("leave of a surface not entered");
        }
        if (taking_grab)
        {
            state.buttons.clear();
        }
        if (!state.buttons.empty())
        {
            Violation("leave with a button held");
        }
        state.entered = false;
        log.push_back(L("leave", surface));
    }

    void PointerMotion(SurfaceId surface, int32_t x, int32_t y, uint32_t time_ms) override
    {
        Alive(surface, "motion");
        NotDragging("motion");
        if (!held[surface].entered)
        {
            Violation("motion on a surface not entered");
        }
        times.push_back(time_ms);
        log.push_back(L("motion", surface, x, y));
    }

    void PointerButton(SurfaceId surface, uint32_t button, bool pressed, uint32_t time_ms,
                       uint32_t modifiers) override
    {
        Alive(surface, "button");
        NotDragging("button");
        Held& state = held[surface];
        if (pressed)
        {
            if (!state.entered)
            {
                Violation("press on a surface not entered");
            }
            if (!state.buttons.insert(button).second)
            {
                Violation("press of a held button");
            }
        }
        else if (state.buttons.erase(button) == 0)
        {
            Violation("release of a button not held");
        }
        times.push_back(time_ms);
        log.push_back(L("button", surface, button, pressed ? "down" : "up", modifiers));
    }

    void PointerScroll(SurfaceId surface, int32_t horizontal, int32_t vertical,
                       uint32_t time_ms) override
    {
        Alive(surface, "scroll");
        NotDragging("scroll");
        if (!held[surface].entered)
        {
            Violation("scroll on a surface not entered");
        }
        times.push_back(time_ms);
        log.push_back(L("scroll", surface, horizontal, vertical));
    }

    void KeyEnter(SurfaceId surface, uint32_t modifiers) override
    {
        Alive(surface, "key enter");
        Held& state = held[surface];
        if (state.key_entered)
        {
            Violation("key enter of a focused surface");
        }
        state.key_entered = true;
        log.push_back(L("keyenter", surface, modifiers));
    }

    void KeyLeave(SurfaceId surface) override
    {
        Alive(surface, "key leave");
        Held& state = held[surface];
        if (!state.key_entered)
        {
            Violation("key leave of a surface not focused");
        }
        state.key_entered = false;
        state.keys.clear();
        log.push_back(L("keyleave", surface));
    }

    void Key(SurfaceId surface, uint32_t code, KeyKind kind, uint32_t modifiers,
             uint32_t time_ms) override
    {
        Alive(surface, "key");
        Held& state = held[surface];
        if (!state.key_entered)
        {
            Violation("key on a surface not focused");
        }
        const bool down = state.keys.count(code) != 0;
        if (taken_down.count(static_cast<uint16_t>(code)) != 0)
        {
            Violation("a key the host took was sent to a surface");
        }
        switch (kind)
        {
        case KeyKind::Press:
            if (down)
            {
                Violation("press of a held key");
            }
            state.keys.insert(code);
            break;
        case KeyKind::Repeat:
            if (!down)
            {
                Violation("repeat of a key not held");
            }
            break;
        case KeyKind::Release:
            if (!down)
            {
                Violation("release of a key not held");
            }
            state.keys.erase(code);
            break;
        }
        times.push_back(time_ms);
        const char* name = kind == KeyKind::Press ? "press"
                           : kind == KeyKind::Repeat ? "repeat"
                                                     : "release";
        log.push_back(L("key", surface, code, name, modifiers));
    }

    // What the host answers to the first press of a capture. The default is the compositor's:
    // a surface under the pointer is raised and gets the focus and the press, and Super with the
    // left button grabs it; over nothing the press goes nowhere.
    struct PressCall
    {
        int32_t x;
        int32_t y;
        uint32_t button;
        uint32_t modifiers;
        uint32_t time;
        SurfaceId under;
    };
    std::function<PressResult(const PressCall&)> decide;
    std::vector<SurfaceId> presses; // the surface under the pointer at each Press
    std::vector<PressCall> press_calls;
    bool super = false;
    std::vector<uint32_t> modifier_calls;
    // InputReset's calls, and the number of them each ModifiersChanged(0) that followed had seen.
    int resets = 0;
    std::vector<int> resets_at_release;
    std::vector<std::pair<int32_t, int32_t>> hovers;
    std::vector<std::array<int32_t, 4>> wheels;
    // Keys the host takes, by code; the answer to a repeat or a release is not used by the seat.
    std::function<bool(uint16_t, KeyKind, uint32_t)> take;
    std::vector<std::string> take_calls;
    std::set<uint16_t> taken_down;
    bool grab_active = false;
    bool grab_cancelled = false;
    int grabs_started = 0;
    int grabs_ended = 0;
    SurfaceId grab_surface = 0;
    int32_t grab_x = 0;
    int32_t grab_y = 0;

    PressResult Press(int32_t x, int32_t y, uint32_t button, uint32_t modifiers,
                      uint32_t time_ms) override
    {
        const SurfaceId under = SurfaceAt(x, y);
        const PressCall call{x, y, button, modifiers, time_ms, under};
        presses.push_back(under);
        press_calls.push_back(call);
        PressResult result = {PressAction::Swallow, false, 0};
        if (decide)
        {
            result = decide(call);
        }
        else if (under != 0)
        {
            Raise(under);
            result = {button == BTN_LEFT && super ? PressAction::Grab : PressAction::Deliver, true,
                      under};
        }
        else
        {
            result = {PressAction::Deliver, false, 0};
        }
        if (result.action == PressAction::Grab)
        {
            if (grab_active)
            {
                Violation("a grab started during a grab");
            }
            grab_active = true;
            ++grabs_started;
            grab_surface = under;
            grab_x = x;
            grab_y = y;
        }
        return result;
    }

    void Raise(SurfaceId surface)
    {
        Alive(surface, "raise");
        const auto at = std::find_if(surfaces.begin(), surfaces.end(),
                                     [surface](const Rect& rect) { return rect.id == surface; });
        if (at != surfaces.end())
        {
            std::rotate(surfaces.begin(), at, at + 1);
        }
        log.push_back(L("raise", surface));
    }

    void GrabMotion(int32_t x, int32_t y, uint32_t) override
    {
        if (!grab_active)
        {
            Violation("grab motion with no grab");
        }
        // The window the grab moves may be gone: telling the seat is the compositor's job.
        if (Rect* rect = Find(grab_surface))
        {
            rect->x += x - grab_x;
            rect->y += y - grab_y;
        }
        log.push_back(L("move", grab_surface, x - grab_x, y - grab_y));
        grab_x = x;
        grab_y = y;
    }

    void GrabEnd(bool cancelled, uint32_t) override
    {
        if (!grab_active)
        {
            Violation("a grab ended that was not there");
        }
        grab_active = false;
        grab_cancelled = cancelled;
        ++grabs_ended;
        log.push_back(L("moveend", grab_surface));
    }

    void Hover(int32_t x, int32_t y) override
    {
        hovers.emplace_back(x, y);
    }

    void Wheel(int32_t x, int32_t y, int32_t horizontal, int32_t vertical, uint32_t) override
    {
        wheels.push_back({x, y, horizontal, vertical});
    }

    bool TakeKey(uint16_t code, KeyKind kind, uint32_t modifiers, uint32_t) override
    {
        take_calls.push_back(L("take", code, kind == KeyKind::Press    ? "press"
                                            : kind == KeyKind::Repeat ? "repeat"
                                                                      : "release"));
        const bool taken = take && take(code, kind, modifiers);
        if (taken && kind == KeyKind::Press)
        {
            taken_down.insert(code);
        }
        else if (kind == KeyKind::Release)
        {
            taken_down.erase(code);
        }
        return taken;
    }

    void ModifiersChanged(uint32_t modifiers, bool super_held) override
    {
        modifier_calls.push_back(modifiers);
        super = super_held;
        if (modifiers == 0)
        {
            resets_at_release.push_back(resets);
        }
    }

    void InputReset() override
    {
        ++resets;
    }

private:
    void Violation(const std::string& what)
    {
        violations.push_back(what);
    }

    void Alive(SurfaceId surface, const char* what)
    {
        if (Find(surface) == nullptr)
        {
            Violation(std::string(what) + " for a surface that is gone");
        }
    }

    void NotDragging(const char* what)
    {
        if (seat != nullptr && seat->IsGrabbing())
        {
            Violation(std::string(what) + " during a move");
        }
    }
};

struct Record
{
    uint16_t type;
    uint16_t code;
    int32_t value;
};

Record Rel(uint16_t axis, int32_t value)
{
    return {EV_REL, axis, value};
}

Record Abs(uint16_t axis, int32_t value)
{
    return {EV_ABS, axis, value};
}

Record Btn(uint16_t button, bool down)
{
    return {EV_KEY, button, down ? 1 : 0};
}

struct Fixture
{
    FakeHost host;
    Seat seat;
    uint32_t time = 100;

    explicit Fixture(bool ctrl_alt_super = false, int32_t width = 1024, int32_t height = 768)
        : seat(&host, ctrl_alt_super)
    {
        host.seat = &seat;
        seat.SetOutput(width, height);
    }

    uint32_t Report(std::initializer_list<Record> records)
    {
        ++time;
        for (const Record& record : records)
        {
            seat.MouseRecord(record.type, record.code, record.value, time);
        }
        seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time);
        return time;
    }

    uint32_t MoveTo(int32_t x, int32_t y)
    {
        return Report({Rel(REL_X, x - seat.X()), Rel(REL_Y, y - seat.Y())});
    }

    uint32_t Press(uint16_t button)
    {
        return Report({Btn(button, true)});
    }

    uint32_t Release(uint16_t button)
    {
        return Report({Btn(button, false)});
    }

    void Key(uint16_t code, KeyKind kind, uint32_t modifiers = 0)
    {
        seat.KeyEvent(code, kind, modifiers, ++time);
    }

    void Remove(SurfaceId id)
    {
        host.Erase(id);
        seat.SurfaceRemoved(id);
    }

    void NoViolations()
    {
        INFO((host.violations.empty() ? std::string() : host.violations.front()));
        CHECK(host.violations.empty());
    }
};

// A at (100,100) 200x200 and B at (400,100) 200x200, A on top where they would meet.
void TwoSurfaces(Fixture& f)
{
    f.host.Add(2, 400, 100, 200, 200);
    f.host.Add(1, 100, 100, 200, 200);
}

} // namespace

TEST_CASE("an absolute report maps 0 and 32767 to the edges at both screen sizes", "[seat]")
{
    struct Case
    {
        int32_t width;
        int32_t height;
        int32_t value;
        int32_t expected_x;
        int32_t expected_y;
    };
    const Case cases[] = {
        {1024, 768, 0, 0, 0},       {1024, 768, 1, 0, 0},       {1024, 768, 16384, 512, 384},
        {1024, 768, 32767, 1023, 767}, {1920, 1080, 0, 0, 0},      {1920, 1080, 1, 0, 0},
        {1920, 1080, 16384, 960, 540}, {1920, 1080, 32767, 1919, 1079},
    };
    for (const Case& test : cases)
    {
        Fixture f(false, test.width, test.height);
        f.Report({Abs(ABS_X, test.value), Abs(ABS_Y, test.value)});
        CHECK(f.seat.X() == test.expected_x);
        CHECK(f.seat.Y() == test.expected_y);
    }
}

TEST_CASE("absolute values out of range are clamped and one axis alone moves one axis", "[seat]")
{
    Fixture f;
    f.Report({Abs(ABS_X, -5), Abs(ABS_Y, 40000)});
    CHECK(f.seat.X() == 0);
    CHECK(f.seat.Y() == 767);
    f.Report({Abs(ABS_X, std::numeric_limits<int32_t>::max())});
    CHECK(f.seat.X() == 1023);
    CHECK(f.seat.Y() == 767);
    f.Report({Abs(ABS_Y, std::numeric_limits<int32_t>::min())});
    CHECK(f.seat.X() == 1023);
    CHECK(f.seat.Y() == 0);
    f.Report({Rel(REL_X, -100)});
    CHECK(f.seat.X() == 923);
    f.Report({Abs(ABS_X, 16384)});
    CHECK(f.seat.X() == 512);
}

TEST_CASE("the pointer is unseen and in the middle until the first report", "[seat]")
{
    Fixture f;
    CHECK_FALSE(f.seat.PointerSeen());
    CHECK(f.seat.X() == 512);
    CHECK(f.seat.Y() == 384);
    f.seat.MouseRecord(EV_REL, REL_X, 5, 1);
    CHECK_FALSE(f.seat.PointerSeen());
    f.seat.MouseRecord(EV_SYN, SYN_REPORT, 0, 1);
    CHECK(f.seat.PointerSeen());
    CHECK(f.seat.X() == 517);
}

TEST_CASE("relative moves are clamped to the output without overflow", "[seat]")
{
    Fixture f;
    f.Report({Rel(REL_X, -5000), Rel(REL_Y, -5000)});
    CHECK(f.seat.X() == 0);
    CHECK(f.seat.Y() == 0);
    f.Report({Rel(REL_X, std::numeric_limits<int32_t>::max()),
              Rel(REL_X, std::numeric_limits<int32_t>::max()),
              Rel(REL_Y, std::numeric_limits<int32_t>::max())});
    CHECK(f.seat.X() == 1023);
    CHECK(f.seat.Y() == 767);
    f.Report({Rel(REL_X, std::numeric_limits<int32_t>::min()),
              Rel(REL_X, std::numeric_limits<int32_t>::min()),
              Rel(REL_Y, std::numeric_limits<int32_t>::min())});
    CHECK(f.seat.X() == 0);
    CHECK(f.seat.Y() == 0);
    f.Report({Rel(REL_X, 3), Rel(REL_X, 4), Rel(REL_Y, -1), Rel(REL_Y, 9)});
    CHECK(f.seat.X() == 7);
    CHECK(f.seat.Y() == 8);
}

TEST_CASE("an output size change clamps the pointer and enters what is under it", "[seat]")
{
    Fixture f;
    f.host.Add(1, 600, 400, 40, 40);
    f.MoveTo(1000, 700);
    f.host.Take();
    f.seat.SetOutput(640, 480);
    CHECK(f.seat.X() == 639);
    CHECK(f.seat.Y() == 479);
    f.seat.SetOutput(2000, 1000);
    CHECK(f.seat.X() == 639);
    f.MoveTo(610, 410);
    CHECK(f.host.Take() == Log{L("enter", 1, 10, 10)});
    f.seat.SetOutput(550, 480);
    CHECK(f.seat.X() == 549);
    CHECK(f.host.Take() == Log{L("leave", 1)});
    f.seat.SetOutput(0, 0);
    CHECK(f.seat.X() == 0);
    CHECK(f.seat.Y() == 0);
    f.NoViolations();
}

TEST_CASE("the pointer enters, moves in and leaves surfaces in their own coordinates", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    CHECK(f.host.Take() == Log{L("enter", 1, 50, 50)});
    const uint32_t time = f.MoveTo(160, 170);
    CHECK(f.host.Take() == Log{L("motion", 1, 60, 70)});
    CHECK(f.host.times.back() == time);
    f.MoveTo(160, 170);
    CHECK(f.host.Take().empty());
    f.MoveTo(450, 150);
    CHECK(f.host.Take() == Log{L("leave", 1), L("enter", 2, 50, 50)});
    f.MoveTo(460, 150);
    CHECK(f.host.Take() == Log{L("motion", 2, 60, 50)});
    f.MoveTo(700, 700);
    CHECK(f.host.Take() == Log{L("leave", 2)});
    CHECK(f.seat.Over() == 0);
    f.NoViolations();
}

TEST_CASE("a press raises and focuses its surface and a press keeps the pointer on it", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.host.Take();

    const uint32_t time = f.Press(Left);
    CHECK(f.host.Take() == Log{L("raise", 1), L("keyenter", 1, 0), L("button", 1, Left, "down", 0)});
    CHECK(f.host.times.back() == time);
    CHECK(f.seat.Focus() == 1);

    f.MoveTo(450, 150);
    CHECK(f.host.Take() == Log{L("motion", 1, 350, 50)});
    f.MoveTo(50, 50);
    CHECK(f.host.Take() == Log{L("motion", 1, -50, -50)});
    CHECK(f.seat.Over() == 1);

    f.Press(Right);
    CHECK(f.host.Take() == Log{L("button", 1, Right, "down", 0)});
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("button", 1, Left, "up", 0)});
    f.MoveTo(40, 40);
    CHECK(f.host.Take() == Log{L("motion", 1, -60, -60)});
    f.Release(Right);
    CHECK(f.host.Take() == Log{L("button", 1, Right, "up", 0), L("leave", 1)});
    CHECK(f.seat.Over() == 0);
    f.NoViolations();
}

TEST_CASE("the side buttons of a mouse reach the surface under the pointer like the others", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.host.Take();

    f.Press(BTN_SIDE);
    CHECK(f.host.Take() ==
          Log{L("raise", 1), L("keyenter", 1, 0), L("button", 1, BTN_SIDE, "down", 0)});
    f.Press(BTN_BACK);
    CHECK(f.host.Take() == Log{L("button", 1, BTN_BACK, "down", 0)});
    f.Release(BTN_SIDE);
    CHECK(f.host.Take() == Log{L("button", 1, BTN_SIDE, "up", 0)});
    f.Release(BTN_BACK);
    CHECK(f.host.Take() == Log{L("button", 1, BTN_BACK, "up", 0)});
    f.NoViolations();
}

TEST_CASE("a release over another surface gives that surface the pointer afterwards", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.host.Take();
    f.MoveTo(450, 150);
    f.host.Take();
    f.Release(Left);
    CHECK(f.host.Take() ==
          Log{L("button", 1, Left, "up", 0), L("leave", 1), L("enter", 2, 50, 50)});
    f.NoViolations();
}

TEST_CASE("clicking another surface moves the focus and a held key is not carried along", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.Release(Left);
    f.Key(KeyA, KeyKind::Press);
    f.host.Take();
    f.MoveTo(450, 150);
    f.host.Take();
    f.Press(Left);
    CHECK(f.host.Take() == Log{L("raise", 2), L("keyleave", 1), L("keyenter", 2, 0),
                               L("button", 2, Left, "down", 0)});
    f.Key(KeyA, KeyKind::Repeat);
    f.Key(KeyA, KeyKind::Release);
    CHECK(f.host.Take().empty());
    f.Key(KeyA, KeyKind::Press);
    CHECK(f.host.Take() == Log{L("key", 2, KeyA, "press", 0)});
    f.NoViolations();
}

TEST_CASE("a press over no surface goes nowhere and the pointer enters nothing until it is up",
          "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(50, 50);
    f.Press(Left);
    f.MoveTo(150, 150);
    f.MoveTo(160, 160);
    CHECK(f.host.Take().empty());
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("enter", 1, 60, 60)});
    f.NoViolations();
}

TEST_CASE("scroll goes to the surface under the pointer, or the one a press holds", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.Report({Rel(REL_WHEEL, 1)});
    CHECK(f.host.Take().empty());
    f.MoveTo(150, 150);
    f.host.Take();
    f.Report({Rel(REL_WHEEL, -2), Rel(REL_HWHEEL, 3)});
    CHECK(f.host.Take() == Log{L("scroll", 1, 3, -2)});
    f.Report({Rel(REL_WHEEL, 1), Rel(REL_WHEEL, 1)});
    CHECK(f.host.Take() == Log{L("scroll", 1, 0, 2)});
    f.Press(Left);
    f.MoveTo(450, 150);
    f.host.Take();
    f.Report({Rel(REL_WHEEL, 1)});
    CHECK(f.host.Take() == Log{L("scroll", 1, 0, 1)});
    f.NoViolations();
}

TEST_CASE("a wheel over no surface and with no button held is the host's own, and a held press "
          "swallows it",
          "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(700, 700);
    f.Report({Rel(REL_WHEEL, -2), Rel(REL_HWHEEL, 3)});
    REQUIRE(f.host.wheels.size() == 1);
    CHECK(f.host.wheels[0] == std::array<int32_t, 4>{700, 700, 3, -2});
    CHECK(f.host.Take().empty());
    // Over a surface it is the surface's.
    f.MoveTo(150, 150);
    f.host.Take();
    f.Report({Rel(REL_WHEEL, 1)});
    CHECK(f.host.wheels.size() == 1);
    // A press the host swallowed holds the pointer: no wheel to anyone.
    f.MoveTo(700, 700);
    f.host.decide = [](const FakeHost::PressCall&) {
        return PressResult{PressAction::Swallow, false, 0};
    };
    f.Press(Left);
    f.Report({Rel(REL_WHEEL, 1)});
    CHECK(f.host.wheels.size() == 1);
    f.Release(Left);
    f.NoViolations();
}

TEST_CASE("natural scrolling turns both wheels round", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.host.log.clear();
    f.Report({Rel(REL_WHEEL, 2), Rel(REL_HWHEEL, -1)});
    const auto traditional = f.host.log;
    f.seat.SetNaturalScroll(true);
    f.host.log.clear();
    f.Report({Rel(REL_WHEEL, -2), Rel(REL_HWHEEL, 1)});
    CHECK_FALSE(traditional.empty());
    CHECK(f.host.log == traditional);
}

TEST_CASE("swapped buttons change over only when no button is held", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.host.Take();
    f.seat.SetSwapButtons(true);
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("button", 1, Left, "up", 0)});
    f.Press(Left);
    f.Release(Left);
    CHECK(f.host.Take() ==
          Log{L("raise", 1), L("button", 1, Right, "down", 0),
                               L("button", 1, Right, "up", 0)});
    f.Press(Right);
    f.seat.SetSwapButtons(false);
    f.Release(Right);
    CHECK(f.host.Take() ==
          Log{L("raise", 1), L("button", 1, Left, "down", 0), L("button", 1, Left, "up", 0)});
    f.NoViolations();
}

TEST_CASE("the pointer speed scales relative movement only and keeps the parts of a pixel", "[seat]")
{
    Fixture f;
    f.Report({Abs(ABS_X, 0), Abs(ABS_Y, 0)});
    f.seat.SetPointerSpeed(50);
    for (int report = 0; report < 5; ++report)
    {
        f.Report({Rel(REL_X, 1), Rel(REL_Y, 3)});
    }
    CHECK(f.seat.X() == 2);
    CHECK(f.seat.Y() == 7);
    f.seat.SetPointerSpeed(200);
    f.Report({Rel(REL_X, 10)});
    CHECK(f.seat.X() == 22);
    f.Report({Rel(REL_X, -1)});
    CHECK(f.seat.X() == 20);
    f.Report({Abs(ABS_X, 0)});
    CHECK(f.seat.X() == 0);
    f.seat.SetPointerSpeed(0);
    f.Report({Rel(REL_X, 10)});
    CHECK(f.seat.X() == 10);
}

TEST_CASE("a report applies its movement, then its buttons in order, then its wheels", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(50, 50);
    f.host.Take();
    f.Report({Btn(Left, true), Rel(REL_WHEEL, 1), Rel(REL_X, 100), Rel(REL_Y, 100)});
    CHECK(f.host.Take() == Log{L("enter", 1, 50, 50), L("raise", 1), L("keyenter", 1, 0),
                               L("button", 1, Left, "down", 0), L("scroll", 1, 0, 1)});
    f.Report({Btn(Left, false), Btn(Left, true), Btn(Right, true), Btn(Right, false)});
    CHECK(f.host.Take() == Log{L("button", 1, Left, "up", 0), L("raise", 1),
                               L("button", 1, Left, "down", 0), L("button", 1, Right, "down", 0),
                               L("button", 1, Right, "up", 0)});
    f.NoViolations();
}

TEST_CASE("more button changes than a report holds are still applied in order", "[seat]")
{
    Fixture f;
    f.host.Add(1, 0, 0, 1024, 768);
    f.MoveTo(10, 10);
    f.host.Take();
    std::vector<Record> records;
    for (int count = 0; count < 20; ++count)
    {
        records.push_back(Btn(Left, count % 2 == 0));
    }
    ++f.time;
    for (const Record& record : records)
    {
        f.seat.MouseRecord(record.type, record.code, record.value, f.time);
    }
    f.seat.MouseRecord(EV_SYN, SYN_REPORT, 0, f.time);
    const Log log = f.host.Take();
    int downs = 0;
    int ups = 0;
    for (const std::string& line : log)
    {
        downs += line.find("down") != std::string::npos ? 1 : 0;
        ups += line.find(" up ") != std::string::npos ? 1 : 0;
    }
    CHECK(downs == 10);
    CHECK(ups == 10);
    CHECK(f.seat.ButtonsDown() == 0);
    f.NoViolations();
}

TEST_CASE("records that are not pointer buttons or motion are ignored", "[seat]")
{
    Fixture f;
    f.host.Add(1, 0, 0, 1024, 768);
    f.MoveTo(10, 10);
    f.host.Take();
    f.Report({Btn(BTN_TASK + 1, true), Btn(30, true), {EV_KEY, Left, 2}, {EV_REL, 0x0B, 4},
              {EV_ABS, 0x02, 4}, {0x15, 0, 1}});
    CHECK(f.host.Take().empty());
    CHECK(f.seat.ButtonsDown() == 0);
    f.Report({Btn(BTN_TASK, true)});
    CHECK(f.seat.ButtonsDown() == 0x80);
    CHECK(f.host.Take() ==
          Log{L("raise", 1), L("keyenter", 1, 0), L("button", 1, BTN_TASK, "down", 0)});
}

TEST_CASE("keys go to the focus, a repeat needs its press and a release its press", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.Key(KeyA, KeyKind::Press);
    CHECK(f.host.Take().empty());
    f.seat.SetFocus(1);
    CHECK(f.host.Take() == Log{L("keyenter", 1, 0)});
    f.Key(KeyA, KeyKind::Release, 0);
    f.Key(KeyA, KeyKind::Repeat, 0);
    CHECK(f.host.Take().empty());

    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.Key(KeyA, KeyKind::Press, ModSuper);
    f.Key(KeyA, KeyKind::Press, ModSuper);
    f.Key(KeyA, KeyKind::Repeat, ModSuper);
    f.Key(KeyA, KeyKind::Release, ModSuper);
    f.Key(KeyMeta, KeyKind::Release, 0);
    CHECK(f.host.Take() == Log{L("key", 1, KeyMeta, "press", ModSuper),
                               L("key", 1, KeyA, "press", ModSuper),
                               L("key", 1, KeyA, "repeat", ModSuper),
                               L("key", 1, KeyA, "repeat", ModSuper),
                               L("key", 1, KeyA, "release", ModSuper),
                               L("key", 1, KeyMeta, "release", 0)});
    CHECK(f.seat.Modifiers() == 0);
    f.NoViolations();
}

TEST_CASE("the focus moving ends the keys of the old surface and gives the new one the modifiers",
          "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.seat.SetFocus(1);
    f.Key(KeyA, KeyKind::Press, ModShift);
    f.host.Take();
    f.seat.SetFocus(2);
    CHECK(f.host.Take() == Log{L("keyleave", 1), L("keyenter", 2, ModShift)});
    f.Key(KeyA, KeyKind::Repeat, ModShift);
    f.Key(KeyA, KeyKind::Release, ModShift);
    CHECK(f.host.Take().empty());
    f.Key(KeyB, KeyKind::Press, ModShift);
    f.seat.SetFocus(2);
    f.seat.SetFocus(0);
    CHECK(f.host.Take() == Log{L("key", 2, KeyB, "press", ModShift), L("keyleave", 2)});
    f.Key(KeyB, KeyKind::Release, 0);
    CHECK(f.host.Take().empty());
    CHECK(f.host.NothingHeld());
    f.NoViolations();
}

TEST_CASE("more keys than the seat tracks are not sent and their releases are not either",
          "[seat]")
{
    Fixture f;
    f.host.Add(1, 0, 0, 100, 100);
    f.seat.SetFocus(1);
    for (uint16_t code = 100; code < 140; ++code)
    {
        f.Key(code, KeyKind::Press);
    }
    for (uint16_t code = 100; code < 140; ++code)
    {
        f.Key(code, KeyKind::Release);
    }
    f.NoViolations();
    CHECK(f.host.NothingHeld());
}

TEST_CASE("hidden releases every held button and key and then drops input", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.Press(Right);
    f.Key(KeyA, KeyKind::Press, ModShift);
    f.Key(KeyB, KeyKind::Press, ModShift);
    f.host.Take();

    f.seat.Hidden(500);
    const Log log = f.host.Take();
    REQUIRE(log.size() == 4);
    CHECK(std::count(log.begin(), log.end(), L("button", 1, Left, "up", 0)) == 1);
    CHECK(std::count(log.begin(), log.end(), L("button", 1, Right, "up", 0)) == 1);
    CHECK(std::count(log.begin(), log.end(), L("key", 1, KeyA, "release", 0)) == 1);
    CHECK(std::count(log.begin(), log.end(), L("key", 1, KeyB, "release", 0)) == 1);
    CHECK(f.host.NothingHeld());
    CHECK(f.seat.IsHidden());
    CHECK(f.seat.ButtonsDown() == 0);
    CHECK(f.seat.Modifiers() == 0);

    f.MoveTo(450, 150);
    f.Release(Left);
    f.Release(Right);
    f.Press(Middle);
    f.Key(KeyA, KeyKind::Release);
    f.Key(KeyA, KeyKind::Press);
    f.Report({Rel(REL_WHEEL, 1)});
    f.seat.Hidden(501);
    CHECK(f.host.Take().empty());
    CHECK(f.seat.X() == 150);
    CHECK(f.seat.Y() == 150);

    f.seat.Shown();
    CHECK(f.host.Take().empty());
    CHECK(f.seat.Over() == 1);
    f.Release(Middle);
    f.Release(Left);
    f.Key(KeyA, KeyKind::Repeat);
    CHECK(f.host.Take().empty());
    f.Key(KeyA, KeyKind::Press);
    f.MoveTo(160, 160);
    CHECK(f.host.Take() == Log{L("key", 1, KeyA, "press", 0), L("motion", 1, 60, 60)});
    f.NoViolations();
}

TEST_CASE("a button pressed before hidden and released while hidden is released once", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.host.Take();
    f.seat.Hidden(500);
    CHECK(f.host.Take() == Log{L("button", 1, Left, "up", 0)});
    f.Release(Left);
    f.seat.Shown();
    f.Release(Left);
    CHECK(f.host.Take().empty());
    f.NoViolations();
}

TEST_CASE("hidden and lost input tell the host before the modifiers they release (a switcher is "
          "cancelled, not committed)",
          "[seat]")
{
    for (const bool hidden : {true, false})
    {
        Fixture f;
        TwoSurfaces(f);
        f.Key(KeyA, KeyKind::Press, ModSuper);
        REQUIRE(f.host.resets == 0);
        f.host.resets_at_release.clear();
        if (hidden)
        {
            f.seat.Hidden(500);
        }
        else
        {
            f.seat.LostInput(500);
        }
        CHECK(f.host.resets == 1);
        REQUIRE(f.host.resets_at_release.size() == 1);
        CHECK(f.host.resets_at_release[0] == 1);
        // A release of the key by the user is not a reset.
        f.host.Take();
    }
    Fixture g;
    TwoSurfaces(g);
    g.Key(KeyA, KeyKind::Press, ModSuper);
    g.Key(KeyA, KeyKind::Release, 0);
    CHECK(g.host.resets == 0);
}

TEST_CASE("shown with the pointer where nothing was gives it the surface now under it", "[seat]")
{
    Fixture f;
    f.host.Add(1, 100, 100, 200, 200);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.MoveTo(500, 500);
    f.host.Take();
    f.seat.Hidden(500);
    f.host.Take();
    CHECK(f.seat.Over() == 1);
    f.seat.Shown();
    CHECK(f.host.Take() == Log{L("leave", 1)});
    CHECK(f.seat.Over() == 0);
    f.NoViolations();
}

TEST_CASE("lost input releases everything held and ends the press", "[seat]")
{
    for (const bool by_record : {false, true})
    {
        Fixture f;
        TwoSurfaces(f);
        f.MoveTo(150, 150);
        f.Press(Left);
        f.Key(KeyA, KeyKind::Press, ModControl);
        f.MoveTo(450, 150);
        f.host.Take();

        f.seat.MouseRecord(EV_REL, REL_X, 7, 600);
        if (by_record)
        {
            f.seat.MouseRecord(EV_SYN, SYN_DROPPED, 0, 601);
        }
        else
        {
            f.seat.LostInput(601);
        }
        const Log log = f.host.Take();
        CHECK(log == Log{L("button", 1, Left, "up", 0), L("key", 1, KeyA, "release", 0),
                         L("leave", 1), L("enter", 2, 50, 50)});
        CHECK(f.host.NothingHeld());
        CHECK(f.seat.Modifiers() == 0);
        CHECK(f.seat.ButtonsDown() == 0);

        f.seat.MouseRecord(EV_SYN, SYN_REPORT, 0, 602);
        CHECK(f.seat.X() == 450);
        f.Key(KeyA, KeyKind::Repeat);
        f.Key(KeyA, KeyKind::Release);
        f.Release(Left);
        CHECK(f.host.Take().empty());
        f.Report({Abs(ABS_X, 16384), Abs(ABS_Y, 16384)});
        CHECK(f.seat.X() == 512);
        f.NoViolations();
    }
}

TEST_CASE("a surface that goes during a press is told nothing and the pointer enters what is below",
          "[seat]")
{
    Fixture f;
    f.host.Add(2, 0, 0, 1000, 700);
    f.host.Add(1, 100, 100, 200, 200);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.host.Take();
    CHECK(f.seat.Focus() == 1);

    f.Remove(1);
    CHECK(f.host.Take() == Log{L("enter", 2, 150, 150)});
    CHECK(f.seat.Over() == 2);
    CHECK(f.seat.Focus() == 0);
    f.MoveTo(160, 160);
    CHECK(f.host.Take() == Log{L("motion", 2, 160, 160)});
    f.Release(Left);
    CHECK(f.host.Take().empty());

    f.Press(Right);
    CHECK(f.host.Take() ==
          Log{L("raise", 2), L("keyenter", 2, 0), L("button", 2, Right, "down", 0)});
    f.Release(Right);
    f.NoViolations();
}

TEST_CASE("a surface that goes while a button of a newer press is held", "[seat]")
{
    Fixture f;
    f.host.Add(2, 0, 0, 1000, 700);
    f.host.Add(1, 100, 100, 200, 200);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.Remove(1);
    f.host.Take();
    f.Press(Right);
    f.Release(Left);
    f.Release(Right);
    CHECK(f.host.Take() == Log{L("raise", 2), L("keyenter", 2, 0),
                               L("button", 2, Right, "down", 0),
                               L("button", 2, Right, "up", 0)});
    f.NoViolations();
}

TEST_CASE("the focus surface going with a key held is not sent a leave", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.seat.SetFocus(1);
    f.Key(KeyA, KeyKind::Press);
    f.host.Take();
    f.Remove(1);
    f.seat.SetFocus(2);
    f.Key(KeyA, KeyKind::Release);
    CHECK(f.host.Take() == Log{L("keyenter", 2, 0)});
    f.Remove(2);
    CHECK(f.seat.Focus() == 0);
    f.NoViolations();
}

TEST_CASE("removing a surface that is not involved sends nothing", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.seat.SetFocus(1);
    f.host.Take();
    f.Remove(2);
    f.seat.SurfaceRemoved(0);
    f.seat.SurfaceRemoved(77);
    CHECK(f.host.Take().empty());
    CHECK(f.seat.Over() == 1);
    CHECK(f.seat.Focus() == 1);
}

TEST_CASE("a surface that vanished without a word is noticed at the next movement", "[seat]")
{
    Fixture f;
    f.host.Add(2, 0, 0, 1000, 700);
    f.host.Add(1, 100, 100, 200, 200);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.host.Take();
    f.host.surfaces.erase(f.host.surfaces.begin());
    f.host.held.erase(1);
    f.MoveTo(160, 160);
    CHECK(f.host.Take() == Log{L("enter", 2, 160, 160)});
    f.Release(Left);
    CHECK(f.host.Take().empty());
    f.NoViolations();
}

TEST_CASE("a changed hit test is followed when no button is held", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.seat.Refresh();
    f.MoveTo(150, 150);
    f.host.Take();
    f.host.Find(1)->x = 300;
    f.seat.Refresh();
    CHECK(f.host.Take() == Log{L("leave", 1)});
    f.host.Find(1)->x = 140;
    f.seat.Refresh();
    CHECK(f.host.Take() == Log{L("enter", 1, 10, 50)});
    f.Press(Left);
    f.host.Take();
    f.host.Find(1)->x = 800;
    f.seat.Refresh();
    CHECK(f.host.Take().empty());
    CHECK(f.seat.Over() == 1);
    f.NoViolations();
}

TEST_CASE("an unseen pointer enters nothing", "[seat]")
{
    Fixture f;
    f.host.Add(1, 0, 0, 1024, 768);
    f.seat.Refresh();
    f.seat.Shown();
    f.seat.SurfaceRemoved(1);
    CHECK(f.host.Take().empty());
    CHECK(f.seat.Over() == 0);
}

TEST_CASE("super and the left button move a surface and it hears none of it", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.seat.SetFocus(1);
    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.host.Take();

    f.Press(Left);
    CHECK(f.host.Take() == Log{L("raise", 1)});
    CHECK(f.seat.IsGrabbing());
    f.MoveTo(170, 160);
    f.MoveTo(165, 200);
    f.Report({Rel(REL_WHEEL, 1)});
    CHECK(f.host.Take() == Log{L("move", 1, 20, 10), L("move", 1, -5, 40)});
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("moveend", 1)});
    CHECK_FALSE(f.seat.IsGrabbing());
    CHECK(f.host.Find(1)->x == 115);
    CHECK(f.host.Find(1)->y == 150);

    f.MoveTo(170, 205);
    CHECK(f.host.Take() == Log{L("motion", 1, 55, 55)});
    f.Key(KeyMeta, KeyKind::Release, 0);
    f.host.Take();
    f.Press(Left);
    CHECK(f.host.Take() == Log{L("raise", 1), L("button", 1, Left, "down", 0)});
    f.NoViolations();
}

TEST_CASE("super moves a surface that was not focused and gives it the focus", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.host.Take();
    f.Press(Left);
    CHECK(f.host.Take() == Log{L("raise", 1), L("keyenter", 1, ModSuper)});
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("moveend", 1)});
    f.NoViolations();
}

TEST_CASE("other buttons and super without the left button reach the client", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.host.Take();
    f.Press(Right);
    CHECK(f.host.Take() ==
          Log{L("raise", 1), L("keyenter", 1, ModSuper), L("button", 1, Right, "down", ModSuper)});
    CHECK_FALSE(f.seat.IsGrabbing());
    f.Release(Right);
    f.host.Take();
    f.MoveTo(50, 50);
    f.host.Take();
    f.Press(Left);
    CHECK(f.host.Take().empty());
    CHECK_FALSE(f.seat.IsGrabbing());
    f.MoveTo(150, 150);
    CHECK(f.host.Take().empty());
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("enter", 1, 50, 50)});
    f.NoViolations();
}

TEST_CASE("letting go of super mid move keeps the move going to the release", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.Press(Left);
    f.host.Take();
    f.Key(KeyMeta, KeyKind::Release, 0);
    f.MoveTo(160, 150);
    CHECK(f.host.Take() == Log{L("move", 1, 10, 0)});
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("moveend", 1)});
    f.NoViolations();
}

TEST_CASE("a second button during a move and the left one let go first stay with the compositor",
          "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.Press(Left);
    f.host.Take();
    f.Press(Right);
    f.Press(Middle);
    f.Release(Middle);
    f.MoveTo(160, 150);
    f.Release(Left);
    f.MoveTo(170, 150);
    CHECK(f.host.Take() == Log{L("move", 1, 10, 0), L("moveend", 1)});
    f.Release(Right);
    CHECK(f.host.Take().empty());
    f.MoveTo(175, 150);
    CHECK(f.host.Take() == Log{L("motion", 1, 65, 50)});
    f.NoViolations();
}

TEST_CASE("a move follows the pointer only as far as the pointer went", "[seat]")
{
    Fixture f;
    f.host.Add(1, 0, 0, 100, 100);
    f.MoveTo(10, 10);
    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.Press(Left);
    f.host.Take();
    f.MoveTo(-500, 10);
    f.MoveTo(-600, 10);
    f.MoveTo(0, 0);
    CHECK(f.host.Take() == Log{L("move", 1, -10, 0), L("move", 1, 0, -10)});
    f.Release(Left);
    f.NoViolations();
}

TEST_CASE("a surface that goes mid grab leaves the grab to the host, which cancels it", "[seat]")
{
    Fixture f;
    f.host.Add(2, 0, 0, 1000, 700);
    f.host.Add(1, 100, 100, 200, 200);
    f.MoveTo(150, 150);
    f.Key(KeyMeta, KeyKind::Press, ModSuper);
    f.Press(Left);
    f.MoveTo(160, 150);
    f.host.Take();
    f.Remove(1);
    // The surface under the pointer is forgotten; the grab and the press go on and nothing enters.
    CHECK(f.host.Take().empty());
    CHECK(f.seat.IsGrabbing());
    CHECK(f.seat.Over() == 0);
    f.seat.CancelGrab(900);
    CHECK(f.host.Take() == Log{L("moveend", 1)});
    CHECK(f.host.grab_cancelled);
    CHECK_FALSE(f.seat.IsGrabbing());
    // The press is still swallowed up to the release, then the pointer enters what is below.
    f.MoveTo(170, 150);
    CHECK(f.host.Take().empty());
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("enter", 2, 170, 150)});
    f.NoViolations();
}

TEST_CASE("hidden and lost input end a move", "[seat]")
{
    for (const bool hidden : {false, true})
    {
        Fixture f;
        TwoSurfaces(f);
        f.MoveTo(150, 150);
        f.Key(KeyMeta, KeyKind::Press, ModSuper);
        f.Press(Left);
        f.MoveTo(160, 150);
        f.host.Take();
        if (hidden)
        {
            f.seat.Hidden(900);
        }
        else
        {
            f.seat.LostInput(900);
        }
        const Log log = f.host.Take();
        CHECK(std::count(log.begin(), log.end(), L("moveend", 1)) == 1);
        CHECK_FALSE(f.seat.IsGrabbing());
        f.NoViolations();
    }
}

TEST_CASE("control and alt count as super only when asked", "[seat]")
{
    for (const bool asked : {false, true})
    {
        Fixture f(asked);
        TwoSurfaces(f);
        f.MoveTo(150, 150);
        f.Key(KeyA, KeyKind::Press, ModControl);
        f.Press(Left);
        CHECK_FALSE(f.seat.IsGrabbing());
        f.Release(Left);
        f.Key(KeyA, KeyKind::Press, ModControl | ModAlt);
        f.Press(Left);
        CHECK(f.seat.IsGrabbing() == asked);
        f.Release(Left);
        f.Key(KeyA, KeyKind::Release, ModAlt);
        f.Press(Left);
        CHECK_FALSE(f.seat.IsGrabbing());
        f.Release(Left);
        f.NoViolations();
    }
}

TEST_CASE("the seat repeats a held key itself once a delay and a rate are set", "[seat]")
{
    Fixture f;
    f.host.Add(1, 0, 0, 1024, 768);
    f.MoveTo(10, 10);
    f.Press(Left);
    f.Release(Left);
    f.host.Take();
    f.seat.SetKeyRepeat(500, 10);
    CHECK(f.seat.NextRepeat() == -1);
    f.Key(KeyA, KeyKind::Press);
    CHECK(f.host.Take() == Log{L("key", 1, KeyA, "press", 0)});
    // The keyboard's own repeats are dropped, the first tick times the delay.
    f.Key(KeyA, KeyKind::Repeat);
    f.Key(KeyA, KeyKind::Press);
    CHECK(f.host.Take().empty());
    CHECK(f.seat.NextRepeat() == 0);
    f.seat.Tick(1000);
    CHECK(f.seat.NextRepeat() == 1500);
    f.seat.Tick(1499);
    CHECK(f.host.Take().empty());
    f.seat.Tick(1500);
    CHECK(f.host.Take() == Log{L("key", 1, KeyA, "repeat", 0)});
    CHECK(f.seat.NextRepeat() == 1600);
    f.seat.Tick(1550);
    CHECK(f.host.Take().empty());
    f.seat.Tick(1600);
    CHECK(f.host.Take() == Log{L("key", 1, KeyA, "repeat", 0)});
    f.Key(KeyA, KeyKind::Release);
    f.host.Take();
    CHECK(f.seat.NextRepeat() == -1);
    f.seat.Tick(5000);
    CHECK(f.host.Take().empty());
    // Modifiers do not repeat, and a delay of 0 passes the keyboard's repeats through.
    f.Key(42, KeyKind::Press);
    f.host.Take();
    CHECK(f.seat.NextRepeat() == -1);
    f.Key(42, KeyKind::Release);
    f.seat.SetKeyRepeat(0, 10);
    f.Key(KeyA, KeyKind::Press);
    f.host.Take();
    f.Key(KeyA, KeyKind::Repeat);
    CHECK(f.host.Take() == Log{L("key", 1, KeyA, "repeat", 0)});
    f.NoViolations();
}

TEST_CASE("events carry the time of their report", "[seat]")
{
    Fixture f;
    f.host.Add(1, 0, 0, 1024, 768);
    f.MoveTo(10, 10);
    f.host.times.clear();
    f.seat.MouseRecord(EV_REL, REL_X, 1, 7000);
    f.seat.MouseRecord(EV_KEY, Left, 1, 7000);
    f.seat.MouseRecord(EV_REL, REL_WHEEL, 1, 7000);
    f.seat.MouseRecord(EV_SYN, SYN_REPORT, 0, 7001);
    f.seat.KeyEvent(KeyA, KeyKind::Press, 0, 7002);
    for (const uint32_t time : f.host.times)
    {
        CHECK((time == 7001 || time == 7002));
    }
    CHECK(f.host.times.size() == 4);
}

namespace
{

class Scenario
{
public:
    explicit Scenario(uint32_t seed) : m_random(seed), m_seat(&m_host, m_random() % 2 == 0)
    {
        m_host.seat = &m_seat;
        m_host.take = [](uint16_t code, KeyKind, uint32_t modifiers)
        { return code % 5 == 0 && (modifiers & ModSuper) != 0; };
        m_host.decide = [this](const FakeHost::PressCall& call)
        {
            // Mostly the compositor's answer; sometimes a swallow, or a grab of nothing in particular.
            const uint32_t roll = Pick(12);
            if (roll == 0)
            {
                return PressResult{PressAction::Swallow, Pick(2) == 0, RandomSurface()};
            }
            if (roll == 1)
            {
                return PressResult{PressAction::Grab, Pick(2) == 0, RandomSurface()};
            }
            if (call.under == 0)
            {
                return PressResult{PressAction::Deliver, false, 0};
            }
            m_host.Raise(call.under);
            return PressResult{call.button == BTN_LEFT && m_host.super ? PressAction::Grab
                                                                       : PressAction::Deliver,
                               true, call.under};
        };
        m_width = static_cast<int32_t>(200 + m_random() % 1500);
        m_height = static_cast<int32_t>(150 + m_random() % 900);
        m_seat.SetOutput(m_width, m_height);
        for (int count = 0; count < 3; ++count)
        {
            AddSurface();
        }
    }

    void Run(int steps)
    {
        for (int step = 0; step < steps; ++step)
        {
            Step();
            Check();
        }
        Finish();
    }

private:
    uint32_t Pick(uint32_t limit)
    {
        return static_cast<uint32_t>(m_random() % limit);
    }

    int32_t Span(int32_t limit)
    {
        return static_cast<int32_t>(Pick(static_cast<uint32_t>(limit * 2 + 1))) - limit;
    }

    SurfaceId RandomSurface()
    {
        if (m_host.surfaces.empty())
        {
            return 0;
        }
        return m_host.surfaces[Pick(static_cast<uint32_t>(m_host.surfaces.size()))].id;
    }

    void AddSurface()
    {
        if (m_host.surfaces.size() >= 8)
        {
            return;
        }
        const SurfaceId id = m_next++;
        const auto width = static_cast<int32_t>(20 + Pick(400));
        const auto height = static_cast<int32_t>(20 + Pick(300));
        m_host.Add(id, Span(100) + static_cast<int32_t>(Pick(static_cast<uint32_t>(m_width))),
                   Span(100) + static_cast<int32_t>(Pick(static_cast<uint32_t>(m_height))), width,
                   height);
        m_seat.Refresh();
    }

    uint32_t Modifiers()
    {
        static constexpr uint32_t Choices[] = {0,
                                               ModShift,
                                               ModSuper,
                                               ModControl,
                                               ModControl | ModAlt,
                                               ModAlt,
                                               ModSuper | ModShift};
        return Choices[Pick(7)];
    }

    void MouseReport()
    {
        std::vector<Record> records;
        const uint32_t count = 1 + Pick(3);
        for (uint32_t index = 0; index < count; ++index)
        {
            switch (Pick(6))
            {
            case 0:
                records.push_back(Rel(REL_X, Span(Pick(10) == 0 ? 3000 : 40)));
                records.push_back(Rel(REL_Y, Span(Pick(10) == 0 ? 3000 : 40)));
                break;
            case 1:
                records.push_back(Abs(ABS_X, Span(20000) + 16384));
                records.push_back(Abs(ABS_Y, Span(20000) + 16384));
                break;
            case 2:
            case 3:
            {
                const auto button = static_cast<uint16_t>(Left + Pick(4));
                const uint32_t bit = 1U << (button - Left);
                const bool down = (m_buttons & bit) == 0;
                if (Pick(20) != 0)
                {
                    m_buttons ^= bit;
                    records.push_back(Btn(button, down));
                }
                else
                {
                    records.push_back(Btn(button, !down));
                }
                break;
            }
            case 4:
                records.push_back(Rel(REL_WHEEL, Span(3)));
                break;
            default:
                records.push_back(Rel(REL_HWHEEL, Span(3)));
                break;
            }
        }
        ++m_time;
        for (const Record& record : records)
        {
            m_seat.MouseRecord(record.type, record.code, record.value, m_time);
        }
        if (Pick(25) != 0)
        {
            m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, m_time);
        }
    }

    void KeyOp()
    {
        const auto code = static_cast<uint16_t>(20 + Pick(12));
        ++m_time;
        const uint32_t modifiers = Modifiers();
        const bool down = m_keys.count(code) != 0;
        switch (Pick(down ? 3 : 2))
        {
        case 0:
            m_keys.insert(code);
            m_seat.KeyEvent(code, KeyKind::Press, modifiers, m_time);
            break;
        case 1:
            if (down)
            {
                m_seat.KeyEvent(code, KeyKind::Repeat, modifiers, m_time);
            }
            else
            {
                m_seat.KeyEvent(code, KeyKind::Release, modifiers, m_time);
            }
            break;
        default:
            m_keys.erase(code);
            m_seat.KeyEvent(code, KeyKind::Release, modifiers, m_time);
            break;
        }
    }

    void Step()
    {
        const uint32_t pick = Pick(100);
        if (pick < 45)
        {
            MouseReport();
        }
        else if (pick < 70)
        {
            KeyOp();
        }
        else if (pick < 76)
        {
            m_seat.SetFocus(Pick(5) == 0 ? 0 : RandomSurface());
        }
        else if (pick < 80)
        {
            if (!m_seat.IsHidden())
            {
                if (Pick(2) == 0)
                {
                    for (const uint16_t code : m_keys)
                    {
                        m_seat.KeyEvent(code, KeyKind::Release, 0, ++m_time);
                    }
                    m_keys.clear();
                }
                m_seat.Hidden(++m_time);
                m_host.taken_down.clear();
                CHECK(m_host.NothingHeld());
            }
            else
            {
                m_seat.Shown();
            }
        }
        else if (pick < 84)
        {
            ++m_time;
            if (Pick(2) == 0)
            {
                m_seat.LostInput(m_time);
            }
            else
            {
                m_seat.MouseRecord(EV_SYN, SYN_DROPPED, 0, m_time);
            }
            m_host.taken_down.clear();
            if (!m_seat.IsHidden())
            {
                CHECK(m_host.NothingHeld());
            }
        }
        else if (pick < 89)
        {
            AddSurface();
        }
        else if (pick < 94)
        {
            const SurfaceId id = RandomSurface();
            if (id != 0)
            {
                m_host.Erase(id);
                m_seat.SurfaceRemoved(id);
            }
        }
        else if (pick < 98)
        {
            const SurfaceId id = RandomSurface();
            if (FakeHost::Rect* rect = m_host.Find(id))
            {
                rect->x += Span(150);
                rect->y += Span(150);
                m_seat.Refresh();
            }
        }
        else
        {
            m_width = static_cast<int32_t>(100 + Pick(1800));
            m_height = static_cast<int32_t>(100 + Pick(1000));
            m_seat.SetOutput(m_width, m_height);
        }
    }

    void Check()
    {
        INFO("seed output " << m_width << "x" << m_height);
        REQUIRE(m_host.violations.empty());
        for (const auto& entry : m_host.held)
        {
            if (!entry.second.buttons.empty())
            {
                REQUIRE(m_seat.Over() == entry.first);
            }
            if (!entry.second.keys.empty())
            {
                REQUIRE(m_seat.Focus() == entry.first);
            }
        }
        // I10: a grab the host started is the seat's until it ends, exactly once.
        REQUIRE(m_host.grab_active == m_seat.IsGrabbing());
        REQUIRE(m_host.grabs_started - m_host.grabs_ended == (m_host.grab_active ? 1 : 0));
        REQUIRE(m_seat.X() >= 0);
        REQUIRE(m_seat.X() < m_width);
        REQUIRE(m_seat.Y() >= 0);
        REQUIRE(m_seat.Y() < m_height);
        if (m_seat.Over() != 0)
        {
            REQUIRE(m_host.Find(m_seat.Over()) != nullptr);
        }
        if (m_seat.Focus() != 0)
        {
            REQUIRE(m_host.Find(m_seat.Focus()) != nullptr);
        }
        if (m_seat.IsHidden())
        {
            REQUIRE(m_host.NothingHeld());
        }
        else if (m_seat.ButtonsDown() == 0 && m_seat.PointerSeen() && !m_seat.IsGrabbing())
        {
            REQUIRE(m_seat.Over() == m_host.SurfaceAt(m_seat.X(), m_seat.Y()));
        }
    }

    // Everything physical is let go: whatever the seat sent a press for must be over.
    void Finish()
    {
        m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, ++m_time);
        if (m_seat.IsHidden())
        {
            m_seat.Shown();
        }
        for (const uint16_t code : m_keys)
        {
            m_seat.KeyEvent(code, KeyKind::Release, 0, ++m_time);
        }
        for (uint32_t index = 0; index < 8; ++index)
        {
            if ((m_buttons & (1U << index)) != 0)
            {
                ++m_time;
                m_seat.MouseRecord(EV_KEY, static_cast<uint16_t>(Left + index), 0, m_time);
                m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, m_time);
            }
        }
        REQUIRE(m_host.violations.empty());
        REQUIRE(m_host.NothingHeld());
        REQUIRE(m_seat.ButtonsDown() == 0);
        REQUIRE_FALSE(m_host.grab_active);
    }

    std::mt19937 m_random;
    FakeHost m_host;
    Seat m_seat;
    int32_t m_width = 0;
    int32_t m_height = 0;
    SurfaceId m_next = 1;
    uint32_t m_time = 1000;
    uint32_t m_buttons = 0;
    std::set<uint16_t> m_keys;
};

} // namespace

// ----------------------------------------------------------------------------------------------
// M41 1.8.1 rule 4: the host decides the first press of a capture

TEST_CASE("the host is asked once per capture, over a surface or over nothing", "[seat]")
{
    Fixture fixture;
    fixture.host.Add(1, 100, 100, 200, 200);
    fixture.MoveTo(150, 150);
    fixture.Press(Left);
    fixture.Press(Right);
    fixture.Release(Right);
    fixture.Release(Left);
    REQUIRE(fixture.host.presses.size() == 1);
    CHECK(fixture.host.presses[0] == 1);
    fixture.MoveTo(500, 500);
    fixture.Press(Left);
    fixture.Release(Left);
    REQUIRE(fixture.host.presses.size() == 2);
    CHECK(fixture.host.presses[1] == 0);
    fixture.NoViolations();
}

TEST_CASE("a swallowed press, its motion, buttons, scroll and release go nowhere", "[seat]")
{
    Fixture fixture;
    fixture.host.Add(1, 100, 100, 200, 200);
    fixture.host.Add(2, 400, 100, 200, 200);
    fixture.MoveTo(150, 150);
    fixture.Press(Left);
    fixture.Release(Left);
    REQUIRE(fixture.seat.Focus() == 1);
    fixture.host.Take();

    fixture.host.decide = [](const FakeHost::PressCall&)
    { return PressResult{PressAction::Swallow, false, 0}; };
    fixture.MoveTo(450, 150);
    fixture.host.Take();
    fixture.Press(Left);
    fixture.MoveTo(460, 160);
    fixture.Report({Btn(Right, true), Rel(REL_WHEEL, 1)});
    fixture.Release(Right);
    fixture.Release(Left);
    // Surface 2 was entered by the move before the press; nothing else reached it, it was not
    // raised or focused, and the focus stayed.
    CHECK(fixture.host.Take().empty());
    CHECK(fixture.seat.Focus() == 1);
    CHECK(fixture.seat.ButtonsDown() == 0);
    CHECK(fixture.seat.Over() == 2);
    fixture.NoViolations();

    // The next press is asked again and is delivered when the host says so.
    fixture.host.decide = nullptr;
    fixture.Press(Left);
    fixture.Release(Left);
    const Log log = fixture.host.Take();
    CHECK(std::find(log.begin(), log.end(), L("raise", 2)) != log.end());
    CHECK(std::find(log.begin(), log.end(), L("button", 2, uint32_t{Left}, "down", 0)) != log.end());
    CHECK(fixture.seat.Focus() == 2);
    fixture.NoViolations();
}

TEST_CASE("a swallowed press over nothing and with Super starts no move", "[seat]")
{
    Fixture fixture;
    fixture.host.Add(1, 100, 100, 200, 200);
    fixture.host.decide = [](const FakeHost::PressCall&)
    { return PressResult{PressAction::Swallow, false, 0}; };
    fixture.MoveTo(150, 150);
    fixture.Key(KeyMeta, KeyKind::Press, ModSuper);
    fixture.host.Take();
    fixture.Press(Left);
    CHECK_FALSE(fixture.seat.IsGrabbing());
    fixture.MoveTo(250, 250);
    fixture.Release(Left);
    CHECK(fixture.host.Take().empty());
    fixture.NoViolations();
}

TEST_CASE("the focus goes where the host says, never to a popup over it", "[seat]")
{
    Fixture fixture;
    fixture.host.Add(1, 100, 100, 400, 400); // the parent
    fixture.host.Add(9, 150, 150, 100, 100); // the popup, on top
    fixture.host.decide = [](const FakeHost::PressCall& call)
    {
        return PressResult{PressAction::Deliver, true, call.under == 9 ? SurfaceId{1} : call.under};
    };
    fixture.seat.SetFocus(1);
    fixture.host.Take();
    fixture.MoveTo(160, 160);
    fixture.host.Take();
    fixture.Press(Left);
    fixture.Release(Left);
    const Log log = fixture.host.Take();
    // The popup gets the press; the focus stays on its parent and nobody is left or entered.
    CHECK(std::find(log.begin(), log.end(), L("button", 9, uint32_t{Left}, "down", 0)) != log.end());
    CHECK(std::find(log.begin(), log.end(), L("button", 9, uint32_t{Left}, "up", 0)) != log.end());
    CHECK(fixture.seat.Focus() == 1);
    CHECK(std::none_of(log.begin(), log.end(), [](const std::string& line)
                       { return line.rfind("keyleave", 0) == 0 || line.rfind("keyenter", 0) == 0; }));
    fixture.NoViolations();

    // Focus 0 leaves the focus alone.
    fixture.host.decide = [](const FakeHost::PressCall&)
    { return PressResult{PressAction::Deliver, false, 0}; };
    fixture.Press(Left);
    fixture.Release(Left);
    CHECK(fixture.seat.Focus() == 1);
    fixture.NoViolations();
}

TEST_CASE("a surface that goes under a held press is not sent the release", "[seat]")
{
    Fixture fixture;
    fixture.host.Add(1, 100, 100, 400, 400);
    fixture.host.Add(9, 150, 150, 100, 100);
    fixture.host.decide = [](const FakeHost::PressCall& call)
    {
        return PressResult{PressAction::Deliver, true, call.under == 9 ? SurfaceId{1} : call.under};
    };
    fixture.seat.SetFocus(1);
    fixture.MoveTo(160, 160);
    fixture.Press(Left);
    fixture.host.Take();
    fixture.Remove(9);
    // The pointer enters what is below, the release goes nowhere and the focus stays.
    CHECK(fixture.seat.Over() == 1);
    CHECK(fixture.seat.Focus() == 1);
    fixture.Release(Left);
    const Log log = fixture.host.Take();
    CHECK(std::none_of(log.begin(), log.end(),
                       [](const std::string& line) { return line.rfind("button", 0) == 0; }));
    fixture.NoViolations();
}

TEST_CASE("random input, focus, hidden, lost input and surface changes keep every press paired",
          "[seat]")
{
    for (uint32_t seed = 1; seed <= 300; ++seed)
    {
        INFO("seed " << seed);
        Scenario scenario(seed);
        scenario.Run(400);
    }
}

// ----------------------------------------------------------------------------------------------
// M40 1.4, D8: the host decides a press, grabs and keys; the seat keeps the promises (I9, I10)

namespace
{

constexpr uint16_t KeyW = 17;
constexpr uint16_t KeyM = 50;

PressResult Answer(PressAction action, bool set_focus = false, SurfaceId focus = 0)
{
    return PressResult{action, set_focus, focus};
}

// Takes the keys in `codes` whatever the modifiers.
void TakeKeys(Fixture& f, std::set<uint16_t> codes)
{
    f.host.take = [codes](uint16_t code, KeyKind, uint32_t) { return codes.count(code) != 0; };
}

} // namespace

TEST_CASE("the host is asked at the pointer's place, with the button, the modifiers and the time",
          "[seat]")
{
    Fixture f;
    f.host.Add(1, 100, 100, 200, 200);
    f.MoveTo(150, 160);
    f.Key(KeyA, KeyKind::Press, ModShift);
    const uint32_t time = f.Press(Right);
    REQUIRE(f.host.press_calls.size() == 1);
    const FakeHost::PressCall& call = f.host.press_calls[0];
    CHECK(call.x == 150);
    CHECK(call.y == 160);
    CHECK(call.button == Right);
    CHECK(call.modifiers == ModShift);
    CHECK(call.time == time);
    CHECK(call.under == 1);
    // A press over nothing is asked too, at its own place.
    f.Release(Right);
    f.MoveTo(600, 500);
    f.Press(Left);
    REQUIRE(f.host.press_calls.size() == 2);
    CHECK(f.host.press_calls[1].x == 600);
    CHECK(f.host.press_calls[1].under == 0);
    f.NoViolations();
}

TEST_CASE("a swallowed press can still move the focus, and a delivered one can leave it", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.seat.SetFocus(2);
    f.host.Take();
    // Swallowed, with the focus to 1: nothing is delivered, the focus moves.
    f.host.decide = [](const FakeHost::PressCall&) { return Answer(PressAction::Swallow, true, 1); };
    f.Press(Left);
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("keyleave", 2), L("keyenter", 1, 0)});
    // Delivered with set_focus false: the focus stays on 1 though the press is on 1 too.
    f.host.decide = [](const FakeHost::PressCall&) { return Answer(PressAction::Deliver, false, 2); };
    f.Press(Left);
    f.Release(Left);
    CHECK(f.seat.Focus() == 1);
    // set_focus with 0 clears it.
    f.host.decide = [](const FakeHost::PressCall&) { return Answer(PressAction::Deliver, true, 0); };
    f.Press(Left);
    f.Release(Left);
    CHECK(f.seat.Focus() == 0);
    f.NoViolations();
}

TEST_CASE("a grab over no surface takes the motion and ends with its button", "[seat]")
{
    Fixture f;
    f.host.Add(1, 100, 100, 200, 200);
    f.host.decide = [](const FakeHost::PressCall&) { return Answer(PressAction::Grab); };
    f.MoveTo(50, 50);
    f.host.Take();
    f.Press(Left);
    CHECK(f.seat.IsGrabbing());
    f.MoveTo(150, 150);
    f.Report({Rel(REL_WHEEL, 1)});
    f.Press(Right);
    f.Release(Right);
    f.MoveTo(160, 150);
    // Nothing is entered or delivered while the grab holds the pointer.
    CHECK(f.host.Take() == Log{L("move", 0, 100, 100), L("move", 0, 10, 0)});
    f.Release(Left);
    CHECK(f.host.Take() == Log{L("moveend", 0), L("enter", 1, 60, 50)});
    CHECK(f.host.grabs_started == 1);
    CHECK(f.host.grabs_ended == 1);
    CHECK_FALSE(f.host.grab_cancelled);
    f.NoViolations();
}

TEST_CASE("a grab is ended once by each way it can end", "[seat]")
{
    enum class Way
    {
        Release,
        Hidden,
        Lost,
        Cancel,
        Dropped,
    };
    for (const Way way : {Way::Release, Way::Hidden, Way::Lost, Way::Cancel, Way::Dropped})
    {
        Fixture f;
        TwoSurfaces(f);
        f.host.decide = [](const FakeHost::PressCall&) { return Answer(PressAction::Grab); };
        f.MoveTo(150, 150);
        f.Press(Left);
        f.Press(Right);
        f.MoveTo(160, 150);
        switch (way)
        {
        case Way::Release:
            f.Release(Right);
            CHECK(f.seat.IsGrabbing());
            f.Release(Left);
            break;
        case Way::Hidden:
            f.seat.Hidden(900);
            f.seat.Hidden(901);
            break;
        case Way::Lost:
            f.seat.LostInput(900);
            break;
        case Way::Cancel:
            f.seat.CancelGrab(900);
            f.seat.CancelGrab(901);
            break;
        case Way::Dropped:
            f.seat.MouseRecord(EV_SYN, SYN_DROPPED, 0, 900);
            break;
        }
        // I10: ended by that way alone, and exactly once whatever comes after.
        CHECK(f.host.grabs_ended == 1);
        CHECK_FALSE(f.seat.IsGrabbing());
        f.seat.CancelGrab(950);
        f.seat.LostInput(960);
        CHECK(f.host.grabs_started == 1);
        CHECK(f.host.grabs_ended == 1);
        CHECK(f.host.grab_cancelled == (way != Way::Release));
        CHECK_FALSE(f.seat.IsGrabbing());
        f.NoViolations();
    }
}

TEST_CASE("a cancelled grab keeps swallowing the buttons to the last release", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.host.decide = [](const FakeHost::PressCall&) { return Answer(PressAction::Grab); };
    f.MoveTo(150, 150);
    f.Press(Left);
    f.Press(Right);
    f.host.Take();
    f.seat.CancelGrab(900);
    CHECK(f.host.Take() == Log{L("moveend", 1)});
    f.MoveTo(170, 160);
    f.Release(Left);
    f.Press(Middle);
    f.Release(Middle);
    f.Report({Rel(REL_WHEEL, 1)});
    CHECK(f.host.Take().empty());
    f.Release(Right);
    CHECK(f.host.Take().empty());
    CHECK(f.host.presses.size() == 1);
    // The press is over: the surface hears the pointer again.
    f.MoveTo(180, 160);
    CHECK(f.host.Take() == Log{L("motion", 1, 80, 60)});
    f.NoViolations();
}

TEST_CASE("cancelling a grab that is not there does nothing", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.host.Take();
    f.seat.CancelGrab(900);
    CHECK(f.host.Take().empty());
    f.MoveTo(160, 150);
    CHECK(f.host.Take() == Log{L("motion", 1, 60, 50)});
    f.NoViolations();
}

TEST_CASE("the host hears the modifiers before it is asked for a key, with or without a focus",
          "[seat]")
{
    Fixture f(true);
    TwoSurfaces(f);
    TakeKeys(f, {KeyW});
    f.Key(KeyW, KeyKind::Press, ModControl | ModAlt);
    REQUIRE(f.host.modifier_calls.size() == 1);
    CHECK(f.host.modifier_calls[0] == (ModControl | ModAlt));
    CHECK(f.host.super);
    CHECK(f.host.take_calls == std::vector<std::string>{L("take", KeyW, "press")});
    f.Key(KeyW, KeyKind::Release, 0);
    CHECK_FALSE(f.host.super);
    // Nothing had the focus, nothing was sent.
    CHECK(f.host.Take().empty());
    f.NoViolations();
}

TEST_CASE("a key the host takes never reaches a client, nor its repeats or release", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.seat.SetFocus(1);
    TakeKeys(f, {KeyW});
    f.host.Take();
    f.Key(KeyW, KeyKind::Press, ModSuper);
    f.Key(KeyW, KeyKind::Repeat, ModSuper);
    f.Key(KeyW, KeyKind::Press, ModSuper);
    f.Key(KeyW, KeyKind::Release, ModSuper);
    CHECK(f.host.Take().empty());
    // The host is told of all four (a repeat steps the switcher), and the key is free again.
    CHECK(f.host.take_calls.size() == 4);
    TakeKeys(f, {});
    f.Key(KeyW, KeyKind::Press, 0);
    CHECK(f.host.Take() == Log{L("key", 1, KeyW, "press", 0)});
    f.NoViolations();
}

TEST_CASE("a taken key stays taken when the focus moves, and its release goes nowhere", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.seat.SetFocus(1);
    TakeKeys(f, {KeyW});
    f.Key(KeyW, KeyKind::Press, ModSuper);
    f.host.Take();
    f.seat.SetFocus(2);
    f.Key(KeyW, KeyKind::Repeat, ModSuper);
    f.Key(KeyW, KeyKind::Release, 0);
    CHECK(f.host.Take() == Log{L("keyleave", 1), L("keyenter", 2, ModSuper)});
    // The same when the surface that had the focus goes.
    f.Key(KeyW, KeyKind::Press, ModSuper);
    f.Remove(2);
    f.Key(KeyW, KeyKind::Release, 0);
    CHECK(f.host.Take().empty());
    f.NoViolations();
}

TEST_CASE("a key a client was sent is not taken from it later, and keeps its release", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.seat.SetFocus(1);
    f.host.Take();
    f.Key(KeyM, KeyKind::Press, 0);
    TakeKeys(f, {KeyM});
    f.Key(KeyM, KeyKind::Repeat, ModSuper);
    f.Key(KeyM, KeyKind::Release, ModSuper);
    CHECK(f.host.Take() == Log{L("key", 1, KeyM, "press", 0), L("key", 1, KeyM, "repeat", ModSuper),
                               L("key", 1, KeyM, "release", ModSuper)});
    f.NoViolations();
}

TEST_CASE("keys are asked with no focus, and only a key not taken goes on to a client", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    TakeKeys(f, {KeyM});
    f.Key(KeyM, KeyKind::Press, ModSuper);
    f.Key(KeyA, KeyKind::Press, 0);
    f.Key(KeyA, KeyKind::Release, 0);
    f.Key(KeyM, KeyKind::Release, 0);
    CHECK(f.host.take_calls.size() == 3);
    CHECK(f.host.Take().empty());
    // A key a client has not been sent a press for has neither repeat nor release for it.
    f.seat.SetFocus(1);
    f.host.Take();
    f.Key(KeyB, KeyKind::Repeat, 0);
    f.Key(KeyB, KeyKind::Release, 0);
    CHECK(f.host.Take().empty());
    f.NoViolations();
}

TEST_CASE("hidden and lost input forget the taken keys and tell the host the modifiers are gone",
          "[seat]")
{
    for (const bool hidden : {false, true})
    {
        Fixture f;
        TwoSurfaces(f);
        f.seat.SetFocus(1);
        TakeKeys(f, {KeyW});
        f.Key(KeyMeta, KeyKind::Press, ModSuper);
        f.Key(KeyW, KeyKind::Press, ModSuper);
        f.host.Take();
        CHECK(f.host.super);
        if (hidden)
        {
            f.seat.Hidden(900);
            f.seat.Shown();
        }
        else
        {
            f.seat.LostInput(900);
        }
        CHECK_FALSE(f.host.super);
        // The key is up as far as anyone knows: a new press is asked again, and a release of the
        // old one is nothing.
        f.host.take_calls.clear();
        f.Key(KeyW, KeyKind::Release, 0);
        CHECK(f.host.take_calls.empty());
        f.Key(KeyW, KeyKind::Press, ModSuper);
        CHECK(f.host.take_calls.size() == 1);
        f.NoViolations();
    }
}

TEST_CASE("the pointer over nothing is the host's to hover, while no button is held", "[seat]")
{
    Fixture f;
    f.host.Add(1, 100, 100, 200, 200);
    CHECK(f.host.hovers.empty());
    f.seat.Refresh();
    CHECK(f.host.hovers.empty());
    f.MoveTo(50, 50);
    REQUIRE_FALSE(f.host.hovers.empty());
    CHECK(f.host.hovers.back() == std::make_pair(50, 50));
    f.MoveTo(60, 70);
    CHECK(f.host.hovers.back() == std::make_pair(60, 70));
    // Entering a surface is not a hover; leaving it into nothing is.
    const size_t before = f.host.hovers.size();
    f.MoveTo(150, 150);
    CHECK(f.host.hovers.size() == before);
    f.MoveTo(20, 20);
    CHECK(f.host.hovers.size() > before);
    CHECK(f.host.hovers.back() == std::make_pair(20, 20));
    // A press holds the pointer: no hover until it is up.
    f.Press(Left);
    const size_t held = f.host.hovers.size();
    f.MoveTo(30, 30);
    CHECK(f.host.hovers.size() == held);
    f.Release(Left);
    CHECK(f.host.hovers.back() == std::make_pair(30, 30));
    // A changed hit test is followed.
    f.host.Find(1)->x = 0;
    f.host.Find(1)->y = 0;
    f.seat.Refresh();
    CHECK(f.seat.Over() == 1);
    f.NoViolations();
}

TEST_CASE("the keyboard handed back and forth between two surfaces: one has it, and a key goes to "
          "that one alone (I8)",
          "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.seat.SetFocus(1);
    f.host.Take();
    // A layer takes the keyboard and gives it back, each time with a key held down.
    for (int round = 0; round < 3; ++round)
    {
        f.Key(KeyA, KeyKind::Press);
        f.seat.SetFocus(2);
        f.Key(KeyB, KeyKind::Press);
        f.Key(KeyA, KeyKind::Release);
        f.seat.SetFocus(1);
        f.Key(KeyB, KeyKind::Release);
        const Log log = f.host.Take();
        CHECK(log == Log{L("key", 1, KeyA, "press", 0), L("keyleave", 1), L("keyenter", 2, 0),
                         L("key", 2, KeyB, "press", 0), L("keyleave", 2), L("keyenter", 1, 0)});
        f.NoViolations();
    }
    // The surface that held it going while the other is asked for it.
    f.seat.SetFocus(2);
    f.Remove(2);
    f.seat.SetFocus(1);
    CHECK(f.host.Take() == Log{L("keyleave", 1), L("keyenter", 2, 0), L("keyenter", 1, 0)});
    CHECK(f.seat.Focus() == 1);
    f.NoViolations();
}

// What the host does around Seat::TakeGrab, as the server will.
bool Take(Fixture& f, SurfaceId surface)
{
    f.host.taking_grab = true;
    f.host.grab_active = true;
    f.host.grab_surface = surface;
    f.host.grab_x = f.seat.X();
    f.host.grab_y = f.seat.Y();
    const bool taken = f.seat.TakeGrab(surface, Left, 5);
    f.host.taking_grab = false;
    f.host.grab_active = taken;
    return taken;
}

TEST_CASE("take grab: the capture becomes the host's and the surface gets no release", "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    f.Press(Left);
    f.host.Take();
    CHECK(f.seat.PressSurface(Left) == 1);
    CHECK(f.seat.PressSurface(Right) == 0);
    CHECK_FALSE(f.seat.TakeGrab(2, Left, 5));
    CHECK_FALSE(f.seat.TakeGrab(1, Right, 5));
    CHECK_FALSE(f.seat.TakeGrab(0, Left, 5));
    CHECK_FALSE(f.seat.TakeGrab(1, 0, 5));

    REQUIRE(Take(f, 1));
    CHECK(f.host.Take() == Log{L("leave", 1)});
    CHECK(f.seat.IsGrabbing());
    CHECK(f.seat.Over() == 0);
    CHECK(f.seat.PressSurface(Left) == 0);
    CHECK_FALSE(f.seat.TakeGrab(1, Left, 5));

    f.MoveTo(170, 160);
    f.Press(Right);
    f.Release(Right);
    f.Report({Rel(REL_WHEEL, 1)});
    const Log moved = f.host.Take();
    REQUIRE(moved.size() == 1);
    CHECK(moved[0].find("move") == 0);

    // The release ends the grab, and only then does the pointer come back.
    f.Release(Left);
    const Log ended = f.host.Take();
    REQUIRE(ended.size() == 2);
    CHECK(ended[0].find("moveend") == 0);
    CHECK(ended[1].find("enter") == 0);
    CHECK_FALSE(f.seat.IsGrabbing());
    f.NoViolations();
}

TEST_CASE("take grab: refused without a delivered press, and cancelled when the console goes",
          "[seat]")
{
    Fixture f;
    TwoSurfaces(f);
    f.MoveTo(150, 150);
    CHECK_FALSE(f.seat.TakeGrab(1, Left, 1));
    f.Press(Left);
    f.Release(Left);
    CHECK_FALSE(f.seat.TakeGrab(1, Left, 1));

    f.Press(Left);
    f.host.Take();
    REQUIRE(Take(f, 1));
    f.host.Take();
    f.seat.Hidden(2);
    const Log hidden = f.host.Take();
    REQUIRE_FALSE(hidden.empty());
    CHECK_FALSE(f.seat.IsGrabbing());
    CHECK(f.seat.ButtonsDown() == 0);
    f.NoViolations();
}

#include <catch2/catch_test_macros.hpp>

#include "libc/include/featheros/framebuffer.h"
#include "user/graphics/surface.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/root.h"
#include "user/ui/window.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;

static_assert(static_cast<unsigned>(UI::Modifier::Shift) == FB_MOD_SHIFT);
static_assert(static_cast<unsigned>(UI::Modifier::Control) == FB_MOD_CONTROL);
static_assert(static_cast<unsigned>(UI::Modifier::Alt) == FB_MOD_ALT);
static_assert(static_cast<unsigned>(UI::Modifier::CapsLock) == FB_MOD_CAPS_LOCK);
static_assert(static_cast<unsigned>(UI::Modifier::Super) == FB_MOD_SUPER);

namespace
{

constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyB = 48;
constexpr uint16_t KeyQ = 16;
constexpr uint16_t KeyK = 37;
constexpr uint8_t Shift = FB_MOD_SHIFT;
constexpr uint8_t Control = FB_MOD_CONTROL;
constexpr uint8_t Alt = FB_MOD_ALT;
constexpr uint8_t CapsLock = FB_MOD_CAPS_LOCK;
constexpr uint8_t Super = FB_MOD_SUPER;
constexpr uint8_t LeftButton = static_cast<uint8_t>(UI::Button::Left);
constexpr uint8_t RightButton = static_cast<uint8_t>(UI::Button::Right);

// What the tests share: counters that say a widget saw an event it must not have seen, or died
// while one of its own handlers was running.
struct Globals
{
    int dead_events = 0;
    int destroyed_in_handler = 0;
    int events_after_quit = 0;
    int handler_depth = 0;
    const UI::Window* window = nullptr;
};

Globals g;

class InHandler
{
public:
    InHandler()
    {
        ++g.handler_depth;
    }

    ~InHandler()
    {
        --g.handler_depth;
    }

    InHandler(const InHandler&) = delete;
    InHandler& operator=(const InHandler&) = delete;
};

struct Log
{
    std::vector<std::string> lines;

    void Add(std::string line)
    {
        lines.push_back(std::move(line));
    }

    size_t Count(const std::string& line) const
    {
        size_t count = 0;
        for (const std::string& entry : lines)
        {
            count += entry == line ? 1 : 0;
        }
        return count;
    }

    bool Has(const std::string& line) const
    {
        return Count(line) > 0;
    }

    std::vector<std::string> With(const std::string& prefix) const
    {
        std::vector<std::string> found;
        for (const std::string& entry : lines)
        {
            if (entry.compare(0, prefix.size(), prefix) == 0)
            {
                found.push_back(entry);
            }
        }
        return found;
    }

    void Clear()
    {
        lines.clear();
    }
};

const char* KindName(UI::PointerKind kind)
{
    switch (kind)
    {
    case UI::PointerKind::Enter:
        return "Enter";
    case UI::PointerKind::Leave:
        return "Leave";
    case UI::PointerKind::Move:
        return "Move";
    case UI::PointerKind::Press:
        return "Press";
    case UI::PointerKind::Release:
        return "Release";
    case UI::PointerKind::Scroll:
        return "Scroll";
    case UI::PointerKind::Cancel:
        return "Cancel";
    }
    return "?";
}

// A widget that logs every event, takes the ones it is told to, and runs a hook on each.
class Probe : public UI::Widget
{
public:
    Probe(std::string name, Log& log, const Rectangle& bounds = {0, 0, 0, 0})
        : m_name(std::move(name)), m_log(log)
    {
        SetLabel(m_name);
        Arrange(bounds);
    }

    ~Probe() override
    {
        if (g.handler_depth > 0)
        {
            ++g.destroyed_in_handler;
        }
        if (alive != nullptr)
        {
            *alive = false;
        }
    }

    const std::string& Name() const
    {
        return m_name;
    }

    UI::Size Measure(int32_t) override
    {
        return measure;
    }

    bool Focusable() const override
    {
        return focusable;
    }

    Rectangle HitBounds() const override
    {
        return hit.has_value() ? *hit : Bounds();
    }

    bool ShowsFocusRing() const override
    {
        return ring;
    }

    bool OnPointer(const UI::PointerEvent& event) override
    {
        const InHandler scope;
        Enter();
        m_log.Add(m_name + ":" + KindName(event.kind) + "@" + std::to_string(event.position.x) +
                  "," + std::to_string(event.position.y));
        last_pointer = event;
        if (on_pointer)
        {
            on_pointer(event);
        }
        switch (event.kind)
        {
        case UI::PointerKind::Press:
            return take_press;
        case UI::PointerKind::Move:
            return take_move;
        case UI::PointerKind::Scroll:
            return take_scroll;
        default:
            return false;
        }
    }

    bool OnKey(const UI::KeyEvent& event) override
    {
        const InHandler scope;
        Enter();
        const char* action = event.action == UI::KeyAction::Press
                                 ? "press"
                                 : (event.action == UI::KeyAction::Repeat ? "repeat" : "release");
        m_log.Add(m_name + ":key:" + std::to_string(event.code) + ":" + action);
        if (on_key)
        {
            on_key(event);
        }
        return take_key;
    }

    bool OnText(char32_t code_point) override
    {
        const InHandler scope;
        Enter();
        m_log.Add(m_name + ":text:" + std::to_string(static_cast<uint32_t>(code_point)));
        if (on_text)
        {
            on_text(code_point);
        }
        return take_text;
    }

    void OnFocus(bool focused) override
    {
        const InHandler scope;
        Enter();
        m_log.Add(m_name + ":focus:" + (focused ? "1" : "0"));
        if (on_focus)
        {
            on_focus(focused);
        }
    }

    bool OnAnimate(uint64_t) override
    {
        const InHandler scope;
        Enter();
        m_log.Add(m_name + ":animate");
        if (on_animate)
        {
            on_animate();
        }
        return false;
    }

    void Paint(Graphics::Canvas&, const UI::PaintContext&) override
    {
        const InHandler scope;
        if (GetRoot() == nullptr)
        {
            ++g.dead_events;
        }
        if (on_paint)
        {
            on_paint();
        }
    }

    UI::Size measure{0, 0};
    bool focusable = false;
    bool ring = true;
    bool take_press = true;
    bool take_move = false;
    bool take_scroll = false;
    bool take_key = false;
    bool take_text = false;
    std::optional<Rectangle> hit;
    bool* alive = nullptr;
    UI::PointerEvent last_pointer;
    std::function<void(const UI::PointerEvent&)> on_pointer;
    std::function<void(const UI::KeyEvent&)> on_key;
    std::function<void(char32_t)> on_text;
    std::function<void(bool)> on_focus;
    std::function<void()> on_animate;
    std::function<void()> on_paint;

private:
    // A widget that left the root, or any widget after Quit, must see nothing more.
    void Enter()
    {
        if (GetRoot() == nullptr)
        {
            ++g.dead_events;
        }
        if (g.window != nullptr && g.window->Quitting())
        {
            ++g.events_after_quit;
        }
    }

    std::string m_name;
    Log& m_log;
};

char32_t Letters(uint16_t code, uint8_t modifiers)
{
    if (code == KeyA)
    {
        return (modifiers & (Shift | CapsLock)) != 0 ? U'A' : U'a';
    }
    if (code == KeyB)
    {
        return U'b';
    }
    if (code == KeyQ)
    {
        return U'q';
    }
    return 0;
}

class Rig
{
public:
    explicit Rig(UI::Size size = {100, 100}) : host(size), window(host)
    {
        g = Globals{};
        g.window = &window;
        window.SetTextSource(&Letters);
        auto top = std::make_unique<Probe>("root", log, Rectangle{0, 0, size.width, size.height});
        root = top.get();
        window.GetRoot().SetContent(std::move(top));
        window.GetRoot().Layout();
    }

    ~Rig()
    {
        g.window = nullptr;
    }

    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    Probe& Add(UI::Widget& parent, const std::string& name, const Rectangle& bounds,
               bool focusable = false)
    {
        auto probe = std::make_unique<Probe>(name, log, bounds);
        Probe& added = *probe;
        added.focusable = focusable;
        parent.Add(std::move(probe));
        return added;
    }

    void Send(const UI::HostEvent& event)
    {
        window.Dispatch(event, now);
    }

    void Advance(uint64_t ms)
    {
        now += ms;
        host.SetNow(now);
    }

    static UI::HostEvent Pointer(UI::HostEventKind kind, int32_t x, int32_t y,
                                 uint8_t modifiers = 0)
    {
        UI::HostEvent event;
        event.kind = kind;
        event.position = {x, y};
        event.modifiers = modifiers;
        return event;
    }

    void Enter(int32_t x, int32_t y)
    {
        Send(Pointer(UI::HostEventKind::PointerEnter, x, y));
    }

    void Leave()
    {
        Send(Pointer(UI::HostEventKind::PointerLeave, 0, 0));
    }

    void Move(int32_t x, int32_t y)
    {
        Send(Pointer(UI::HostEventKind::PointerMove, x, y));
    }

    void Press(int32_t x, int32_t y, UI::Button button = UI::Button::Left, uint8_t modifiers = 0)
    {
        UI::HostEvent event = Pointer(UI::HostEventKind::PointerButton, x, y, modifiers);
        event.button = button;
        event.pressed = true;
        Send(event);
    }

    void Release(int32_t x, int32_t y, UI::Button button = UI::Button::Left)
    {
        UI::HostEvent event = Pointer(UI::HostEventKind::PointerButton, x, y);
        event.button = button;
        event.pressed = false;
        Send(event);
    }

    void Click(int32_t x, int32_t y)
    {
        Press(x, y);
        Release(x, y);
    }

    void Scroll(int32_t x, int32_t y, int32_t dx, int32_t dy)
    {
        UI::HostEvent event = Pointer(UI::HostEventKind::PointerScroll, x, y);
        event.scroll_x = dx;
        event.scroll_y = dy;
        Send(event);
    }

    void Key(uint16_t code, UI::KeyAction action = UI::KeyAction::Press, uint8_t modifiers = 0)
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::Key;
        event.key = {code, action, modifiers};
        Send(event);
    }

    void Tap(uint16_t code, uint8_t modifiers = 0)
    {
        Key(code, UI::KeyAction::Press, modifiers);
        Key(code, UI::KeyAction::Release, modifiers);
    }

    void Tab(uint8_t modifiers = 0)
    {
        Tap(UI::KeyTab, modifiers);
    }

    void KeyFocus(bool gained)
    {
        UI::HostEvent event;
        event.kind = UI::HostEventKind::KeyFocus;
        event.pressed = gained;
        Send(event);
    }

    void Plain(UI::HostEventKind kind)
    {
        UI::HostEvent event;
        event.kind = kind;
        Send(event);
    }

    bool Frame()
    {
        return window.Frame(now);
    }

    std::string FocusName() const
    {
        const auto* probe = dynamic_cast<const Probe*>(window.Focus());
        return probe == nullptr ? std::string() : probe->Name();
    }

    // The invariants a window keeps after any call (I6 to I8).
    void CheckInvariants()
    {
        const UI::Root& tree = window.GetRoot();
        if (const UI::Widget* focus = window.Focus())
        {
            CHECK(tree.Attached(*focus));
            CHECK(focus->Active());
            CHECK(focus->Focusable());
        }
        if (const UI::Widget* captured = tree.Captured())
        {
            CHECK(tree.Attached(*captured));
            CHECK(captured->Pressed());
        }
        for (const UI::Widget* widget : tree.HoverChain())
        {
            CHECK(tree.Attached(*widget));
            CHECK(widget->Hovered());
        }
    }

    Log log;
    UI::OffscreenHost host;
    UI::Window window;
    Probe* root = nullptr;
    uint64_t now = 0;
};

} // namespace

TEST_CASE("ui events modifier bits equal the kernel's", "[ui]")
{
    CHECK(UI::Mask(UI::Modifier::Super) == FB_MOD_SUPER);
    CHECK(UI::Mask(UI::Modifier::CapsLock) == FB_MOD_CAPS_LOCK);
}

TEST_CASE("ui events a press goes to the deepest widget, later children win overlaps", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 60, 60});
    Probe& b = rig.Add(a, "B", {5, 5, 30, 30});
    rig.Add(b, "C", {5, 5, 10, 10});
    Probe& d = rig.Add(a, "D", {20, 20, 30, 30});

    rig.Click(22, 22);
    CHECK(rig.log.With("C:Press") == std::vector<std::string>{"C:Press@2,2"});
    CHECK(rig.log.With("B:Press").empty());

    rig.log.Clear();
    rig.Click(35, 35);
    CHECK(rig.log.Has("D:Press@5,5"));
    CHECK(rig.log.With("B:Press").empty());
    CHECK(rig.window.GetRoot().HitTest({35, 35}) == &d);

    rig.log.Clear();
    rig.Click(16, 16);
    CHECK(rig.log.Has("B:Press@1,1"));
    CHECK(rig.window.GetRoot().HitTest({16, 16}) == &b);
    CHECK(rig.window.GetRoot().HitTest({65, 15}) == &a);
    CHECK(rig.window.GetRoot().HitTest({5, 5}) == rig.root);
    CHECK(rig.window.GetRoot().HitTest({-5, 5}) == nullptr);
    CHECK(rig.window.GetRoot().HitTest({100, 5}) == nullptr);
}

TEST_CASE("ui events bubble from the deepest widget up and stop at the first that takes them",
          "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 60, 60});
    Probe& b = rig.Add(a, "B", {5, 5, 30, 30});
    Probe& c = rig.Add(b, "C", {5, 5, 10, 10});
    c.take_press = false;
    b.take_press = false;
    a.take_press = true;

    rig.Press(22, 22);
    CHECK(rig.log.With("C:Press") == std::vector<std::string>{"C:Press@2,2"});
    CHECK(rig.log.With("B:Press") == std::vector<std::string>{"B:Press@7,7"});
    CHECK(rig.log.With("A:Press") == std::vector<std::string>{"A:Press@12,12"});
    CHECK(rig.log.With("root:Press").empty());
    CHECK(rig.window.GetRoot().Captured() == &a);

    // Nobody takes a press on the root: no capture.
    rig.Release(22, 22);
    rig.root->take_press = false;
    rig.Press(2, 2);
    CHECK(rig.window.GetRoot().Captured() == nullptr);
    CHECK(rig.log.Has("root:Press@2,2"));

    // Moves and scrolls bubble the same way.
    rig.log.Clear();
    rig.Release(2, 2);
    b.take_move = true;
    rig.Move(22, 22);
    CHECK(rig.log.With("C:Move").size() == 1);
    CHECK(rig.log.With("B:Move").size() == 1);
    CHECK(rig.log.With("A:Move").empty());
    a.take_scroll = true;
    rig.Scroll(22, 22, 0, 1);
    CHECK(rig.log.With("A:Scroll") == std::vector<std::string>{"A:Scroll@12,12"});
    CHECK(rig.log.With("root:Scroll").empty());
}

TEST_CASE("ui events hidden and disabled widgets take no pointer events", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 60, 60});
    Probe& b = rig.Add(a, "B", {5, 5, 30, 30});
    Probe& c = rig.Add(b, "C", {5, 5, 10, 10});
    UI::Root& tree = rig.window.GetRoot();

    b.SetEnabled(false);
    CHECK(tree.HitTest({22, 22}) == &a);
    CHECK(tree.HitTest({16, 16}) == &a);
    rig.Click(22, 22);
    CHECK(rig.log.Has("A:Press@12,12"));
    CHECK(rig.log.With("B:").empty());
    CHECK(rig.log.With("C:").empty());

    b.SetEnabled(true);
    CHECK(tree.HitTest({22, 22}) == &c);
    b.SetVisible(false);
    CHECK(tree.HitTest({22, 22}) == &a);
    b.SetVisible(true);
    c.SetVisible(false);
    CHECK(tree.HitTest({22, 22}) == &b);
    CHECK_FALSE(c.Active());
    CHECK(b.Active());
    c.SetVisible(true);
    c.SetEnabled(false);
    CHECK_FALSE(c.Active());
    CHECK(tree.HitTest({22, 22}) == &b);
}

TEST_CASE("ui events HitBounds grow a widget's reach, cut by every ancestor's", "[ui]")
{
    Rig rig;
    // A row 16 high whose reach is 24 high, as a checkbox row's will be.
    Probe& row = rig.Add(*rig.root, "row", {0, 10, 50, 16});
    row.hit = Rectangle{0, 6, 50, 24};
    UI::Root& tree = rig.window.GetRoot();
    CHECK(tree.HitTest({10, 5}) == rig.root);
    CHECK(tree.HitTest({10, 6}) == &row);
    CHECK(tree.HitTest({10, 29}) == &row);
    CHECK(tree.HitTest({10, 30}) == rig.root);
    CHECK(tree.HitTest({50, 12}) == rig.root);

    // A child whose reach leaves its parent is cut at the parent's reach.
    Probe& parent = rig.Add(*rig.root, "parent", {20, 40, 40, 10});
    Probe& kid = rig.Add(parent, "kid", {0, 0, 40, 5});
    kid.hit = Rectangle{0, -10, 40, 17};
    CHECK(tree.HitTest({30, 32}) == rig.root);
    CHECK(tree.HitTest({30, 39}) == rig.root);
    CHECK(tree.HitTest({30, 40}) == &kid);
    CHECK(tree.HitTest({30, 44}) == &kid);
    // Inside the parent, below the kid's picture but within its reach.
    CHECK(tree.HitTest({30, 46}) == &kid);
    CHECK(tree.HitTest({30, 47}) == &parent);

    // A parent whose own reach is wider than its bounds lets a child use it.
    parent.hit = Rectangle{20, 40, 60, 10};
    Probe& wide = rig.Add(parent, "wide", {45, 0, 10, 10});
    CHECK(tree.HitTest({70, 45}) == &wide);
    CHECK(tree.HitTest({81, 45}) == rig.root);

    // A widget with no area is never found.
    rig.Add(*rig.root, "empty", {70, 70, 0, 0});
    CHECK(tree.HitTest({70, 70}) == rig.root);
}

TEST_CASE("ui events layers: the topmost first, falling through unless modal", "[ui]")
{
    Rig rig;
    Probe& under = rig.Add(*rig.root, "under", {10, 10, 30, 30});

    UI::Widget& first_layer =
        rig.window.AddLayer(std::make_unique<Probe>("L1", rig.log), UI::LayerOptions{});
    rig.window.GetRoot().Layout();
    Probe& first_child = rig.Add(first_layer, "L1child", {50, 10, 20, 20});

    rig.Click(15, 15);
    CHECK(rig.log.Has("under:Press@5,5"));
    CHECK(rig.log.With("L1:").empty());
    rig.log.Clear();
    rig.Click(55, 15);
    CHECK(rig.log.Has("L1child:Press@5,5"));
    CHECK(rig.window.GetRoot().HitTest({55, 15}) == &first_child);

    UI::LayerOptions modal;
    modal.modal = true;
    UI::Widget& second_layer =
        rig.window.AddLayer(std::make_unique<Probe>("L2", rig.log), modal);
    rig.window.GetRoot().Layout();
    Probe& second_child = rig.Add(second_layer, "L2child", {0, 0, 10, 10});
    rig.log.Clear();
    rig.Click(15, 15);
    CHECK(rig.log.Has("L2:Press@15,15"));
    CHECK(rig.log.With("under:").empty());
    rig.log.Clear();
    rig.Click(55, 15);
    CHECK(rig.log.Has("L2:Press@55,15"));
    CHECK(rig.log.With("L1child:").empty());
    CHECK(rig.window.GetRoot().HitTest({5, 5}) == &second_child);

    // Hidden, the modal layer lets everything through again.
    second_layer.SetVisible(false);
    CHECK(rig.window.GetRoot().HitTest({15, 15}) == &under);
    second_layer.SetVisible(true);
    CHECK(rig.window.GetRoot().HitTest({15, 15}) == &second_layer);

    // Removed, it gives the pointer back.
    rig.window.RemoveLayer(second_layer);
    CHECK(rig.window.GetRoot().HitTest({15, 15}) == &under);
    CHECK(rig.window.GetRoot().LayerCount() == 1);
}

TEST_CASE("ui events hover enters outermost first, leaves deepest first, and sets the flags",
          "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 60, 60});
    Probe& b = rig.Add(a, "B", {5, 5, 30, 30});

    rig.Enter(50, 80);
    CHECK(rig.root->Hovered());
    CHECK_FALSE(a.Hovered());
    rig.log.Clear();
    rig.Move(20, 20);
    CHECK(rig.log.lines == std::vector<std::string>{"A:Enter@10,10", "B:Enter@5,5", "B:Move@5,5",
                                                    "A:Move@10,10", "root:Move@20,20"});
    CHECK(a.Hovered());
    CHECK(b.Hovered());
    CHECK(rig.window.GetRoot().HoverChain() == std::vector<UI::Widget*>{&b, &a, rig.root});

    rig.log.Clear();
    rig.Move(60, 60);
    CHECK(rig.log.With("B:Leave").size() == 1);
    CHECK(rig.log.With("A:").size() == 1);
    CHECK(a.Hovered());
    CHECK_FALSE(b.Hovered());

    rig.Move(20, 20);
    rig.log.Clear();
    rig.Leave();
    REQUIRE(rig.log.lines.size() == 3);
    CHECK(rig.log.lines[0].rfind("B:Leave", 0) == 0);
    CHECK(rig.log.lines[1].rfind("A:Leave", 0) == 0);
    CHECK(rig.log.lines[2].rfind("root:Leave", 0) == 0);
    CHECK_FALSE(rig.root->Hovered());
    CHECK(rig.window.GetRoot().HoverChain().empty());

    rig.log.Clear();
    rig.Enter(20, 20);
    CHECK(rig.log.Count("B:Enter@5,5") == 1);
}

TEST_CASE("ui events a hover change repaints the widget that paints it, not a layout", "[ui]")
{
    UI::OffscreenHost host({100, 100});
    UI::Window window(host);
    auto box = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    Log log;
    auto child = std::make_unique<Probe>("p", log, Rectangle{0, 0, 30, 20});
    Probe* probe = child.get();
    probe->measure = {30, 20};
    box->Add(std::move(child));
    window.GetRoot().SetContent(std::move(box));
    window.GetRoot().Layout();
    window.Frame(0);
    REQUIRE_FALSE(window.GetRoot().HasDamage());

    UI::HostEvent move;
    move.kind = UI::HostEventKind::PointerMove;
    move.position = {5, 5};
    window.Dispatch(move, 0);
    CHECK(probe->Hovered());
    CHECK(window.GetRoot().Damage() == Graphics::Region(probe->Bounds()));
    window.Frame(1);
    move.position = {60, 60};
    window.Dispatch(move, 2);
    CHECK_FALSE(probe->Hovered());
    CHECK(window.GetRoot().Damage() == Graphics::Region(probe->Bounds()));
}

TEST_CASE("ui events hover follows widgets that move under a still pointer", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 20, 20});
    rig.Move(60, 60);
    rig.log.Clear();
    CHECK_FALSE(a.Hovered());

    a.Arrange({50, 50, 20, 20});
    rig.Frame();
    CHECK(a.Hovered());
    CHECK(rig.log.Has("A:Enter@10,10"));

    a.Arrange({0, 0, 20, 20});
    rig.Frame();
    CHECK_FALSE(a.Hovered());
    CHECK(rig.log.With("A:Leave").size() == 1);

    // A resize that takes the content from under the pointer ends the root's hover.
    rig.host.Resize({30, 30});
    rig.window.Resized();
    rig.Frame();
    CHECK_FALSE(rig.root->Hovered());
    rig.CheckInvariants();
}

TEST_CASE("ui events a hovered widget that is removed leaves no hover behind", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 60, 60});
    Probe* b = &rig.Add(a, "B", {5, 5, 30, 30});
    rig.Move(20, 20);
    REQUIRE(b->Hovered());
    rig.log.Clear();

    std::unique_ptr<UI::Widget> removed = a.Remove(*b);
    REQUIRE(removed != nullptr);
    CHECK_FALSE(b->Hovered());
    CHECK(rig.log.With("B:").empty());
    for (const UI::Widget* hovered : rig.window.GetRoot().HoverChain())
    {
        CHECK(hovered != b);
        CHECK(rig.window.GetRoot().Attached(*hovered));
    }
    // A, which is still under the pointer, stays hovered; B is gone for good.
    CHECK(a.Hovered());
    removed.reset();
    b = nullptr;

    rig.Move(90, 90);
    rig.Move(20, 20);
    rig.Move(5, 5);
    CHECK(g.dead_events == 0);
    rig.CheckInvariants();
}

TEST_CASE("ui events the pointer's shape is asked of the host only when it changes", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 40, 40});
    Probe& b = rig.Add(a, "B", {5, 5, 20, 20});
    a.SetPointerShape(UI::PointerId::Text);
    CHECK(rig.host.ShapeCalls() == 0);

    rig.Enter(80, 80);
    CHECK(rig.host.ShapeCalls() == 1);
    CHECK(rig.host.Shape() == UI::PointerId::Arrow);
    rig.Move(81, 80);
    rig.Move(85, 85);
    CHECK(rig.host.ShapeCalls() == 1);

    rig.Move(12, 12);
    CHECK(rig.host.ShapeCalls() == 2);
    CHECK(rig.host.Shape() == UI::PointerId::Text);
    // B has none of its own: it inherits A's.
    rig.Move(20, 20);
    CHECK(rig.window.GetRoot().HoverChain().front() == &b);
    CHECK(rig.host.ShapeCalls() == 2);

    b.SetPointerShape(UI::PointerId::Link);
    CHECK(rig.host.ShapeCalls() == 3);
    CHECK(rig.host.Shape() == UI::PointerId::Link);
    rig.Move(21, 21);
    CHECK(rig.host.ShapeCalls() == 3);
    b.ClearPointerShape();
    CHECK(rig.host.Shape() == UI::PointerId::Text);
    CHECK(rig.host.ShapeCalls() == 4);
    rig.Move(80, 80);
    CHECK(rig.host.Shape() == UI::PointerId::Arrow);
    CHECK(rig.host.ShapeCalls() == 5);

    // Leaving and coming back asks again, since the host's pointer was somewhere else.
    rig.Leave();
    rig.Enter(80, 80);
    CHECK(rig.host.ShapeCalls() == 6);
}

TEST_CASE("ui events a press captures the pointer for the widget that took it", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30});
    rig.Move(20, 20);
    rig.Press(20, 20);
    UI::Root& tree = rig.window.GetRoot();
    CHECK(tree.Captured() == &a);
    CHECK(a.Pressed());
    CHECK(a.last_pointer.click_count == 1);
    CHECK(a.last_pointer.buttons == LeftButton);

    // A drag far outside still goes to it, in its own coordinates; hover stays on it.
    rig.log.Clear();
    rig.Move(95, 90);
    rig.Move(-10, 5);
    CHECK(rig.log.lines == std::vector<std::string>{"A:Move@85,80", "A:Move@-20,-5"});
    CHECK(a.Hovered());
    CHECK(tree.HoverChain().front() == &a);
    rig.Scroll(95, 90, 0, 2);
    CHECK(rig.log.Has("A:Scroll@85,80"));

    // Released outside: it gets the release, then the pointer is free and hover moves on.
    rig.log.Clear();
    rig.Release(95, 90);
    CHECK(rig.log.lines[0] == "A:Release@85,80");
    CHECK(tree.Captured() == nullptr);
    CHECK_FALSE(a.Pressed());
    CHECK_FALSE(a.Hovered());
    CHECK(rig.log.Has("A:Leave@85,80"));
    rig.CheckInvariants();
}

TEST_CASE("ui events a capture lasts until the last button is up", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30});
    UI::Root& tree = rig.window.GetRoot();
    rig.Press(20, 20, UI::Button::Left);
    rig.log.Clear();
    rig.Press(70, 70, UI::Button::Right);
    CHECK(rig.log.lines == std::vector<std::string>{"A:Press@60,60"});
    CHECK(a.last_pointer.buttons == (LeftButton | RightButton));
    CHECK(a.last_pointer.click_count == 1);
    CHECK(tree.Captured() == &a);

    rig.Release(70, 70, UI::Button::Left);
    CHECK(tree.Captured() == &a);
    CHECK(a.Pressed());
    rig.Move(75, 75);
    CHECK(rig.log.Has("A:Move@65,65"));
    rig.Release(70, 70, UI::Button::Right);
    CHECK(tree.Captured() == nullptr);
    CHECK_FALSE(a.Pressed());

    // The other order.
    rig.Press(20, 20, UI::Button::Left);
    rig.Press(20, 20, UI::Button::Middle);
    rig.Release(20, 20, UI::Button::Middle);
    CHECK(tree.Captured() == &a);
    rig.Release(20, 20, UI::Button::Left);
    CHECK(tree.Captured() == nullptr);

    // A release with no capture goes nowhere.
    rig.log.Clear();
    rig.Release(20, 20, UI::Button::Left);
    CHECK(rig.log.With("A:Release").empty());
}

TEST_CASE("ui events a capture ends with a Cancel at PointerLeave without a button, lost focus, "
          "PopupDone",
          "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30});
    UI::Root& tree = rig.window.GetRoot();

    // Inside the toolkit's root a leave with every button up ends it.
    UI::PointerEvent press;
    press.kind = UI::PointerKind::Press;
    press.position = {20, 20};
    press.buttons = LeftButton;
    tree.DispatchPointer(press);
    REQUIRE(tree.Captured() == &a);
    UI::PointerEvent leave;
    leave.kind = UI::PointerKind::Leave;
    leave.buttons = 0;
    tree.DispatchPointer(leave);
    CHECK(tree.Captured() == nullptr);
    CHECK(rig.log.Has("A:Cancel@10,10"));
    CHECK_FALSE(a.Pressed());

    // Through the window, a leave with a button held keeps the capture.
    rig.log.Clear();
    rig.Enter(20, 20);
    rig.Press(20, 20);
    REQUIRE(tree.Captured() == &a);
    rig.Leave();
    CHECK(tree.Captured() == &a);
    CHECK(rig.log.With("A:Cancel").empty());
    rig.Release(200, 200);
    CHECK(tree.Captured() == nullptr);
    CHECK(rig.log.With("A:Cancel").empty());

    rig.log.Clear();
    rig.Enter(20, 20);
    rig.Press(20, 20);
    REQUIRE(tree.Captured() == &a);
    rig.KeyFocus(false);
    CHECK(tree.Captured() == nullptr);
    CHECK(rig.log.Count("A:Cancel@10,10") == 1);
    CHECK_FALSE(a.Pressed());
    // The late release is dropped, and a new press captures again.
    rig.Release(20, 20);
    CHECK(rig.log.With("A:Release").empty());
    rig.KeyFocus(true);
    rig.Press(20, 20);
    CHECK(tree.Captured() == &a);

    rig.log.Clear();
    rig.Plain(UI::HostEventKind::PopupDone);
    CHECK(tree.Captured() == nullptr);
    CHECK(rig.log.Count("A:Cancel@10,10") == 1);
    rig.Plain(UI::HostEventKind::PopupDone);
    CHECK(rig.log.Count("A:Cancel@10,10") == 1);
    rig.CheckInvariants();
}

TEST_CASE("ui events a captured widget that is removed, hidden or disabled loses the capture",
          "[ui]")
{
    Rig rig;
    Probe* a = &rig.Add(*rig.root, "A", {10, 10, 30, 30});
    UI::Root& tree = rig.window.GetRoot();
    rig.Press(20, 20);
    REQUIRE(tree.Captured() == a);

    // Removed: it is told nothing, and the drag goes on to nobody.
    rig.log.Clear();
    rig.root->Remove(*a).reset();
    a = nullptr;
    CHECK(tree.Captured() == nullptr);
    rig.Move(20, 20);
    rig.Release(20, 20);
    CHECK(g.dead_events == 0);

    a = &rig.Add(*rig.root, "A", {10, 10, 30, 30});
    rig.Press(20, 20);
    REQUIRE(tree.Captured() == a);
    a->SetVisible(false);
    CHECK(tree.Captured() == nullptr);
    CHECK(rig.log.Has("A:Cancel@10,10"));
    CHECK_FALSE(a->Pressed());

    a->SetVisible(true);
    rig.Release(20, 20);
    rig.Press(20, 20);
    REQUIRE(tree.Captured() == a);
    rig.log.Clear();
    a->SetEnabled(false);
    CHECK(tree.Captured() == nullptr);
    CHECK(rig.log.Has("A:Cancel@10,10"));

    // An ancestor hidden or disabled does the same.
    Probe& parent = rig.Add(*rig.root, "P", {50, 50, 40, 40});
    Probe& child = rig.Add(parent, "K", {0, 0, 20, 20});
    rig.Release(0, 0);
    rig.Press(55, 55);
    REQUIRE(tree.Captured() == &child);
    parent.SetEnabled(false);
    CHECK(tree.Captured() == nullptr);
    rig.CheckInvariants();
}

TEST_CASE("ui events a press that nobody takes does not capture, and one the parent takes does",
          "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30});
    Probe& b = rig.Add(a, "B", {5, 5, 10, 10});
    b.take_press = false;
    rig.Press(17, 17);
    CHECK(rig.window.GetRoot().Captured() == &a);
    CHECK(a.Pressed());
    CHECK_FALSE(b.Pressed());
    rig.Release(17, 17);
    a.take_press = false;
    rig.root->take_press = false;
    rig.Press(17, 17);
    CHECK(rig.window.GetRoot().Captured() == nullptr);
}

TEST_CASE("ui events a click on a disabled control does nothing and focuses nothing", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30}, true);
    Probe& other = rig.Add(*rig.root, "O", {50, 10, 30, 30}, true);
    rig.Click(60, 20);
    CHECK(rig.FocusName() == "O");
    a.SetEnabled(false);
    rig.log.Clear();
    rig.Click(20, 20);
    CHECK(rig.log.With("A:").empty());
    CHECK(rig.FocusName() == "O");
    other.SetEnabled(false);
    CHECK(rig.window.Focus() == nullptr);
}

TEST_CASE("ui events pointer events carry the modifiers and the buttons held", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {0, 0, 100, 100});
    a.take_move = true;
    UI::HostEvent move = Rig::Pointer(UI::HostEventKind::PointerMove, 5, 5, Control | Shift);
    rig.Send(move);
    CHECK(a.last_pointer.modifiers == (Control | Shift));
    rig.Press(5, 5, UI::Button::Left, Alt);
    CHECK(a.last_pointer.modifiers == Alt);
    CHECK(a.last_pointer.button == UI::Button::Left);
    CHECK(a.last_pointer.buttons == LeftButton);
    rig.Press(5, 5, UI::Button::Right);
    CHECK(a.last_pointer.button == UI::Button::Right);
    CHECK(a.last_pointer.buttons == (LeftButton | RightButton));
    rig.Release(5, 5, UI::Button::Left);
    CHECK(a.last_pointer.button == UI::Button::Left);
    CHECK(a.last_pointer.buttons == RightButton);
    rig.Release(5, 5, UI::Button::Right);
    CHECK(a.last_pointer.buttons == 0);
}

TEST_CASE("ui events the click count counts presses within 400 ms and 4 px", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {0, 0, 100, 100});
    auto press = [&](uint64_t at, int32_t x, int32_t y, UI::Button button = UI::Button::Left)
    {
        rig.now = at;
        rig.Press(x, y, button);
        const uint8_t count = a.last_pointer.click_count;
        rig.Release(x, y, button);
        return count;
    };
    CHECK(press(1000, 10, 10) == 1);
    CHECK(press(1300, 12, 11) == 2);
    CHECK(press(1500, 11, 10) == 3);
    // A fourth press starts again.
    CHECK(press(1600, 11, 10) == 1);
    CHECK(press(1700, 11, 10) == 2);
    // Too late: 401 ms after the last one.
    CHECK(press(2101, 11, 10) == 1);
    // Exactly 400 ms, exactly 4 px.
    CHECK(press(2501, 15, 14) == 2);
    // 5 px away.
    CHECK(press(2600, 20, 14) == 1);
    CHECK(press(2700, 20, 19) == 1);
    // Another button counts on its own.
    CHECK(press(2800, 20, 19, UI::Button::Right) == 1);
    CHECK(press(2900, 20, 19, UI::Button::Right) == 2);
    CHECK(press(3000, 20, 19, UI::Button::Left) == 1);
    // A clock that went backwards restarts the count.
    CHECK(press(2000, 20, 19, UI::Button::Left) == 1);
    CHECK(press(2100, 20, 19, UI::Button::Left) == 2);

    // A release carries its press's count.
    rig.now = 5000;
    rig.Press(10, 10);
    rig.now = 5100;
    rig.Release(10, 10);
    rig.now = 5200;
    rig.Press(10, 10);
    rig.Release(10, 10);
    CHECK(a.last_pointer.kind == UI::PointerKind::Release);
    CHECK(a.last_pointer.click_count == 2);
}

TEST_CASE("ui events at 200% the click distance is 8 px", "[ui][scale]")
{
    Rig rig;
    rig.window.GetRoot().SetScale(2000);
    Probe& a = rig.Add(*rig.root, "A", {0, 0, 100, 100});
    auto press = [&](uint64_t at, int32_t x, int32_t y)
    {
        rig.now = at;
        rig.Press(x, y);
        const uint8_t count = a.last_pointer.click_count;
        rig.Release(x, y);
        return count;
    };
    CHECK(press(1000, 10, 10) == 1);
    CHECK(press(1100, 18, 18) == 2);
    CHECK(press(1200, 27, 18) == 1);
    CHECK(press(1300, 27, 27) == 1);
}

namespace
{

// Four focusable probes in nested groups: root > g1 > (f1, inner > (f2, f3)), f4 under the root.
struct Nest
{
    explicit Nest(Rig& rig)
        : g1(rig.Add(*rig.root, "g1", {0, 0, 100, 40})),
          f1(rig.Add(g1, "f1", {0, 0, 20, 20}, true)),
          inner(rig.Add(g1, "inner", {30, 0, 60, 40})),
          f2(rig.Add(inner, "f2", {0, 0, 20, 20}, true)),
          f3(rig.Add(inner, "f3", {30, 0, 20, 20}, true)),
          f4(rig.Add(*rig.root, "f4", {0, 60, 20, 20}, true))
    {
    }

    Probe& g1;
    Probe& f1;
    Probe& inner;
    Probe& f2;
    Probe& f3;
    Probe& f4;
};

} // namespace

TEST_CASE("ui events Tab walks the focusable widgets in tree order and wraps", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    CHECK(rig.FocusName().empty());
    std::vector<std::string> seen;
    for (int index = 0; index < 9; ++index)
    {
        rig.Tab();
        seen.push_back(rig.FocusName());
    }
    CHECK(seen == std::vector<std::string>{"f1", "f2", "f3", "f4", "f1", "f2", "f3", "f4", "f1"});

    seen.clear();
    for (int index = 0; index < 6; ++index)
    {
        rig.Tab(Shift);
        seen.push_back(rig.FocusName());
    }
    CHECK(seen == std::vector<std::string>{"f4", "f3", "f2", "f1", "f4", "f3"});
    rig.CheckInvariants();
}

TEST_CASE("ui events Shift+Tab with no focus starts at the last, Tab at the first", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.Tab(Shift);
    CHECK(rig.FocusName() == "f4");
    CHECK(nest.f4.Focused());
    CHECK(rig.log.Has("f4:focus:1"));
    CHECK(rig.window.FocusRingShown());
    // Caps Lock changes nothing.
    rig.Tab(CapsLock);
    CHECK(rig.FocusName() == "f1");
    rig.Tab(Shift | CapsLock);
    CHECK(rig.FocusName() == "f4");
    CHECK(rig.log.Has("f4:focus:0"));
    CHECK_FALSE(nest.f1.Focused());
}

TEST_CASE("ui events Tab skips hidden and disabled widgets and their subtrees", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    nest.inner.SetVisible(false);
    rig.Tab();
    rig.Tab();
    CHECK(rig.FocusName() == "f4");
    nest.inner.SetVisible(true);
    nest.f4.SetEnabled(false);
    rig.window.SetFocus(&nest.f3);
    rig.Tab();
    CHECK(rig.FocusName() == "f1");
    nest.g1.SetEnabled(false);
    rig.Tab();
    CHECK(rig.window.Focus() == nullptr);
    nest.f4.SetEnabled(true);
    rig.Tab();
    CHECK(rig.FocusName() == "f4");
    nest.g1.SetEnabled(true);
    nest.f2.SetVisible(false);
    rig.Tab();
    CHECK(rig.FocusName() == "f1");
    rig.Tab();
    CHECK(rig.FocusName() == "f3");
    rig.CheckInvariants();
}

TEST_CASE("ui events Tab with one focusable stays on it, with none does nothing", "[ui]")
{
    Rig rig;
    rig.Tab();
    CHECK(rig.window.Focus() == nullptr);
    rig.Tab(Shift);
    CHECK(rig.window.Focus() == nullptr);

    Probe& only = rig.Add(*rig.root, "only", {0, 0, 10, 10}, true);
    rig.Tab();
    CHECK(rig.window.Focus() == &only);
    rig.log.Clear();
    rig.Tab();
    rig.Tab(Shift);
    CHECK(rig.window.Focus() == &only);
    CHECK(rig.log.With("only:focus").empty());
}

TEST_CASE("ui events a widget that takes Tab keeps the focus, and Tab with Control or Alt "
          "moves nothing",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.Tab();
    REQUIRE(rig.FocusName() == "f1");
    nest.f1.take_key = true;
    rig.Tab();
    CHECK(rig.FocusName() == "f1");
    nest.f1.take_key = false;
    rig.Tab(Control);
    rig.Tab(Alt);
    rig.Tab(Super);
    CHECK(rig.FocusName() == "f1");
    rig.Tab();
    CHECK(rig.FocusName() == "f2");
}

TEST_CASE("ui events focus after removal, hiding or disabling goes to the next widget", "[ui]")
{
    {
        Rig rig;
        Nest nest(rig);
        rig.window.SetFocus(&nest.f2);
        std::unique_ptr<UI::Widget> removed = nest.inner.Remove(nest.f2);
        CHECK(rig.FocusName() == "f3");
        CHECK(removed != nullptr);
        CHECK_FALSE(removed->Focused());
        CHECK(rig.log.With("f2:focus").size() == 1);
        rig.CheckInvariants();
    }
    {
        // The last one wraps to the first.
        Rig rig;
        Nest nest(rig);
        rig.window.SetFocus(&nest.f4);
        rig.root->Remove(nest.f4).reset();
        CHECK(rig.FocusName() == "f1");
    }
    {
        // A whole group with the focus inside: the next after the group.
        Rig rig;
        Nest nest(rig);
        rig.window.SetFocus(&nest.f2);
        rig.root->Remove(nest.g1).reset();
        CHECK(rig.FocusName() == "f4");
    }
    {
        Rig rig;
        Nest nest(rig);
        rig.window.SetFocus(&nest.f1);
        nest.f1.SetVisible(false);
        CHECK(rig.FocusName() == "f2");
        nest.inner.SetVisible(false);
        CHECK(rig.FocusName() == "f4");
        nest.f4.SetEnabled(false);
        CHECK(rig.window.Focus() == nullptr);
        CHECK_FALSE(nest.f4.Focused());
        // Hidden or disabled, the old one is told it lost the focus.
        CHECK(rig.log.Has("f4:focus:0"));
        CHECK(rig.log.Has("f1:focus:0"));
    }
    {
        Rig rig;
        Nest nest(rig);
        rig.window.SetFocus(&nest.f3);
        nest.inner.SetEnabled(false);
        CHECK(rig.FocusName() == "f4");
        nest.g1.SetEnabled(true);
    }
    {
        // Removing something else leaves the focus alone.
        Rig rig;
        Nest nest(rig);
        rig.window.SetFocus(&nest.f3);
        rig.root->Remove(nest.f4).reset();
        nest.inner.Remove(nest.f2).reset();
        CHECK(rig.FocusName() == "f3");
        CHECK(rig.log.With("f3:focus").size() == 1);
    }
    {
        // Everything gone.
        Rig rig;
        Nest nest(rig);
        rig.window.SetFocus(&nest.f3);
        rig.root->Remove(nest.g1).reset();
        CHECK(rig.FocusName() == "f4");
        rig.root->Remove(nest.f4).reset();
        CHECK(rig.window.Focus() == nullptr);
        rig.Tab();
        CHECK(rig.window.Focus() == nullptr);
    }
}

TEST_CASE("ui events replacing the content moves the focus into the new content", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f2);
    auto fresh = std::make_unique<Probe>("fresh", rig.log, Rectangle{0, 0, 100, 100});
    Probe* fresh_pointer = fresh.get();
    Probe* child = new Probe("fresh-child", rig.log, Rectangle{0, 0, 10, 10});
    child->focusable = true;
    fresh->Add(std::unique_ptr<UI::Widget>(child));
    rig.window.GetRoot().SetContent(std::move(fresh));
    CHECK(rig.window.Focus() == child);
    CHECK(fresh_pointer->Parent() == nullptr);
    rig.CheckInvariants();
}

TEST_CASE("ui events a press focuses the nearest focusable widget and shows no ring", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    nest.inner.focusable = true;
    // The press lands on an unfocusable child of a focusable parent.
    Probe& label = rig.Add(nest.inner, "label", {0, 25, 20, 10});
    rig.Click(35, 30);
    CHECK(rig.window.Focus() == &nest.inner);
    CHECK_FALSE(rig.window.FocusRingShown());
    rig.Click(5, 5);
    CHECK(rig.window.Focus() == &nest.f1);
    CHECK(nest.f1.Focused());
    CHECK_FALSE(nest.inner.Focused());
    CHECK(rig.log.Has("f1:focus:1"));
    CHECK(rig.log.Has("inner:focus:0"));

    // Tab shows the ring; a click hides it again.
    rig.Tab();
    CHECK(rig.window.FocusRingShown());
    rig.Click(55, 5);
    CHECK_FALSE(rig.window.FocusRingShown());
    CHECK(rig.window.Focus() == &nest.inner);
    (void)label;

    // A press on something that cannot focus leaves the focus where it was.
    rig.Click(90, 90);
    CHECK(rig.window.Focus() == &nest.inner);
}

TEST_CASE("ui events SetFocus checks what can take the focus, and tells both widgets", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    CHECK(rig.window.SetFocus(&nest.f1));
    rig.log.Clear();
    CHECK(rig.window.SetFocus(&nest.f1));
    CHECK(rig.log.lines.empty());
    CHECK(rig.window.SetFocus(&nest.f2));
    CHECK(rig.log.lines == std::vector<std::string>{"f1:focus:0", "f2:focus:1"});
    CHECK_FALSE(rig.window.SetFocus(&nest.g1));
    CHECK_FALSE(rig.window.SetFocus(&nest.inner));
    nest.f3.SetEnabled(false);
    CHECK_FALSE(rig.window.SetFocus(&nest.f3));
    nest.f3.SetEnabled(true);
    nest.inner.SetVisible(false);
    CHECK_FALSE(rig.window.SetFocus(&nest.f3));
    CHECK(rig.window.SetFocus(nullptr));
    CHECK(rig.window.Focus() == nullptr);
    CHECK_FALSE(nest.f2.Focused());
    Probe loose("loose", rig.log);
    loose.focusable = true;
    CHECK_FALSE(rig.window.SetFocus(&loose));
}

TEST_CASE("ui events the ring shows for keyboard and program focus after a key, not after a "
          "pointer",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f1);
    CHECK_FALSE(rig.window.FocusRingShown());
    rig.Tap(KeyB);
    rig.window.SetFocus(&nest.f2);
    CHECK(rig.window.FocusRingShown());
    rig.window.SetFocus(&nest.f3, UI::FocusSource::Pointer);
    CHECK_FALSE(rig.window.FocusRingShown());
    rig.window.SetFocus(&nest.f4, UI::FocusSource::Keyboard);
    CHECK(rig.window.FocusRingShown());
    rig.Click(5, 5);
    rig.window.SetFocus(&nest.f2);
    CHECK_FALSE(rig.window.FocusRingShown());
}

TEST_CASE("ui events losing the keyboard ends the capture and tells the focus, getting it back "
          "tells it again",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.Tab();
    REQUIRE(rig.FocusName() == "f1");
    rig.log.Clear();
    rig.KeyFocus(false);
    CHECK_FALSE(nest.f1.Focused());
    CHECK_FALSE(rig.window.FocusRingShown());
    CHECK(rig.window.Focus() == &nest.f1);
    CHECK(rig.log.Has("f1:focus:0"));
    // Nothing is typed while the window has no keyboard.
    rig.Tap(KeyA);
    CHECK(rig.log.With("f1:key").empty());
    rig.KeyFocus(false);
    CHECK(rig.log.Count("f1:focus:0") == 1);
    rig.KeyFocus(true);
    CHECK(nest.f1.Focused());
    CHECK(rig.window.FocusRingShown());
    CHECK(rig.log.Has("f1:focus:1"));
    rig.Tap(KeyA);
    CHECK(rig.log.Has("f1:key:30:press"));
}

TEST_CASE("ui events keys go to the focused widget, then its ancestors, then the window", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f2);
    nest.inner.take_key = false;
    nest.g1.take_key = true;
    rig.Tap(KeyA);
    CHECK(rig.log.With("f2:key:30:press").size() == 1);
    CHECK(rig.log.With("inner:key:30:press").size() == 1);
    CHECK(rig.log.With("g1:key:30:press").size() == 1);
    CHECK(rig.log.With("root:key").empty());
    // g1 took it: nothing typed.
    CHECK(rig.log.With("f2:text").empty());

    // No focus: keys reach the window alone, which has nothing here.
    rig.window.SetFocus(nullptr);
    rig.log.Clear();
    rig.Tap(KeyA);
    CHECK(rig.log.lines.empty());
}

TEST_CASE("ui events text goes to the focus only when OnKey did not take the key and no "
          "Control, Alt or Super is held",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f2);
    rig.Tap(KeyA);
    CHECK(rig.log.Has("f2:text:97"));
    rig.log.Clear();

    rig.Tap(KeyA, Shift);
    CHECK(rig.log.Has("f2:text:65"));
    rig.log.Clear();
    rig.Tap(KeyA, CapsLock);
    CHECK(rig.log.Has("f2:text:65"));
    rig.log.Clear();
    rig.Tap(KeyA, Shift | CapsLock);
    CHECK(rig.log.Has("f2:text:65"));
    rig.log.Clear();

    for (const uint8_t held : {Control, Alt, Super, uint8_t(Control | Shift), uint8_t(Alt | Control)})
    {
        rig.Tap(KeyA, held);
        CHECK(rig.log.With("f2:text").empty());
        CHECK(rig.log.With("f2:key:30:press").size() == 1);
        rig.log.Clear();
    }

    nest.f2.take_key = true;
    rig.Tap(KeyA);
    CHECK(rig.log.With("f2:text").empty());
    nest.f2.take_key = false;
    rig.log.Clear();

    // A key with no character types nothing; the parent gets what the child leaves.
    rig.Tap(UI::KeyEnter);
    CHECK(rig.log.With("f2:text").empty());
    nest.f2.take_text = false;
    rig.Tap(KeyB);
    CHECK(rig.log.Has("f2:text:98"));
    CHECK(rig.log.Has("inner:text:98"));
    CHECK(rig.log.Has("g1:text:98"));
    CHECK(rig.log.Has("root:text:98"));
    rig.log.Clear();
    nest.inner.take_text = true;
    rig.Tap(KeyB);
    CHECK(rig.log.Has("inner:text:98"));
    CHECK(rig.log.With("g1:text").empty());

    // Without a text source nothing types.
    rig.window.SetTextSource(nullptr);
    rig.log.Clear();
    rig.Tap(KeyB);
    CHECK(rig.log.With("f2:text").empty());
}

TEST_CASE("ui events repeats activate no shortcut but type, and widgets see them as repeats",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f1);
    int fired = 0;
    rig.window.AddShortcut(KeyQ, Control, [&] { ++fired; });
    rig.window.AddShortcut(KeyK, 0, [&] { ++fired; });

    rig.Key(KeyQ, UI::KeyAction::Press, Control);
    rig.Key(KeyQ, UI::KeyAction::Repeat, Control);
    rig.Key(KeyQ, UI::KeyAction::Repeat, Control);
    rig.Key(KeyQ, UI::KeyAction::Release, Control);
    CHECK(fired == 1);
    // A repeat of a shortcut without modifiers types nothing either.
    rig.Key(KeyK, UI::KeyAction::Press);
    rig.Key(KeyK, UI::KeyAction::Repeat);
    CHECK(fired == 2);

    rig.log.Clear();
    rig.Key(KeyA, UI::KeyAction::Press);
    rig.Key(KeyA, UI::KeyAction::Repeat);
    rig.Key(KeyA, UI::KeyAction::Repeat);
    CHECK(rig.log.Count("f1:text:97") == 3);
    CHECK(rig.log.Count("f1:key:30:repeat") == 2);

    // A widget that takes the key gets the repeats and nothing is typed.
    nest.f1.take_key = true;
    rig.log.Clear();
    rig.Key(KeyA, UI::KeyAction::Repeat);
    CHECK(rig.log.Count("f1:key:30:repeat") == 1);
    CHECK(rig.log.With("f1:text").empty());
}

TEST_CASE("ui events a release goes to the widget that took the press, wherever the focus is",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f1);
    nest.f1.take_key = true;
    rig.Key(UI::KeySpace, UI::KeyAction::Press);
    rig.window.SetFocus(&nest.f2);
    rig.log.Clear();
    rig.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(rig.log.lines == std::vector<std::string>{"f1:key:57:release"});

    // A second release finds no press.
    rig.log.Clear();
    rig.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(rig.log.lines.empty());

    // A release whose press nobody took is dropped, so a widget focused since is not activated.
    rig.Key(KeyA, UI::KeyAction::Press);
    rig.window.SetFocus(&nest.f3);
    nest.f3.take_key = true;
    rig.log.Clear();
    rig.Key(KeyA, UI::KeyAction::Release);
    CHECK(rig.log.lines.empty());

    // A release whose press widget is gone, or whose window lost the keyboard, is dropped too.
    rig.window.SetFocus(&nest.f1);
    rig.Key(UI::KeySpace, UI::KeyAction::Press);
    rig.log.Clear();
    rig.root->Remove(nest.g1).reset();
    rig.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(rig.log.With("f1:").empty());
    CHECK(g.dead_events == 0);

    rig.window.SetFocus(&nest.f4);
    nest.f4.take_key = true;
    rig.Key(UI::KeySpace, UI::KeyAction::Press);
    rig.KeyFocus(false);
    rig.KeyFocus(true);
    rig.log.Clear();
    rig.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(rig.log.With("f4:key:57:release").empty());
}

TEST_CASE("ui events shortcuts fire in the window when no widget took the key", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f1);
    std::vector<int> fired;
    const uint32_t one = rig.window.AddShortcut(KeyQ, Control, [&] { fired.push_back(1); });
    const uint32_t two = rig.window.AddShortcut(KeyQ, Control | Shift, [&] { fired.push_back(2); });
    CHECK(one != 0);
    CHECK(two != 0);
    CHECK(one != two);

    rig.Tap(KeyQ, Control);
    CHECK(fired == std::vector<int>{1});
    rig.Tap(KeyQ, Control | Shift);
    CHECK(fired == std::vector<int>{1, 2});
    rig.Tap(KeyQ, Control | CapsLock);
    CHECK(fired == std::vector<int>{1, 2, 1});
    rig.Tap(KeyQ, Control | Alt);
    rig.Tap(KeyQ);
    CHECK(fired == std::vector<int>{1, 2, 1});

    // The focused widget goes first.
    nest.f1.take_key = true;
    rig.Tap(KeyQ, Control);
    CHECK(fired == std::vector<int>{1, 2, 1});
    nest.f1.take_key = false;

    rig.window.RemoveShortcut(one);
    rig.Tap(KeyQ, Control);
    CHECK(fired == std::vector<int>{1, 2, 1});
    rig.window.RemoveShortcut(one);

    // One that removes itself and adds another, from its own callback.
    uint32_t again = 0;
    again = rig.window.AddShortcut(KeyB, Control,
                                   [&]
                                   {
                                       fired.push_back(3);
                                       rig.window.RemoveShortcut(again);
                                       rig.window.AddShortcut(KeyB, Control,
                                                              [&] { fired.push_back(4); });
                                   });
    rig.Tap(KeyB, Control);
    rig.Tap(KeyB, Control);
    CHECK(fired == std::vector<int>{1, 2, 1, 3, 4});
}

TEST_CASE("ui events a shortcut owned by a widget goes with it", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    int fired = 0;
    rig.window.AddShortcut(KeyQ, Control, [&] { ++fired; }, &nest.f2);
    rig.window.AddShortcut(KeyB, Control, [&] { ++fired; }, &nest.f4);
    rig.window.AddTimer(10, [&] { ++fired; }, &nest.f2);
    rig.Tap(KeyQ, Control);
    CHECK(fired == 1);
    rig.root->Remove(nest.g1).reset();
    rig.Tap(KeyQ, Control);
    CHECK(fired == 1);
    CHECK(rig.window.Run(1000) == 0);
    rig.Tap(KeyB, Control);
    CHECK(fired == 2);
}

TEST_CASE("ui events a trapping layer takes the focus, keeps Tab inside and gives it back",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f2);
    UI::LayerOptions trap;
    trap.trap_focus = true;
    trap.modal = true;
    auto dialog = std::make_unique<Probe>("dialog", rig.log);
    UI::Widget& layer = rig.window.AddLayer(std::move(dialog), trap);
    rig.window.GetRoot().Layout();
    Probe& d1 = rig.Add(layer, "d1", {10, 10, 20, 20}, true);
    Probe& d2 = rig.Add(layer, "d2", {40, 10, 20, 20}, true);
    rig.window.SetFocus(&d1);

    std::vector<std::string> seen;
    for (int index = 0; index < 4; ++index)
    {
        rig.Tab();
        seen.push_back(rig.FocusName());
    }
    CHECK(seen == std::vector<std::string>{"d2", "d1", "d2", "d1"});
    rig.Tab(Shift);
    CHECK(rig.FocusName() == "d2");

    // The old widgets cannot take the focus, by program or by pointer.
    CHECK_FALSE(rig.window.SetFocus(&nest.f1));
    rig.Click(5, 5);
    CHECK(rig.FocusName() == "d2");
    CHECK_FALSE(nest.f2.Focused());
    rig.CheckInvariants();

    rig.window.RemoveLayer(layer);
    CHECK(rig.FocusName() == "f2");
    CHECK(nest.f2.Focused());
    CHECK(rig.window.GetRoot().LayerCount() == 0);
    rig.CheckInvariants();
}

TEST_CASE("ui events adding a trapping layer focuses its first widget, an empty one nothing",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f3);
    UI::LayerOptions trap;
    trap.trap_focus = true;
    UI::Widget& layer = rig.window.AddLayer(std::make_unique<Probe>("dialog", rig.log), trap);
    rig.window.GetRoot().Layout();
    CHECK(rig.window.Focus() == nullptr);
    CHECK_FALSE(nest.f3.Focused());
    rig.Tab();
    CHECK(rig.window.Focus() == nullptr);

    Probe& first = rig.Add(layer, "first", {0, 0, 10, 10}, true);
    rig.Add(layer, "second", {20, 0, 10, 10}, true);
    rig.Tab();
    CHECK(rig.window.Focus() == &first);
    rig.window.RemoveLayer(layer);
    CHECK(rig.FocusName() == "f3");

    // The first focusable is taken when the layer arrives.
    UI::Widget& with = rig.window.AddLayer(std::make_unique<Probe>("dlg", rig.log), trap);
    Probe& child = rig.Add(with, "c", {0, 0, 10, 10}, true);
    rig.window.RemoveLayer(with);
    CHECK(rig.FocusName() == "f3");
    (void)child;
}

TEST_CASE("ui events the widget a layer gave the focus back to may be gone by then", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f2);
    UI::LayerOptions trap;
    trap.trap_focus = true;
    UI::Widget& layer = rig.window.AddLayer(std::make_unique<Probe>("dialog", rig.log), trap);
    rig.window.GetRoot().Layout();
    Probe& d1 = rig.Add(layer, "d1", {10, 10, 20, 20}, true);
    rig.window.SetFocus(&d1);
    nest.inner.Remove(nest.f2).reset();
    CHECK(rig.FocusName() == "d1");
    rig.window.RemoveLayer(layer);
    CHECK(rig.FocusName() == "f1");
    rig.CheckInvariants();

    // Disabled meanwhile: the next one.
    rig.window.SetFocus(&nest.f1);
    UI::Widget& second = rig.window.AddLayer(std::make_unique<Probe>("dialog2", rig.log), trap);
    rig.Add(second, "e1", {10, 10, 20, 20}, true);
    rig.window.GetRoot().Layout();
    nest.f1.SetEnabled(false);
    rig.window.RemoveLayer(second);
    CHECK(rig.FocusName() == "f3");
}

TEST_CASE("ui events two trapping layers give the focus back in order", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f1);
    UI::LayerOptions trap;
    trap.trap_focus = true;
    UI::Widget& first = rig.window.AddLayer(std::make_unique<Probe>("L1", rig.log), trap);
    rig.Add(first, "a1", {0, 0, 10, 10}, true);
    rig.Add(first, "a2", {20, 0, 10, 10}, true);
    rig.window.GetRoot().Layout();
    rig.window.SetFocus(first.ChildAt(1));
    UI::Widget& second = rig.window.AddLayer(std::make_unique<Probe>("L2", rig.log), trap);
    rig.Add(second, "b1", {0, 0, 10, 10}, true);
    rig.window.GetRoot().Layout();
    rig.Tab();
    CHECK(rig.FocusName() == "b1");
    rig.window.RemoveLayer(second);
    CHECK(rig.FocusName() == "a2");
    rig.window.RemoveLayer(first);
    CHECK(rig.FocusName() == "f1");
}

TEST_CASE("ui events keys go to the topmost layer that takes them", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f1);
    UI::LayerOptions keys;
    keys.takes_keys = true;
    UI::Widget& layer = rig.window.AddLayer(std::make_unique<Probe>("menu", rig.log), keys);
    rig.window.GetRoot().Layout();
    rig.log.Clear();
    rig.Tap(KeyA);
    // The focus is outside the layer: the layer's root gets the key, the old focus does not.
    CHECK(rig.log.With("f1:key").empty());
    CHECK(rig.log.With("menu:key:30:press").size() == 1);
    CHECK(rig.log.Has("menu:text:97"));
    rig.window.RemoveLayer(layer);
    rig.log.Clear();
    rig.Tap(KeyA);
    CHECK(rig.log.With("f1:key:30:press").size() == 1);
    CHECK(rig.log.With("menu:").empty());
}

TEST_CASE("ui events the window's own events: close, disconnect, popups and theme", "[ui]")
{
    Rig rig;
    int closes = 0;
    rig.window.SetCloseHandler([&] { ++closes; });
    rig.Plain(UI::HostEventKind::CloseRequested);
    CHECK(closes == 1);
    CHECK_FALSE(rig.window.Quitting());
    rig.window.SetCloseHandler(nullptr);
    rig.Plain(UI::HostEventKind::CloseRequested);
    CHECK(rig.window.Quitting());

    Rig other;
    other.Plain(UI::HostEventKind::Disconnected);
    CHECK(other.window.Quitting());
    other.log.Clear();
    other.Move(5, 5);
    other.Tap(KeyA);
    other.Click(5, 5);
    CHECK(other.log.lines.empty());
    CHECK_FALSE(other.Frame());
    CHECK(other.window.Run(100) == 0);
    CHECK_FALSE(other.window.RequestOutstanding());
}

TEST_CASE("ui events pointer events for a popup's surface are not the window's", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30});
    UI::OffscreenHost popup({10, 10});
    UI::HostEvent event = Rig::Pointer(UI::HostEventKind::PointerMove, 20, 20);
    event.surface = &popup;
    rig.Send(event);
    event.kind = UI::HostEventKind::PointerButton;
    event.pressed = true;
    rig.Send(event);
    CHECK(rig.log.lines.empty());
    CHECK_FALSE(a.Hovered());
    CHECK(rig.window.GetRoot().Captured() == nullptr);
}

TEST_CASE("ui events resizing and theme events reach the root", "[ui]")
{
    Rig rig;
    rig.Frame();
    rig.host.Resize({60, 40});
    rig.Plain(UI::HostEventKind::Resized);
    CHECK(rig.window.GetRoot().GetSize() == UI::Size{60, 40});
    CHECK(rig.window.GetRoot().NeedsLayout());
    CHECK(rig.Frame());
    CHECK(rig.root->Bounds().width == 60);

    UI::HostEvent event;
    event.kind = UI::HostEventKind::ThemeChanged;
    event.theme = UI::ThemeId::Ember;
    event.accent = UI::AccentId::Teal;
    event.reduce_motion = true;
    rig.Send(event);
    CHECK(rig.window.GetRoot().GetTheme().id == UI::ThemeId::Ember);
    CHECK(rig.window.GetRoot().GetTheme().accent ==
          UI::WithAccent(UI::BaseTheme(UI::ThemeId::Ember), UI::AccentId::Teal).accent);
    CHECK(rig.window.ReduceMotion());
}

TEST_CASE("ui events the offscreen host posts events, keeps a clock and gives frame events",
          "[ui]")
{
    UI::OffscreenHost host({10, 10});
    UI::HostEvent out;
    CHECK_FALSE(host.Wait(50, &out));
    CHECK(host.NowMs() == 50);
    host.SetNow(10);
    CHECK(host.NowMs() == 10);

    UI::HostEvent key;
    key.kind = UI::HostEventKind::Key;
    key.key.code = 7;
    host.Post(key);
    UI::HostEvent close;
    close.kind = UI::HostEventKind::CloseRequested;
    host.Post(close);
    CHECK(host.PendingEvents() == 2);
    REQUIRE(host.Wait(100, &out));
    CHECK(out.kind == UI::HostEventKind::Key);
    CHECK(out.key.code == 7);
    REQUIRE(host.Wait(100, &out));
    CHECK(out.kind == UI::HostEventKind::CloseRequested);
    CHECK(host.NowMs() == 10);

    host.RequestFrame();
    REQUIRE(host.Wait(100, &out));
    CHECK(out.kind == UI::HostEventKind::FrameReady);
    CHECK_FALSE(host.Wait(20, &out));
    CHECK(host.NowMs() == 20);
    CHECK_FALSE(host.Wait(5, &out));
    CHECK(host.NowMs() == 20);

    host.SetPointerShape(UI::PointerId::Link);
    host.SetTitle("hello");
    CHECK(host.Shape() == UI::PointerId::Link);
    CHECK(host.Title() == "hello");
    CHECK(host.ShapeCalls() == 1);
}

TEST_CASE("ui events a widget is found by its role and label", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    nest.f2.SetRole(UI::Role::Button);
    nest.f3.SetRole(UI::Role::Button);
    nest.f3.SetLabel("OK");
    CHECK(rig.root->Find(UI::Role::Button, "f2") == &nest.f2);
    CHECK(rig.root->Find(UI::Role::Button, "OK") == &nest.f3);
    CHECK(rig.root->Find(UI::Role::Button, "missing") == nullptr);
    CHECK(rig.root->Find(UI::Role::Generic, "g1") == &nest.g1);
    CHECK(nest.inner.Find(UI::Role::Button, "f1") == nullptr);
    CHECK(nest.f2.GetRole() == UI::Role::Button);
    CHECK(nest.f2.Label() == "f2");
}

namespace
{

enum class Trigger
{
    Press,
    Move,
    Release,
    Scroll,
    Enter,
    Leave,
    Cancel,
    Key,
    KeyRelease,
    Text,
    FocusGained,
    FocusLost,
    Shortcut,
    Timer,
    OwnedTimer,
    Animate,
    PaintPass,
};

enum class Action
{
    RemoveSelf,
    RemoveParent,
    RemoveSibling,
    RemoveFocused,
    RemoveCaptured,
    RemoveHovered,
    ReplaceContent,
    Quit,
    HideParent,
    DisableSelf,
    RemoveOther,
};

constexpr Trigger Triggers[] = {Trigger::Press,       Trigger::Move,        Trigger::Release,
                                Trigger::Scroll,      Trigger::Enter,       Trigger::Leave,
                                Trigger::Cancel,      Trigger::Key,         Trigger::KeyRelease,
                                Trigger::Text,        Trigger::FocusGained, Trigger::FocusLost,
                                Trigger::Shortcut,    Trigger::Timer,       Trigger::OwnedTimer,
                                Trigger::Animate,     Trigger::PaintPass};

constexpr Action Actions[] = {Action::RemoveSelf,     Action::RemoveParent,  Action::RemoveSibling,
                              Action::RemoveFocused,  Action::RemoveCaptured, Action::RemoveHovered,
                              Action::ReplaceContent, Action::Quit,           Action::HideParent,
                              Action::DisableSelf,    Action::RemoveOther};

// Root > P > (T, S), and O beside P. T runs one action from the handler a trigger names.
class Scenario
{
public:
    Scenario()
    {
        p = &rig.Add(*rig.root, "P", {10, 10, 80, 60});
        t = &rig.Add(*p, "T", {5, 5, 30, 30}, true);
        s = &rig.Add(*p, "S", {45, 5, 30, 30}, true);
        o = &rig.Add(*rig.root, "O", {10, 75, 30, 20}, true);
        Probe* all[] = {p, t, s, o};
        for (size_t index = 0; index < 4; ++index)
        {
            all[index]->alive = &alive[index];
            alive[index] = true;
        }
        p->take_press = false;
        t->take_press = true;
        t->take_scroll = false;
    }

    void Remove(UI::Widget* widget)
    {
        if (widget != nullptr && widget->Parent() != nullptr)
        {
            widget->Parent()->Remove(*widget);
        }
    }

    void Act(Action action)
    {
        UI::Root& tree = rig.window.GetRoot();
        switch (action)
        {
        case Action::RemoveSelf:
            Remove(t);
            break;
        case Action::RemoveParent:
            Remove(p);
            break;
        case Action::RemoveSibling:
            Remove(s);
            break;
        case Action::RemoveFocused:
            Remove(rig.window.Focus());
            break;
        case Action::RemoveCaptured:
            Remove(tree.Captured());
            break;
        case Action::RemoveHovered:
            if (!tree.HoverChain().empty())
            {
                Remove(tree.HoverChain().front());
            }
            break;
        case Action::ReplaceContent:
        {
            auto fresh = std::make_unique<Probe>("fresh", rig.log, Rectangle{0, 0, 100, 100});
            fresh->focusable = true;
            tree.SetContent(std::move(fresh));
            break;
        }
        case Action::Quit:
            rig.window.Quit();
            break;
        case Action::HideParent:
            p->SetVisible(false);
            break;
        case Action::DisableSelf:
            t->SetEnabled(false);
            break;
        case Action::RemoveOther:
            Remove(o);
            break;
        }
    }

    // Runs the trigger, which makes T's handler run `action`.
    void Run(Trigger trigger, Action action)
    {
        auto fire = [this, action]
        {
            if (!fired)
            {
                fired = true;
                Act(action);
            }
        };
        switch (trigger)
        {
        case Trigger::Press:
            t->on_pointer = [fire](const UI::PointerEvent& e)
            { if (e.kind == UI::PointerKind::Press) fire(); };
            rig.Move(20, 20);
            rig.Press(20, 20);
            break;
        case Trigger::Move:
            t->on_pointer = [fire](const UI::PointerEvent& e)
            { if (e.kind == UI::PointerKind::Move) fire(); };
            rig.Move(20, 20);
            break;
        case Trigger::Release:
            t->on_pointer = [fire](const UI::PointerEvent& e)
            { if (e.kind == UI::PointerKind::Release) fire(); };
            rig.Press(20, 20);
            rig.Release(20, 20);
            break;
        case Trigger::Scroll:
            t->on_pointer = [fire](const UI::PointerEvent& e)
            { if (e.kind == UI::PointerKind::Scroll) fire(); };
            rig.Scroll(20, 20, 0, 1);
            break;
        case Trigger::Enter:
            t->on_pointer = [fire](const UI::PointerEvent& e)
            { if (e.kind == UI::PointerKind::Enter) fire(); };
            rig.Enter(95, 95);
            rig.Move(20, 20);
            break;
        case Trigger::Leave:
            t->on_pointer = [fire](const UI::PointerEvent& e)
            { if (e.kind == UI::PointerKind::Leave) fire(); };
            rig.Move(20, 20);
            rig.Move(95, 95);
            break;
        case Trigger::Cancel:
            t->on_pointer = [fire](const UI::PointerEvent& e)
            { if (e.kind == UI::PointerKind::Cancel) fire(); };
            rig.Press(20, 20);
            rig.KeyFocus(false);
            break;
        case Trigger::Key:
            rig.window.SetFocus(t);
            t->on_key = [fire](const UI::KeyEvent& e)
            { if (e.action == UI::KeyAction::Press) fire(); };
            rig.Key(KeyB);
            break;
        case Trigger::KeyRelease:
            rig.window.SetFocus(t);
            t->take_key = true;
            t->on_key = [fire](const UI::KeyEvent& e)
            { if (e.action == UI::KeyAction::Release) fire(); };
            rig.Key(KeyB);
            rig.Key(KeyB, UI::KeyAction::Release);
            break;
        case Trigger::Text:
            rig.window.SetFocus(t);
            t->on_text = [fire](char32_t) { fire(); };
            rig.Tap(KeyA);
            break;
        case Trigger::FocusGained:
            t->on_focus = [fire](bool gained)
            { if (gained) fire(); };
            rig.window.SetFocus(t);
            break;
        case Trigger::FocusLost:
            rig.window.SetFocus(t);
            t->on_focus = [fire](bool gained)
            { if (!gained) fire(); };
            rig.window.SetFocus(s);
            break;
        case Trigger::Shortcut:
            rig.window.AddShortcut(KeyQ, Control, fire);
            rig.Tap(KeyQ, Control);
            break;
        case Trigger::Timer:
            rig.window.AddTimer(5, fire);
            rig.Advance(10);
            rig.window.Run(rig.now);
            break;
        case Trigger::OwnedTimer:
            rig.window.AddTimer(5, fire, t);
            rig.window.AddRepeating(7, [] {}, t);
            rig.Advance(10);
            rig.window.Run(rig.now);
            break;
        case Trigger::Animate:
            t->on_animate = fire;
            t->Animate();
            rig.Frame();
            break;
        case Trigger::PaintPass:
            t->on_paint = fire;
            t->Invalidate();
            rig.Frame();
            break;
        }
    }

    // What any window must survive afterwards, whatever the state.
    void Poke()
    {
        rig.Advance(50);
        rig.Move(20, 20);
        rig.Move(60, 30);
        rig.Press(60, 30);
        rig.Move(95, 95);
        rig.Release(95, 95);
        rig.Press(20, 20, UI::Button::Right);
        rig.Release(20, 20, UI::Button::Right);
        rig.Scroll(20, 20, 1, 1);
        rig.Tab();
        rig.Tab(Shift);
        rig.Tap(KeyA);
        rig.Tap(KeyQ, Control);
        rig.Advance(100);
        rig.window.Run(rig.now);
        rig.Frame();
        rig.window.GetRoot().InvalidateAll();
        rig.Frame();
        rig.KeyFocus(false);
        rig.KeyFocus(true);
        rig.Leave();
        rig.Enter(20, 20);
        rig.Frame();
    }

    Rig rig;
    Probe* p = nullptr;
    Probe* t = nullptr;
    Probe* s = nullptr;
    Probe* o = nullptr;
    bool alive[4] = {};
    bool fired = false;
};

} // namespace

TEST_CASE("ui events every handler may remove, hide or replace anything, or quit (I7)", "[ui]")
{
    int combinations = 0;
    for (const Trigger trigger : Triggers)
    {
        for (const Action action : Actions)
        {
            INFO("trigger " << static_cast<int>(trigger) << " action " << static_cast<int>(action));
            Scenario scenario;
            scenario.Run(trigger, action);
            CHECK(scenario.fired);
            CHECK(g.dead_events == 0);
            CHECK(g.destroyed_in_handler == 0);
            CHECK(g.events_after_quit == 0);
            scenario.rig.CheckInvariants();
            if (action == Action::RemoveSelf || action == Action::RemoveParent ||
                action == Action::ReplaceContent)
            {
                // Gone for good, and only once the dispatch was over.
                CHECK_FALSE(scenario.alive[1]);
            }
            if (action == Action::RemoveParent || action == Action::ReplaceContent)
            {
                CHECK_FALSE(scenario.alive[0]);
                CHECK_FALSE(scenario.alive[2]);
            }
            if (action == Action::RemoveSibling)
            {
                CHECK_FALSE(scenario.alive[2]);
            }
            scenario.Poke();
            CHECK(g.dead_events == 0);
            CHECK(g.destroyed_in_handler == 0);
            CHECK(g.events_after_quit == 0);
            scenario.rig.CheckInvariants();
            ++combinations;
        }
    }
    CHECK(combinations == 17 * 11);
}

TEST_CASE("ui events a widget that removes itself is destroyed after the handler, not in it",
          "[ui]")
{
    Rig rig;
    bool alive = true;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30});
    a.alive = &alive;
    bool destroyed_in_handler = true;
    a.on_pointer = [&](const UI::PointerEvent& event)
    {
        if (event.kind != UI::PointerKind::Press)
        {
            return;
        }
        rig.root->Remove(a);
        destroyed_in_handler = !alive;
        if (!alive)
        {
            return;
        }
        // It is out of the tree at once, and still safe to touch; hover and capture forgot it.
        CHECK(a.GetRoot() == nullptr);
        CHECK(a.Parent() == nullptr);
        CHECK_FALSE(a.Hovered());
        for (const UI::Widget* hovered : rig.window.GetRoot().HoverChain())
        {
            CHECK(hovered != &a);
        }
    };
    rig.Press(20, 20);
    CHECK_FALSE(destroyed_in_handler);
    CHECK_FALSE(alive);
    CHECK(rig.window.GetRoot().Captured() == nullptr);
    CHECK(g.dead_events == 0);
    CHECK(g.destroyed_in_handler == 0);
}

TEST_CASE("ui events a removal outside any dispatch hands the widget back, with the state "
          "cleaned",
          "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 30, 30}, true);
    rig.window.AddTimer(10, [] {}, &a);
    rig.window.SetFocus(&a);
    rig.Press(20, 20);
    CHECK(rig.window.GetRoot().Captured() == &a);
    std::unique_ptr<UI::Widget> removed = rig.root->Remove(a);
    REQUIRE(removed != nullptr);
    CHECK(rig.window.Focus() == nullptr);
    CHECK(rig.window.GetRoot().Captured() == nullptr);
    CHECK_FALSE(removed->Focused());
    CHECK_FALSE(removed->Pressed());
    CHECK_FALSE(removed->Hovered());
    uint64_t next = 0;
    CHECK_FALSE(rig.window.NextTimerDeadline(&next));
    // It may be added again, and starts clean.
    rig.root->Add(std::move(removed));
    CHECK_FALSE(a.Focused());
    CHECK(rig.window.SetFocus(&a));
}

namespace
{

std::vector<uint32_t> Pixels(const Graphics::Surface& surface)
{
    std::vector<uint32_t> pixels;
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            pixels.push_back(surface.PixelAt(x, y));
        }
    }
    return pixels;
}

// Fills its bounds, so a picture shows where it is.
class Painter : public Probe
{
public:
    Painter(std::string name, Log& log, const Rectangle& bounds, Graphics::Color color)
        : Probe(std::move(name), log, bounds), m_color(color)
    {
    }

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext&) override
    {
        canvas.FillRectangle({0, 0, Bounds().width, Bounds().height}, m_color);
    }

private:
    Graphics::Color m_color;
};

uint32_t Surface(const Rig& rig)
{
    return rig.window.GetRoot().GetTheme().surface & Graphics::ColorMask;
}

uint32_t FocusColour(const Rig& rig)
{
    return rig.window.GetRoot().GetTheme().focus & Graphics::ColorMask;
}

uint32_t At(const Rig& rig, int32_t x, int32_t y)
{
    return rig.host.Compose().PixelAt(x, y);
}

int Count(const Rig& rig, uint32_t colour)
{
    int count = 0;
    for (const uint32_t pixel : Pixels(rig.host.Compose()))
    {
        count += pixel == colour ? 1 : 0;
    }
    return count;
}

// The frames so far equal a repaint of everything (I2 with the ring).
void CheckFullRepaint(Rig& rig)
{
    const std::vector<uint32_t> incremental = Pixels(rig.host.Compose());
    rig.window.GetRoot().InvalidateAll();
    rig.Frame();
    CHECK(Pixels(rig.host.Compose()) == incremental);
}

} // namespace

TEST_CASE("ui events the focus ring is drawn by the root around a keyboard focus", "[ui]")
{
    Rig rig;
    Probe& w = rig.Add(*rig.root, "W", {20, 20, 20, 10}, true);
    rig.Frame();
    CHECK(Count(rig, FocusColour(rig)) == 0);

    rig.Tab();
    CHECK(rig.host.TakeFrameReady());
    CHECK(rig.window.RequestOutstanding());
    REQUIRE(rig.window.Focus() == &w);
    rig.window.Frame(0);
    // 3 px beyond the bounds, 2 px wide: x 17 and 18 on the left, 41 and 42 on the right.
    CHECK(At(rig, 17, 25) == FocusColour(rig));
    CHECK(At(rig, 18, 25) == FocusColour(rig));
    CHECK(At(rig, 19, 25) == Surface(rig));
    CHECK(At(rig, 20, 25) == Surface(rig));
    CHECK(At(rig, 41, 25) == FocusColour(rig));
    CHECK(At(rig, 42, 25) == FocusColour(rig));
    CHECK(At(rig, 43, 25) == Surface(rig));
    CHECK(At(rig, 30, 17) == FocusColour(rig));
    CHECK(At(rig, 30, 18) == FocusColour(rig));
    CHECK(At(rig, 30, 19) == Surface(rig));
    CHECK(At(rig, 30, 31) == FocusColour(rig));
    CHECK(At(rig, 30, 32) == FocusColour(rig));
    CHECK(At(rig, 30, 33) == Surface(rig));
    // The ring is damage of its own: exactly the grown bounds.
    CHECK(rig.host.Frames().back() == Graphics::Region(Rectangle{17, 17, 26, 16}));
    CheckFullRepaint(rig);

    // A theme change recolours it.
    rig.window.SetTheme(UI::BaseTheme(UI::ThemeId::Paper));
    rig.Frame();
    CHECK(At(rig, 17, 25) == (UI::BaseTheme(UI::ThemeId::Paper).focus & Graphics::ColorMask));

    // Gone with the focus, and the pixels are the surface's again.
    rig.window.SetFocus(nullptr);
    CHECK(rig.host.TakeFrameReady());
    rig.Frame();
    CHECK(Count(rig, FocusColour(rig)) == 0);
    CheckFullRepaint(rig);
}

TEST_CASE("ui events the ring appears, moves and goes without leaving a pixel behind", "[ui]")
{
    Rig rig;
    Probe& a = rig.Add(*rig.root, "A", {10, 10, 20, 10}, true);
    Probe& b = rig.Add(*rig.root, "B", {50, 40, 20, 10}, true);
    rig.Frame();

    rig.Tab();
    rig.Frame();
    CheckFullRepaint(rig);
    rig.Tab();
    rig.Frame();
    CheckFullRepaint(rig);
    CHECK(At(rig, 47, 45) == FocusColour(rig));
    CHECK(At(rig, 7, 15) == Surface(rig));

    // The focused widget itself moves.
    b.Arrange({55, 60, 20, 10});
    rig.Frame();
    CheckFullRepaint(rig);
    CHECK(At(rig, 47, 45) == Surface(rig));
    CHECK(At(rig, 52, 65) == FocusColour(rig));
    b.Arrange({55, 60, 30, 14});
    rig.Frame();
    CheckFullRepaint(rig);

    rig.Tab(Shift);
    rig.Frame();
    CheckFullRepaint(rig);
    CHECK(At(rig, 52, 65) == Surface(rig));
    CHECK(At(rig, 7, 15) == FocusColour(rig));

    // Hidden: the focus moves and the old ring leaves.
    a.SetVisible(false);
    rig.Frame();
    CheckFullRepaint(rig);
    CHECK(rig.window.Focus() == &b);
    CHECK(At(rig, 7, 15) == Surface(rig));
    // Removed.
    rig.root->Remove(b).reset();
    rig.Frame();
    CHECK(Count(rig, FocusColour(rig)) == 0);
    CheckFullRepaint(rig);

    // The window losing the keyboard hides it, getting it back shows it.
    Probe& c = rig.Add(*rig.root, "C", {10, 10, 20, 10}, true);
    rig.window.SetFocus(&c, UI::FocusSource::Keyboard);
    rig.Frame();
    CHECK(Count(rig, FocusColour(rig)) > 0);
    rig.KeyFocus(false);
    rig.Frame();
    CHECK(Count(rig, FocusColour(rig)) == 0);
    rig.KeyFocus(true);
    rig.Frame();
    CHECK(Count(rig, FocusColour(rig)) > 0);
    CheckFullRepaint(rig);
}

TEST_CASE("ui events a ring is clipped by the ancestors' clips and follows a scroll (I3)",
          "[ui]")
{
    Rig rig;
    Probe& viewport = rig.Add(*rig.root, "viewport", {10, 10, 40, 30});
    Probe& w = rig.Add(viewport, "W", {0, 0, 20, 10}, true);
    rig.Frame();
    rig.window.SetFocus(&w, UI::FocusSource::Keyboard);
    rig.Frame();
    // The ring's left and top (x, y 7 and 8) are outside the viewport: not drawn.
    CHECK(At(rig, 8, 15) == Surface(rig));
    CHECK(At(rig, 20, 8) == Surface(rig));
    CHECK(At(rig, 31, 15) == FocusColour(rig));
    CHECK(At(rig, 32, 15) == FocusColour(rig));
    CHECK(At(rig, 20, 21) == FocusColour(rig));
    CheckFullRepaint(rig);

    // "Scrolled": the widget slides down inside the viewport, then leaves its clip.
    for (const int32_t y : {5, 12, 20, 25, 28, 30, 31, 40, 80})
    {
        w.Arrange({0, y, 20, 10});
        rig.Frame();
        CheckFullRepaint(rig);
        for (int32_t py = 0; py < rig.host.Compose().Height(); ++py)
        {
            for (int32_t px = 0; px < rig.host.Compose().Width(); ++px)
            {
                const bool inside = px >= 10 && px < 50 && py >= 10 && py < 40;
                if (!inside)
                {
                    CHECK(At(rig, px, py) != FocusColour(rig));
                }
            }
        }
    }
    CHECK(Count(rig, FocusColour(rig)) == 0);

    // The viewport itself moves: the ring goes along and its old place is cleaned.
    w.Arrange({0, 0, 20, 10});
    rig.Frame();
    viewport.Arrange({30, 50, 40, 30});
    rig.Frame();
    CheckFullRepaint(rig);
    CHECK(At(rig, 31, 15) == Surface(rig));
    CHECK(At(rig, 51, 55) == FocusColour(rig));
}

TEST_CASE("ui events a widget may do without the ring, and layers cover it", "[ui]")
{
    Rig rig;
    Probe& w = rig.Add(*rig.root, "W", {20, 20, 20, 10}, true);
    w.ring = false;
    rig.window.SetFocus(&w, UI::FocusSource::Keyboard);
    rig.Frame();
    CHECK(Count(rig, FocusColour(rig)) == 0);
    w.ring = true;
    w.Invalidate();
    rig.window.SetFocus(nullptr);
    rig.window.SetFocus(&w, UI::FocusSource::Keyboard);
    rig.Frame();
    CHECK(At(rig, 17, 25) == FocusColour(rig));

    // A layer over the ring paints over it: the ring belongs to the tree that holds the focus.
    const Graphics::Color cover = Graphics::Rgb(1, 2, 3);
    rig.window.AddLayer(std::make_unique<Painter>("cover", rig.log, Rectangle{0, 0, 100, 100}, cover),
                        UI::LayerOptions{});
    rig.Frame();
    CHECK(At(rig, 17, 25) == (cover & Graphics::ColorMask));
    CHECK(Count(rig, FocusColour(rig)) == 0);
    CheckFullRepaint(rig);
}

TEST_CASE("ui events a ring asks for a frame once, and an idle window asks for none (I9)",
          "[ui]")
{
    Rig rig;
    rig.Add(*rig.root, "W", {20, 20, 20, 10}, true);
    rig.Frame();
    const size_t requests = rig.host.RequestCount();
    CHECK_FALSE(rig.window.RequestOutstanding());
    rig.Tab();
    CHECK(rig.host.RequestCount() == requests + 1);
    rig.Tab();
    rig.Tab(Shift);
    CHECK(rig.host.RequestCount() == requests + 1);
    CHECK(rig.Frame());
    CHECK_FALSE(rig.window.RequestOutstanding());
    // Tab with the focus staying put changes nothing, so nothing is asked.
    rig.Tab();
    CHECK(rig.host.RequestCount() == requests + 1);
    CHECK_FALSE(rig.Frame());
}

TEST_CASE("ui events a widget whose focusability changed gives the focus up", "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f1);
    nest.f1.focusable = false;
    nest.f1.FocusableChanged();
    CHECK(rig.FocusName() == "f2");
    CHECK_FALSE(nest.f1.Focused());
    rig.CheckInvariants();
}

TEST_CASE("ui events a key handler that removes itself, its parent, the content or the window "
          "leaves no held key behind",
          "[ui]")
{
    enum class Way
    {
        Self,
        Parent,
        Content,
        Quit,
    };
    for (const Way way : {Way::Self, Way::Parent, Way::Content, Way::Quit})
    {
        for (const bool repeat_first : {false, true})
        {
            Rig rig;
            Nest nest(rig);
            rig.window.SetFocus(&nest.f2);
            nest.f2.take_key = true;
            nest.f2.on_key = [&](const UI::KeyEvent&)
            {
                switch (way)
                {
                case Way::Self:
                    nest.inner.Remove(nest.f2);
                    break;
                case Way::Parent:
                    nest.g1.Remove(nest.inner);
                    break;
                case Way::Content:
                    rig.window.GetRoot().SetContent(std::make_unique<Probe>("fresh", rig.log));
                    break;
                case Way::Quit:
                    rig.window.Quit();
                    break;
                }
            };
            rig.Key(UI::KeySpace, repeat_first ? UI::KeyAction::Repeat : UI::KeyAction::Press);
            // The press went through a dispatch that has ended; the release comes later.
            rig.Key(UI::KeySpace, UI::KeyAction::Release);
            rig.Tap(KeyA);
            rig.Frame();
            CHECK(g.dead_events == 0);
            CHECK(rig.log.With("f2:key:57:release").empty());
            CHECK(g.destroyed_in_handler == 0);
        }
    }
}

TEST_CASE("ui events shortcut and text handlers that remove widgets leave nothing dangling",
          "[ui]")
{
    Rig rig;
    Nest nest(rig);
    rig.window.SetFocus(&nest.f3);
    rig.window.AddShortcut(KeyQ, Control, [&] { nest.g1.Remove(nest.inner); });
    rig.Key(KeyQ, UI::KeyAction::Press, Control);
    rig.Key(KeyQ, UI::KeyAction::Release, Control);
    CHECK(rig.window.Focus() == &nest.f4);

    nest.f4.take_text = true;
    nest.f4.on_text = [&](char32_t) { rig.root->Remove(nest.f4); };
    rig.Key(KeyA);
    rig.Key(KeyA, UI::KeyAction::Release);
    rig.Tab();
    rig.Frame();
    CHECK(g.dead_events == 0);
    CHECK(g.destroyed_in_handler == 0);
    rig.CheckInvariants();
}

#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/surface.h"
#include "user/ui/animation.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/navigation_stack.h"
#include "user/ui/event.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/layout.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyLeftBracket = 26;
constexpr UI::Size WindowSize{300, 200};

struct Page
{
    UI::Widget* root = nullptr;
    UI::PushButton* first = nullptr;
    UI::PushButton* second = nullptr;
    bool* gone = nullptr;
};

class Tracked final : public UI::Box
{
public:
    explicit Tracked(bool* gone) : UI::Box(UI::Box::Direction::Column), m_gone(gone) {}

    ~Tracked() override
    {
        if (m_gone != nullptr)
        {
            *m_gone = true;
        }
    }

private:
    bool* m_gone;
};

std::unique_ptr<UI::Widget> MakePage(const std::string& name, Page* page, bool* gone = nullptr)
{
    auto box = std::make_unique<Tracked>(gone);
    box->SetPadding({8, 8, 8, 8});
    box->SetSpacing(6);
    UI::LayoutParams start;
    start.align = UI::Align::Start;
    auto first = std::make_unique<UI::PushButton>(name + " first");
    auto second = std::make_unique<UI::PushButton>(name + " second");
    first->SetLayout(start);
    second->SetLayout(start);
    page->root = box.get();
    page->first = first.get();
    page->second = second.get();
    page->gone = gone;
    box->Add(std::move(first));
    box->Add(std::move(second));
    return box;
}

class StackRig
{
public:
    explicit StackRig(bool reduce_motion = false, UI::Size size = WindowSize)
        : host(size), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(reduce_motion);
        auto view = std::make_unique<UI::NavigationStack>(window);
        stack = view.get();
        stack->SetRoot("Settings", MakePage("Root", &pages[0]));
        window.GetRoot().SetContent(std::move(view));
        driver.KeyFocus(true);
        driver.Settle();
    }

    void Push(const std::string& title, size_t slot, bool animate = true, bool* gone = nullptr)
    {
        stack->Push(title, MakePage(title, &pages[slot], gone), animate);
    }

    Rectangle ScreenBounds(size_t slot) const
    {
        return pages[slot].root->Parent()->Bounds();
    }

    bool Shown(size_t slot) const
    {
        return pages[slot].root->Active();
    }

    // Moves the clock `ms` on and draws a frame.
    void Step(uint64_t ms)
    {
        driver.Advance(ms);
        driver.Frame();
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::NavigationStack* stack = nullptr;
    Page pages[4];
};

bool HasNode(const StackRig& rig, UI::Role role, const std::string& name)
{
    for (const UI::WalkedNode& entry : UI::WalkTree(rig.window))
    {
        if (entry.node.role == role && entry.node.name == name)
        {
            return true;
        }
    }
    return false;
}

int32_t BarHeight(const StackRig& rig)
{
    return rig.stack->BackButton().Parent()->Bounds().height;
}

} // namespace

TEST_CASE("ui navigation stack: push and pop keep the depth and the titles", "[ui][navstack]")
{
    StackRig rig(true);
    std::vector<size_t> changed;
    rig.stack->SetOnChanged([&](size_t depth) { changed.push_back(depth); });
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.stack->TopTitle() == "Settings");
    CHECK_FALSE(rig.stack->BackButton().Visible());
    CHECK_FALSE(rig.stack->Pop());
    CHECK_FALSE(rig.stack->PopToRoot());
    CHECK(changed.empty());

    rig.Push("Network", 1);
    rig.Push("Wi-Fi", 2);
    rig.driver.Settle();
    CHECK(rig.stack->Depth() == 3);
    CHECK(rig.stack->TopTitle() == "Wi-Fi");
    CHECK(rig.stack->TitleAt(0) == "Settings");
    CHECK(rig.stack->TitleAt(1) == "Network");
    CHECK(rig.stack->TitleAt(3).empty());
    CHECK(rig.stack->TitleLabel().Text() == "Wi-Fi");
    CHECK(rig.stack->BackButton().Visible());
    CHECK(rig.stack->BackButton().Text() == "Network");
    CHECK(rig.stack->TopScreen() == rig.pages[2].root);

    CHECK(rig.stack->Pop());
    rig.driver.Settle();
    CHECK(rig.stack->Depth() == 2);
    CHECK(rig.stack->TopTitle() == "Network");
    CHECK(rig.stack->BackButton().Text() == "Settings");
    CHECK(rig.stack->PopToRoot());
    rig.driver.Settle();
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.stack->TopTitle() == "Settings");
    CHECK_FALSE(rig.stack->BackButton().Visible());
    CHECK(changed == std::vector<size_t>{2, 3, 2, 1});
}

TEST_CASE("ui navigation stack: PopToRoot drops every screen between", "[ui][navstack]")
{
    StackRig rig(true);
    bool gone[3] = {false, false, false};
    rig.Push("A", 1, true, &gone[0]);
    rig.Push("B", 2, true, &gone[1]);
    rig.Push("C", 3, true, &gone[2]);
    rig.driver.Settle();
    CHECK(rig.stack->Depth() == 4);
    CHECK(rig.stack->PopToRoot());
    rig.driver.Settle();
    CHECK(gone[0]);
    CHECK(gone[1]);
    CHECK(gone[2]);
    CHECK(rig.Shown(0));
}

TEST_CASE("ui navigation stack: only the top screen is shown, laid out and in the focus order",
          "[ui][navstack]")
{
    StackRig rig(true);
    rig.Push("Network", 1);
    rig.driver.Settle();
    CHECK(rig.Shown(1));
    CHECK_FALSE(rig.Shown(0));
    const Rectangle area = rig.ScreenBounds(1);
    CHECK(area.x == 0);
    CHECK(area.y == BarHeight(rig));
    CHECK(area.width == WindowSize.width);
    CHECK(area.height == WindowSize.height - BarHeight(rig));

    std::vector<UI::Widget*> order;
    for (int step = 0; step < 6; ++step)
    {
        rig.driver.Tap(UI::KeyTab);
        order.push_back(rig.window.Focus());
    }
    for (UI::Widget* focus : order)
    {
        CHECK(focus != rig.pages[0].first);
        CHECK(focus != rig.pages[0].second);
    }
    CHECK(order[0] == rig.pages[1].second);
    CHECK(order[1] == &rig.stack->BackButton());
    CHECK(order[2] == rig.pages[1].first);
}

TEST_CASE("ui navigation stack: the back button names the previous screen and the bar the title",
          "[ui][navstack]")
{
    StackRig rig(true);
    CHECK(HasNode(rig, UI::Role::Heading, "Settings"));
    CHECK_FALSE(HasNode(rig, UI::Role::Button, "Back to Settings"));
    rig.Push("Network", 1);
    rig.Push("Wi-Fi", 2);
    rig.driver.Settle();
    CHECK(HasNode(rig, UI::Role::Heading, "Wi-Fi"));
    CHECK_FALSE(HasNode(rig, UI::Role::Heading, "Network"));
    CHECK(HasNode(rig, UI::Role::Button, "Back to Network"));
    CHECK(HasNode(rig, UI::Role::Pane, "Wi-Fi"));
    CHECK(rig.stack->BackButton().Label() == "Back to Network");
    CHECK(HasNode(rig, UI::Role::Button, "Wi-Fi first"));
    CHECK_FALSE(HasNode(rig, UI::Role::Button, "Root first"));

    const Rectangle bar = rig.stack->BackButton().Parent()->Bounds();
    const Rectangle title = rig.stack->TitleLabel().Bounds();
    CHECK(std::abs((title.x + title.width / 2) - bar.width / 2) <= 1);
}

TEST_CASE("ui navigation stack: the back button pops", "[ui][navstack]")
{
    StackRig rig(true);
    rig.Push("Network", 1);
    rig.driver.Settle();
    const Rectangle back = rig.stack->BackButton().Bounds();
    const Rectangle bar = rig.stack->BackButton().Parent()->Bounds();
    rig.driver.Click(bar.x + back.x + back.width / 2, bar.y + back.y + back.height / 2);
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.Shown(0));
}

TEST_CASE("ui navigation stack: a push slides in from the right while the old screen moves left "
          "and fades",
          "[ui][navstack]")
{
    StackRig rig;
    const int32_t width = WindowSize.width;
    rig.Push("Network", 1);
    CHECK(rig.stack->Sliding());
    rig.driver.Frame();
    // t = 0: the new screen is just off the right edge, the old one has not moved.
    CHECK(rig.ScreenBounds(1).x == width);
    CHECK(rig.ScreenBounds(0).x == 0);
    CHECK(rig.Shown(0));
    CHECK(rig.Shown(1));

    rig.Step(120);
    const int32_t eased = UI::Ease(500, UI::StandardEasing());
    const int32_t over = (width * (1000 - eased) + 500) / 1000;
    const int32_t under =
        -((width * UI::NavigationStack::UnderShiftMilli * eased + 500000) / 1000000);
    CHECK(std::abs(rig.ScreenBounds(1).x - over) <= 1);
    CHECK(std::abs(rig.ScreenBounds(0).x - under) <= 1);
    CHECK(rig.ScreenBounds(1).x > 0);
    CHECK(rig.ScreenBounds(1).x < width);
    CHECK(rig.ScreenBounds(0).x < 0);
    CHECK(rig.ScreenBounds(0).x > -width * 3 / 10);
    CHECK(rig.stack->Sliding());

    rig.Step(120);
    CHECK_FALSE(rig.stack->Sliding());
    CHECK(rig.ScreenBounds(1).x == 0);
    CHECK_FALSE(rig.Shown(0));
    CHECK(rig.Shown(1));
    CHECK(rig.window.Focus() == rig.pages[1].first);
}

TEST_CASE("ui navigation stack: a pop is the reverse and the stack owns the screen until it ends",
          "[ui][navstack]")
{
    StackRig rig;
    const int32_t width = WindowSize.width;
    bool gone = false;
    rig.Push("Network", 1, false, &gone);
    rig.driver.Settle();
    CHECK_FALSE(rig.stack->Sliding());
    REQUIRE(rig.stack->Pop());
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.stack->Sliding());
    rig.driver.Frame();
    CHECK(rig.ScreenBounds(1).x == 0);
    CHECK(rig.ScreenBounds(0).x == -width * 3 / 10);
    CHECK_FALSE(gone);

    rig.Step(120);
    CHECK(rig.ScreenBounds(1).x > 0);
    CHECK(rig.ScreenBounds(1).x < width);
    CHECK(rig.ScreenBounds(0).x < 0);
    CHECK(rig.ScreenBounds(0).x > -width * 3 / 10);
    CHECK_FALSE(gone);
    CHECK(rig.Shown(1));

    rig.Step(120);
    CHECK_FALSE(rig.stack->Sliding());
    CHECK(gone);
    CHECK(rig.ScreenBounds(0).x == 0);
    CHECK(rig.Shown(0));
}

TEST_CASE("ui navigation stack: a push or pop in the middle of a slide ends that slide first",
          "[ui][navstack]")
{
    StackRig rig;
    bool gone = false;
    rig.Push("Network", 1, true, &gone);
    rig.driver.Frame();
    rig.Step(60);
    rig.Push("Wi-Fi", 2);
    rig.driver.Frame();
    CHECK(rig.stack->Depth() == 3);
    CHECK_FALSE(rig.Shown(0));
    CHECK(rig.ScreenBounds(1).x == 0);
    CHECK(rig.ScreenBounds(2).x == WindowSize.width);
    rig.Step(240);
    CHECK_FALSE(rig.stack->Sliding());
    CHECK_FALSE(gone);
    CHECK(rig.stack->Pop());
    rig.driver.Frame();
    CHECK(rig.stack->Pop());
    rig.driver.Frame();
    rig.Step(240);
    CHECK(gone);
    CHECK(rig.Shown(0));
    CHECK(rig.stack->Depth() == 1);
}

TEST_CASE("ui navigation stack: no slide with reduce-motion, with animations off, or when asked",
          "[ui][navstack]")
{
    {
        StackRig rig(true);
        bool gone = false;
        rig.Push("Network", 1, true, &gone);
        CHECK_FALSE(rig.stack->Sliding());
        rig.driver.Settle();
        CHECK(rig.ScreenBounds(1).x == 0);
        CHECK_FALSE(rig.Shown(0));
        CHECK(rig.stack->Pop());
        CHECK_FALSE(rig.stack->Sliding());
        CHECK(gone);
        rig.driver.Settle();
        CHECK(rig.ScreenBounds(0).x == 0);
    }
    {
        StackRig rig;
        rig.stack->SetAnimated(false);
        CHECK_FALSE(rig.stack->Animated());
        rig.Push("Network", 1);
        CHECK_FALSE(rig.stack->Sliding());
        rig.driver.Settle();
        CHECK_FALSE(rig.Shown(0));
        rig.stack->SetAnimated(true);
        CHECK(rig.stack->Pop(false));
        CHECK_FALSE(rig.stack->Sliding());
    }
    {
        StackRig rig;
        rig.Push("Network", 1, false);
        CHECK_FALSE(rig.stack->Sliding());
    }
}

TEST_CASE(
    "ui navigation stack: Escape and Super+Left-bracket pop above the root and are left at it",
    "[ui][navstack]")
{
    StackRig rig(true);
    CHECK_FALSE(rig.stack->OnKey({UI::KeyEscape, UI::KeyAction::Press, 0}));
    CHECK_FALSE(
        rig.stack->OnKey({KeyLeftBracket, UI::KeyAction::Press, UI::Mask(UI::Modifier::Super)}));
    rig.driver.Tap(UI::KeyEscape);
    CHECK(rig.stack->Depth() == 1);

    rig.Push("Network", 1);
    rig.Push("Wi-Fi", 2);
    rig.driver.Settle();
    rig.driver.Tap(UI::KeyEscape);
    CHECK(rig.stack->Depth() == 2);
    rig.driver.Tap(KeyLeftBracket, UI::Mask(UI::Modifier::Super));
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.Shown(0));

    rig.Push("Network", 1);
    rig.driver.Settle();
    // Other chords and the bare bracket do nothing.
    rig.driver.Tap(KeyLeftBracket);
    rig.driver.Tap(UI::KeyEscape, UI::Mask(UI::Modifier::Shift));
    rig.driver.Tap(KeyLeftBracket, UI::Mask(UI::Modifier::Control));
    CHECK(rig.stack->Depth() == 2);
    // The key repeating takes no second pop.
    rig.driver.Key(UI::KeyEscape, UI::KeyAction::Press);
    rig.driver.Key(UI::KeyEscape, UI::KeyAction::Repeat);
    rig.driver.Key(UI::KeyEscape, UI::KeyAction::Release);
    CHECK(rig.stack->Depth() == 1);
}

TEST_CASE("ui navigation stack: the mouse back button pops above the root and is left at it",
          "[ui][navstack]")
{
    StackRig rig(true);
    const auto back_button = [&rig](bool pressed)
    {
        UI::HostEvent event =
            Driver::Pointer(UI::HostEventKind::PointerButton, WindowSize.width / 2, 150);
        event.button = UI::Button::Back;
        event.pressed = pressed;
        rig.driver.Send(event);
    };
    back_button(true);
    back_button(false);
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.Shown(0));

    rig.Push("Network", 1);
    rig.Push("Wi-Fi", 2);
    rig.driver.Settle();
    back_button(true);
    CHECK(rig.stack->Depth() == 2);
    back_button(false);
    CHECK(rig.stack->Depth() == 2);
    CHECK(rig.Shown(1));
    // A left click on the page does not pop.
    rig.driver.Click(WindowSize.width / 2, 150);
    CHECK(rig.stack->Depth() == 2);
    back_button(true);
    back_button(false);
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.Shown(0));
}

TEST_CASE("ui navigation stack: the back menu item is enabled above the root and pops",
          "[ui][navstack]")
{
    StackRig rig(true);
    UI::MenuBarModel menus;
    UI::MenuModel* menu = menus.AddMenu("Go");
    REQUIRE(menu != nullptr);
    const UI::MenuItem& item = rig.stack->AddBackMenuItem(*menu);
    CHECK(item.text == "Back");
    CHECK(item.shortcut == "Super+[");
    CHECK_FALSE(item.enabled);
    CHECK_FALSE(menus.Choose(menus.IdOf(0, 0)));
    CHECK(rig.stack->Depth() == 1);

    rig.Push("Network", 1);
    rig.Push("Wi-Fi", 2);
    rig.driver.Settle();
    UI::MenuBarModel again;
    UI::MenuModel* second = again.AddMenu("Go");
    REQUIRE(second != nullptr);
    CHECK(rig.stack->AddBackMenuItem(*second, "Previous").enabled);
    uint32_t flags = 0;
    const uint32_t id = again.IdOf(0, 0);
    REQUIRE(id != 0);
    REQUIRE(again.FlagsOf(id, &flags));
    CHECK((flags & FeatherOS::Desktop::Wire::MenuEnabled) != 0);
    CHECK(again.Choose(id));
    CHECK(rig.stack->Depth() == 2);
    CHECK(again.Choose(id));
    CHECK(rig.stack->Depth() == 1);
    // A row built at depth 3 and chosen at the root pops nothing.
    CHECK(again.Choose(id));
    CHECK(rig.stack->Depth() == 1);
}

TEST_CASE("ui navigation stack: a push focuses the first control, a pop the one that pushed",
          "[ui][navstack]")
{
    StackRig rig(true);
    REQUIRE(rig.window.SetFocus(rig.pages[0].second));
    rig.Push("Network", 1);
    rig.driver.Settle();
    CHECK(rig.window.Focus() == rig.pages[1].first);
    REQUIRE(rig.window.SetFocus(rig.pages[1].second));
    rig.Push("Wi-Fi", 2);
    rig.driver.Settle();
    CHECK(rig.window.Focus() == rig.pages[2].first);

    rig.stack->Pop();
    rig.driver.Settle();
    CHECK(rig.window.Focus() == rig.pages[1].second);
    rig.stack->Pop();
    rig.driver.Settle();
    CHECK(rig.window.Focus() == rig.pages[0].second);
}

TEST_CASE("ui navigation stack: a pop falls back to the first control when the pusher is gone",
          "[ui][navstack]")
{
    StackRig rig(true);
    REQUIRE(rig.window.SetFocus(rig.pages[0].second));
    rig.Push("Network", 1);
    rig.driver.Settle();
    rig.pages[0].root->Remove(*rig.pages[0].second);
    rig.driver.Settle();
    rig.stack->Pop();
    rig.driver.Settle();
    CHECK(rig.window.Focus() == rig.pages[0].first);
}

TEST_CASE("ui navigation stack: a screen without controls leaves the focus on the back button",
          "[ui][navstack]")
{
    StackRig rig(true);
    rig.stack->Push("Empty", std::make_unique<UI::Label>("Nothing here"));
    rig.driver.Settle();
    CHECK(rig.window.Focus() == &rig.stack->BackButton());
}

TEST_CASE("ui navigation stack: the focus after a slide stays where the push put it",
          "[ui][navstack]")
{
    StackRig rig;
    rig.Push("Network", 1);
    rig.driver.Frame();
    rig.Step(240);
    CHECK(rig.window.Focus() == rig.pages[1].first);
    rig.stack->Pop();
    rig.driver.Frame();
    CHECK(rig.window.Focus() == rig.pages[0].first);
    rig.Step(240);
    CHECK(rig.window.Focus() == rig.pages[0].first);
}

TEST_CASE("ui navigation stack: SetRoot replaces every screen and never calls back",
          "[ui][navstack]")
{
    StackRig rig(true);
    bool gone = false;
    rig.Push("Network", 1, true, &gone);
    rig.driver.Settle();
    size_t calls = 0;
    rig.stack->SetOnChanged([&](size_t) { ++calls; });
    rig.stack->SetRoot("Home", MakePage("Home", &rig.pages[3]));
    rig.driver.Settle();
    CHECK(gone);
    CHECK(rig.stack->Depth() == 1);
    CHECK(rig.stack->TopTitle() == "Home");
    CHECK(rig.stack->TitleLabel().Text() == "Home");
    CHECK_FALSE(rig.stack->BackButton().Visible());
    CHECK(calls == 0);
}

TEST_CASE("ui navigation stack: a long back title is cut and the title stays centred",
          "[ui][navstack]")
{
    StackRig rig(true, {200, 120});
    rig.stack->SetRoot("A very long name for the first screen of the stack",
                       MakePage("Root", &rig.pages[0]));
    rig.stack->Push("Next", MakePage("Next", &rig.pages[1]));
    rig.driver.Settle();
    const Rectangle bar = rig.stack->BackButton().Parent()->Bounds();
    const Rectangle back = rig.stack->BackButton().Bounds();
    const Rectangle title = rig.stack->TitleLabel().Bounds();
    CHECK(back.width <= bar.width / 3);
    CHECK(title.x >= back.x + back.width);
    CHECK(std::abs((title.x + title.width / 2) - bar.width / 2) <= 1);
}

TEST_CASE("ui navigation stack: the stack measures as the bar over the largest screen",
          "[ui][navstack]")
{
    StackRig rig(true);
    const UI::Size before = rig.stack->Measure(UI::Unbounded);
    rig.stack->Push("Network", std::make_unique<UI::Label>(std::string(120, 'x')));
    const UI::Size after = rig.stack->Measure(UI::Unbounded);
    CHECK(after.width > before.width);
    rig.stack->Pop();
    CHECK(rig.stack->Measure(UI::Unbounded).width == before.width);
}

namespace
{

constexpr uint32_t NavigationPins[UI::ThemeCount] = {
    0x005143ee, 0x6a931240, 0x1c5a85b9, 0x0fe3d157, 0x7493bf20, 0x9d58c458, 0x822487bf, 0x3ebc89e7};

UITest::SheetCell NavigationCell(const std::string& name, UI::Size size, int step)
{
    return {name, size, [step](Driver& driver)
            {
                REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
                auto stack = std::make_unique<UI::NavigationStack>(driver.window);
                UI::NavigationStack* raw = stack.get();
                Page root;
                Page next;
                raw->SetRoot("Settings", MakePage("Root", &root));
                driver.window.GetRoot().SetContent(std::move(stack));
                driver.Settle();
                if (step >= 1)
                {
                    raw->Push("Network", MakePage("Network", &next), step == 2);
                    driver.Frame();
                }
                if (step == 2)
                {
                    driver.Advance(120);
                    driver.Frame();
                }
                if (step == 3)
                {
                    driver.window.SetFocus(&raw->BackButton(), UI::FocusSource::Keyboard);
                }
            }};
}

} // namespace

TEST_CASE("ui navigation stack sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("navigation-stack", NavigationPins,
                        {NavigationCell("root", {320, 120}, 0),
                         NavigationCell("pushed", {320, 120}, 1),
                         NavigationCell("sliding, half way", {320, 120}, 2),
                         NavigationCell("back button focused", {320, 120}, 3)},
                        2);
}

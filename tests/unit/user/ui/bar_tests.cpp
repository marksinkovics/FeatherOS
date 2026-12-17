#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/bottombar.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/slider.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/toolbar.h"
#include "user/ui/keymap.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyTab = 15;

Rectangle Absolute(const UI::Widget& widget)
{
    Rectangle area = widget.Bounds();
    for (const UI::Widget* parent = widget.Parent(); parent != nullptr; parent = parent->Parent())
    {
        area.x += parent->Bounds().x;
        area.y += parent->Bounds().y;
    }
    return area;
}

class BarRig
{
public:
    explicit BarRig(int32_t scale = 1000, int32_t width = 900)
        : host({width, 120}), window(host), driver(host, window)
    {
        window.GetRoot().SetScale(scale);
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    }

    UI::Widget& Show(std::unique_ptr<UI::Widget> bar)
    {
        UI::Widget& shown = column->Add(std::move(bar));
        window.GetRoot().SetContent(std::move(column));
        driver.KeyFocus(true);
        driver.Settle();
        return shown;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    std::unique_ptr<UI::Box> column;
};

struct Parts
{
    UI::Toolbar* bar = nullptr;
    UI::Widget* back = nullptr;
    UI::Widget* forward = nullptr;
    UI::Widget* up = nullptr;
    UI::Widget* path = nullptr;
    UI::Widget* more = nullptr;
};

Parts Build(BarRig& rig)
{
    Parts parts;
    auto bar = std::make_unique<UI::Toolbar>();
    parts.bar = bar.get();
    parts.back = &bar->AddLeading(std::make_unique<UI::PushButton>("Back"));
    parts.forward = &bar->AddLeading(std::make_unique<UI::PushButton>("Forward"));
    parts.up = &bar->AddLeading(std::make_unique<UI::PushButton>("Up"));
    auto path = std::make_unique<UI::TextField>(rig.window);
    path->SetLabel("Path");
    parts.path = &bar->SetMiddle(std::move(path));
    parts.more = &bar->AddTrailing(std::make_unique<UI::PushButton>("More"));
    rig.Show(std::move(bar));
    return parts;
}

std::vector<std::string> FocusOrder(BarRig& rig, size_t stops)
{
    std::vector<std::string> names;
    for (size_t index = 0; index < stops; ++index)
    {
        rig.driver.Tap(KeyTab);
        names.push_back(rig.window.Focus() != nullptr ? rig.window.Focus()->Label() : "");
    }
    return names;
}

} // namespace

TEST_CASE("ui toolbar: slots pack left and right and the middle fills, at every scale",
          "[ui][bar]")
{
    for (const int32_t scale : {1000, 1250, 1500, 2000})
    {
        INFO("scale " << scale);
        BarRig rig(scale);
        const Parts parts = Build(rig);
        const int32_t pad = parts.bar->Px(UI::ControlBar::Padding);
        const int32_t gap = parts.bar->Px(UI::ControlBar::Gap);
        const Rectangle bar = Absolute(*parts.bar);
        const Rectangle back = Absolute(*parts.back);
        const Rectangle forward = Absolute(*parts.forward);
        const Rectangle up = Absolute(*parts.up);
        const Rectangle path = Absolute(*parts.path);
        const Rectangle more = Absolute(*parts.more);
        CHECK(bar.width == 900);
        CHECK(bar.height == parts.bar->Px(UI::ControlHeight) + 2 * pad);
        CHECK(back.x == bar.x + pad);
        CHECK(forward.x == back.x + back.width + gap);
        CHECK(up.x == forward.x + forward.width + gap);
        CHECK(path.x == up.x + up.width + gap);
        CHECK(more.x + more.width == bar.x + bar.width - pad);
        CHECK(path.x + path.width + gap == more.x);
        for (const Rectangle& area : {back, forward, up, path, more})
        {
            CHECK(area.y >= bar.y + pad);
            CHECK(area.y + area.height <= bar.y + bar.height - pad);
            CHECK((area.y - bar.y) + area.height / 2 == bar.height / 2);
        }
    }
}

TEST_CASE("ui toolbar: the hairline is on the bottom edge and the bottom bar's on the top",
          "[ui][bar]")
{
    BarRig below;
    const Parts parts = Build(below);
    const Graphics::Surface& picture = below.host.Compose();
    const Rectangle bar = Absolute(*parts.bar);
    const int32_t x = 1;
    const uint32_t body = picture.PixelAt(x, bar.y + bar.height / 2);
    CHECK(picture.PixelAt(x, bar.y + bar.height - 1) != body);
    CHECK(picture.PixelAt(x, bar.y) == body);

    BarRig above;
    auto bottom = std::make_unique<UI::Bottombar>();
    bottom->SetMiddle(std::make_unique<UI::Label>("12 items"));
    UI::Widget& shown = above.Show(std::move(bottom));
    const Graphics::Surface& other = above.host.Compose();
    const Rectangle area = Absolute(shown);
    const uint32_t plain = other.PixelAt(x, area.y + area.height / 2);
    CHECK(other.PixelAt(x, area.y) != plain);
    CHECK(other.PixelAt(x, area.y + area.height - 1) == plain);
}

TEST_CASE("ui bar: a hidden child takes no space, no focus and no node", "[ui][bar]")
{
    BarRig rig;
    const Parts parts = Build(rig);
    const Rectangle before = Absolute(*parts.up);
    const int32_t gap = parts.bar->Px(UI::ControlBar::Gap);
    const Rectangle forward = Absolute(*parts.forward);

    CHECK(parts.bar->SetChildVisible(*parts.forward, false));
    rig.driver.Settle();
    CHECK(Absolute(*parts.up).x == Absolute(*parts.back).x + Absolute(*parts.back).width + gap);
    CHECK(Absolute(*parts.up).x < before.x);
    CHECK(Absolute(*parts.path).width > 0);
    CHECK(FocusOrder(rig, 4) ==
          std::vector<std::string>{"Back", "Up", "Path", "More"});
    bool seen = false;
    for (const UI::WalkedNode& entry : UI::WalkTree(rig.window))
    {
        seen = seen || entry.node.name == "Forward";
    }
    CHECK_FALSE(seen);

    CHECK(parts.bar->SetChildVisible(*parts.forward, true));
    rig.driver.Settle();
    CHECK(Absolute(*parts.forward).x == forward.x);
    CHECK(Absolute(*parts.up).x == before.x);

    UI::PushButton stray("Stray");
    CHECK_FALSE(parts.bar->SetChildVisible(stray, false));
}

TEST_CASE("ui bar: an empty or hidden slot leaves no gap", "[ui][bar]")
{
    BarRig rig;
    const Parts parts = Build(rig);
    const int32_t pad = parts.bar->Px(UI::ControlBar::Padding);
    for (UI::Widget* leading : {parts.back, parts.forward, parts.up})
    {
        parts.bar->SetChildVisible(*leading, false);
    }
    parts.bar->SetChildVisible(*parts.more, false);
    rig.driver.Settle();
    const Rectangle bar = Absolute(*parts.bar);
    const Rectangle path = Absolute(*parts.path);
    CHECK(path.x == bar.x + pad);
    CHECK(path.x + path.width == bar.x + bar.width - pad);
}

TEST_CASE("ui bar: a narrow bar cuts the slots and shrinks the middle to nothing", "[ui][bar]")
{
    BarRig rig(1000, 120);
    const Parts parts = Build(rig);
    const Rectangle bar = Absolute(*parts.bar);
    const Rectangle path = Absolute(*parts.path);
    CHECK(path.width == 0);
    for (const UI::Widget* child : {parts.back, parts.more})
    {
        const Rectangle slot = Absolute(*child->Parent());
        CHECK(slot.x >= bar.x);
        CHECK(slot.x + slot.width <= bar.x + bar.width);
    }
    CHECK(parts.bar->Measure(UI::Unbounded).width > 120);
    CHECK(parts.bar->Measure(60).width == 60);
}

TEST_CASE("ui bar: focus runs leading, middle, trailing whatever the order of the calls",
          "[ui][bar]")
{
    BarRig rig;
    auto bar = std::make_unique<UI::Toolbar>();
    bar->AddTrailing(std::make_unique<UI::PushButton>("Last"));
    auto field = std::make_unique<UI::TextField>(rig.window);
    field->SetLabel("Middle");
    bar->SetMiddle(std::move(field));
    bar->AddLeading(std::make_unique<UI::PushButton>("First"));
    bar->AddLeading(std::make_unique<UI::PushButton>("Second"));
    rig.Show(std::move(bar));
    CHECK(FocusOrder(rig, 5) ==
          std::vector<std::string>{"First", "Second", "Middle", "Last", "First"});
}

TEST_CASE("ui bar: a reader sees a group with the children in it and no slots", "[ui][bar]")
{
    BarRig rig;
    const Parts parts = Build(rig);
    std::vector<std::string> inside;
    size_t depth = 0;
    for (const UI::WalkedNode& entry : UI::WalkTree(rig.window))
    {
        if (entry.node.role == UI::Role::Group && entry.node.name == "Toolbar")
        {
            depth = entry.depth;
            continue;
        }
        if (depth != 0 && entry.depth == depth + 1)
        {
            inside.emplace_back(entry.node.name);
        }
    }
    CHECK(depth != 0);
    CHECK(inside == std::vector<std::string>{"Back", "Forward", "Up", "Path", "More"});
    CHECK(parts.bar->GetRole() == UI::Role::Group);
}

TEST_CASE("ui bar: the middle child is replaced and a tall child makes the bar taller",
          "[ui][bar]")
{
    BarRig rig(2000);
    auto bottom = std::make_unique<UI::Bottombar>();
    UI::Bottombar* raw = bottom.get();
    UI::Widget& first = bottom->SetMiddle(std::make_unique<UI::Label>("12 items"));
    rig.Show(std::move(bottom));
    CHECK(raw->Middle() == &first);
    const int32_t plain = raw->Bounds().height;
    CHECK(plain == raw->Px(UI::ControlHeight) + 2 * raw->Px(UI::ControlBar::Padding));

    UI::Widget& second = raw->SetMiddle(
        std::make_unique<UI::Label>("Large", UI::TypeRole::Title));
    rig.driver.Settle();
    CHECK(raw->Middle() == &second);
    CHECK(raw->Bounds().height >= Absolute(second).height + 2 * raw->Px(UI::ControlBar::Padding));
    CHECK(raw->Bounds().height >= plain);
}

namespace
{

constexpr uint32_t BarPins[UI::ThemeCount] = {
    0x66deabf9, 0x1e53c92a, 0x5be6458e, 0x8b13f18e, 0x58b06122, 0xd8626d38, 0x8b835d41, 0xdf1de1fc};

UITest::SheetCell ToolbarCell(const std::string& name, bool hide, bool focus)
{
    return {name, {360, 44}, [hide, focus](Driver& driver)
            {
                REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
                auto bar = std::make_unique<UI::Toolbar>();
                UI::Widget& back = bar->AddLeading(std::make_unique<UI::PushButton>("Back"));
                UI::Widget& forward =
                    bar->AddLeading(std::make_unique<UI::PushButton>("Forward"));
                bar->AddLeading(std::make_unique<UI::PushButton>("Up"));
                auto path = std::make_unique<UI::TextField>(driver.window);
                path->SetLabel("Path");
                bar->SetMiddle(std::move(path));
                bar->AddTrailing(std::make_unique<UI::PushButton>("More"));
                if (hide)
                {
                    bar->SetChildVisible(forward, false);
                }
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->Add(std::move(bar));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                if (focus)
                {
                    driver.window.SetFocus(&back, UI::FocusSource::Keyboard);
                }
            }};
}

UITest::SheetCell BottombarCell(const std::string& name, bool slider)
{
    return {name, {360, 44}, [slider](Driver& driver)
            {
                REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
                auto bar = std::make_unique<UI::Bottombar>();
                bar->SetMiddle(std::make_unique<UI::Label>("3 of 12 selected", UI::TypeRole::Body,
                                                           UI::Tone::Muted));
                if (slider)
                {
                    auto size = std::make_unique<UI::Slider>();
                    size->SetRange(0, 100);
                    size->SetValue(40);
                    bar->AddTrailing(std::move(size));
                }
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->Add(std::move(bar));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
            }};
}

} // namespace

TEST_CASE("ui toolbar and bottom bar sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("bars", BarPins,
                        {ToolbarCell("toolbar", false, false),
                         ToolbarCell("toolbar, forward hidden, back focused", true, true),
                         BottombarCell("bottom bar", false), BottombarCell("bottom bar, slider", true)},
                        1);
}

#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/canvas.h"
#include "user/graphics/surface.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/progress.h"
#include "user/ui/controls/segmented.h"
#include "user/ui/controls/simple.h"
#include "user/ui/controls/slider.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/fade.h"
#include "user/ui/fonts.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using Graphics::Rectangle;
using UITest::Driver;

namespace
{

constexpr int32_t Margin = 12;
constexpr uint16_t KeyKeypadEnter = 96;

uint32_t Rgb(Graphics::Color color)
{
    return color & Graphics::ColorMask;
}

std::string Describe(const Rectangle& rectangle)
{
    return std::to_string(rectangle.x) + "," + std::to_string(rectangle.y) + " " +
           std::to_string(rectangle.width) + "x" + std::to_string(rectangle.height);
}

void LoadTestArt()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

UI::LayoutParams Start()
{
    UI::LayoutParams params;
    params.align = UI::Align::Start;
    return params;
}

// One window holding a column of controls, each at its natural size from the top-left.
class Rig
{
public:
    explicit Rig(UI::Size size = {220, 60}, UI::ThemeId theme_id = UI::ThemeId::Dusk)
        : host(size), window(host), driver(host, window), theme(UI::BaseTheme(theme_id))
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({Margin, Margin, Margin, Margin});
        column->SetSpacing(10);
        box = column.get();
        window.GetRoot().SetContent(std::move(column));
    }

    template <typename T> T& Add(std::unique_ptr<T> widget, bool natural = true)
    {
        T& reference = *widget;
        if (natural)
        {
            widget->SetLayout(Start());
        }
        box->Add(std::move(widget));
        driver.Settle();
        return reference;
    }

    UI::PushButton& Button(const std::string& text, UI::ButtonKind kind = UI::ButtonKind::Default)
    {
        return Add(std::make_unique<UI::PushButton>(text, kind));
    }

    uint32_t Pixel(int32_t x, int32_t y) const
    {
        return Rgb(host.Compose().PixelAt(x, y));
    }

    UI::Point Center(const UI::Widget& widget) const
    {
        const Rectangle bounds = widget.Bounds();
        return {bounds.x + bounds.width / 2, bounds.y + 13};
    }

    void Hover(const UI::Widget& widget)
    {
        const UI::Point point = Center(widget);
        driver.Enter(point.x, point.y);
        driver.Move(point.x, point.y);
        driver.Settle();
    }

    int32_t Border() const
    {
        return theme.family == UI::Family::HighContrast ? UI::ContrastBorderWidth : 1;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::Box* box = nullptr;
};

int32_t Channel(uint32_t color, int shift)
{
    return static_cast<int32_t>((color >> shift) & 0xFF);
}

int32_t Brightened(int32_t channel)
{
    return std::min(255, (channel * 107 + 50) / 100);
}

uint32_t BrightenedColor(uint32_t color)
{
    return static_cast<uint32_t>(Brightened(Channel(color, 16)) << 16 |
                                 Brightened(Channel(color, 8)) << 8 |
                                 Brightened(Channel(color, 0)));
}

void ExpectNear(uint32_t actual, uint32_t expected, int32_t tolerance)
{
    for (const int shift : {0, 8, 16})
    {
        CHECK(std::abs(Channel(actual, shift) - Channel(expected, shift)) <= tolerance);
    }
}

// The theme's colour at 45% over `surface`, as a disabled control shows it (premultiplied, so a
// colour or two of rounding).
uint32_t Faded45(uint32_t color, uint32_t surface)
{
    uint32_t result = 0;
    for (const int shift : {0, 8, 16})
    {
        const int32_t back = Channel(surface, shift);
        const int32_t value = back + (Channel(color, shift) - back) * 115 / 255;
        result |= static_cast<uint32_t>(value) << shift;
    }
    return result;
}

struct Expected
{
    uint32_t fill;
    uint32_t border;
    uint32_t text;
};

// Design 1.6, restated from the table; a missing fill or border is the surface.
Expected ExpectedLook(const UI::Theme& theme, UI::ButtonKind kind, bool hovered, bool pressed)
{
    const uint32_t surface = Rgb(theme.surface);
    // Design 1.6.1: in high contrast `line` is `text`, so the highlight is `text` under `surface`.
    const bool contrast = theme.family == UI::Family::HighContrast;
    const uint32_t highlight = contrast ? Rgb(theme.text) : Rgb(theme.line);
    const uint32_t on_highlight = contrast ? surface : Rgb(theme.text);
    switch (kind)
    {
    case UI::ButtonKind::Primary:
        if (hovered)
        {
            return {BrightenedColor(Rgb(theme.accent)), BrightenedColor(Rgb(theme.accent)),
                    BrightenedColor(Rgb(theme.on_accent))};
        }
        return {Rgb(theme.accent), Rgb(theme.accent), Rgb(theme.on_accent)};
    case UI::ButtonKind::Quiet:
        // The hover fill runs under the invisible border.
        return {hovered ? highlight : surface, hovered ? highlight : surface,
                hovered ? on_highlight : Rgb(theme.text)};
    case UI::ButtonKind::Destructive:
        if (hovered)
        {
            return {Rgb(theme.bad), Rgb(theme.bad), 0xFFFFFF};
        }
        return {surface, Rgb(theme.bad), Rgb(theme.bad)};
    case UI::ButtonKind::Default:
        break;
    }
    return {pressed ? highlight : Rgb(theme.raised), hovered ? Rgb(theme.muted) : Rgb(theme.line),
            pressed ? on_highlight : Rgb(theme.text)};
}

bool HasPixel(const Rig& rig, const Rectangle& area, uint32_t color)
{
    for (int32_t y = area.y; y < area.y + area.height; ++y)
    {
        for (int32_t x = area.x; x < area.x + area.width; ++x)
        {
            if (rig.Pixel(x, y) == color)
            {
                return true;
            }
        }
    }
    return false;
}

void ExpectLook(Rig& rig, const UI::PushButton& button, const Expected& expected)
{
    const Rectangle bounds = button.Bounds();
    const int32_t middle = bounds.x + bounds.width / 2;
    const int32_t border = rig.Border();
    CHECK(rig.Pixel(bounds.x + 5, bounds.y + 13) == expected.fill);
    for (int32_t row = 0; row < border; ++row)
    {
        CHECK(rig.Pixel(middle, bounds.y + row) == expected.border);
        CHECK(rig.Pixel(middle, bounds.y + bounds.height - 1 - row) == expected.border);
        CHECK(rig.Pixel(bounds.x + row, bounds.y + 13) == expected.border);
    }
    CHECK(rig.Pixel(middle, bounds.y + border) == expected.fill);
    CHECK(HasPixel(rig, {bounds.x + 13, bounds.y + 4, bounds.width - 26, 18}, expected.text));
}

const UI::ButtonKind AllKinds[] = {UI::ButtonKind::Default, UI::ButtonKind::Primary,
                                   UI::ButtonKind::Quiet, UI::ButtonKind::Destructive};

} // namespace

TEST_CASE("ui button is 26 high and as wide as its content plus 26", "[ui]")
{
    Rig rig;
    const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body);
    UI::PushButton& button = rig.Button("Save changes");
    CHECK(button.GetRole() == UI::Role::Button);
    CHECK(button.Label() == "Save changes");
    CHECK(button.Bounds().height == 26);
    CHECK(button.Bounds().x == Margin);
    CHECK(button.Bounds().y == Margin);
    CHECK(button.Bounds().width == font.MeasureText("Save changes") + 26);
    CHECK(button.Measure(UI::Unbounded).height == 26);
    CHECK(button.Measure(40).width == 40);
    CHECK(button.Measure(1000).width == font.MeasureText("Save changes") + 26);

    button.SetGlyph(UI::GlyphId::Plus);
    rig.driver.Settle();
    CHECK(button.Bounds().width == font.MeasureText("Save changes") + 26 + 12 + 6);

    button.SetText("");
    rig.driver.Settle();
    CHECK(button.Bounds().width == 26 + 12);

    button.ClearGlyph();
    rig.driver.Settle();
    CHECK(button.Bounds().width == 26);
}

TEST_CASE("ui button measures the same in a high-contrast theme", "[ui]")
{
    Rig normal({220, 60}, UI::ThemeId::Dusk);
    Rig contrast({220, 60}, UI::ThemeId::ContrastDark);
    CHECK(normal.Button("Open").Bounds().width == contrast.Button("Open").Bounds().width);
}

TEST_CASE("ui button look: every kind and state from the tokens in every theme", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        for (const UI::ButtonKind kind : AllKinds)
        {
            for (const int state : {0, 1, 2})
            {
                Rig rig({220, 60}, static_cast<UI::ThemeId>(index));
                INFO("theme " << rig.theme.name << " kind " << static_cast<int>(kind) << " state "
                              << state);
                UI::PushButton& button = rig.Button("Apply", kind);
                if (state >= 1)
                {
                    rig.Hover(button);
                }
                if (state == 2)
                {
                    const UI::Point point = rig.Center(button);
                    rig.driver.Press(point.x, point.y);
                    rig.driver.Settle();
                }
                ExpectLook(rig, button, ExpectedLook(rig.theme, kind, state >= 1, state == 2));
            }
        }
    }
}

TEST_CASE("ui button primary hover brightens by 107% rounded and clamped", "[ui]")
{
    // Literal values: Dusk's accent and on_accent through (c * 107 + 50) / 100.
    CHECK(Brightened(0) == 0);
    CHECK(Brightened(100) == 107);
    CHECK(Brightened(1) == 1);
    CHECK(Brightened(50) == 54);
    CHECK(Brightened(238) == 255);
    CHECK(Brightened(239) == 255);
    CHECK(Brightened(255) == 255);

    UI::Theme theme = UI::BaseTheme(UI::ThemeId::Dusk);
    theme.accent = 0xFF05F0FA;
    theme.on_accent = 0xFF010164;
    Rig rig;
    rig.window.SetTheme(theme);
    UI::PushButton& button = rig.Button("Go", UI::ButtonKind::Primary);
    rig.Hover(button);
    const Rectangle bounds = button.Bounds();
    // 5 -> 5, 240 -> 255 (clamped), 250 -> 255.
    CHECK(rig.Pixel(bounds.x + 5, bounds.y + 13) == 0x05FFFF);
    CHECK(rig.Pixel(bounds.x + bounds.width / 2, bounds.y) == 0x05FFFF);
    // The text takes it too: 1 -> 1, 1 -> 1, 100 -> 107.
    CHECK(HasPixel(rig, {bounds.x + 13, bounds.y + 4, bounds.width - 26, 18}, 0x01016B));
}

TEST_CASE("ui button pressed changes only the default kind", "[ui]")
{
    for (const UI::ButtonKind kind : AllKinds)
    {
        Rig rig;
        INFO("kind " << static_cast<int>(kind));
        UI::PushButton& button = rig.Button("Apply", kind);
        rig.Hover(button);
        const std::vector<uint32_t> hovered = rig.driver.Pixels();
        const UI::Point point = rig.Center(button);
        rig.driver.Press(point.x, point.y);
        rig.driver.Settle();
        const bool changed = rig.driver.Pixels() != hovered;
        CHECK(changed == (kind == UI::ButtonKind::Default));
        rig.driver.Release(point.x, point.y);
        rig.driver.Settle();
        CHECK(rig.driver.Pixels() == hovered);
    }
}

TEST_CASE("ui button keyboard focus draws the ring from the root, a click does not", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        Rig rig({220, 60}, static_cast<UI::ThemeId>(index));
        INFO("theme " << rig.theme.name);
        UI::PushButton& button = rig.Button("Apply");
        const Rectangle bounds = button.Bounds();
        const int32_t middle = bounds.x + bounds.width / 2;
        REQUIRE(rig.window.SetFocus(&button, UI::FocusSource::Keyboard));
        rig.driver.Settle();
        // Grown by 3, 2 px wide: the pixels 2 and 3 outside the button's edge.
        CHECK(rig.Pixel(middle, bounds.y - 3) == Rgb(rig.theme.focus));
        CHECK(rig.Pixel(middle, bounds.y - 2) == Rgb(rig.theme.focus));
        CHECK(rig.Pixel(middle, bounds.y - 1) == Rgb(rig.theme.surface));
        CHECK(rig.Pixel(bounds.x - 3, bounds.y + 13) == Rgb(rig.theme.focus));
        CHECK(rig.Pixel(middle, bounds.y + bounds.height + 2) == Rgb(rig.theme.focus));

        rig.window.SetFocus(nullptr);
        rig.driver.Settle();
        CHECK(rig.Pixel(middle, bounds.y - 3) == Rgb(rig.theme.surface));
        const UI::Point point = rig.Center(button);
        rig.driver.Click(point.x, point.y);
        rig.driver.Settle();
        CHECK(rig.window.Focus() == &button);
        CHECK_FALSE(rig.window.FocusRingShown());
        CHECK(rig.Pixel(middle, bounds.y - 3) == Rgb(rig.theme.surface));
    }
}

TEST_CASE("ui button disabled is sunken, line and muted at 45% in every kind", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        for (const UI::ButtonKind kind : AllKinds)
        {
            Rig rig({220, 60}, static_cast<UI::ThemeId>(index));
            INFO("theme " << rig.theme.name << " kind " << static_cast<int>(kind));
            UI::PushButton& button = rig.Button("Apply", kind);
            button.SetEnabled(false);
            rig.driver.Settle();
            const Rectangle bounds = button.Bounds();
            const uint32_t surface = Rgb(rig.theme.surface);
            ExpectNear(rig.Pixel(bounds.x + 5, bounds.y + 13),
                       Faded45(Rgb(rig.theme.sunken), surface), 2);
            ExpectNear(rig.Pixel(bounds.x + bounds.width / 2, bounds.y),
                       Faded45(Rgb(rig.theme.line), surface), 2);
            if (rig.Border() == 2)
            {
                ExpectNear(rig.Pixel(bounds.x + bounds.width / 2, bounds.y + 1),
                           Faded45(Rgb(rig.theme.line), surface), 2);
            }
            // The text is muted, never brighter than the muted colour at 45%.
            bool found = false;
            for (int32_t y = bounds.y + 4; y < bounds.y + 22 && !found; ++y)
            {
                for (int32_t x = bounds.x + 13; x < bounds.x + bounds.width - 13; ++x)
                {
                    const uint32_t pixel = rig.Pixel(x, y);
                    uint32_t target = Faded45(Rgb(rig.theme.muted), surface);
                    int32_t distance = 0;
                    for (const int shift : {0, 8, 16})
                    {
                        distance += std::abs(Channel(pixel, shift) - Channel(target, shift));
                    }
                    if (distance <= 6)
                    {
                        found = true;
                        break;
                    }
                }
            }
            CHECK(found);
        }
    }
}

TEST_CASE("ui button disabled picture is the same for every kind and ignores the pointer", "[ui]")
{
    std::vector<uint32_t> first;
    for (const UI::ButtonKind kind : AllKinds)
    {
        Rig rig;
        UI::PushButton& button = rig.Button("Apply", kind);
        button.SetEnabled(false);
        rig.driver.Settle();
        rig.Hover(button);
        const UI::Point point = rig.Center(button);
        rig.driver.Press(point.x, point.y);
        rig.driver.Settle();
        if (first.empty())
        {
            first = rig.driver.Pixels();
        }
        CHECK(rig.driver.Pixels() == first);
    }
}

namespace
{

// A button in a window, with the number of times it was activated.
struct Pressable
{
    explicit Pressable(UI::Size size = {220, 60}) : rig(size), count(0)
    {
        button = &rig.Button("Apply");
        button->SetOnActivated([this] { ++count; });
        center = rig.Center(*button);
    }

    Rig rig;
    UI::PushButton* button = nullptr;
    UI::Point center{0, 0};
    int count;
};

UI::HostEvent RightButton(bool pressed, UI::Point point)
{
    UI::HostEvent event = Driver::Pointer(UI::HostEventKind::PointerButton, point.x, point.y);
    event.button = UI::Button::Right;
    event.pressed = pressed;
    return event;
}

} // namespace

TEST_CASE("ui button activates on a left press and release inside", "[ui]")
{
    Pressable test;
    test.rig.Hover(*test.button);
    test.rig.driver.Press(test.center.x, test.center.y);
    CHECK(test.count == 0);
    test.rig.driver.Release(test.center.x, test.center.y);
    CHECK(test.count == 1);
    test.rig.driver.Click(test.center.x, test.center.y);
    CHECK(test.count == 2);
}

TEST_CASE("ui button: leaving and coming back still activates, releasing outside does not", "[ui]")
{
    Pressable test;
    test.rig.Hover(*test.button);
    test.rig.driver.Press(test.center.x, test.center.y);
    test.rig.driver.Move(test.center.x, 50);
    test.rig.driver.Move(test.center.x, test.center.y);
    test.rig.driver.Release(test.center.x, test.center.y);
    CHECK(test.count == 1);

    test.rig.driver.Press(test.center.x, test.center.y);
    test.rig.driver.Move(test.center.x, 50);
    test.rig.driver.Release(test.center.x, 50);
    CHECK(test.count == 1);
    test.rig.driver.Settle();

    // Released just outside the edge.
    const Rectangle bounds = test.button->Bounds();
    test.rig.driver.Press(test.center.x, test.center.y);
    test.rig.driver.Move(bounds.x + bounds.width, test.center.y);
    test.rig.driver.Release(bounds.x + bounds.width, test.center.y);
    CHECK(test.count == 1);
    test.rig.driver.Press(test.center.x, test.center.y);
    test.rig.driver.Move(bounds.x + bounds.width - 1, test.center.y);
    test.rig.driver.Release(bounds.x + bounds.width - 1, test.center.y);
    CHECK(test.count == 2);
}

TEST_CASE("ui button: a press elsewhere released on it does nothing", "[ui]")
{
    Pressable test;
    test.rig.driver.Press(5, 5);
    test.rig.driver.Move(test.center.x, test.center.y);
    test.rig.driver.Release(test.center.x, test.center.y);
    CHECK(test.count == 0);
}

TEST_CASE("ui button: the right and middle buttons do nothing", "[ui]")
{
    Pressable test;
    test.rig.driver.Send(RightButton(true, test.center));
    test.rig.driver.Send(RightButton(false, test.center));
    CHECK(test.count == 0);
    test.rig.driver.Settle();
    CHECK_FALSE(test.button->Pressed());
    // A right press during a left press does not end or double it.
    test.rig.driver.Press(test.center.x, test.center.y);
    test.rig.driver.Send(RightButton(true, test.center));
    test.rig.driver.Send(RightButton(false, test.center));
    test.rig.driver.Release(test.center.x, test.center.y);
    CHECK(test.count == 1);
}

TEST_CASE("ui button: Enter activates on the press and repeats nothing", "[ui]")
{
    Pressable test;
    REQUIRE(test.rig.window.SetFocus(test.button, UI::FocusSource::Keyboard));
    test.rig.driver.Key(UI::KeyEnter, UI::KeyAction::Press);
    CHECK(test.count == 1);
    test.rig.driver.Key(UI::KeyEnter, UI::KeyAction::Repeat);
    test.rig.driver.Key(UI::KeyEnter, UI::KeyAction::Repeat);
    CHECK(test.count == 1);
    test.rig.driver.Key(UI::KeyEnter, UI::KeyAction::Release);
    CHECK(test.count == 1);
    test.rig.driver.Tap(KeyKeypadEnter);
    CHECK(test.count == 2);
    test.rig.driver.Tap(UI::KeyEnter, UI::Mask(UI::Modifier::Control));
    CHECK(test.count == 2);
}

TEST_CASE("ui button: Space activates on the release and repeats nothing", "[ui]")
{
    Pressable test;
    REQUIRE(test.rig.window.SetFocus(test.button, UI::FocusSource::Keyboard));
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
    test.rig.driver.Settle();
    CHECK(test.count == 0);
    const std::vector<uint32_t> pressed = test.rig.driver.Pixels();
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Repeat);
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Repeat);
    CHECK(test.count == 0);
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
    test.rig.driver.Settle();
    CHECK(test.count == 1);
    // The pressed look is gone again after the release.
    CHECK(test.rig.driver.Pixels() != pressed);
    // A release with no press activates nothing.
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(test.count == 1);
}

TEST_CASE("ui button: Space is cancelled by Escape and by losing the focus", "[ui]")
{
    Pressable test;
    REQUIRE(test.rig.window.SetFocus(test.button, UI::FocusSource::Keyboard));
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
    test.rig.driver.Key(UI::KeyEscape, UI::KeyAction::Press);
    test.rig.driver.Key(UI::KeyEscape, UI::KeyAction::Release);
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(test.count == 0);

    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
    test.rig.driver.KeyFocus(false);
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
    test.rig.driver.KeyFocus(true);
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(test.count == 0);

    // Moving the focus away does the same.
    UI::PushButton& other = test.rig.Button("Other");
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
    REQUIRE(test.rig.window.SetFocus(&other, UI::FocusSource::Keyboard));
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(test.count == 0);
}

TEST_CASE("ui button disabled takes no focus, no click and no key", "[ui]")
{
    Pressable test;
    UI::PushButton& other = test.rig.Button("Other");
    test.button->SetEnabled(false);
    test.rig.driver.Settle();
    CHECK_FALSE(test.rig.window.SetFocus(test.button, UI::FocusSource::Keyboard));
    test.rig.driver.Click(test.center.x, test.center.y);
    CHECK(test.count == 0);
    CHECK(test.rig.window.Focus() != test.button);
    test.rig.driver.Tap(UI::KeyEnter);
    test.rig.driver.Tap(UI::KeySpace);
    test.rig.driver.Tap(UI::KeyTab);
    CHECK(test.rig.window.Focus() == &other);
    test.rig.driver.Tap(UI::KeyTab);
    CHECK(test.rig.window.Focus() == &other);
    CHECK(test.count == 0);

    // Disabled while held down: the release does nothing, and a focused one hands the focus on.
    test.button->SetEnabled(true);
    test.rig.driver.Settle();
    REQUIRE(test.rig.window.SetFocus(test.button, UI::FocusSource::Keyboard));
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
    test.button->SetEnabled(false);
    test.rig.driver.Settle();
    test.rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
    CHECK(test.count == 0);
    CHECK(test.rig.window.Focus() != test.button);

    test.button->SetEnabled(true);
    test.rig.driver.Settle();
    test.rig.driver.Press(test.center.x, test.center.y);
    test.button->SetEnabled(false);
    test.rig.driver.Settle();
    test.rig.driver.Release(test.center.x, test.center.y);
    CHECK(test.count == 0);
}

TEST_CASE("ui button is a Tab stop in tree order", "[ui]")
{
    Rig rig;
    UI::PushButton& first = rig.Button("One");
    UI::PushButton& second = rig.Button("Two", UI::ButtonKind::Primary);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == &first);
    CHECK(rig.window.FocusRingShown());
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == &second);
    rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.window.Focus() == &first);
}

TEST_CASE("ui button: the action may remove the button", "[ui]")
{
    for (const int how : {0, 1, 2, 3})
    {
        Rig rig;
        UI::PushButton& button = rig.Button("Apply");
        UI::Box* box = rig.box;
        int count = 0;
        button.SetOnActivated(
            [&]
            {
                ++count;
                REQUIRE(box->Remove(button) == nullptr);
            });
        const UI::Point point = rig.Center(button);
        REQUIRE(rig.window.SetFocus(&button, UI::FocusSource::Keyboard));
        switch (how)
        {
        case 0:
            rig.driver.Click(point.x, point.y);
            break;
        case 1:
            rig.driver.Key(UI::KeyEnter, UI::KeyAction::Press);
            rig.driver.Key(UI::KeyEnter, UI::KeyAction::Release);
            break;
        case 2:
            rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
            rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
            break;
        default:
            rig.driver.Key(UI::KeyEnter, UI::KeyAction::Press);
            rig.driver.Key(UI::KeyEnter, UI::KeyAction::Repeat);
            rig.driver.Key(UI::KeyEnter, UI::KeyAction::Release);
            break;
        }
        rig.driver.Settle();
        CHECK(count == 1);
        CHECK(rig.box->ChildCount() == 0);
        rig.driver.Click(point.x, point.y);
        rig.driver.Tap(UI::KeyEnter);
        CHECK(count == 1);
    }
}

TEST_CASE("ui button follows hover, kind, text and theme", "[ui]")
{
    Rig rig;
    UI::PushButton& button = rig.Button("Apply");
    const std::vector<uint32_t> idle = rig.driver.Pixels();
    rig.Hover(button);
    CHECK(rig.driver.Pixels() != idle);
    rig.driver.Leave();
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() == idle);

    button.SetKind(UI::ButtonKind::Destructive);
    rig.driver.Settle();
    CHECK(rig.driver.Pixels() != idle);
    CHECK(button.Kind() == UI::ButtonKind::Destructive);

    button.SetText("A longer label");
    rig.driver.Settle();
    CHECK(button.Bounds().width ==
          UI::FontOf(UI::TypeRole::Body).MeasureText("A longer label") + 26);
    CHECK(button.Label() == "A longer label");

    rig.window.SetTheme(UI::BaseTheme(UI::ThemeId::Airy));
    rig.driver.Settle();
    const Rectangle bounds = button.Bounds();
    CHECK(rig.Pixel(bounds.x + bounds.width / 2, bounds.y) ==
          Rgb(UI::BaseTheme(UI::ThemeId::Airy).bad));
}

TEST_CASE("ui button text is cut with an ellipsis inside the padding", "[ui]")
{
    Rig rig({120, 60});
    auto button = std::make_unique<UI::PushButton>("A name that is much too long");
    UI::PushButton& reference = rig.Add(std::move(button), false);
    const Rectangle bounds = reference.Bounds();
    CHECK(bounds.width == 96);
    // Nothing of the text reaches the right padding.
    for (int32_t y = bounds.y + 4; y < bounds.y + 22; ++y)
    {
        for (int32_t x = bounds.x + bounds.width - 12; x < bounds.x + bounds.width - 2; ++x)
        {
            CHECK(rig.Pixel(x, y) == Rgb(rig.theme.raised));
        }
    }
    // Nothing outside the box but the ring's place.
    CHECK(rig.Pixel(bounds.x + bounds.width, bounds.y + 13) == Rgb(rig.theme.surface));
}

TEST_CASE("ui button glyph sits 6 px before the text, in the text's colour", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        Rig rig({220, 60}, static_cast<UI::ThemeId>(index));
        INFO("theme " << rig.theme.name);
        UI::PushButton& button = rig.Button("Add", UI::ButtonKind::Primary);
        button.SetGlyph(UI::GlyphId::Plus);
        rig.driver.Settle();
        const Rectangle bounds = button.Bounds();
        // The reference: the same glyph and text on the same fill.
        Graphics::Surface reference(bounds.width, 26);
        Graphics::Canvas canvas(reference);
        reference.Fill(Rgb(rig.theme.surface));
        canvas.FillRoundedRectangle({0, 0, bounds.width, 26}, 4, rig.theme.accent);
        UI::DrawGlyph(canvas, UI::GlyphId::Plus, {13, 7, 12, 12}, rig.theme.on_accent);
        const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body);
        canvas.DrawTextEllipsis(
            font,
            {13 + 12 + 6, (26 - font.LineHeight()) / 2, bounds.width - 26 - 18, font.LineHeight()},
            "Add", rig.theme.on_accent);
        canvas.StrokeRoundedRectangle({0, 0, bounds.width, 26}, 4, rig.Border(), rig.theme.accent);
        for (int32_t y = 0; y < 26; ++y)
        {
            for (int32_t x = 0; x < bounds.width; ++x)
            {
                REQUIRE(rig.Pixel(bounds.x + x, bounds.y + y) == Rgb(reference.PixelAt(x, y)));
            }
        }
    }
}

namespace
{

void PaintSample(Graphics::Canvas& canvas)
{
    const Graphics::Font& font = UI::FontOf(UI::TypeRole::Body);
    canvas.FillRoundedRectangle({0, 0, 50, 30}, 8, 0xFF2060A0);
    canvas.FillRectangle({6, 6, 20, 10}, 0x80FF8000);
    canvas.StrokeRoundedRectangle({2, 2, 46, 26}, 6, 2, 0xFFEEEEEE);
    canvas.DrawText(font, 8, 8, "Fade", 0xFFFFFFFF);
}

Graphics::Surface Background()
{
    Graphics::Surface surface(64, 48);
    for (int32_t y = 0; y < 48; ++y)
    {
        for (int32_t x = 0; x < 64; ++x)
        {
            surface.Pixels()[y * 64 + x] = 0xFF000000U | static_cast<uint32_t>((x * 4) << 16) |
                                           static_cast<uint32_t>((y * 5) << 8) | 0x40U;
        }
    }
    return surface;
}

// What a faded picture must equal: the whole picture on a premultiplied layer as large as the
// surface, drawn faded through the same clip.
Graphics::Surface FadedReference(const Rectangle& clip, int32_t origin_x, int32_t origin_y,
                                 const Rectangle& extent, uint8_t opacity)
{
    Graphics::Surface result = Background();
    if (opacity == 255)
    {
        Graphics::Canvas canvas(result);
        canvas.ClipTo(clip);
        canvas.Translate(origin_x, origin_y);
        canvas.ClipTo(extent);
        PaintSample(canvas);
        return result;
    }
    Graphics::Surface layer(64, 48, Graphics::PixelFormat::PremultipliedArgb);
    layer.Fill(0);
    Graphics::Canvas picture(layer);
    picture.Translate(origin_x, origin_y);
    picture.ClipTo(extent);
    PaintSample(picture);
    Graphics::Canvas canvas(result);
    canvas.ClipTo(clip);
    canvas.DrawSurfaceFaded(layer, 0, 0, opacity);
    return result;
}

} // namespace

TEST_CASE("ui fade equals DrawSurfaceFaded of the picture on a layer", "[ui]")
{
    UITest::UseSystemFonts();
    std::mt19937 random(41);
    const auto pick = [&](int32_t low, int32_t high)
    { return low + static_cast<int32_t>(random() % static_cast<uint32_t>(high - low + 1)); };
    const uint8_t opacities[] = {0, 1, 115, 153, 200, 254, 255};
    for (int round = 0; round < 400; ++round)
    {
        const Rectangle clip{pick(0, 30), pick(0, 20), pick(0, 64), pick(0, 48)};
        const int32_t origin_x = pick(-20, 40);
        const int32_t origin_y = pick(-20, 30);
        Rectangle extent{pick(-10, 30), pick(-10, 20), pick(0, 60), pick(0, 40)};
        if (round % 10 == 0)
        {
            extent = {-100000, -100000, 300000, 300000};
        }
        const uint8_t opacity = opacities[round % 7];
        INFO("round " << round << " clip " << clip.x << "," << clip.y << " " << clip.width << "x"
                      << clip.height << " origin " << origin_x << "," << origin_y << " extent "
                      << extent.x << "," << extent.y << " " << extent.width << "x" << extent.height
                      << " opacity " << int{opacity});
        Graphics::Surface actual = Background();
        Graphics::Canvas canvas(actual);
        canvas.ClipTo(clip);
        canvas.Translate(origin_x, origin_y);
        UI::PaintFaded(canvas, extent, opacity,
                       [](Graphics::Canvas& scratch) { PaintSample(scratch); });
        const Graphics::Surface expected =
            FadedReference(clip, origin_x, origin_y, extent, opacity);
        REQUIRE(actual.Checksum() == expected.Checksum());
    }
}

TEST_CASE("ui fade of an opaque layer paints straight, with no scratch", "[ui]")
{
    Graphics::Surface surface = Background();
    Graphics::Canvas canvas(surface);
    const Graphics::Canvas* seen = nullptr;
    UI::PaintFaded(canvas, {0, 0, 10, 10}, 255, [&](Graphics::Canvas& target) { seen = &target; });
    CHECK(seen == &canvas);
    seen = nullptr;
    UI::PaintFaded(canvas, {0, 0, 10, 10}, 115, [&](Graphics::Canvas& target) { seen = &target; });
    CHECK(seen != nullptr);
    CHECK(seen != &canvas);
    seen = nullptr;
    UI::PaintFaded(canvas, {0, 0, 10, 10}, 0, [&](Graphics::Canvas& target) { seen = &target; });
    CHECK(seen == nullptr);
}

TEST_CASE("ui fade of a zero, empty or outside extent paints nothing and is safe", "[ui]")
{
    Graphics::Surface surface = Background();
    const uint32_t before = surface.Checksum();
    Graphics::Canvas canvas(surface);
    int calls = 0;
    const auto paint = [&](Graphics::Canvas& target)
    {
        ++calls;
        target.FillRectangle({-1000, -1000, 5000, 5000}, 0xFFFFFFFF);
    };
    UI::PaintFaded(canvas, {0, 0, 0, 20}, 115, paint);
    UI::PaintFaded(canvas, {0, 0, 20, 0}, 115, paint);
    UI::PaintFaded(canvas, {0, 0, -5, -5}, 115, paint);
    UI::PaintFaded(canvas, {200, 200, 20, 20}, 115, paint);
    UI::PaintFaded(canvas, {INT32_MAX - 5, INT32_MAX - 5, 100, 100}, 115, paint);
    CHECK(calls == 0);
    CHECK(surface.Checksum() == before);
    canvas.ClipTo({0, 0, 0, 0});
    UI::PaintFaded(canvas, {0, 0, 20, 20}, 115, paint);
    CHECK(calls == 0);
    // A huge extent is bounded by the clip, so no scratch of that size is made.
    Graphics::Canvas whole(surface);
    UI::PaintFaded(whole, {-1000000, -1000000, 3000000, 3000000}, 115, paint);
    CHECK(calls == 1);
    CHECK(surface.Checksum() != before);
}

TEST_CASE("ui fade: Faded is true under any disabled ancestor", "[ui]")
{
    UI::Box parent(UI::Box::Direction::Row);
    auto child = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    UI::Box& reference = *child;
    parent.Add(std::move(child));
    CHECK_FALSE(UI::Faded(reference));
    parent.SetEnabled(false);
    CHECK(UI::Faded(reference));
    parent.SetEnabled(true);
    reference.SetEnabled(false);
    CHECK(UI::Faded(reference));
    CHECK_FALSE(UI::Faded(parent));
}

TEST_CASE("ui controls painted by damage equal a repaint, disabled ones included", "[ui]")
{
    Rig rig({300, 200});
    rig.Button("Plain");
    UI::PushButton& off = rig.Button("Off", UI::ButtonKind::Primary);
    off.SetEnabled(false);
    rig.Add(std::make_unique<UI::Badge>("Connected", UI::Tone::Ok)).SetEnabled(false);
    rig.Add(std::make_unique<UI::Badge>("Warning", UI::Tone::Warn));
    rig.Add(std::make_unique<UI::Separator>(), false).SetEnabled(false);
    rig.Add(std::make_unique<UI::GlyphView>(UI::GlyphId::Gear, 24)).SetEnabled(false);
    rig.Add(std::make_unique<UI::AppTileView>(UI::AppId::Files, 40)).SetEnabled(false);
    rig.window.GetRoot().InvalidateAll();
    rig.driver.Settle();
    const std::vector<uint32_t> full = rig.driver.Pixels();
    std::mt19937 random(7);
    UI::Widget& content = *rig.window.GetRoot().Content();
    for (int round = 0; round < 150; ++round)
    {
        const int rectangles = 1 + static_cast<int>(random() % 4);
        for (int index = 0; index < rectangles; ++index)
        {
            const int32_t x = static_cast<int32_t>(random() % 300) - 10;
            const int32_t y = static_cast<int32_t>(random() % 200) - 10;
            content.Invalidate(
                {x, y, static_cast<int32_t>(random() % 80), static_cast<int32_t>(random() % 60)});
        }
        rig.driver.Settle();
        REQUIRE(rig.driver.Pixels() == full);
    }
}

TEST_CASE("ui badge is 18 high, padded 6, with a 1 px border and the text in its tone", "[ui]")
{
    const UI::Tone tones[] = {UI::Tone::Text, UI::Tone::Muted, UI::Tone::Ok,    UI::Tone::Warn,
                              UI::Tone::Bad,  UI::Tone::Info,  UI::Tone::Accent};
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        for (const UI::Tone tone : tones)
        {
            Rig rig({200, 60}, static_cast<UI::ThemeId>(index));
            INFO("theme " << rig.theme.name << " tone " << static_cast<int>(tone));
            UI::Badge& badge = rig.Add(std::make_unique<UI::Badge>("Connected", tone));
            CHECK(badge.GetRole() == UI::Role::Badge);
            CHECK(badge.Label() == "Connected");
            const Rectangle bounds = badge.Bounds();
            CHECK(bounds.height == 18);
            CHECK(bounds.width == UI::FontOf(UI::TypeRole::Body).MeasureText("Connected") + 14);
            const uint32_t color = Rgb(UI::ToneColor(rig.theme, tone));
            CHECK(rig.Pixel(bounds.x + bounds.width / 2, bounds.y) == color);
            CHECK(rig.Pixel(bounds.x + bounds.width / 2, bounds.y + 17) == color);
            CHECK(rig.Pixel(bounds.x, bounds.y + 9) == color);
            CHECK(rig.Pixel(bounds.x + bounds.width - 1, bounds.y + 9) == color);
            // Pill: the corner is the surface, the inside too.
            CHECK(rig.Pixel(bounds.x, bounds.y) == Rgb(rig.theme.surface));
            CHECK(rig.Pixel(bounds.x + 3, bounds.y + 9) == Rgb(rig.theme.surface));
            CHECK(HasPixel(rig, {bounds.x + 7, bounds.y + 1, bounds.width - 14, 16}, color));
        }
    }
}

TEST_CASE("ui badge cuts its text with an ellipsis and stays inside its bounds", "[ui]")
{
    Rig rig({120, 60});
    UI::Badge& badge =
        rig.Add(std::make_unique<UI::Badge>("A status text that is much too long"), false);
    const Rectangle bounds = badge.Bounds();
    CHECK(bounds.width == 96);
    for (int32_t y = 0; y < 60; ++y)
    {
        for (int32_t x = 0; x < 120; ++x)
        {
            const bool inside = x >= bounds.x && x < bounds.x + bounds.width && y >= bounds.y &&
                                y < bounds.y + bounds.height;
            if (!inside)
            {
                REQUIRE(rig.Pixel(x, y) == Rgb(rig.theme.surface));
            }
        }
    }
    CHECK(badge.Measure(50).width == 50);
    CHECK(badge.Measure(UI::Unbounded).width > 96);
    badge.SetLayout(Start());
    badge.SetText("OK");
    badge.SetTone(UI::Tone::Ok);
    rig.driver.Settle();
    CHECK(badge.Bounds().width == UI::FontOf(UI::TypeRole::Body).MeasureText("OK") + 14);
    CHECK(badge.GetTone() == UI::Tone::Ok);
}

TEST_CASE("ui badge disabled is faded to 45%", "[ui]")
{
    Rig rig;
    UI::Badge& badge = rig.Add(std::make_unique<UI::Badge>("Connected", UI::Tone::Ok));
    badge.SetEnabled(false);
    rig.driver.Settle();
    const Rectangle bounds = badge.Bounds();
    ExpectNear(rig.Pixel(bounds.x + bounds.width / 2, bounds.y),
               Faded45(Rgb(rig.theme.ok), Rgb(rig.theme.surface)), 2);
}

TEST_CASE("ui separator is a 1 px line in line", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        Rig rig({100, 60}, static_cast<UI::ThemeId>(index));
        INFO("theme " << rig.theme.name);
        UI::Separator& horizontal = rig.Add(std::make_unique<UI::Separator>(), false);
        CHECK(Describe(horizontal.Bounds()) == Describe(Rectangle{Margin, Margin, 76, 1}));
        const uint32_t line = Rgb(rig.theme.line);
        CHECK(rig.Pixel(Margin, Margin) == line);
        CHECK(rig.Pixel(Margin + 75, Margin) == line);
        CHECK(rig.Pixel(Margin + 76, Margin) == Rgb(rig.theme.surface));
        CHECK(rig.Pixel(Margin, Margin + 1) == Rgb(rig.theme.surface));
        CHECK(rig.Pixel(Margin, Margin - 1) == Rgb(rig.theme.surface));
        CHECK(horizontal.Measure(33).width == 33);
        CHECK(horizontal.Measure(UI::Unbounded).height == 1);
    }

    Rig rig({100, 60});
    auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    auto vertical = std::make_unique<UI::Separator>(UI::Separator::Orientation::Vertical);
    UI::Separator& reference = *vertical;
    row->Add(std::move(vertical));
    rig.Add(std::move(row), false);
    CHECK(reference.Bounds().width == 1);
    CHECK(reference.GetOrientation() == UI::Separator::Orientation::Vertical);
    CHECK(reference.Measure(UI::Unbounded) == UI::Size{1, 0});
}

TEST_CASE("ui glyph view draws the glyph in its tone in the centred square", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        Rig rig({220, 80}, static_cast<UI::ThemeId>(index));
        INFO("theme " << rig.theme.name);
        UI::GlyphView& glyph =
            rig.Add(std::make_unique<UI::GlyphView>(UI::GlyphId::Gear, 24, UI::Tone::Accent));
        CHECK(Describe(glyph.Bounds()) == Describe(Rectangle{Margin, Margin, 24, 24}));
        Graphics::Surface reference(220, 80);
        reference.Fill(Rgb(rig.theme.surface));
        Graphics::Canvas canvas(reference);
        UI::DrawGlyph(canvas, UI::GlyphId::Gear, {Margin, Margin, 24, 24}, rig.theme.accent);
        for (int32_t y = 0; y < 80; ++y)
        {
            for (int32_t x = 0; x < 220; ++x)
            {
                REQUIRE(rig.Pixel(x, y) == Rgb(reference.PixelAt(x, y)));
            }
        }
    }

    // Stretched to a wide box it keeps its square, centred.
    Rig rig({220, 80});
    UI::GlyphView& wide = rig.Add(std::make_unique<UI::GlyphView>(UI::GlyphId::Plus, 16), false);
    CHECK(wide.Bounds().width == 196);
    Graphics::Surface reference(220, 80);
    reference.Fill(Rgb(rig.theme.surface));
    Graphics::Canvas canvas(reference);
    UI::DrawGlyph(canvas, UI::GlyphId::Plus, {Margin + (196 - 16) / 2, Margin, 16, 16},
                  rig.theme.text);
    CHECK(rig.host.Compose().Checksum() == reference.Checksum());
    wide.SetGlyph(UI::GlyphId::Home);
    wide.SetTone(UI::Tone::Bad);
    wide.SetPreferredSize(20);
    rig.driver.Settle();
    CHECK(wide.Bounds().height == 20);
    CHECK(wide.Glyph() == UI::GlyphId::Home);
}

TEST_CASE("ui app tile view draws the tile in the theme's form in the centred square", "[ui]")
{
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        for (const UI::TileStyle style : {UI::TileStyle::Full, UI::TileStyle::Small})
        {
            Rig rig({120, 80}, static_cast<UI::ThemeId>(index));
            INFO("theme " << rig.theme.name);
            UI::AppTileView& tile =
                rig.Add(std::make_unique<UI::AppTileView>(UI::AppId::Notes, 40, style));
            CHECK(Describe(tile.Bounds()) == Describe(Rectangle{Margin, Margin, 40, 40}));
            Graphics::Surface reference(120, 80);
            reference.Fill(Rgb(rig.theme.surface));
            Graphics::Canvas canvas(reference);
            UI::DrawAppTile(canvas, {Margin, Margin, 40, 40},
                            UI::MakeAppTile(UI::AppId::Notes, rig.theme), style);
            CHECK(rig.host.Compose().Checksum() == reference.Checksum());
        }
    }
}

TEST_CASE("ui views with the art missing draw an empty box and no crash", "[ui]")
{
    Rig rig({160, 80});
    REQUIRE(UI::LoadArt("/nonexistent/outlines.fvo") != Graphics::OutlineStatus::Ok);
    UI::GlyphView& glyph =
        rig.Add(std::make_unique<UI::GlyphView>(UI::GlyphId::Gear, 24, UI::Tone::Accent));
    UI::AppTileView& tile = rig.Add(std::make_unique<UI::AppTileView>(UI::AppId::Files, 40));
    rig.window.GetRoot().InvalidateAll();
    rig.driver.Settle();
    const uint32_t accent = Rgb(rig.theme.accent);
    const Rectangle bounds = glyph.Bounds();
    CHECK(rig.Pixel(bounds.x, bounds.y) == accent);
    CHECK(rig.Pixel(bounds.x + 23, bounds.y + 23) == accent);
    CHECK(rig.Pixel(bounds.x + 12, bounds.y) == accent);
    CHECK(rig.Pixel(bounds.x + 12, bounds.y + 12) == Rgb(rig.theme.surface));
    // The tile is its square with the glyph's empty box on it.
    Graphics::Surface reference(160, 80);
    reference.Fill(Rgb(rig.theme.surface));
    Graphics::Canvas canvas(reference);
    UI::DrawGlyph(canvas, UI::GlyphId::Gear, glyph.Bounds(), rig.theme.accent);
    UI::DrawAppTile(canvas, tile.Bounds(), UI::MakeAppTile(UI::AppId::Files, rig.theme),
                    UI::TileStyle::Full);
    CHECK(rig.host.Compose().Checksum() == reference.Checksum());
    // A glyph out of range is the same empty box.
    glyph.SetGlyph(static_cast<UI::GlyphId>(200));
    rig.driver.Settle();
    CHECK(rig.Pixel(bounds.x, bounds.y) == accent);
    LoadTestArt();
}

TEST_CASE("ui views have no size of their own beyond the one asked", "[ui]")
{
    UI::GlyphView glyph(UI::GlyphId::Gear, -5);
    CHECK(glyph.Measure(UI::Unbounded) == UI::Size{0, 0});
    glyph.SetPreferredSize(1 << 30);
    CHECK(glyph.Measure(UI::Unbounded) ==
          UI::Size{Graphics::MaximumDimension, Graphics::MaximumDimension});
    UI::AppTileView tile(UI::AppId::Files);
    CHECK(tile.Measure(5) == UI::Size{40, 40});
}

namespace
{

// The sheets' pins, in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta,
// ContrastDark, ContrastLight.
constexpr uint32_t ButtonPins[UI::ThemeCount] = {0xa42ce555, 0x0a5b20ce, 0x7504f2da, 0xb6e2e5d3,
                                                 0x3f8876e5, 0x0d21a265, 0x8ac66203, 0xac528857};
constexpr uint32_t BadgePins[UI::ThemeCount] = {0x675baec4, 0xd6a8a3d7, 0xc6b772b1, 0x39c33802,
                                                0x08eb252b, 0x13bd55f9, 0xeb12192e, 0x7c1e4abc};
constexpr uint32_t SeparatorPins[UI::ThemeCount] = {0x1dac6e25, 0x8bc738e5, 0x95aa2685, 0x3076e0fd,
                                                    0x119ed4a5, 0x8e68955d, 0x0f7140c5, 0xa70a02c5};
constexpr uint32_t GlyphViewPins[UI::ThemeCount] = {0x50287a61, 0x3796b66d, 0xaea04f07, 0x8d916787,
                                                    0x8b78fb84, 0x46d17918, 0x1982f602, 0xc67ab45a};
constexpr uint32_t AppTilePins[UI::ThemeCount] = {0x0f2386e8, 0xa8c8f030, 0x544c1a52, 0x53edfaca,
                                                  0x99b80aaf, 0xf733c930, 0x304524f3, 0xc597490b};

enum class ButtonState
{
    Normal,
    Hover,
    Pressed,
    Focus,
    Disabled,
};

UITest::SheetCell ButtonCell(const std::string& name, UI::Size size,
                             std::function<void(UI::PushButton&)> setup, ButtonState state,
                             bool natural = true)
{
    return {name, size, [setup = std::move(setup), state, natural](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Margin, Margin, Margin, Margin});
                auto button = std::make_unique<UI::PushButton>();
                UI::PushButton* raw = button.get();
                if (natural)
                {
                    button->SetLayout(Start());
                }
                column->Add(std::move(button));
                driver.window.GetRoot().SetContent(std::move(column));
                setup(*raw);
                driver.Settle();
                const UI::Rectangle bounds = raw->Bounds();
                const int32_t x = bounds.x + std::min(bounds.width / 2, 20);
                const int32_t y = bounds.y + 13;
                switch (state)
                {
                case ButtonState::Normal:
                    break;
                case ButtonState::Hover:
                    driver.Enter(x, y);
                    driver.Move(x, y);
                    break;
                case ButtonState::Pressed:
                    driver.Enter(x, y);
                    driver.Move(x, y);
                    driver.Press(x, y);
                    break;
                case ButtonState::Focus:
                    driver.window.SetFocus(raw, UI::FocusSource::Keyboard);
                    break;
                case ButtonState::Disabled:
                    raw->SetEnabled(false);
                    break;
                }
            }};
}

std::vector<UITest::SheetCell> ButtonCells()
{
    const UI::Size size{110, 50};
    const char* kind_names[] = {"default", "primary", "quiet", "destructive"};
    std::vector<UITest::SheetCell> cells;
    for (size_t kind = 0; kind < 4; ++kind)
    {
        const UI::ButtonKind value = AllKinds[kind];
        const std::string base = kind_names[kind];
        const auto set = [value](UI::PushButton& button)
        {
            button.SetText("Apply");
            button.SetKind(value);
        };
        cells.push_back(ButtonCell(base + " normal", size, set, ButtonState::Normal));
        cells.push_back(ButtonCell(base + " hover", size, set, ButtonState::Hover));
        cells.push_back(ButtonCell(base + " pressed", size, set, ButtonState::Pressed));
        cells.push_back(ButtonCell(base + " focus", size, set, ButtonState::Focus));
        cells.push_back(ButtonCell(base + " disabled", size, set, ButtonState::Disabled));
    }
    cells.push_back(ButtonCell(
        "glyph and text", {130, 50},
        [](UI::PushButton& button)
        {
            button.SetText("Add item");
            button.SetGlyph(UI::GlyphId::Plus);
        },
        ButtonState::Normal));
    cells.push_back(ButtonCell(
        "glyph only quiet hover", size,
        [](UI::PushButton& button)
        {
            button.SetKind(UI::ButtonKind::Quiet);
            button.SetGlyph(UI::GlyphId::Gear);
        },
        ButtonState::Hover));
    cells.push_back(ButtonCell(
        "primary glyph disabled", {130, 50},
        [](UI::PushButton& button)
        {
            button.SetText("Install");
            button.SetKind(UI::ButtonKind::Primary);
            button.SetGlyph(UI::GlyphId::Plus);
        },
        ButtonState::Disabled));
    cells.push_back(ButtonCell(
        "destructive focus hover", size,
        [](UI::PushButton& button)
        {
            button.SetText("Delete");
            button.SetKind(UI::ButtonKind::Destructive);
        },
        ButtonState::Focus));
    cells.push_back(ButtonCell(
        "long text cut", {110, 50}, [](UI::PushButton& button)
        { button.SetText("A very long button name"); }, ButtonState::Normal, false));
    return cells;
}

UITest::SheetCell WidgetCell(const std::string& name, UI::Size size,
                             std::function<void(UI::Box&)> setup)
{
    return {name, size, [setup = std::move(setup)](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Margin, Margin, Margin, Margin});
                column->SetSpacing(6);
                setup(*column);
                driver.window.GetRoot().SetContent(std::move(column));
            }};
}

template <typename T> void AddStart(UI::Box& box, std::unique_ptr<T> widget, bool enabled = true)
{
    widget->SetLayout(Start());
    widget->SetEnabled(enabled);
    box.Add(std::move(widget));
}

std::vector<UITest::SheetCell> BadgeCells()
{
    return {
        WidgetCell("tones", {150, 190},
                   [](UI::Box& box)
                   {
                       AddStart(box, std::make_unique<UI::Badge>("Sample 72%"));
                       AddStart(box, std::make_unique<UI::Badge>("Muted", UI::Tone::Muted));
                       AddStart(box, std::make_unique<UI::Badge>("Connected", UI::Tone::Ok));
                       AddStart(box, std::make_unique<UI::Badge>("Warning", UI::Tone::Warn));
                       AddStart(box, std::make_unique<UI::Badge>("Error", UI::Tone::Bad));
                       AddStart(box, std::make_unique<UI::Badge>("Info", UI::Tone::Info));
                       AddStart(box, std::make_unique<UI::Badge>("Accent", UI::Tone::Accent));
                   }),
        WidgetCell(
            "ellipsis", {110, 42}, [](UI::Box& box)
            { box.Add(std::make_unique<UI::Badge>("A status that is too long", UI::Tone::Ok)); }),
        WidgetCell(
            "disabled", {110, 42}, [](UI::Box& box)
            { AddStart(box, std::make_unique<UI::Badge>("Connected", UI::Tone::Ok), false); }),
        WidgetCell("empty", {70, 42},
                   [](UI::Box& box) { AddStart(box, std::make_unique<UI::Badge>("")); }),
    };
}

std::vector<UITest::SheetCell> SeparatorCells()
{
    return {
        WidgetCell("horizontal", {120, 42},
                   [](UI::Box& box) { box.Add(std::make_unique<UI::Separator>()); }),
        WidgetCell("horizontal disabled", {120, 42},
                   [](UI::Box& box)
                   {
                       auto separator = std::make_unique<UI::Separator>();
                       separator->SetEnabled(false);
                       box.Add(std::move(separator));
                   }),
        {"vertical",
         {40, 60},
         [](Driver& driver)
         {
             auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
             row->SetPadding({Margin, Margin, Margin, Margin});
             row->Add(std::make_unique<UI::Separator>(UI::Separator::Orientation::Vertical));
             driver.window.GetRoot().SetContent(std::move(row));
         }},
    };
}

std::vector<UITest::SheetCell> GlyphViewCells()
{
    return {
        WidgetCell("tones", {260, 70},
                   [](UI::Box& box)
                   {
                       auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                       row->SetSpacing(8);
                       const UI::Tone tones[] = {UI::Tone::Text, UI::Tone::Muted, UI::Tone::Accent,
                                                 UI::Tone::Ok,   UI::Tone::Warn,  UI::Tone::Bad,
                                                 UI::Tone::Info};
                       for (const UI::Tone tone : tones)
                       {
                           row->Add(std::make_unique<UI::GlyphView>(UI::GlyphId::Check, 24, tone));
                       }
                       box.Add(std::move(row));
                   }),
        WidgetCell("sizes", {150, 70},
                   [](UI::Box& box)
                   {
                       auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                       row->SetSpacing(8);
                       for (const int32_t size : {12, 14, 16, 20, 24})
                       {
                           row->Add(std::make_unique<UI::GlyphView>(UI::GlyphId::Gear, size));
                       }
                       box.Add(std::move(row));
                   }),
        WidgetCell("disabled", {70, 70},
                   [](UI::Box& box)
                   {
                       AddStart(box,
                                std::make_unique<UI::GlyphView>(UI::GlyphId::Folder, 32,
                                                                UI::Tone::Accent),
                                false);
                   }),
    };
}

std::vector<UITest::SheetCell> AppTileCells()
{
    return {
        WidgetCell(
            "every app", {480, 160},
            [](UI::Box& box)
            {
                auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                row->SetSpacing(6);
                for (uint32_t app = 0; app < 5; ++app)
                {
                    row->Add(std::make_unique<UI::AppTileView>(static_cast<UI::AppId>(app), 64));
                }
                box.Add(std::move(row));
                auto second = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                second->SetSpacing(6);
                for (uint32_t app = 5; app < UI::AppCount; ++app)
                {
                    second->Add(std::make_unique<UI::AppTileView>(static_cast<UI::AppId>(app), 64));
                }
                box.Add(std::move(second));
            }),
        WidgetCell("styles", {200, 70},
                   [](UI::Box& box)
                   {
                       auto row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
                       row->SetSpacing(8);
                       row->Add(std::make_unique<UI::AppTileView>(UI::AppId::Settings, 40,
                                                                  UI::TileStyle::Full));
                       row->Add(std::make_unique<UI::AppTileView>(UI::AppId::Settings, 24,
                                                                  UI::TileStyle::Small));
                       row->Add(std::make_unique<UI::AppTileView>(UI::AppId::Settings, 24,
                                                                  UI::TileStyle::Plain));
                       box.Add(std::move(row));
                   }),
        WidgetCell(
            "disabled", {70, 70}, [](UI::Box& box)
            { AddStart(box, std::make_unique<UI::AppTileView>(UI::AppId::Terminal, 40), false); }),
    };
}

} // namespace

TEST_CASE("ui button sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("button", ButtonPins, ButtonCells(), 5);
}

TEST_CASE("ui badge sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("badge", BadgePins, BadgeCells(), 4);
}

TEST_CASE("ui separator sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("separator", SeparatorPins, SeparatorCells(), 3);
}

TEST_CASE("ui glyph view sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("glyph-view", GlyphViewPins, GlyphViewCells(), 3);
}

TEST_CASE("ui app tile view sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("app-tile-view", AppTilePins, AppTileCells(), 3);
}

namespace
{

constexpr uint16_t KeyHomeCode = 102;
constexpr uint16_t KeyUpCode = 103;
constexpr uint16_t KeyPageUpCode = 104;
constexpr uint16_t KeyLeftCode = 105;
constexpr uint16_t KeyRightCode = 106;
constexpr uint16_t KeyEndCode = 107;
constexpr uint16_t KeyDownCode = 108;
constexpr uint16_t KeyPageDownCode = 109;

UI::Point Origin(const UI::Widget& widget)
{
    UI::Point origin{0, 0};
    for (const UI::Widget* node = &widget; node != nullptr; node = node->Parent())
    {
        origin.x += node->Bounds().x;
        origin.y += node->Bounds().y;
    }
    return origin;
}

// A pixel of the widget, in its own coordinates.
uint32_t PixelOf(const Rig& rig, const UI::Widget& widget, int32_t x, int32_t y)
{
    const UI::Point origin = Origin(widget);
    return rig.Pixel(origin.x + x, origin.y + y);
}

UI::Point CenterOf(const UI::Widget& widget)
{
    const UI::Point origin = Origin(widget);
    return {origin.x + widget.Bounds().width / 2, origin.y + widget.Bounds().height / 2};
}

int32_t Border(const UI::Theme& theme)
{
    return theme.family == UI::Family::HighContrast ? UI::ContrastBorderWidth : 1;
}

// The indicator's top in a row: centred in the row's height.
int32_t IndicatorTop(const UI::Widget& widget, int32_t height)
{
    return (widget.Bounds().height - height) / 2;
}

const UI::ThemeId AllThemes[] = {UI::ThemeId::Dusk,         UI::ThemeId::Airy,
                                 UI::ThemeId::Ink,          UI::ThemeId::Paper,
                                 UI::ThemeId::Ember,        UI::ThemeId::Terracotta,
                                 UI::ThemeId::ContrastDark, UI::ThemeId::ContrastLight};

// A window with a column holding one control, its callback counts and the clock.
template <typename T> struct One
{
    explicit One(std::unique_ptr<T> widget, UI::Size size = {220, 70},
                 UI::ThemeId theme = UI::ThemeId::Dusk)
        : rig(size, theme)
    {
        control = &rig.Add(std::move(widget));
    }

    Rig rig;
    T* control = nullptr;
};

} // namespace

TEST_CASE("ui toggle sizes: a 16 box, 32x18 switch, the label 7 px after", "[ui]")
{
    UITest::UseSystemFonts();
    const int32_t line = UI::FontOf(UI::TypeRole::Body).LineHeight();
    const int32_t text = UI::FontOf(UI::TypeRole::Body).MeasureText("Remember me");
    UI::CheckBox box;
    CHECK(box.Measure(UI::Unbounded) == UI::Size{16, std::max(16, line)});
    box.SetText("Remember me");
    CHECK(box.Measure(UI::Unbounded) == UI::Size{16 + 7 + text, std::max(16, line)});
    CHECK(box.Measure(40).width == 40);
    CHECK(box.GetRole() == UI::Role::CheckBox);
    CHECK(box.Label() == "Remember me");
    UI::RadioButton radio("Remember me");
    CHECK(radio.Measure(UI::Unbounded) == UI::Size{16 + 7 + text, std::max(16, line)});
    CHECK(radio.GetRole() == UI::Role::RadioButton);
    UI::Switch toggle("Remember me");
    CHECK(toggle.Measure(UI::Unbounded) == UI::Size{32 + 7 + text, std::max(18, line)});
    CHECK(UI::Switch().Measure(UI::Unbounded) == UI::Size{32, std::max(18, line)});
    CHECK(toggle.GetRole() == UI::Role::Switch);
}

TEST_CASE("ui toggle look: check box, radio and switch from the tokens in every theme", "[ui]")
{
    for (const UI::ThemeId id : AllThemes)
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        INFO("theme " << theme.name);
        const uint32_t surface = Rgb(theme.surface);
        const int32_t border = Border(theme);
        Rig rig({260, 120}, id);
        UI::CheckBox& off = rig.Add(std::make_unique<UI::CheckBox>("Off"));
        UI::CheckBox& on = rig.Add(std::make_unique<UI::CheckBox>("On"));
        on.SetChecked(true);
        UI::RadioButton& radio_off = rig.Add(std::make_unique<UI::RadioButton>("Off"));
        UI::RadioButton& radio_on = rig.Add(std::make_unique<UI::RadioButton>("On"));
        radio_on.SetChecked(true);
        rig.driver.Settle();
        const int32_t top = IndicatorTop(off, 16);

        for (int32_t row = 0; row < border; ++row)
        {
            CHECK(PixelOf(rig, off, 8, top + row) == Rgb(theme.muted));
            CHECK(PixelOf(rig, off, row, top + 8) == Rgb(theme.muted));
            CHECK(PixelOf(rig, off, 15 - row, top + 8) == Rgb(theme.muted));
        }
        CHECK(PixelOf(rig, off, 8, top + border) == Rgb(theme.sunken));
        CHECK(PixelOf(rig, off, 8, top + 8) == Rgb(theme.sunken));
        // The rounded corners leave the surface almost alone.
        ExpectNear(PixelOf(rig, off, 0, top), surface, 24);
        ExpectNear(PixelOf(rig, off, 15, top + 15), surface, 24);

        for (int32_t row = 0; row < border; ++row)
        {
            CHECK(PixelOf(rig, on, 8, top + row) == Rgb(theme.accent));
        }
        CHECK(PixelOf(rig, on, 1 + border, top + 8) == Rgb(theme.accent));
        // The glyph's strokes are anti-aliased: some pixel inside is nearer to the glyph colour.
        bool glyph = false;
        for (int32_t y = 2; y < 14; ++y)
        {
            for (int32_t x = 2; x < 14; ++x)
            {
                const uint32_t pixel = PixelOf(rig, on, x, top + y);
                glyph = glyph || std::abs(Channel(pixel, 8) - Channel(Rgb(theme.on_accent), 8)) <
                                     std::abs(Channel(pixel, 8) - Channel(Rgb(theme.accent), 8));
            }
        }
        CHECK(glyph);
        ExpectNear(PixelOf(rig, on, 0, top), surface, 24);

        CHECK(PixelOf(rig, radio_off, 8, top) == Rgb(theme.muted));
        CHECK(PixelOf(rig, radio_off, 0, top + 8) == Rgb(theme.muted));
        CHECK(PixelOf(rig, radio_off, 8, top + 8) == Rgb(theme.sunken));
        ExpectNear(PixelOf(rig, radio_off, 0, top), surface, 24);
        CHECK(PixelOf(rig, radio_on, 8, top) == Rgb(theme.accent));
        CHECK(PixelOf(rig, radio_on, 8, top + 4) == Rgb(theme.accent));
        // The 6 px dot covers 5 to 10 in both directions.
        CHECK(PixelOf(rig, radio_on, 7, top + 7) == Rgb(theme.on_accent));
        CHECK(PixelOf(rig, radio_on, 8, top + 8) == Rgb(theme.on_accent));
        CHECK(PixelOf(rig, radio_on, 7, top + 8) == Rgb(theme.on_accent));
        CHECK(PixelOf(rig, radio_on, 8, top + 7) == Rgb(theme.on_accent));
        CHECK(PixelOf(rig, radio_on, 8, top + 3) == Rgb(theme.accent));
        CHECK(PixelOf(rig, radio_on, 8, top + 11) == Rgb(theme.accent));
        CHECK(PixelOf(rig, radio_on, 3, top + 8) == Rgb(theme.accent));
        CHECK(PixelOf(rig, radio_on, 12, top + 8) == Rgb(theme.accent));
        CHECK(PixelOf(rig, radio_on, 4, top + 8) == Rgb(theme.accent));
        ExpectNear(PixelOf(rig, radio_on, 0, top), surface, 24);
    }
}

TEST_CASE("ui toggle look: the switch's track and knob at both ends", "[ui]")
{
    for (const UI::ThemeId id : AllThemes)
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        INFO("theme " << theme.name);
        Rig rig({120, 90}, id);
        rig.window.SetReduceMotion(true);
        UI::Switch& off = rig.Add(std::make_unique<UI::Switch>());
        UI::Switch& on = rig.Add(std::make_unique<UI::Switch>());
        on.SetChecked(true);
        rig.driver.Settle();
        const int32_t top = IndicatorTop(off, 18);
        // Design 1.6.1: an off switch is `surface` in a `text` border in high contrast.
        const bool contrast = theme.family == UI::Family::HighContrast;
        CHECK(PixelOf(rig, off, 16, top) == Rgb(contrast ? theme.text : theme.line));
        CHECK(PixelOf(rig, off, 28, top + 9) == Rgb(contrast ? theme.surface : theme.line));
        CHECK(PixelOf(rig, off, 2 + 7, top + 9) == Rgb(theme.text));
        CHECK(PixelOf(rig, off, 2 + 3, top + 9) == Rgb(theme.text));
        CHECK(PixelOf(rig, off, 2 + 14 + 3, top + 9) == Rgb(contrast ? theme.surface : theme.line));
        CHECK(PixelOf(rig, off, 0, top) == Rgb(theme.surface));
        CHECK(PixelOf(rig, on, 16, top) == Rgb(theme.accent));
        CHECK(PixelOf(rig, on, 3, top + 9) == Rgb(theme.accent));
        CHECK(PixelOf(rig, on, 16 + 7, top + 9) == Rgb(theme.on_accent));
        CHECK(PixelOf(rig, on, 16 + 14 - 3, top + 9) == Rgb(theme.on_accent));
        CHECK(PixelOf(rig, on, 16 - 3, top + 9) == Rgb(theme.accent));
    }
}

TEST_CASE("ui toggle: the label sits 7 px after the box, in the text colour", "[ui]")
{
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight})
    {
        Rig rig({200, 70}, id);
        UI::CheckBox& box = rig.Add(std::make_unique<UI::CheckBox>("Remember me"));
        const uint32_t surface = Rgb(rig.theme.surface);
        const UI::Point origin = Origin(box);
        bool before = false;
        bool after = false;
        for (int32_t y = 0; y < box.Bounds().height; ++y)
        {
            for (int32_t x = 16; x < box.Bounds().width; ++x)
            {
                const bool inked = rig.Pixel(origin.x + x, origin.y + y) != surface;
                before = before || (inked && x < 16 + 7);
                after = after || (inked && x >= 16 + 7);
            }
        }
        CHECK_FALSE(before);
        CHECK(after);
    }
}

TEST_CASE("ui toggle: the hit area grows to 24 px and the picture does not", "[ui]")
{
    Rig rig({200, 90});
    UI::CheckBox& box = rig.Add(std::make_unique<UI::CheckBox>("Remember me"));
    int count = 0;
    box.SetOnToggled([&](bool) { ++count; });
    const Rectangle bounds = box.Bounds();
    REQUIRE(bounds.height < 24);
    const Rectangle hit = box.HitBounds();
    CHECK(hit.height == 24);
    CHECK(hit.x == bounds.x);
    CHECK(hit.width == bounds.width);
    const int32_t above = (24 - bounds.height) / 2;
    CHECK(hit.y == bounds.y - above);
    // Nothing outside the bounds is painted.
    for (int32_t x = bounds.x; x < bounds.x + bounds.width; ++x)
    {
        CHECK(rig.Pixel(x, bounds.y - 1) == Rgb(rig.theme.surface));
        CHECK(rig.Pixel(x, bounds.y + bounds.height) == Rgb(rig.theme.surface));
    }
    rig.driver.Click(bounds.x + 4, bounds.y - above);
    CHECK(count == 1);
    rig.driver.Click(bounds.x + 4, bounds.y + bounds.height - 1 + (24 - bounds.height - above));
    CHECK(count == 2);
    rig.driver.Click(bounds.x + 4, bounds.y - above - 1);
    rig.driver.Click(bounds.x + 4, hit.y + hit.height);
    CHECK(count == 2);

    UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>());
    CHECK(toggle.HitBounds().height == 24);
    UI::RadioButton& radio = rig.Add(std::make_unique<UI::RadioButton>());
    CHECK(radio.HitBounds().height == 24);
}

TEST_CASE("ui toggle: a click on the box or on the label toggles, a press elsewhere does not",
          "[ui]")
{
    Rig rig({200, 90});
    UI::CheckBox& box = rig.Add(std::make_unique<UI::CheckBox>("Remember me"));
    std::vector<bool> seen;
    box.SetOnToggled([&](bool checked) { seen.push_back(checked); });
    const UI::Point origin = Origin(box);
    rig.driver.Click(origin.x + 8, origin.y + 8);
    CHECK(box.Checked());
    rig.driver.Click(origin.x + box.Bounds().width - 3, origin.y + 8);
    CHECK_FALSE(box.Checked());
    CHECK(seen == std::vector<bool>{true, false});

    // Pressed on it, released outside: nothing.
    rig.driver.Press(origin.x + 8, origin.y + 8);
    rig.driver.Move(origin.x + 8, origin.y + 60);
    rig.driver.Release(origin.x + 8, origin.y + 60);
    CHECK(seen.size() == 2);
    // Pressed elsewhere, released on it: nothing.
    rig.driver.Press(origin.x + 150, origin.y + 60);
    rig.driver.Move(origin.x + 8, origin.y + 8);
    rig.driver.Release(origin.x + 8, origin.y + 8);
    CHECK(seen.size() == 2);
    // Another button: nothing.
    rig.driver.Send(RightButton(true, {origin.x + 8, origin.y + 8}));
    rig.driver.Send(RightButton(false, {origin.x + 8, origin.y + 8}));
    CHECK(seen.size() == 2);
    // SetChecked never calls back.
    box.SetChecked(true);
    box.SetChecked(false);
    CHECK(seen.size() == 2);
}

TEST_CASE("ui toggle: Space activates on the release, repeats and Enter do nothing", "[ui]")
{
    Rig rig({200, 70});
    UI::CheckBox& box = rig.Add(std::make_unique<UI::CheckBox>("Remember me"));
    UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>());
    int count = 0;
    box.SetOnToggled([&](bool) { ++count; });
    toggle.SetOnToggled([&](bool) { ++count; });
    for (UI::Widget* widget : {static_cast<UI::Widget*>(&box), static_cast<UI::Widget*>(&toggle)})
    {
        const int before = count;
        REQUIRE(rig.window.SetFocus(widget, UI::FocusSource::Keyboard));
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
        CHECK(count == before);
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Repeat);
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Repeat);
        CHECK(count == before);
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
        CHECK(count == before + 1);
        // A release with no press, Enter and Control+Space do nothing.
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
        rig.driver.Tap(UI::KeyEnter);
        rig.driver.Tap(KeyKeypadEnter);
        rig.driver.Tap(UI::KeySpace, UI::Mask(UI::Modifier::Control));
        CHECK(count == before + 1);
        // Escape and losing the focus cancel a press.
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
        rig.driver.Key(UI::KeyEscape, UI::KeyAction::Press);
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
        CHECK(count == before + 1);
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Press);
        rig.driver.KeyFocus(false);
        rig.driver.KeyFocus(true);
        rig.driver.Key(UI::KeySpace, UI::KeyAction::Release);
        CHECK(count == before + 1);
    }
    CHECK(box.Checked());
    CHECK(toggle.Checked());
}

TEST_CASE("ui toggle disabled takes no click, no key and no focus, and is faded to 45%", "[ui]")
{
    Rig rig({220, 120});
    UI::CheckBox& box = rig.Add(std::make_unique<UI::CheckBox>("Remember me"));
    UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>("Wi-Fi"));
    UI::RadioButton& radio = rig.Add(std::make_unique<UI::RadioButton>("One"));
    UI::CheckBox& other = rig.Add(std::make_unique<UI::CheckBox>("Other"));
    int count = 0;
    box.SetOnToggled([&](bool) { ++count; });
    toggle.SetOnToggled([&](bool) { ++count; });
    radio.SetOnSelected([&] { ++count; });
    box.SetChecked(true);
    box.SetEnabled(false);
    toggle.SetEnabled(false);
    radio.SetEnabled(false);
    rig.driver.Settle();
    // The unchecked box's border at 45% over the surface.
    ExpectNear(PixelOf(rig, box, 8, IndicatorTop(box, 16)),
               Faded45(Rgb(rig.theme.accent), Rgb(rig.theme.surface)), 2);
    for (UI::Widget* widget : {static_cast<UI::Widget*>(&box), static_cast<UI::Widget*>(&toggle),
                               static_cast<UI::Widget*>(&radio)})
    {
        CHECK_FALSE(rig.window.SetFocus(widget, UI::FocusSource::Keyboard));
        const UI::Point center = CenterOf(*widget);
        rig.driver.Click(center.x, center.y);
        rig.driver.Tap(UI::KeySpace);
    }
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == &other);
    rig.driver.Tap(UI::KeySpace);
    CHECK(other.Checked());
    CHECK(count == 0);
    CHECK(box.Checked());
    CHECK_FALSE(toggle.Checked());
    CHECK_FALSE(radio.Checked());
}

TEST_CASE("ui toggle: the callback may remove the control", "[ui]")
{
    for (const int how : {0, 1, 2})
    {
        for (const int kind : {0, 1, 2})
        {
            Rig rig({200, 70});
            UI::Widget* widget = nullptr;
            int count = 0;
            const auto remove = [&]
            {
                ++count;
                REQUIRE(rig.box->Remove(*widget) == nullptr);
            };
            if (kind == 0)
            {
                auto& control = rig.Add(std::make_unique<UI::CheckBox>("A"));
                control.SetOnToggled([&](bool) { remove(); });
                widget = &control;
            }
            else if (kind == 1)
            {
                auto& control = rig.Add(std::make_unique<UI::Switch>("A"));
                control.SetOnToggled([&](bool) { remove(); });
                widget = &control;
            }
            else
            {
                auto& control = rig.Add(std::make_unique<UI::RadioButton>("A"));
                control.SetOnSelected(remove);
                widget = &control;
            }
            const UI::Point center = CenterOf(*widget);
            REQUIRE(rig.window.SetFocus(widget, UI::FocusSource::Keyboard));
            if (how == 0)
            {
                rig.driver.Click(center.x, center.y);
            }
            else
            {
                rig.driver.Tap(UI::KeySpace);
            }
            rig.driver.Settle();
            CHECK(count == 1);
            CHECK(rig.box->ChildCount() == 0);
            rig.driver.Click(center.x, center.y);
            rig.driver.Tap(UI::KeySpace);
            CHECK(count == 1);
        }
    }
}

namespace
{

// A group of three radios between two buttons, in a window tall enough for them.
struct Group
{
    explicit Group(size_t checked = 3, UI::ThemeId theme = UI::ThemeId::Dusk)
        : rig({220, 170}, theme)
    {
        before = &rig.Button("Before");
        group = &rig.Add(std::make_unique<UI::RadioGroup>(rig.window));
        for (const char* text : {"One", "Two", "Three"})
        {
            radios.push_back(&group->AddRadio(std::make_unique<UI::RadioButton>(text)));
        }
        after = &rig.Button("After");
        group->SetOnChanged([this](size_t index) { changes.push_back(index); });
        group->SetSelected(checked);
        rig.driver.Settle();
    }

    Rig rig;
    UI::PushButton* before = nullptr;
    UI::PushButton* after = nullptr;
    UI::RadioGroup* group = nullptr;
    std::vector<UI::RadioButton*> radios;
    std::vector<size_t> changes;
};

} // namespace

TEST_CASE("ui radio group: one checked at most, set by index or by the radio", "[ui]")
{
    Group test;
    CHECK(test.group->RadioCount() == 3);
    CHECK(test.group->Selected() == 3);
    CHECK(test.group->GetRole() == UI::Role::RadioGroup);
    test.group->SetSelected(1);
    CHECK(test.group->Selected() == 1);
    test.radios[2]->SetChecked(true);
    CHECK(test.group->Selected() == 2);
    CHECK_FALSE(test.radios[1]->Checked());
    test.group->SetSelected(7);
    CHECK(test.group->Selected() == 3);
    for (const UI::RadioButton* radio : test.radios)
    {
        CHECK_FALSE(radio->Checked());
    }
    // A radio added checked loses to the one already checked.
    test.group->SetSelected(0);
    UI::RadioButton& added = test.group->AddRadio(std::make_unique<UI::RadioButton>("Four"));
    added.SetChecked(true);
    CHECK(test.group->Selected() == 3);
    auto late = std::make_unique<UI::RadioButton>("Five");
    late->SetChecked(true);
    UI::RadioButton& five = test.group->AddRadio(std::move(late));
    CHECK(test.group->Selected() == 3);
    CHECK_FALSE(five.Checked());
    // Programmatic changes never call back.
    CHECK(test.changes.empty());
}

TEST_CASE("ui radio group is one Tab stop: the selected radio, else the first", "[ui]")
{
    for (const size_t checked : {size_t{1}, size_t{3}})
    {
        Group test(checked);
        test.rig.driver.Tap(UI::KeyTab);
        CHECK(test.rig.window.Focus() == test.before);
        test.rig.driver.Tap(UI::KeyTab);
        CHECK(test.rig.window.Focus() == test.radios[checked == 3 ? 0 : checked]);
        test.rig.driver.Tap(UI::KeyTab);
        CHECK(test.rig.window.Focus() == test.after);
        test.rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
        CHECK(test.rig.window.Focus() == test.radios[checked == 3 ? 0 : checked]);
        test.rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
        CHECK(test.rig.window.Focus() == test.before);
    }
}

TEST_CASE("ui radio group: arrows select and focus the next, wrapping, skipping disabled", "[ui]")
{
    Group test(0);
    REQUIRE(test.rig.window.SetFocus(test.radios[0], UI::FocusSource::Keyboard));
    test.rig.driver.Tap(KeyDownCode);
    CHECK(test.group->Selected() == 1);
    CHECK(test.rig.window.Focus() == test.radios[1]);
    CHECK(test.rig.window.FocusRingShown());
    test.rig.driver.Tap(KeyRightCode);
    CHECK(test.group->Selected() == 2);
    test.rig.driver.Tap(KeyDownCode);
    CHECK(test.group->Selected() == 0);
    CHECK(test.rig.window.Focus() == test.radios[0]);
    test.rig.driver.Tap(KeyUpCode);
    CHECK(test.group->Selected() == 2);
    test.rig.driver.Tap(KeyLeftCode);
    CHECK(test.group->Selected() == 1);
    CHECK(test.changes == std::vector<size_t>{1, 2, 0, 2, 1});

    test.radios[0]->SetEnabled(false);
    test.rig.driver.Settle();
    test.rig.driver.Tap(KeyLeftCode);
    CHECK(test.group->Selected() == 2);
    test.rig.driver.Tap(KeyRightCode);
    CHECK(test.group->Selected() == 1);
    // A repeat moves too; a release does not; Control and the other keys do not.
    test.rig.driver.Key(KeyDownCode, UI::KeyAction::Repeat);
    CHECK(test.group->Selected() == 2);
    test.rig.driver.Key(KeyDownCode, UI::KeyAction::Release);
    CHECK(test.group->Selected() == 2);
    test.rig.driver.Tap(KeyDownCode, UI::Mask(UI::Modifier::Control));
    test.rig.driver.Tap(KeyHomeCode);
    CHECK(test.group->Selected() == 2);
    // Still one Tab stop, on the selected radio.
    test.rig.driver.Tap(UI::KeyTab);
    CHECK(test.rig.window.Focus() == test.after);
    test.rig.driver.Tap(UI::KeyTab, UI::Mask(UI::Modifier::Shift));
    CHECK(test.rig.window.Focus() == test.radios[2]);
}

TEST_CASE("ui radio group: with nothing selected an arrow selects the neighbour of the focus",
          "[ui]")
{
    Group test;
    test.rig.driver.Tap(UI::KeyTab);
    test.rig.driver.Tap(UI::KeyTab);
    REQUIRE(test.rig.window.Focus() == test.radios[0]);
    test.rig.driver.Tap(UI::KeySpace);
    CHECK(test.group->Selected() == 0);
    CHECK(test.changes == std::vector<size_t>{0});
    // Space on the selected one changes nothing and calls nothing.
    test.rig.driver.Tap(UI::KeySpace);
    CHECK(test.changes == std::vector<size_t>{0});
}

TEST_CASE("ui radio group: a click selects and focuses without the ring", "[ui]")
{
    Group test(0);
    int selected = 0;
    test.radios[2]->SetOnSelected([&] { ++selected; });
    const UI::Point point = CenterOf(*test.radios[2]);
    test.rig.driver.Click(point.x, point.y);
    CHECK(test.group->Selected() == 2);
    CHECK(test.rig.window.Focus() == test.radios[2]);
    CHECK_FALSE(test.rig.window.FocusRingShown());
    CHECK(selected == 1);
    CHECK(test.changes == std::vector<size_t>{2});
    // A click on the selected one changes nothing.
    test.rig.driver.Click(point.x, point.y);
    CHECK(selected == 1);
    CHECK(test.changes.size() == 1);
    // The label counts.
    const UI::Point label = {Origin(*test.radios[1]).x + test.radios[1]->Bounds().width - 3,
                             CenterOf(*test.radios[1]).y};
    test.rig.driver.Click(label.x, label.y);
    CHECK(test.group->Selected() == 1);
}

TEST_CASE("ui radio group: choosing by code moves a focus that sat in the group", "[ui]")
{
    Group test(0);
    REQUIRE(test.rig.window.SetFocus(test.radios[0], UI::FocusSource::Keyboard));
    test.group->SetSelected(2);
    test.rig.driver.Settle();
    CHECK(test.rig.window.Focus() == test.radios[2]);
    test.group->SetSelected(9);
    test.rig.driver.Settle();
    CHECK(test.rig.window.Focus() == test.radios[0]);
    // A focus elsewhere stays.
    REQUIRE(test.rig.window.SetFocus(test.after, UI::FocusSource::Keyboard));
    test.group->SetSelected(1);
    test.rig.driver.Settle();
    CHECK(test.rig.window.Focus() == test.after);
}

TEST_CASE("ui radio group: a disabled group takes nothing, the callback may remove it", "[ui]")
{
    {
        Group test(0);
        test.group->SetEnabled(false);
        test.rig.driver.Settle();
        const UI::Point point = CenterOf(*test.radios[2]);
        test.rig.driver.Click(point.x, point.y);
        test.rig.driver.Tap(UI::KeyTab);
        CHECK(test.rig.window.Focus() == test.before);
        test.rig.driver.Tap(UI::KeyTab);
        CHECK(test.rig.window.Focus() == test.after);
        CHECK(test.group->Selected() == 0);
    }
    for (const int how : {0, 1})
    {
        Group test(0);
        UI::Box* box = test.rig.box;
        UI::RadioGroup* group = test.group;
        int count = 0;
        group->SetOnChanged(
            [&](size_t)
            {
                ++count;
                REQUIRE(box->Remove(*group) == nullptr);
            });
        REQUIRE(test.rig.window.SetFocus(test.radios[0], UI::FocusSource::Keyboard));
        if (how == 0)
        {
            const UI::Point point = CenterOf(*test.radios[2]);
            test.rig.driver.Click(point.x, point.y);
        }
        else
        {
            test.rig.driver.Tap(KeyDownCode);
        }
        test.rig.driver.Settle();
        CHECK(count == 1);
        test.rig.driver.Tap(UI::KeyTab);
        test.rig.driver.Tap(KeyDownCode);
        CHECK(count == 1);
    }
}

TEST_CASE("ui radio button outside a group is a Tab stop that only checks itself", "[ui]")
{
    Rig rig({200, 100});
    UI::RadioButton& first = rig.Add(std::make_unique<UI::RadioButton>("A"));
    UI::RadioButton& second = rig.Add(std::make_unique<UI::RadioButton>("B"));
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == &first);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == &second);
    rig.driver.Tap(UI::KeySpace);
    CHECK(second.Checked());
    rig.driver.Tap(UI::KeySpace);
    CHECK(second.Checked());
    rig.driver.Tap(KeyDownCode);
    CHECK(rig.window.Focus() == &second);
    first.SetChecked(true);
    CHECK(second.Checked());
}

namespace
{

uint32_t MixColors(uint32_t from, uint32_t to, int32_t milli)
{
    uint32_t result = 0;
    for (const int shift : {0, 8, 16})
    {
        const double a = Channel(from, shift);
        const double b = Channel(to, shift);
        result |= static_cast<uint32_t>(std::lround(a + (b - a) * milli / 1000.0)) << shift;
    }
    return result;
}

// The switch as design 1.6 draws it with the motion at `milli` thousandths toward `on`, built from
// shapes here and not from the control.
Graphics::Surface ReferenceSwitch(const UI::Theme& theme, int32_t milli, bool on)
{
    Graphics::Surface surface(32, 18);
    surface.Fill(Rgb(theme.surface));
    Graphics::Canvas canvas(surface);
    if (theme.family == UI::Family::HighContrast)
    {
        canvas.FillRoundedRectangle({0, 0, 32, 18}, 9,
                                    MixColors(Rgb(theme.surface), Rgb(theme.accent), milli) |
                                        0xFF000000U);
        canvas.StrokeRoundedRectangle({0, 0, 32, 18}, 9, UI::ContrastBorderWidth,
                                      MixColors(Rgb(theme.text), Rgb(theme.accent), milli) |
                                          0xFF000000U);
    }
    else
    {
        canvas.FillRoundedRectangle(
            {0, 0, 32, 18}, 9, MixColors(Rgb(theme.line), Rgb(theme.accent), milli) | 0xFF000000U);
    }
    const int32_t left = 2 + (14 * milli + 500) / 1000;
    canvas.FillRoundedRectangle({left, 2, 14, 14}, 7, on ? theme.on_accent : theme.text);
    return surface;
}

int32_t Eased(int32_t time_milli)
{
    return UI::Ease(time_milli, UI::StandardEasing());
}

// How many pixels of the switch differ from the reference, a colour or so of rounding aside.
int32_t SwitchDifference(const Rig& rig, const UI::Switch& toggle,
                         const Graphics::Surface& reference)
{
    const UI::Point origin = Origin(toggle);
    const int32_t top = IndicatorTop(toggle, 18);
    int32_t different = 0;
    for (int32_t y = 0; y < 18; ++y)
    {
        for (int32_t x = 0; x < 32; ++x)
        {
            const uint32_t actual = rig.Pixel(origin.x + x, origin.y + top + y);
            const uint32_t expected = Rgb(reference.PixelAt(x, y));
            for (const int shift : {0, 8, 16})
            {
                if (std::abs(Channel(actual, shift) - Channel(expected, shift)) > 2)
                {
                    ++different;
                    break;
                }
            }
        }
    }
    return different;
}

} // namespace

TEST_CASE("ui switch: the knob and the track move over 120 ms along the easing", "[ui]")
{
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::Paper, UI::ThemeId::ContrastDark})
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        Rig rig({120, 50}, id);
        UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>());
        CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(theme, 0, false)) == 0);
        std::vector<bool> seen;
        toggle.SetOnToggled([&](bool checked) { seen.push_back(checked); });
        rig.driver.Click(CenterOf(toggle).x, CenterOf(toggle).y);
        CHECK(seen == std::vector<bool>{true});
        // The animation starts at the next frame, from rest.
        rig.driver.Frame();
        CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(theme, 0, true)) == 0);
        for (const int32_t at : {20, 40, 60, 80, 100, 120, 150})
        {
            rig.driver.now = static_cast<uint64_t>(at);
            rig.driver.Frame();
            const int32_t milli = at >= 120 ? 1000 : Eased(at * 1000 / 120);
            INFO("at " << at << " ms, " << milli << "/1000");
            CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(theme, milli, true)) == 0);
        }
        // Back: the same way down.
        rig.driver.Click(CenterOf(toggle).x, CenterOf(toggle).y);
        rig.driver.Frame();
        rig.driver.now += 60;
        rig.driver.Frame();
        CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(theme, 1000 - Eased(500), false)) == 0);
        rig.driver.now += 200;
        rig.driver.Frame();
        CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(theme, 0, false)) == 0);
    }
}

TEST_CASE("ui switch: a reversal in the middle starts from where the knob is", "[ui]")
{
    Rig rig({120, 50});
    UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>());
    toggle.SetChecked(true);
    rig.driver.Frame();
    rig.driver.now = 60;
    rig.driver.Frame();
    REQUIRE(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, Eased(500), true)) == 0);
    toggle.SetChecked(false);
    rig.driver.Frame();
    // The frame of the reversal keeps the position and the track colour; the knob's own colour
    // follows the new target at once, as in the prototype.
    CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, Eased(500), false)) == 0);
    rig.driver.now = 90;
    rig.driver.Frame();
    // 30 ms into a 120 ms movement back from the middle, eased.
    const int32_t start = Eased(500);
    const int32_t milli = start - start * Eased(250) / 1000;
    CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, milli, false)) == 0);
    rig.driver.now = 400;
    rig.driver.Frame();
    CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, 0, false)) == 0);
}

TEST_CASE("ui switch: reduced motion jumps, and no frame is asked for", "[ui]")
{
    Rig rig({120, 50});
    UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>());
    rig.window.SetReduceMotion(true);
    toggle.SetChecked(true);
    CHECK_FALSE(rig.window.Animating());
    rig.driver.Frame();
    CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, 1000, true)) == 0);
    rig.driver.Click(CenterOf(toggle).x, CenterOf(toggle).y);
    CHECK_FALSE(rig.window.Animating());
    rig.driver.Frame();
    CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, 0, false)) == 0);
    // Reduced motion on while the knob is travelling: the next retarget jumps.
    rig.window.SetReduceMotion(false);
    toggle.SetChecked(true);
    rig.driver.Frame();
    rig.window.SetReduceMotion(true);
    toggle.SetChecked(false);
    rig.driver.now = 10;
    rig.driver.Frame();
    rig.driver.now = 11;
    rig.driver.Frame();
    CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, 0, false)) == 0);
}

TEST_CASE("ui switch: frames are asked for while it moves and stop when it ends", "[ui]")
{
    Rig rig({120, 50});
    UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>());
    while (rig.host.TakeFrameReady())
    {
        rig.window.Frame(0);
    }
    const size_t before = rig.host.RequestCount();
    toggle.SetChecked(true);
    toggle.SetChecked(false);
    toggle.SetChecked(true);
    CHECK(rig.window.Animating());
    CHECK(rig.host.RequestCount() == before + 1);
    int frames = 0;
    uint64_t now = 0;
    while (rig.host.TakeFrameReady())
    {
        REQUIRE(frames < 50);
        rig.window.Frame(now);
        now += 16;
        ++frames;
    }
    CHECK(frames >= 7);
    CHECK(frames <= 10);
    CHECK_FALSE(rig.window.Animating());
    CHECK_FALSE(rig.window.RequestOutstanding());
    const size_t settled = rig.host.RequestCount();
    CHECK_FALSE(rig.window.Frame(now));
    CHECK(rig.host.RequestCount() == settled);
    // A state change that does not change the state asks for nothing.
    toggle.SetChecked(true);
    CHECK(rig.host.RequestCount() == settled);
    CHECK_FALSE(rig.window.Animating());
    CHECK(SwitchDifference(rig, toggle, ReferenceSwitch(rig.theme, 1000, true)) == 0);
}

TEST_CASE("ui switch damage: a change repaints the switch and nothing else", "[ui]")
{
    Rig rig({160, 100});
    UI::CheckBox& above = rig.Add(std::make_unique<UI::CheckBox>("Above"));
    UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>("Wi-Fi"));
    UI::CheckBox& below = rig.Add(std::make_unique<UI::CheckBox>("Below"));
    const size_t frames = rig.host.Frames().size();
    toggle.SetChecked(true);
    rig.driver.Frame();
    rig.driver.now = 60;
    rig.driver.Frame();
    rig.driver.now = 200;
    rig.driver.Frame();
    const Rectangle bounds = toggle.Bounds();
    REQUIRE(rig.host.Frames().size() > frames);
    for (size_t index = frames; index < rig.host.Frames().size(); ++index)
    {
        const Rectangle painted = rig.host.Frames()[index].Bounds();
        CHECK(painted.x >= bounds.x);
        CHECK(painted.y >= bounds.y);
        CHECK(painted.x + painted.width <= bounds.x + bounds.width);
        CHECK(painted.y + painted.height <= bounds.y + bounds.height);
    }
    const size_t before = rig.host.Frames().size();
    above.SetChecked(true);
    rig.driver.Settle();
    const Rectangle other = above.Bounds();
    REQUIRE(rig.host.Frames().size() > before);
    for (size_t index = before; index < rig.host.Frames().size(); ++index)
    {
        const Rectangle painted = rig.host.Frames()[index].Bounds();
        CHECK(painted.y + painted.height <= other.y + other.height);
        CHECK_FALSE(rig.host.Frames()[index].Contains(below.Bounds().x + 3, below.Bounds().y + 3));
    }
}

namespace
{

struct Segments
{
    explicit Segments(UI::ThemeId theme = UI::ThemeId::Dusk, bool natural = true,
                      UI::Size size = {260, 70})
        : rig(size, theme)
    {
        auto control = std::make_unique<UI::SegmentedControl>();
        for (const char* text : {"Small", "Medium", "Large"})
        {
            control->AddItem(text);
        }
        control->SetOnChanged([this](size_t index) { changes.push_back(index); });
        segments = &rig.Add(std::move(control), natural);
        font = &UI::FontOf(UI::TypeRole::Body);
    }

    // Where an item begins in the control (its divider included), at the natural width.
    int32_t Edge(size_t index) const
    {
        int32_t edge = 0;
        for (size_t at = 0; at < index; ++at)
        {
            edge += 1 + font->MeasureText(segments->ItemText(at).c_str()) + 20;
        }
        return edge;
    }

    int32_t Middle(size_t index) const
    {
        return (Edge(index) + Edge(index + 1)) / 2;
    }

    Rig rig;
    UI::SegmentedControl* segments = nullptr;
    const Graphics::Font* font = nullptr;
    std::vector<size_t> changes;
};

} // namespace

TEST_CASE("ui segmented control measures its items padded 4 10 with 1 px dividers", "[ui]")
{
    Segments test;
    const Graphics::Font& font = *test.font;
    int32_t width = 2;
    for (const char* text : {"Small", "Medium", "Large"})
    {
        width += font.MeasureText(text) + 20;
    }
    width += 2;
    const UI::Size size = test.segments->Measure(UI::Unbounded);
    CHECK(size == UI::Size{width, font.LineHeight() + 10});
    CHECK(test.segments->Bounds().width == width);
    CHECK(test.segments->Measure(50).width == 50);
    CHECK(test.segments->GetRole() == UI::Role::SegmentedControl);
    CHECK(UI::SegmentedControl().Measure(UI::Unbounded).width == 2);
    CHECK(test.segments->Selected() == 3);
    CHECK(test.segments->ItemText(1) == "Medium");
    CHECK(test.segments->ItemText(9).empty());
}

TEST_CASE("ui segmented control look: border, dividers, selected item in every theme", "[ui]")
{
    for (const UI::ThemeId id : AllThemes)
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        INFO("theme " << theme.name);
        Segments test(id);
        const int32_t border = Border(theme);
        test.segments->SetSelected(1);
        test.rig.driver.Settle();
        const UI::Widget& control = *test.segments;
        const int32_t height = control.Bounds().height;
        CHECK(PixelOf(test.rig, control, test.Middle(0), 0) == Rgb(theme.line));
        CHECK(PixelOf(test.rig, control, test.Middle(0), height - 1) == Rgb(theme.line));
        CHECK(PixelOf(test.rig, control, 0, height / 2) == Rgb(theme.line));
        CHECK(PixelOf(test.rig, control, test.Edge(3), height / 2) == Rgb(theme.line));
        // The empty padding: sunken beside, accent in the selected item.
        CHECK(PixelOf(test.rig, control, test.Edge(0) + 3 + border, height / 2) ==
              Rgb(theme.sunken));
        CHECK(PixelOf(test.rig, control, test.Edge(2) + 4 + border, height / 2) ==
              Rgb(theme.sunken));
        CHECK(PixelOf(test.rig, control, test.Edge(1) + 6, 3) == Rgb(theme.accent));
        CHECK(PixelOf(test.rig, control, test.Edge(2) - 3, height - 4) == Rgb(theme.accent));
        // The dividers.
        CHECK(PixelOf(test.rig, control, test.Edge(1), height / 2) == Rgb(theme.line));
        CHECK(PixelOf(test.rig, control, test.Edge(2), height / 2) == Rgb(theme.line));
        // The rounded outer corners of the selected item are not accent; its inner ones are
        // straight.
        CHECK(PixelOf(test.rig, control, test.Edge(1) + 2, border) == Rgb(theme.accent));

        const auto has = [&](size_t item, uint32_t color)
        {
            for (int32_t y = 4; y < height - 4; ++y)
            {
                for (int32_t x = test.Edge(item) + 2; x < test.Edge(item + 1) - 2; ++x)
                {
                    if (PixelOf(test.rig, control, x, y) == color)
                    {
                        return true;
                    }
                }
            }
            return false;
        };
        CHECK(has(0, Rgb(theme.text)));
        const bool distinct =
            Rgb(theme.on_accent) != Rgb(theme.text) && Rgb(theme.on_accent) != Rgb(theme.sunken);
        if (distinct)
        {
            CHECK_FALSE(has(0, Rgb(theme.on_accent)));
        }
        CHECK(has(1, Rgb(theme.on_accent)));
        if (distinct)
        {
            CHECK_FALSE(has(1, Rgb(theme.text)));
        }
        CHECK(has(2, Rgb(theme.text)));
        // The first and last item's outer corners are rounded by the control's radius of 4.
        test.segments->SetSelected(0);
        test.rig.driver.Settle();
        ExpectNear(PixelOf(test.rig, control, 0, 0), Rgb(theme.surface), 24);
        CHECK(PixelOf(test.rig, control, 4 + border, border) == Rgb(theme.accent));
    }
}

TEST_CASE("ui segmented control: a click selects the item under its press and release", "[ui]")
{
    Segments test;
    const UI::Point origin = Origin(*test.segments);
    const int32_t y = origin.y + 13;
    test.rig.driver.Click(origin.x + test.Middle(1), y);
    CHECK(test.segments->Selected() == 1);
    test.rig.driver.Click(origin.x + test.Middle(1), y);
    CHECK(test.changes == std::vector<size_t>{1});
    test.rig.driver.Click(origin.x + test.Middle(2), y);
    test.rig.driver.Click(origin.x + test.Edge(1), y);
    CHECK(test.segments->Selected() == 1);
    CHECK(test.rig.window.Focus() == test.segments);
    CHECK_FALSE(test.rig.window.FocusRingShown());
    // Another item at the release, outside it, a right click: nothing.
    test.rig.driver.Press(origin.x + test.Middle(0), y);
    test.rig.driver.Move(origin.x + test.Middle(2), y);
    test.rig.driver.Release(origin.x + test.Middle(2), y);
    test.rig.driver.Press(origin.x + test.Middle(0), y);
    test.rig.driver.Move(origin.x + test.Middle(0), y + 60);
    test.rig.driver.Release(origin.x + test.Middle(0), y + 60);
    test.rig.driver.Send(RightButton(true, {origin.x + test.Middle(2), y}));
    test.rig.driver.Send(RightButton(false, {origin.x + test.Middle(2), y}));
    CHECK(test.segments->Selected() == 1);
    CHECK(test.changes == std::vector<size_t>{1, 2, 1});
    // The control's own padding strip at the far end still belongs to the last item.
    test.rig.driver.Click(origin.x + test.Edge(3), y);
    CHECK(test.segments->Selected() == 2);
}

TEST_CASE("ui segmented control: arrows move the selection round, it is one Tab stop", "[ui]")
{
    Segments test;
    UI::PushButton& after = test.rig.Button("After");
    test.rig.driver.Tap(UI::KeyTab);
    CHECK(test.rig.window.Focus() == test.segments);
    CHECK(test.rig.window.FocusRingShown());
    test.rig.driver.Tap(KeyRightCode);
    CHECK(test.segments->Selected() == 0);
    test.rig.driver.Tap(KeyRightCode);
    test.rig.driver.Tap(KeyDownCode);
    CHECK(test.segments->Selected() == 2);
    test.rig.driver.Tap(KeyRightCode);
    CHECK(test.segments->Selected() == 0);
    test.rig.driver.Tap(KeyLeftCode);
    CHECK(test.segments->Selected() == 2);
    test.rig.driver.Tap(KeyUpCode);
    CHECK(test.segments->Selected() == 1);
    CHECK(test.changes == std::vector<size_t>{0, 1, 2, 0, 2, 1});
    test.rig.driver.Key(KeyRightCode, UI::KeyAction::Repeat);
    CHECK(test.segments->Selected() == 2);
    test.rig.driver.Key(KeyRightCode, UI::KeyAction::Release);
    test.rig.driver.Tap(KeyRightCode, UI::Mask(UI::Modifier::Control));
    test.rig.driver.Tap(KeyHomeCode);
    CHECK(test.segments->Selected() == 2);
    test.rig.driver.Tap(UI::KeyTab);
    CHECK(test.rig.window.Focus() == &after);
    // From nothing selected, Left takes the last item.
    test.segments->SetSelected(9);
    CHECK(test.segments->Selected() == 3);
    REQUIRE(test.rig.window.SetFocus(test.segments, UI::FocusSource::Keyboard));
    test.rig.driver.Tap(KeyLeftCode);
    CHECK(test.segments->Selected() == 2);
    // SetSelected never calls back.
    test.segments->SetSelected(0);
    CHECK(test.changes.size() == 8);
}

TEST_CASE("ui segmented control disabled, empty, or removed by its callback", "[ui]")
{
    {
        Segments test;
        test.segments->SetEnabled(false);
        test.rig.driver.Settle();
        const UI::Point origin = Origin(*test.segments);
        test.rig.driver.Click(origin.x + test.Middle(1), origin.y + 13);
        CHECK_FALSE(test.rig.window.SetFocus(test.segments, UI::FocusSource::Keyboard));
        test.rig.driver.Tap(KeyRightCode);
        CHECK(test.changes.empty());
        CHECK(test.segments->Selected() == 3);
    }
    {
        Rig rig({100, 60});
        UI::SegmentedControl& empty = rig.Add(std::make_unique<UI::SegmentedControl>());
        CHECK_FALSE(empty.Focusable());
        rig.driver.Tap(UI::KeyTab);
        CHECK(rig.window.Focus() == nullptr);
        rig.driver.Click(rig.Center(empty).x, rig.Center(empty).y);
    }
    for (const int how : {0, 1})
    {
        Segments test;
        int count = 0;
        UI::Box* box = test.rig.box;
        UI::SegmentedControl* control = test.segments;
        control->SetOnChanged(
            [&](size_t)
            {
                ++count;
                REQUIRE(box->Remove(*control) == nullptr);
            });
        const UI::Point origin = Origin(*control);
        const UI::Point point{origin.x + test.Middle(1), origin.y + 13};
        REQUIRE(test.rig.window.SetFocus(control, UI::FocusSource::Keyboard));
        if (how == 0)
        {
            test.rig.driver.Click(point.x, point.y);
        }
        else
        {
            test.rig.driver.Tap(KeyRightCode);
        }
        test.rig.driver.Settle();
        CHECK(count == 1);
        test.rig.driver.Click(point.x, point.y);
        test.rig.driver.Tap(KeyRightCode);
        CHECK(count == 1);
    }
}

TEST_CASE("ui segmented control: width beyond the natural one is shared among the items", "[ui]")
{
    Segments test(UI::ThemeId::Dusk, false, {300, 70});
    const Rectangle bounds = test.segments->Bounds();
    CHECK(bounds.width == 300 - 24);
    test.segments->SetSelected(2);
    test.rig.driver.Settle();
    const UI::Point origin = Origin(*test.segments);
    // The right border is at the far edge and the selected last item reaches it.
    CHECK(test.rig.Pixel(origin.x + bounds.width - 1, origin.y + 13) == Rgb(test.rig.theme.line));
    CHECK(test.rig.Pixel(origin.x + bounds.width - 3, origin.y + 13) == Rgb(test.rig.theme.accent));
    // A click near the right end hits the last item, one near the left the first.
    test.rig.driver.Click(origin.x + 6, origin.y + 13);
    CHECK(test.segments->Selected() == 0);
    test.rig.driver.Click(origin.x + bounds.width - 6, origin.y + 13);
    CHECK(test.segments->Selected() == 2);
}

TEST_CASE("ui segmented control damage: a change repaints the control", "[ui]")
{
    Segments test;
    UI::CheckBox& below = test.rig.Add(std::make_unique<UI::CheckBox>("Below"));
    const size_t frames = test.rig.host.Frames().size();
    test.segments->SetSelected(1);
    test.rig.driver.Settle();
    const Rectangle bounds = test.segments->Bounds();
    REQUIRE(test.rig.host.Frames().size() > frames);
    for (size_t index = frames; index < test.rig.host.Frames().size(); ++index)
    {
        const Rectangle painted = test.rig.host.Frames()[index].Bounds();
        CHECK(painted.x >= bounds.x);
        CHECK(painted.y >= bounds.y);
        CHECK(painted.x + painted.width <= bounds.x + bounds.width);
        CHECK(painted.y + painted.height <= bounds.y + bounds.height);
        CHECK_FALSE(
            test.rig.host.Frames()[index].Contains(below.Bounds().x + 3, below.Bounds().y + 3));
    }
}

namespace
{

struct SliderRig
{
    explicit SliderRig(UI::ThemeId theme = UI::ThemeId::Dusk) : rig({220, 70}, theme)
    {
        slider = &rig.Add(std::make_unique<UI::Slider>(), false);
        width = slider->Bounds().width;
        // One pixel of travel per value, so a value is a thumb position.
        slider->SetRange(0, width - 14);
        slider->SetOnChanged([this](int32_t value) { changes.push_back(value); });
        rig.driver.Settle();
    }

    UI::Point At(int32_t x, int32_t y = 8) const
    {
        const UI::Point origin = Origin(*slider);
        return {origin.x + x, origin.y + y};
    }

    Rig rig;
    UI::Slider* slider = nullptr;
    int32_t width = 0;
    std::vector<int32_t> changes;
};

} // namespace

TEST_CASE("ui slider is 16 high and fills the width it is given", "[ui]")
{
    UI::Slider slider;
    CHECK(slider.Measure(UI::Unbounded) == UI::Size{140, 16});
    CHECK(slider.Measure(90) == UI::Size{90, 16});
    CHECK(slider.GetRole() == UI::Role::Slider);
    CHECK(slider.Minimum() == 0);
    CHECK(slider.Maximum() == 100);
    CHECK(slider.Step() == 1);
    CHECK(slider.Value() == 0);
}

TEST_CASE("ui slider look: a 4 px track, accent up to the thumb, a 14 px thumb", "[ui]")
{
    for (const UI::ThemeId id : AllThemes)
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        INFO("theme " << theme.name);
        SliderRig test(id);
        const UI::Widget& slider = *test.slider;
        const int32_t travel = test.width - 14;
        for (const int32_t value : {0, 70, travel})
        {
            test.slider->SetValue(value);
            test.rig.driver.Settle();
            INFO("value " << value);
            const int32_t left = value;
            // The thumb: accent ring of 2, text inside; 14 square.
            CHECK(PixelOf(test.rig, slider, left + 7, 8) == Rgb(theme.text));
            CHECK(PixelOf(test.rig, slider, left + 7, 4) == Rgb(theme.text));
            CHECK(PixelOf(test.rig, slider, left + 1, 8) == Rgb(theme.accent));
            CHECK(PixelOf(test.rig, slider, left + 12, 8) == Rgb(theme.accent));
            CHECK(PixelOf(test.rig, slider, left + 7, 2) == Rgb(theme.accent));
            CHECK(PixelOf(test.rig, slider, left + 7, 13) == Rgb(theme.accent));
            CHECK(PixelOf(test.rig, slider, left + 7, 0) == Rgb(theme.surface));
            CHECK(PixelOf(test.rig, slider, left + 7, 15) == Rgb(theme.surface));
            if (left > 3)
            {
                CHECK(PixelOf(test.rig, slider, left - 2, 7) == Rgb(theme.accent));
                CHECK(PixelOf(test.rig, slider, left - 2, 6) == Rgb(theme.accent));
                CHECK(PixelOf(test.rig, slider, left - 2, 9) == Rgb(theme.accent));
                CHECK(PixelOf(test.rig, slider, left - 2, 5) == Rgb(theme.surface));
                CHECK(PixelOf(test.rig, slider, left - 2, 10) == Rgb(theme.surface));
            }
            if (left + 16 < test.width - 3)
            {
                CHECK(PixelOf(test.rig, slider, left + 16, 7) == Rgb(theme.line));
                CHECK(PixelOf(test.rig, slider, test.width - 3, 7) == Rgb(theme.line));
            }
        }
        // The track's ends are rounded by 2: the corner pixel is not the track's colour.
        test.slider->SetValue(travel / 2);
        test.rig.driver.Settle();
        CHECK(PixelOf(test.rig, slider, test.width - 1, 6) != Rgb(theme.line));
        CHECK(PixelOf(test.rig, slider, 0, 6) != Rgb(theme.accent));
        CHECK(PixelOf(test.rig, slider, test.width - 3, 7) == Rgb(theme.line));
        CHECK(PixelOf(test.rig, slider, 2, 7) == Rgb(theme.accent));
    }
}

TEST_CASE("ui slider: a click on the track puts the thumb there, a drag follows the pointer",
          "[ui]")
{
    SliderRig test;
    test.rig.driver.Press(test.At(57).x, test.At(57).y);
    CHECK(test.slider->Value() == 50);
    CHECK(test.rig.window.Focus() == test.slider);
    CHECK_FALSE(test.rig.window.FocusRingShown());
    // The pointer leaves the slider on a drag: the capture goes on, and it clamps at both ends.
    test.rig.driver.Move(test.At(90, 40).x, test.At(90, 40).y);
    CHECK(test.slider->Value() == 83);
    test.rig.driver.Move(test.At(4000, 60).x, test.At(4000, 60).y);
    CHECK(test.slider->Value() == test.width - 14);
    test.rig.driver.Move(test.At(-500, 60).x, test.At(-500, 60).y);
    CHECK(test.slider->Value() == 0);
    test.rig.driver.Release(test.At(-500, 60).x, test.At(-500, 60).y);
    const std::vector<int32_t> done = test.changes;
    test.rig.driver.Move(test.At(100).x, test.At(100).y);
    CHECK(test.slider->Value() == 0);
    CHECK(test.changes == done);
    CHECK(done == std::vector<int32_t>{50, 83, test.width - 14, 0});
    // A press on the thumb does not move it, and it is held where it was taken.
    test.slider->SetValue(60);
    test.changes.clear();
    test.rig.driver.Press(test.At(60 + 2).x, test.At(60 + 2).y);
    CHECK(test.slider->Value() == 60);
    CHECK(test.changes.empty());
    test.rig.driver.Move(test.At(60 + 12).x, test.At(60 + 12).y);
    CHECK(test.slider->Value() == 70);
    test.rig.driver.Move(test.At(60 - 5).x, test.At(60 - 5).y);
    CHECK(test.slider->Value() == 53);
    test.rig.driver.Release(test.At(60 - 5).x, test.At(60 - 5).y);
    // A move with the button up and a right click do nothing.
    test.rig.driver.Move(test.At(100).x, test.At(100).y);
    test.rig.driver.Send(RightButton(true, test.At(120)));
    test.rig.driver.Send(RightButton(false, test.At(120)));
    CHECK(test.slider->Value() == 53);
}

TEST_CASE("ui slider: arrows, Page Up and Down, Home and End, with a step", "[ui]")
{
    SliderRig test;
    test.slider->SetRange(32, 64);
    test.slider->SetStep(4);
    test.slider->SetValue(48);
    REQUIRE(test.rig.window.SetFocus(test.slider, UI::FocusSource::Keyboard));
    test.changes.clear();
    test.rig.driver.Tap(KeyRightCode);
    CHECK(test.slider->Value() == 52);
    test.rig.driver.Tap(KeyUpCode);
    CHECK(test.slider->Value() == 56);
    test.rig.driver.Tap(KeyLeftCode);
    test.rig.driver.Tap(KeyDownCode);
    CHECK(test.slider->Value() == 48);
    test.rig.driver.Key(KeyRightCode, UI::KeyAction::Repeat);
    CHECK(test.slider->Value() == 52);
    test.rig.driver.Key(KeyRightCode, UI::KeyAction::Release);
    test.rig.driver.Tap(KeyPageUpCode);
    CHECK(test.slider->Value() == 64);
    test.rig.driver.Tap(KeyRightCode);
    CHECK(test.slider->Value() == 64);
    test.rig.driver.Tap(KeyPageDownCode);
    CHECK(test.slider->Value() == 32);
    test.rig.driver.Tap(KeyLeftCode);
    CHECK(test.slider->Value() == 32);
    test.rig.driver.Tap(KeyEndCode);
    CHECK(test.slider->Value() == 64);
    test.rig.driver.Tap(KeyHomeCode);
    CHECK(test.slider->Value() == 32);
    test.rig.driver.Tap(KeyRightCode, UI::Mask(UI::Modifier::Control));
    test.rig.driver.Tap(UI::KeyEnter);
    CHECK(test.slider->Value() == 32);
    CHECK(test.changes == std::vector<int32_t>{52, 56, 52, 48, 52, 64, 32, 64, 32});

    // A maximum that is not on a step is a stop of its own.
    test.slider->SetRange(0, 10);
    test.slider->SetValue(8);
    test.changes.clear();
    test.rig.driver.Tap(KeyRightCode);
    CHECK(test.slider->Value() == 10);
    test.rig.driver.Tap(KeyLeftCode);
    CHECK(test.slider->Value() == 8);
    test.rig.driver.Tap(KeyEndCode);
    test.rig.driver.Tap(KeyPageDownCode);
    CHECK(test.slider->Value() == 0);
    CHECK(test.changes == std::vector<int32_t>{10, 8, 10, 0});
}

TEST_CASE("ui slider: range, step and value clamp and snap; SetValue never calls back", "[ui]")
{
    UI::Slider slider;
    int calls = 0;
    slider.SetOnChanged([&](int32_t) { ++calls; });
    slider.SetRange(0, 10);
    slider.SetStep(4);
    for (const auto& [asked, wanted] : std::vector<std::pair<int32_t, int32_t>>{{5, 4},
                                                                                {6, 8},
                                                                                {10, 10},
                                                                                {9, 8},
                                                                                {-5, 0},
                                                                                {99, 10},
                                                                                {2, 4},
                                                                                {1, 0},
                                                                                {INT32_MAX, 10},
                                                                                {INT32_MIN, 0}})
    {
        slider.SetValue(asked);
        CHECK(slider.Value() == wanted);
    }
    slider.SetStep(0);
    CHECK(slider.Step() == 1);
    slider.SetStep(-7);
    CHECK(slider.Step() == 1);
    slider.SetValue(7);
    slider.SetRange(10, 5);
    CHECK(slider.Minimum() == 10);
    CHECK(slider.Maximum() == 10);
    CHECK(slider.Value() == 10);
    slider.SetRange(0, 100);
    slider.SetValue(40);
    slider.SetRange(50, 60);
    CHECK(slider.Value() == 50);
    slider.SetRange(0, 20);
    slider.SetValue(20);
    slider.SetRange(0, 5);
    CHECK(slider.Value() == 5);
    CHECK(calls == 0);
}

TEST_CASE("ui slider: the extreme int32 range is exact at both ends and in the middle", "[ui]")
{
    UI::Slider slider;
    std::vector<int32_t> seen;
    slider.SetOnChanged([&](int32_t value) { seen.push_back(value); });
    slider.SetRange(INT32_MIN, INT32_MAX);
    slider.SetValue(INT32_MAX);
    CHECK(slider.Value() == INT32_MAX);
    slider.SetValue(INT32_MIN);
    CHECK(slider.Value() == INT32_MIN);
    for (const int32_t step : {1, 3, 1 << 20, INT32_MAX})
    {
        slider.SetStep(step);
        slider.SetValue(INT32_MAX);
        const int32_t top = slider.Value();
        CHECK(top <= INT32_MAX);
        CHECK(static_cast<int64_t>(top) >= static_cast<int64_t>(INT32_MAX) - step);
        slider.SetValue(INT32_MIN);
        CHECK(slider.Value() == INT32_MIN);
    }
    slider.SetStep(1);
    slider.Arrange({0, 0, 1 << 30, 16});
    // A press at a pixel gives a value at the same fraction of the range, to a pixel's width.
    const auto press = [&](int32_t x)
    {
        UI::PointerEvent event;
        event.kind = UI::PointerKind::Press;
        event.position = {x, 8};
        event.button = UI::Button::Left;
        event.buttons = static_cast<uint8_t>(UI::Button::Left);
        slider.OnPointer(event);
        UI::PointerEvent release = event;
        release.kind = UI::PointerKind::Release;
        slider.OnPointer(release);
        return slider.Value();
    };
    const int64_t travel = (int64_t{1} << 30) - 14;
    CHECK(press(7) == INT32_MIN);
    const int64_t span = int64_t{INT32_MAX} - int64_t{INT32_MIN};
    CHECK(int64_t{press(1 << 29)} ==
          int64_t{INT32_MIN} + (((int64_t{1} << 29) - 7) * span + travel / 2) / travel);
    CHECK(press((1 << 30) - 7) == INT32_MAX);
    CHECK(press(0) == INT32_MIN);
    CHECK(press(1 << 30) == INT32_MAX);
    CHECK(press(INT32_MAX) == INT32_MAX);
    CHECK(press(INT32_MIN) == INT32_MIN);
    // Keys at the ends stay put; a page from the bottom is ten steps.
    UI::KeyEvent key;
    key.code = KeyLeftCode;
    slider.SetValue(INT32_MIN);
    CHECK(slider.OnKey(key));
    CHECK(slider.Value() == INT32_MIN);
    key.code = KeyPageUpCode;
    slider.OnKey(key);
    CHECK(slider.Value() == INT32_MIN + 10);
    slider.SetValue(INT32_MAX);
    key.code = KeyRightCode;
    slider.OnKey(key);
    CHECK(slider.Value() == INT32_MAX);
    slider.SetStep(INT32_MAX);
    slider.SetValue(INT32_MIN);
    key.code = KeyPageUpCode;
    slider.OnKey(key);
    CHECK(slider.Value() == INT32_MAX);
    key.code = KeyPageDownCode;
    slider.OnKey(key);
    CHECK(slider.Value() == INT32_MIN);
    CHECK_FALSE(seen.empty());
}

TEST_CASE("ui slider: a track as narrow as its thumb, or narrower, is safe", "[ui]")
{
    for (const int32_t width : {0, 1, 7, 13, 14, 15, 16})
    {
        INFO("width " << width);
        UI::Slider slider;
        slider.SetRange(0, 100);
        slider.SetValue(40);
        slider.Arrange({0, 0, width, 16});
        UI::PointerEvent event;
        event.kind = UI::PointerKind::Press;
        event.button = UI::Button::Left;
        event.buttons = static_cast<uint8_t>(UI::Button::Left);
        event.position = {width / 2, 8};
        slider.OnPointer(event);
        event.kind = UI::PointerKind::Move;
        event.position = {width * 3, 8};
        slider.OnPointer(event);
        event.kind = UI::PointerKind::Release;
        slider.OnPointer(event);
        if (width <= 14)
        {
            // Nowhere to go: the pointer cannot change the value.
            CHECK(slider.Value() == 40);
        }
        Graphics::Surface surface(40, 16);
        Graphics::Canvas canvas(surface);
        const UI::Theme& theme = UI::BaseTheme(UI::ThemeId::Dusk);
        slider.Paint(canvas, UI::PaintContext{theme, 0});
        slider.SetValue(100);
        slider.Paint(canvas, UI::PaintContext{theme, 0});
    }
    UI::Slider flat;
    flat.SetRange(5, 5);
    flat.Arrange({0, 0, 100, 16});
    flat.SetValue(9);
    CHECK(flat.Value() == 5);
    UI::PointerEvent press;
    press.kind = UI::PointerKind::Press;
    press.position = {50, 8};
    flat.OnPointer(press);
    CHECK(flat.Value() == 5);
}

TEST_CASE("ui slider disabled takes no click, key or focus and is faded to 45%", "[ui]")
{
    SliderRig test;
    UI::PushButton& other = test.rig.Button("Other");
    test.slider->SetValue(60);
    test.slider->SetEnabled(false);
    test.rig.driver.Settle();
    test.changes.clear();
    CHECK_FALSE(test.rig.window.SetFocus(test.slider, UI::FocusSource::Keyboard));
    test.rig.driver.Click(test.At(100).x, test.At(100).y);
    test.rig.driver.Tap(KeyRightCode);
    test.rig.driver.Tap(KeyEndCode);
    test.rig.driver.Tap(UI::KeyTab);
    CHECK(test.rig.window.Focus() == &other);
    CHECK(test.slider->Value() == 60);
    CHECK(test.changes.empty());
    const uint32_t thumb = PixelOf(test.rig, *test.slider, 60 + 7, 8);
    ExpectNear(thumb, Faded45(Rgb(test.rig.theme.text), Rgb(test.rig.theme.surface)), 3);
    // Disabled in the middle of a drag: the drag stops.
    test.slider->SetEnabled(true);
    test.rig.driver.Settle();
    test.rig.driver.Press(test.At(60 + 7).x, test.At(60 + 7).y);
    test.slider->SetEnabled(false);
    test.rig.driver.Settle();
    test.rig.driver.Move(test.At(100).x, test.At(100).y);
    test.rig.driver.Release(test.At(100).x, test.At(100).y);
    CHECK(test.slider->Value() == 60);
}

TEST_CASE("ui slider: the callback may remove the slider", "[ui]")
{
    for (const int how : {0, 1, 2})
    {
        SliderRig test;
        UI::Box* box = test.rig.box;
        UI::Slider* slider = test.slider;
        int count = 0;
        slider->SetOnChanged(
            [&](int32_t)
            {
                ++count;
                REQUIRE(box->Remove(*slider) == nullptr);
            });
        const UI::Point point = test.At(100);
        REQUIRE(test.rig.window.SetFocus(slider, UI::FocusSource::Keyboard));
        if (how == 0)
        {
            test.rig.driver.Click(point.x, point.y);
        }
        else if (how == 1)
        {
            test.rig.driver.Press(point.x, point.y);
            test.rig.driver.Move(point.x + 5, point.y);
        }
        else
        {
            test.rig.driver.Tap(KeyEndCode);
        }
        test.rig.driver.Settle();
        CHECK(count == 1);
        test.rig.driver.Move(point.x + 9, point.y);
        test.rig.driver.Release(point.x + 9, point.y);
        test.rig.driver.Click(point.x, point.y);
        test.rig.driver.Tap(KeyHomeCode);
        CHECK(count == 1);
    }
}

TEST_CASE("ui slider damage: a change repaints the slider only", "[ui]")
{
    SliderRig test;
    UI::CheckBox& below = test.rig.Add(std::make_unique<UI::CheckBox>("Below"));
    const size_t frames = test.rig.host.Frames().size();
    test.rig.driver.Press(test.At(100).x, test.At(100).y);
    test.rig.driver.Move(test.At(30).x, test.At(30).y);
    test.rig.driver.Release(test.At(30).x, test.At(30).y);
    test.rig.driver.Settle();
    const Rectangle bounds = test.slider->Bounds();
    REQUIRE(test.rig.host.Frames().size() > frames);
    for (size_t index = frames; index < test.rig.host.Frames().size(); ++index)
    {
        const Rectangle painted = test.rig.host.Frames()[index].Bounds();
        CHECK(painted.x >= bounds.x);
        CHECK(painted.y >= bounds.y);
        CHECK(painted.x + painted.width <= bounds.x + bounds.width);
        CHECK(painted.y + painted.height <= bounds.y + bounds.height);
        CHECK_FALSE(
            test.rig.host.Frames()[index].Contains(below.Bounds().x + 3, below.Bounds().y + 3));
    }
}

namespace
{

struct ProgressRig
{
    explicit ProgressRig(UI::ThemeId theme = UI::ThemeId::Dusk) : rig({220, 70}, theme)
    {
        bar = &rig.Add(std::make_unique<UI::ProgressBar>(), false);
        width = bar->Bounds().width;
    }

    uint32_t At(int32_t x, int32_t y = 3) const
    {
        return PixelOf(rig, *bar, x, y);
    }

    // The block's columns at a time, from the design's numbers: 32% wide, from -32% to +102.4%.
    std::pair<int64_t, int64_t> Block(uint64_t now) const
    {
        const int64_t milli = -320 + 1344 * static_cast<int64_t>(now % 1300) / 1300;
        const int64_t left = static_cast<int64_t>(width) * milli / 1000;
        return {left, left + static_cast<int64_t>(width) * 320 / 1000};
    }

    Rig rig;
    UI::ProgressBar* bar = nullptr;
    int32_t width = 0;
};

} // namespace

TEST_CASE("ui progress bar is 6 high and takes the width it is given", "[ui]")
{
    UI::ProgressBar bar;
    CHECK(bar.Measure(UI::Unbounded) == UI::Size{140, 6});
    CHECK(bar.Measure(80) == UI::Size{80, 6});
    CHECK(bar.GetRole() == UI::Role::ProgressBar);
    CHECK_FALSE(bar.Focusable());
    CHECK_FALSE(bar.Indeterminate());
    bar.SetValue(-5);
    CHECK(bar.Value() == 0);
    bar.SetValue(5000);
    CHECK(bar.Value() == 1000);
    bar.SetValue(INT32_MIN);
    CHECK(bar.Value() == 0);
    bar.SetValue(INT32_MAX);
    CHECK(bar.Value() == 1000);
}

TEST_CASE("ui progress look: a 6 px line track and the accent fill in thousandths", "[ui]")
{
    for (const UI::ThemeId id : AllThemes)
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        INFO("theme " << theme.name);
        ProgressRig test(id);
        const int32_t width = test.width;
        // Nothing in the rows above and below.
        CHECK(test.At(width / 2, -1) == Rgb(theme.surface));
        CHECK(test.At(width / 2, 6) == Rgb(theme.surface));
        CHECK(test.At(width / 2, 0) == Rgb(theme.line));
        CHECK(test.At(width / 2, 5) == Rgb(theme.line));
        CHECK(test.At(width - 4, 3) == Rgb(theme.line));
        CHECK(test.At(3, 3) == Rgb(theme.line));
        CHECK(test.At(0, 0) != Rgb(theme.line));
        for (const int32_t value : {1, 480, 999, 1000})
        {
            test.bar->SetValue(value);
            test.rig.driver.Settle();
            const int32_t fill = static_cast<int32_t>((int64_t{width} * value + 500) / 1000);
            INFO("value " << value << " fill " << fill);
            // The ends are rounded, the fill's as well as the track's: the columns within 3 of
            // either are not checked.
            for (int32_t x = 3; x < width - 3; ++x)
            {
                if (x >= fill - 3 && x < fill + 3)
                {
                    continue;
                }
                CHECK(test.At(x, 3) == Rgb(x < fill ? theme.accent : theme.line));
                CHECK(test.At(x, 5) == Rgb(x < fill ? theme.accent : theme.line));
            }
            if (fill > 8 && fill < width - 8)
            {
                // The fill is a pill of its own, as in the prototype: its corner is the track's.
                CHECK(test.At(fill - 1, 0) != Rgb(theme.accent));
                CHECK(test.At(fill - 1, 5) != Rgb(theme.accent));
                CHECK(test.At(fill - 4, 3) == Rgb(theme.accent));
                CHECK(test.At(fill + 1, 3) == Rgb(theme.line));
            }
        }
        // Full: both ends rounded as the track is.
        CHECK(test.At(width - 1, 0) != Rgb(theme.accent));
        CHECK(test.At(0, 5) != Rgb(theme.accent));
        test.bar->SetValue(1);
        test.rig.driver.Settle();
        for (int32_t x = 3; x < width - 3; ++x)
        {
            CHECK(test.At(x, 3) == Rgb(theme.line));
        }
        test.bar->SetValue(0);
        test.rig.driver.Settle();
        CHECK(test.At(3, 3) == Rgb(theme.line));
    }
}

TEST_CASE("ui progress indeterminate: a 32% block from -32% to 102.4% over 1.3 s", "[ui]")
{
    for (const UI::ThemeId id : {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight})
    {
        const UI::Theme& theme = UI::BaseTheme(id);
        ProgressRig test(id);
        test.bar->SetIndeterminate(true);
        CHECK(test.bar->Indeterminate());
        CHECK(test.rig.window.Animating());
        for (const uint64_t at : {0, 100, 325, 650, 975, 1200, 1299, 1300, 1950, 2600})
        {
            test.rig.driver.now = at;
            test.rig.driver.Frame();
            const auto [left, right] = test.Block(at);
            INFO("at " << at << " ms: block " << left << " to " << right);
            for (int32_t x = 3; x < test.width - 3; x += 3)
            {
                const bool inside = x >= left + 1 && x < right - 1;
                const bool outside = x < left - 1 || x >= right + 1;
                if (inside)
                {
                    CHECK(test.At(x, 3) == Rgb(theme.accent));
                }
                if (outside)
                {
                    CHECK(test.At(x, 3) == Rgb(theme.line));
                }
            }
        }
        // The loop closes: the same picture one period on.
        test.rig.driver.now = 400;
        test.rig.driver.Frame();
        const std::vector<uint32_t> first = test.rig.driver.Pixels();
        test.rig.driver.now = 1700;
        test.rig.driver.Frame();
        CHECK(test.rig.driver.Pixels() == first);
    }
}

TEST_CASE("ui progress indeterminate asks for frames only while it is shown", "[ui]")
{
    Rig rig({220, 70});
    auto holder = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    UI::Box* row = &rig.Add(std::move(holder));
    auto owned = std::make_unique<UI::ProgressBar>();
    UI::ProgressBar& bar = static_cast<UI::ProgressBar&>(row->Add(std::move(owned)));
    rig.driver.Settle();
    const auto quiet = [&]
    {
        for (int round = 0; round < 3; ++round)
        {
            rig.driver.now += 16;
            rig.driver.Frame();
        }
        return !rig.window.Animating() && !rig.window.RequestOutstanding();
    };
    CHECK(quiet());
    bar.SetIndeterminate(true);
    CHECK(rig.window.Animating());
    for (int round = 0; round < 5; ++round)
    {
        rig.driver.now += 16;
        rig.driver.Frame();
        CHECK(rig.window.Animating());
    }
    // Hidden itself, then the loop stops.
    bar.SetVisible(false);
    CHECK(quiet());
    // Shown again: painting asks for the loop back.
    bar.SetVisible(true);
    rig.driver.Settle();
    CHECK(rig.window.Animating());
    // Hidden through its parent.
    row->SetVisible(false);
    CHECK(quiet());
    row->SetVisible(true);
    rig.driver.Settle();
    CHECK(rig.window.Animating());
    // Determinate again: it stops.
    bar.SetIndeterminate(false);
    CHECK(quiet());
    // Switching off before the first frame never leaves a request behind.
    bar.SetIndeterminate(true);
    bar.SetIndeterminate(false);
    CHECK(quiet());
}

TEST_CASE("ui progress indeterminate under reduced motion stands still at 34% to 66%", "[ui]")
{
    ProgressRig test;
    test.rig.window.SetReduceMotion(true);
    test.bar->SetIndeterminate(true);
    CHECK_FALSE(test.rig.window.Animating());
    test.rig.driver.Settle();
    const int32_t left = test.width * 340 / 1000;
    const int32_t right = left + test.width * 320 / 1000;
    const UI::Theme& theme = test.rig.theme;
    CHECK(test.At(left + 2) == Rgb(theme.accent));
    CHECK(test.At(right - 3) == Rgb(theme.accent));
    CHECK(test.At(left - 3) == Rgb(theme.line));
    CHECK(test.At(right + 2) == Rgb(theme.line));
    const std::vector<uint32_t> still = test.rig.driver.Pixels();
    for (const uint64_t at : {100, 650, 1299, 5000})
    {
        test.rig.driver.now = at;
        test.rig.driver.Frame();
        CHECK(test.rig.driver.Pixels() == still);
        CHECK_FALSE(test.rig.window.Animating());
        CHECK_FALSE(test.rig.window.RequestOutstanding());
    }
    // Reduced motion switched on while it runs: it stops where the design says.
    test.rig.window.SetReduceMotion(false);
    test.rig.window.GetRoot().InvalidateAll();
    test.rig.driver.now = 650;
    test.rig.driver.Frame();
    CHECK(test.rig.window.Animating());
    test.rig.window.SetReduceMotion(true);
    test.rig.window.GetRoot().InvalidateAll();
    test.rig.driver.now = 700;
    test.rig.driver.Frame();
    test.rig.driver.Settle();
    CHECK(test.rig.driver.Pixels() == still);
    CHECK_FALSE(test.rig.window.Animating());
}

TEST_CASE("ui progress disabled is faded to 45% and damage stays in the bar", "[ui]")
{
    ProgressRig test;
    UI::CheckBox& below = test.rig.Add(std::make_unique<UI::CheckBox>("Below"));
    test.bar->SetValue(500);
    test.bar->SetEnabled(false);
    test.rig.driver.Settle();
    ExpectNear(test.At(5), Faded45(Rgb(test.rig.theme.accent), Rgb(test.rig.theme.surface)), 3);
    ExpectNear(test.At(test.width - 5),
               Faded45(Rgb(test.rig.theme.line), Rgb(test.rig.theme.surface)), 3);
    test.bar->SetEnabled(true);
    test.rig.driver.Settle();
    const size_t frames = test.rig.host.Frames().size();
    test.bar->SetValue(700);
    test.rig.driver.Settle();
    const Rectangle bounds = test.bar->Bounds();
    REQUIRE(test.rig.host.Frames().size() > frames);
    for (size_t index = frames; index < test.rig.host.Frames().size(); ++index)
    {
        const Rectangle painted = test.rig.host.Frames()[index].Bounds();
        CHECK(painted.x >= bounds.x);
        CHECK(painted.y >= bounds.y);
        CHECK(painted.x + painted.width <= bounds.x + bounds.width);
        CHECK(painted.y + painted.height <= bounds.y + bounds.height);
        CHECK_FALSE(
            test.rig.host.Frames()[index].Contains(below.Bounds().x + 3, below.Bounds().y + 3));
    }
    // Pointer and keys pass through it.
    test.rig.driver.Click(test.rig.Center(*test.bar).x, test.rig.Center(*test.bar).y);
    test.rig.driver.Tap(UI::KeyTab);
    CHECK(test.rig.window.Focus() == &below);
}

TEST_CASE("ui toggles, segments, slider and progress: random states painted by damage equal a "
          "repaint",
          "[ui]")
{
    for (const UI::ThemeId theme : {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight})
    {
        std::mt19937 random(theme == UI::ThemeId::Dusk ? 19 : 23);
        Rig rig({240, 260}, theme);
        UI::CheckBox& check = rig.Add(std::make_unique<UI::CheckBox>("Check"));
        UI::RadioGroup& group = rig.Add(std::make_unique<UI::RadioGroup>(rig.window));
        for (const char* text : {"One", "Two", "Three"})
        {
            group.AddRadio(std::make_unique<UI::RadioButton>(text));
        }
        UI::Switch& toggle = rig.Add(std::make_unique<UI::Switch>("Wi-Fi"));
        UI::SegmentedControl& segments = rig.Add(std::make_unique<UI::SegmentedControl>());
        for (const char* text : {"Small", "Medium", "Large"})
        {
            segments.AddItem(text);
        }
        UI::Slider& slider = rig.Add(std::make_unique<UI::Slider>(), false);
        UI::ProgressBar& bar = rig.Add(std::make_unique<UI::ProgressBar>(), false);
        UI::ProgressBar& busy = rig.Add(std::make_unique<UI::ProgressBar>(), false);
        busy.SetIndeterminate(true);
        UI::Widget* all[] = {&check, &group, &toggle, &segments, &slider, &bar, &busy};
        for (int step = 0; step < 300; ++step)
        {
            INFO("step " << step);
            switch (random() % 14)
            {
            case 0:
                check.SetChecked(random() % 2 == 0);
                break;
            case 1:
                group.SetSelected(random() % 4);
                break;
            case 2:
                toggle.SetChecked(random() % 2 == 0);
                break;
            case 3:
                segments.SetSelected(random() % 4);
                break;
            case 4:
                slider.SetValue(static_cast<int32_t>(random() % 101));
                break;
            case 5:
                bar.SetValue(static_cast<int32_t>(random() % 1001));
                break;
            case 6:
                static_cast<UI::Widget*>(all[random() % 7])->SetEnabled(random() % 3 != 0);
                break;
            case 7:
                rig.driver.Tap(random() % 2 == 0 ? UI::KeyTab : KeyRightCode);
                break;
            case 8:
                rig.driver.Tap(random() % 2 == 0 ? UI::KeySpace : KeyDownCode);
                break;
            case 9:
            {
                UI::Widget& target = *all[random() % 7];
                const UI::Point point = CenterOf(target);
                rig.driver.Click(point.x - static_cast<int32_t>(random() % 20),
                                 point.y + static_cast<int32_t>(random() % 6));
                break;
            }
            case 10:
                busy.SetVisible(random() % 4 != 0);
                break;
            case 11:
                // As a ThemeChanged event does: the flag, then a repaint of everything.
                rig.window.SetReduceMotion(random() % 5 == 0);
                rig.window.GetRoot().InvalidateAll();
                break;
            default:
                break;
            }
            rig.driver.now += static_cast<uint64_t>(random() % 70);
            rig.host.SetNow(rig.driver.now);
            rig.driver.Frame();
            if (step % 7 == 0)
            {
                rig.driver.Frame();
                const std::vector<uint32_t> incremental = rig.driver.Pixels();
                rig.window.GetRoot().InvalidateAll();
                rig.driver.Frame();
                const std::vector<uint32_t> full = rig.driver.Pixels();
                size_t first = 0;
                while (first < full.size() && full[first] == incremental[first])
                {
                    ++first;
                }
                INFO("first difference at " << first % 240 << "," << first / 240);
                REQUIRE(first == full.size());
            }
        }
    }
}

namespace
{

// The sheets' pins, in the order of UI::ThemeId, like the earlier ones.
constexpr uint32_t CheckBoxPins[UI::ThemeCount] = {0xd1eabcd7, 0xc9342268, 0xd57b03e3, 0x4190b1e5,
                                                   0x2a757cd1, 0xd4d05fa4, 0x1048ec30, 0x377d6215};
constexpr uint32_t RadioPins[UI::ThemeCount] = {0xf14f7d0c, 0x88a5603f, 0x0a525d12, 0xfbff8f83,
                                                0x4be10dc6, 0x57e2f4a6, 0xca708df4, 0xc70de6e4};
constexpr uint32_t SwitchPins[UI::ThemeCount] = {0x2dbb6fca, 0x1f835cff, 0xc85a2ff0, 0xd09d5916,
                                                 0xd253baf3, 0x2f6d23c4, 0x2831414c, 0xd1e38b80};
constexpr uint32_t SegmentedPins[UI::ThemeCount] = {0x319f0b49, 0x69599b4d, 0xb6897233, 0x94a979f7,
                                                    0x370ec990, 0xdab415b1, 0x0b6ef3e2, 0x93a49f37};
constexpr uint32_t SliderPins[UI::ThemeCount] = {0x40a6d831, 0x445cef11, 0x3d61c3c9, 0xf46f4dc1,
                                                 0xeba41331, 0xedc08ba5, 0xfc90e305, 0x67f92a3d};
constexpr uint32_t ProgressPins[UI::ThemeCount] = {0x7aad7cb9, 0xe89b2105, 0xd6b2716d, 0xc383782d,
                                                   0x06fe3eb1, 0x58b2e70d, 0x543600f1, 0x9ffbf18d};

// A cell with one control in the column's corner; `state` puts it into the state to be pictured,
// after the layout, and may move the clock.
template <typename T>
UITest::SheetCell ControlCell(const std::string& name, UI::Size size,
                              std::function<std::unique_ptr<T>()> make,
                              std::function<void(Driver&, T&)> state = {}, bool natural = true)
{
    return {name, size, [make = std::move(make), state = std::move(state), natural](Driver& driver)
            {
                LoadTestArt();
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({Margin, Margin, Margin, Margin});
                std::unique_ptr<T> control = make();
                T* raw = control.get();
                if (natural)
                {
                    control->SetLayout(Start());
                }
                column->Add(std::move(control));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                if (state)
                {
                    state(driver, *raw);
                }
            }};
}

void FocusIt(Driver& driver, UI::Widget& widget)
{
    driver.window.SetFocus(&widget, UI::FocusSource::Keyboard);
}

std::vector<UITest::SheetCell> CheckBoxCells()
{
    const auto make = [](const char* text)
    { return [text] { return std::make_unique<UI::CheckBox>(text); }; };
    const auto checked = [](Driver&, UI::CheckBox& box) { box.SetChecked(true); };
    const UI::Size size{170, 44};
    using State = std::function<void(Driver&, UI::CheckBox&)>;
    return {
        ControlCell<UI::CheckBox>("unchecked", size, make("Remember me")),
        ControlCell<UI::CheckBox>("checked", size, make("Remember me"), checked),
        ControlCell<UI::CheckBox>(
            "unchecked focus", size, make("Remember me"),
            State([](Driver& driver, UI::CheckBox& box) { FocusIt(driver, box); })),
        ControlCell<UI::CheckBox>("checked focus", size, make("Remember me"),
                                  State(
                                      [](Driver& driver, UI::CheckBox& box)
                                      {
                                          box.SetChecked(true);
                                          FocusIt(driver, box);
                                      })),
        ControlCell<UI::CheckBox>("unchecked disabled", size, make("Remember me"),
                                  State([](Driver&, UI::CheckBox& box) { box.SetEnabled(false); })),
        ControlCell<UI::CheckBox>("checked disabled", size, make("Remember me"),
                                  State(
                                      [](Driver&, UI::CheckBox& box)
                                      {
                                          box.SetChecked(true);
                                          box.SetEnabled(false);
                                      })),
        ControlCell<UI::CheckBox>("no label unchecked", {44, 44}, make("")),
        ControlCell<UI::CheckBox>("no label checked", {44, 44}, make(""), checked),
        ControlCell<UI::CheckBox>("label cut", {100, 44}, make("Remember me on this computer"),
                                  checked, false),
    };
}

std::vector<UITest::SheetCell> RadioCells()
{
    const UI::Size size{120, 100};
    std::vector<UITest::SheetCell> cells;
    const auto add = [&](const std::string& name, size_t selected, int focus, bool enabled)
    {
        cells.push_back({name, size, [=](Driver& driver)
                         {
                             LoadTestArt();
                             auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                             column->SetPadding({Margin, Margin, Margin, Margin});
                             auto radios = std::make_unique<UI::RadioGroup>(driver.window);
                             radios->SetLayout(Start());
                             radios->SetSpacing(4);
                             UI::RadioGroup* raw = radios.get();
                             for (const char* text : {"Small", "Medium", "Large"})
                             {
                                 raw->AddRadio(std::make_unique<UI::RadioButton>(text));
                             }
                             column->Add(std::move(radios));
                             driver.window.GetRoot().SetContent(std::move(column));
                             raw->SetSelected(selected);
                             driver.Settle();
                             if (focus >= 0)
                             {
                                 FocusIt(driver, *raw->RadioAt(static_cast<size_t>(focus)));
                             }
                             raw->SetEnabled(enabled);
                         }});
    };
    add("second selected", 1, -1, true);
    add("second focus", 1, 1, true);
    add("none selected", 3, -1, true);
    add("none focus", 3, 0, true);
    add("disabled", 0, -1, false);
    const auto single = [](bool checked, bool enabled)
    {
        return [=](Driver&, UI::RadioButton& radio)
        {
            radio.SetChecked(checked);
            radio.SetEnabled(enabled);
        };
    };
    using State = std::function<void(Driver&, UI::RadioButton&)>;
    const auto make = [] { return std::make_unique<UI::RadioButton>("Remember me"); };
    cells.push_back(
        ControlCell<UI::RadioButton>("alone off", {170, 44}, make, State(single(false, true))));
    cells.push_back(
        ControlCell<UI::RadioButton>("alone on", {170, 44}, make, State(single(true, true))));
    cells.push_back(ControlCell<UI::RadioButton>("alone on disabled", {170, 44}, make,
                                                 State(single(true, false))));
    cells.push_back(ControlCell<UI::RadioButton>(
        "no label", {44, 44}, [] { return std::make_unique<UI::RadioButton>(); },
        State(single(true, true))));
    return cells;
}

std::vector<UITest::SheetCell> SwitchCells()
{
    using State = std::function<void(Driver&, UI::Switch&)>;
    const auto make = [] { return std::make_unique<UI::Switch>("Wi-Fi"); };
    const UI::Size size{110, 44};
    // Turns it on at time 0 and shows it `ms` later; with `back`, turns it off again there and
    // shows it `after` ms on.
    const auto moving = [](uint64_t ms, int64_t back, uint64_t after)
    {
        return State(
            [=](Driver& driver, UI::Switch& toggle)
            {
                toggle.SetChecked(true);
                driver.Frame();
                driver.Advance(ms);
                driver.Frame();
                if (back >= 0)
                {
                    toggle.SetChecked(false);
                    driver.Frame();
                    driver.Advance(after);
                    driver.Frame();
                }
            });
    };
    // On and at rest: the motion has run its course.
    const auto turn_on = [](Driver& driver, UI::Switch& toggle)
    {
        toggle.SetChecked(true);
        driver.Frame();
        driver.Advance(300);
        driver.Frame();
    };
    std::vector<UITest::SheetCell> cells;
    cells.push_back(ControlCell<UI::Switch>("off", size, make));
    cells.push_back(ControlCell<UI::Switch>("on", size, make, State(turn_on)));
    cells.push_back(ControlCell<UI::Switch>("to on after 40 ms", size, make, moving(40, -1, 0)));
    cells.push_back(ControlCell<UI::Switch>("to on after 60 ms", size, make, moving(60, -1, 0)));
    cells.push_back(ControlCell<UI::Switch>("to on after 90 ms", size, make, moving(90, -1, 0)));
    cells.push_back(
        ControlCell<UI::Switch>("on, back 30 ms after 60", size, make, moving(60, 1, 30)));
    cells.push_back(ControlCell<UI::Switch>(
        "off focus", size, make,
        State([](Driver& driver, UI::Switch& toggle) { FocusIt(driver, toggle); })));
    cells.push_back(ControlCell<UI::Switch>("on focus", size, make,
                                            State(
                                                [turn_on](Driver& driver, UI::Switch& toggle)
                                                {
                                                    turn_on(driver, toggle);
                                                    FocusIt(driver, toggle);
                                                })));
    cells.push_back(ControlCell<UI::Switch>(
        "off disabled", size, make,
        State([](Driver&, UI::Switch& toggle) { toggle.SetEnabled(false); })));
    cells.push_back(ControlCell<UI::Switch>("on disabled", size, make,
                                            State(
                                                [turn_on](Driver& driver, UI::Switch& toggle)
                                                {
                                                    turn_on(driver, toggle);
                                                    toggle.SetEnabled(false);
                                                })));
    cells.push_back(ControlCell<UI::Switch>(
        "no label on", {58, 44}, [] { return std::make_unique<UI::Switch>(); }, State(turn_on)));
    cells.push_back(ControlCell<UI::Switch>("reduced motion on", size, make,
                                            State(
                                                [](Driver& driver, UI::Switch& toggle)
                                                {
                                                    driver.window.SetReduceMotion(true);
                                                    toggle.SetChecked(true);
                                                })));
    return cells;
}

std::vector<UITest::SheetCell> SegmentedCells()
{
    using State = std::function<void(Driver&, UI::SegmentedControl&)>;
    const auto make = []
    {
        auto control = std::make_unique<UI::SegmentedControl>();
        for (const char* text : {"Small", "Medium", "Large"})
        {
            control->AddItem(text);
        }
        return control;
    };
    const UI::Size size{250, 50};
    const auto select = [](size_t index, bool focus, bool enabled)
    {
        return State(
            [=](Driver& driver, UI::SegmentedControl& control)
            {
                control.SetSelected(index);
                if (focus)
                {
                    FocusIt(driver, control);
                }
                control.SetEnabled(enabled);
            });
    };
    std::vector<UITest::SheetCell> cells;
    cells.push_back(
        ControlCell<UI::SegmentedControl>("first selected", size, make, select(0, false, true)));
    cells.push_back(
        ControlCell<UI::SegmentedControl>("second selected", size, make, select(1, false, true)));
    cells.push_back(
        ControlCell<UI::SegmentedControl>("last selected", size, make, select(2, false, true)));
    cells.push_back(
        ControlCell<UI::SegmentedControl>("none selected", size, make, select(3, false, true)));
    cells.push_back(
        ControlCell<UI::SegmentedControl>("second focus", size, make, select(1, true, true)));
    cells.push_back(
        ControlCell<UI::SegmentedControl>("none focus", size, make, select(3, true, true)));
    cells.push_back(
        ControlCell<UI::SegmentedControl>("second disabled", size, make, select(1, false, false)));
    cells.push_back(ControlCell<UI::SegmentedControl>("wide, second", {300, 50}, make,
                                                      select(1, false, true), false));
    cells.push_back(ControlCell<UI::SegmentedControl>(
        "two items", {140, 50},
        []
        {
            auto control = std::make_unique<UI::SegmentedControl>();
            control->AddItem("On");
            control->AddItem("Off");
            return control;
        },
        select(0, false, true)));
    return cells;
}

std::vector<UITest::SheetCell> SliderCells()
{
    using State = std::function<void(Driver&, UI::Slider&)>;
    const auto make = [] { return std::make_unique<UI::Slider>(); };
    const auto value = [](int32_t v, bool focus, bool enabled)
    {
        return State(
            [=](Driver& driver, UI::Slider& slider)
            {
                slider.SetValue(v);
                if (focus)
                {
                    FocusIt(driver, slider);
                }
                slider.SetEnabled(enabled);
            });
    };
    const UI::Size size{180, 44};
    std::vector<UITest::SheetCell> cells;
    cells.push_back(ControlCell<UI::Slider>("0", size, make, value(0, false, true), false));
    cells.push_back(ControlCell<UI::Slider>("30", size, make, value(30, false, true), false));
    cells.push_back(ControlCell<UI::Slider>("62", size, make, value(62, false, true), false));
    cells.push_back(ControlCell<UI::Slider>("100", size, make, value(100, false, true), false));
    cells.push_back(ControlCell<UI::Slider>("62 focus", size, make, value(62, true, true), false));
    cells.push_back(
        ControlCell<UI::Slider>("62 disabled", size, make, value(62, false, false), false));
    cells.push_back(ControlCell<UI::Slider>("dock size 48 of 32 to 64", size, make,
                                            State(
                                                [](Driver&, UI::Slider& slider)
                                                {
                                                    slider.SetRange(32, 64);
                                                    slider.SetStep(4);
                                                    slider.SetValue(48);
                                                }),
                                            false));
    cells.push_back(
        ControlCell<UI::Slider>("narrow 50", {70, 44}, make, value(50, false, true), false));
    return cells;
}

std::vector<UITest::SheetCell> ProgressCells()
{
    using State = std::function<void(Driver&, UI::ProgressBar&)>;
    const auto make = [] { return std::make_unique<UI::ProgressBar>(); };
    const auto value = [](int32_t v, bool enabled)
    {
        return State(
            [=](Driver&, UI::ProgressBar& bar)
            {
                bar.SetValue(v);
                bar.SetEnabled(enabled);
            });
    };
    const auto busy = [](uint64_t at, bool reduce, bool enabled)
    {
        return State(
            [=](Driver& driver, UI::ProgressBar& bar)
            {
                driver.window.SetReduceMotion(reduce);
                bar.SetIndeterminate(true);
                bar.SetEnabled(enabled);
                driver.now = at;
                driver.Frame();
            });
    };
    const UI::Size size{180, 34};
    std::vector<UITest::SheetCell> cells;
    cells.push_back(ControlCell<UI::ProgressBar>("0", size, make, value(0, true), false));
    cells.push_back(ControlCell<UI::ProgressBar>("1 percent", size, make, value(10, true), false));
    cells.push_back(ControlCell<UI::ProgressBar>("2 percent", size, make, value(20, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("48 percent", size, make, value(480, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("99 percent", size, make, value(990, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("100 percent", size, make, value(1000, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("48 disabled", size, make, value(480, false), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("busy at 0", size, make, busy(0, false, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("busy at 130", size, make, busy(130, false, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("busy at 650", size, make, busy(650, false, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("busy at 1170", size, make, busy(1170, false, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("busy still", size, make, busy(300, true, true), false));
    cells.push_back(
        ControlCell<UI::ProgressBar>("busy disabled", size, make, busy(650, false, false), false));
    return cells;
}

} // namespace

TEST_CASE("ui check box sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("check-box", CheckBoxPins, CheckBoxCells(), 3);
}

TEST_CASE("ui radio sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("radio", RadioPins, RadioCells(), 3);
}

TEST_CASE("ui switch sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("switch", SwitchPins, SwitchCells(), 3);
}

TEST_CASE("ui segmented control sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("segmented", SegmentedPins, SegmentedCells(), 3);
}

TEST_CASE("ui slider sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("slider", SliderPins, SliderCells(), 2);
}

TEST_CASE("ui progress sheets, in every theme", "[ui]")
{
    UITest::CheckSheets("progress", ProgressPins, ProgressCells(), 2);
}

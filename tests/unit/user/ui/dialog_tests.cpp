#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/graphics/surface.h"
#include "user/ui/animation.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/dialog.h"
#include "user/ui/fonts.h"
#include "user/ui/gallery.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/toast.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using UITest::Driver;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeySpace = 57;

constexpr UI::Size WindowSize{320, 260};

void LoadTestArt()
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
}

int32_t Line(UI::TypeRole role)
{
    UITest::UseSystemFonts();
    return UI::FontOf(role).LineHeight();
}

// A window with two buttons in a column at (20, 20), as the menu tests have; `still` is reduce
// motion, so a dialog and a toast are whole as soon as they show.
class Rig
{
public:
    explicit Rig(UI::Size size = WindowSize, bool still = true,
                 UI::ThemeId theme = UI::ThemeId::Dusk)
        : host(size), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(UI::BaseTheme(theme));
        window.SetReduceMotion(still);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetPadding({20, 20, 20, 20});
        column->SetSpacing(40);
        UI::LayoutParams params;
        params.align = UI::Align::Start;
        auto first = std::make_unique<UI::PushButton>("Open");
        first->SetLayout(params);
        first->SetOnActivated([this] { ++open_activated; });
        button = first.get();
        column->Add(std::move(first));
        auto next = std::make_unique<UI::PushButton>("Other");
        next->SetLayout(params);
        next->SetOnActivated([this] { ++other_activated; });
        second = next.get();
        column->Add(std::move(next));
        window.GetRoot().SetContent(std::move(column));
        driver.Settle();
        driver.KeyFocus(true);
    }

    UI::Point Center(const UI::Widget& widget) const
    {
        const UI::Rectangle bounds = widget.Bounds();
        return {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2};
    }

    std::function<void()> Say(const char* name)
    {
        return [this, name] { log.emplace_back(name); };
    }

    std::vector<UI::DialogButton> Two()
    {
        return {{"Cancel", UI::ButtonKind::Default, Say("cancel")},
                {"Replace", UI::ButtonKind::Primary, Say("replace")}};
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::PushButton* button = nullptr;
    UI::PushButton* second = nullptr;
    int open_activated = 0;
    int other_activated = 0;
    std::vector<std::string> log;
};

std::vector<uint32_t> PixelsOf(Rig& rig)
{
    return rig.driver.Pixels();
}

} // namespace

TEST_CASE("ui dialog: it takes the focus to its primary button and keeps Tab inside", "[ui][dialog]")
{
    Rig rig;
    rig.driver.Tap(KeyTab);
    REQUIRE(rig.window.Focus() == rig.button);
    rig.window.ShowDialog("Replace notes.txt?", "A file with this name exists.", rig.Two());
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    UI::DialogBox* dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    CHECK(dialog->GetRole() == UI::Role::Dialog);
    CHECK(dialog->Title() == "Replace notes.txt?");
    REQUIRE(dialog->ButtonCount() == 2);
    CHECK(&dialog->DefaultButton() == &dialog->ButtonAt(1));
    CHECK(rig.window.Focus() == &dialog->ButtonAt(1));
    CHECK(rig.window.FocusRingShown());
    CHECK(rig.window.GetRoot().LayerCount() == 2);

    // The ring of the first Tab goes round the two buttons and never to the page.
    UI::Widget* seen[4];
    for (UI::Widget*& step : seen)
    {
        rig.driver.Tap(KeyTab);
        step = rig.window.Focus();
    }
    CHECK(seen[0] == &dialog->ButtonAt(0));
    CHECK(seen[1] == &dialog->ButtonAt(1));
    CHECK(seen[2] == &dialog->ButtonAt(0));
    CHECK(seen[3] == &dialog->ButtonAt(1));
    rig.driver.Tap(KeyTab, UI::Mask(UI::Modifier::Shift));
    CHECK(rig.window.Focus() == &dialog->ButtonAt(0));
    CHECK(rig.log.empty());
}

TEST_CASE("ui dialog: Enter activates the focused button, closes first and runs its action",
          "[ui][dialog]")
{
    Rig rig;
    rig.driver.Tap(KeyTab);
    bool open_in_action = true;
    std::vector<UI::DialogButton> buttons = rig.Two();
    buttons[1].action = [&rig, &open_in_action]
    {
        open_in_action = rig.window.DialogOpen();
        rig.log.emplace_back("replace");
    };
    rig.window.ShowDialog("Title", "Body", std::move(buttons));
    rig.driver.Settle();
    rig.driver.Tap(KeyEnter);
    CHECK(rig.log == std::vector<std::string>{"replace"});
    CHECK_FALSE(open_in_action);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.GetRoot().LayerCount() == 0);
    CHECK(rig.window.Focus() == rig.button);
    CHECK(rig.open_activated == 0);

    // Space on the other button activates it on release.
    rig.log.clear();
    rig.window.ShowDialog("Title", "Body", rig.Two());
    rig.driver.Settle();
    rig.driver.Tap(KeyTab);
    CHECK(rig.window.Focus() == &rig.window.OpenDialog()->ButtonAt(0));
    rig.driver.Tap(KeySpace);
    CHECK(rig.log == std::vector<std::string>{"cancel"});
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.Focus() == rig.button);
}

TEST_CASE("ui dialog: Escape closes a dialog, returns the focus and runs the cancel handler",
          "[ui][dialog]")
{
    Rig rig;
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeyTab);
    REQUIRE(rig.window.Focus() == rig.second);
    rig.window.ShowDialog("Title", "Body", rig.Two(), rig.Say("cancelled"));
    rig.driver.Settle();
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.Focus() != rig.second);
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog() == nullptr);
    CHECK(rig.window.GetRoot().LayerCount() == 0);
    CHECK(rig.log == std::vector<std::string>{"cancelled"});
    CHECK(rig.window.Focus() == rig.second);
    CHECK(rig.window.FocusRingShown());

    // A keyboard that is not on a button gets it back too: Escape with the focus nowhere.
    rig.window.SetFocus(nullptr);
    rig.window.ShowDialog("Title", "Body", rig.Two());
    rig.driver.Settle();
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.GetRoot().LayerCount() == 0);
    CHECK(rig.window.Focus() != nullptr);
}

TEST_CASE("ui dialog: without a primary button the first takes the focus", "[ui][dialog]")
{
    Rig rig;
    rig.window.ShowDialog("Empty the Trash?", "This cannot be undone.",
                          {{"Cancel", UI::ButtonKind::Default, {}},
                           {"Empty Trash", UI::ButtonKind::Destructive, {}}});
    rig.driver.Settle();
    UI::DialogBox* dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    CHECK(&dialog->DefaultButton() == &dialog->ButtonAt(0));
    CHECK(rig.window.Focus() == &dialog->ButtonAt(0));
    CHECK(dialog->ButtonAt(1).Kind() == UI::ButtonKind::Destructive);

    // No buttons at all gives an OK.
    rig.driver.Tap(KeyEscape);
    rig.window.ShowDialog("Done", "", {});
    rig.driver.Settle();
    dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    REQUIRE(dialog->ButtonCount() == 1);
    CHECK(dialog->ButtonAt(0).Text() == "OK");
    CHECK(dialog->ButtonAt(0).Kind() == UI::ButtonKind::Primary);
}

TEST_CASE("ui alert: the first button is primary and Escape does nothing", "[ui][dialog]")
{
    Rig rig;
    rig.driver.Tap(KeyTab);
    rig.window.ShowAlert("Disk full", "Free some space.",
                         {{"Open Files", UI::ButtonKind::Destructive, rig.Say("files")},
                          {"Later", UI::ButtonKind::Default, rig.Say("later")}});
    rig.driver.Settle();
    UI::DialogBox* alert = rig.window.OpenDialog();
    REQUIRE(alert != nullptr);
    CHECK(alert->GetRole() == UI::Role::Alert);
    CHECK(alert->IsAlert());
    CHECK(alert->ButtonAt(0).Kind() == UI::ButtonKind::Primary);
    CHECK(alert->ButtonAt(1).Kind() == UI::ButtonKind::Default);
    CHECK(rig.window.Focus() == &alert->ButtonAt(0));
    rig.driver.Tap(KeyEscape);
    CHECK(rig.window.DialogOpen());
    CHECK(rig.log.empty());
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeySpace);
    CHECK(rig.log == std::vector<std::string>{"later"});
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.Focus() == rig.button);
}

TEST_CASE("ui dialog: a second dialog waits behind the first, in order, and the focus returns once",
          "[ui][dialog]")
{
    Rig rig;
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeyTab);
    REQUIRE(rig.window.Focus() == rig.second);
    rig.window.ShowDialog("One", "", {{"A", UI::ButtonKind::Primary, rig.Say("a")}});
    rig.window.ShowDialog("Two", "", {{"B", UI::ButtonKind::Primary, rig.Say("b")}});
    rig.window.ShowAlert("Three", "", {{"C", UI::ButtonKind::Primary, rig.Say("c")}});
    rig.driver.Settle();
    CHECK(rig.window.OpenDialog()->Title() == "One");
    CHECK(rig.window.DialogsWaiting() == 2);
    CHECK(rig.window.GetRoot().LayerCount() == 2);

    rig.driver.Tap(KeyEnter);
    CHECK(rig.log == std::vector<std::string>{"a"});
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.DialogsWaiting() == 2);
    CHECK(rig.window.Focus() == rig.second);
    rig.driver.Advance(0);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->Title() == "Two");
    CHECK(rig.window.DialogsWaiting() == 1);
    CHECK(rig.window.Focus() == &rig.window.OpenDialog()->ButtonAt(0));
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.Focus() == rig.second);
    rig.driver.Advance(0);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->IsAlert());
    CHECK(rig.window.DialogsWaiting() == 0);
    rig.driver.Tap(KeyEnter);
    CHECK(rig.log == std::vector<std::string>{"a", "c"});
    rig.driver.Advance(0);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.GetRoot().LayerCount() == 0);
    CHECK(rig.window.Focus() == rig.second);
}

TEST_CASE("ui dialog: one shown by an action waits behind the dialogs already queued", "[ui][dialog]")
{
    Rig rig;
    rig.driver.Tap(KeyTab);
    rig.window.ShowDialog("One", "",
                          {{"A", UI::ButtonKind::Primary,
                            [&rig]
                            {
                                rig.window.ShowDialog("Sure?", "",
                                                      {{"Yes", UI::ButtonKind::Primary,
                                                        rig.Say("yes")}});
                            }}});
    rig.window.ShowDialog("Two", "", {{"B", UI::ButtonKind::Primary, rig.Say("b")}});
    rig.driver.Settle();
    rig.driver.Tap(KeyEnter);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.DialogsWaiting() == 2);
    rig.driver.Advance(0);
    CHECK(rig.window.OpenDialog()->Title() == "Two");
    rig.driver.Tap(KeyEnter);
    rig.driver.Advance(0);
    CHECK(rig.window.OpenDialog()->Title() == "Sure?");
    rig.driver.Tap(KeyEnter);
    rig.driver.Advance(0);
    CHECK(rig.log == std::vector<std::string>{"b", "yes"});
    CHECK(rig.window.Focus() == rig.button);
}

TEST_CASE("ui dialog: the scrim takes the pointer; a button is clicked, nothing under it is",
          "[ui][dialog]")
{
    Rig rig;
    rig.window.ShowDialog("Title", "Body", rig.Two());
    rig.driver.Settle();
    const UI::Point under = rig.Center(*rig.second);
    rig.driver.Enter(under.x, under.y);
    rig.driver.Click(under.x, under.y);
    rig.driver.Click(rig.Center(*rig.button).x, rig.Center(*rig.button).y);
    CHECK(rig.other_activated == 0);
    CHECK(rig.open_activated == 0);
    CHECK_FALSE(rig.second->Hovered());
    CHECK(rig.window.DialogOpen());

    const UI::Rectangle bounds = rig.window.OpenDialog()->ButtonAt(0).Bounds();
    rig.driver.Click(bounds.x + 5, bounds.y + 5);
    CHECK(rig.log == std::vector<std::string>{"cancel"});
    CHECK_FALSE(rig.window.DialogOpen());
    rig.driver.Click(under.x, under.y);
    CHECK(rig.other_activated == 1);
}

TEST_CASE("ui dialog: the box is 380 wide and centred, the buttons at the right", "[ui][dialog]")
{
    Rig rig({500, 400});
    rig.window.ShowDialog("Replace notes.txt?", "Body.", rig.Two());
    rig.driver.Settle();
    UI::DialogBox* dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    const UI::Rectangle box = dialog->Box();
    const int32_t heading = Line(UI::TypeRole::Heading);
    const int32_t body = Line(UI::TypeRole::Body);
    CHECK(box.width == 380);
    CHECK(box.x == 60);
    CHECK(box.height == 2 * 17 + heading + 10 + body + 10 + 4 + UI::ControlHeight);
    CHECK(box.y == (400 - box.height) / 2);
    const UI::Rectangle ok = dialog->ButtonAt(1).Bounds();
    const UI::Rectangle cancel = dialog->ButtonAt(0).Bounds();
    CHECK(ok.x + ok.width == box.x + box.width - 17);
    CHECK(cancel.x + cancel.width + 6 == ok.x);
    CHECK(ok.y == cancel.y);
    CHECK(ok.height == UI::ControlHeight);
    CHECK(ok.y + ok.height == box.y + box.height - 17);

    // A window narrower than 412 leaves 16 px on each side.
    rig.host.Resize({300, 400});
    rig.window.Resized();
    rig.driver.Settle();
    CHECK(dialog->Box().width == 268);
    CHECK(dialog->Box().x == 16);
}

TEST_CASE("ui dialog: buttons that do not fit wrap to rows, each right-aligned", "[ui][dialog]")
{
    Rig rig({240, 400});
    rig.window.ShowDialog("Title", "Body.",
                          {{"First button", UI::ButtonKind::Default, {}},
                           {"Second button", UI::ButtonKind::Default, {}},
                           {"Go", UI::ButtonKind::Primary, {}}});
    rig.driver.Settle();
    UI::DialogBox* dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    const UI::Rectangle box = dialog->Box();
    const UI::Rectangle first = dialog->ButtonAt(0).Bounds();
    const UI::Rectangle second = dialog->ButtonAt(1).Bounds();
    const UI::Rectangle third = dialog->ButtonAt(2).Bounds();
    CHECK(first.y < second.y);
    CHECK(second.y == first.y + UI::ControlHeight + 6);
    CHECK(first.x + first.width == box.x + box.width - 17);
    CHECK(third.x + third.width == box.x + box.width - 17);
    CHECK(third.y == second.y);
    CHECK(second.x + second.width + 6 == third.x);
    CHECK(third.y + third.height == box.y + box.height - 17);
}

TEST_CASE("ui dialog: it fades in and rises over 120 ms, and nothing moves under reduce motion",
          "[ui][dialog]")
{
    Rig rig(WindowSize, false);
    rig.window.ShowDialog("Title", "Body", rig.Two());
    UI::DialogBox* dialog = rig.window.OpenDialog();
    REQUIRE(dialog != nullptr);
    uint8_t opacity = 99;
    UI::Point offset{9, 9};
    CHECK(dialog->LayerTransition(0, &opacity, &offset));
    CHECK(opacity == 0);
    CHECK(offset.y == 6);
    CHECK(rig.window.Animating());

    rig.driver.Advance(1000);
    rig.driver.Frame();
    const UI::Animation reference(0, 1000, 120, 1000);
    for (const uint64_t at : {1000, 1030, 1060, 1090})
    {
        INFO("at " << at);
        REQUIRE(dialog->LayerTransition(at, &opacity, &offset));
        const int32_t value = reference.Value(at);
        CHECK(opacity == (value * 255 + 500) / 1000);
        CHECK(offset.x == 0);
        CHECK(offset.y == 6 - (6 * value + 500) / 1000);
    }
    rig.driver.Advance(60);
    rig.driver.Frame();
    CHECK(rig.window.Animating());
    rig.driver.Advance(60);
    rig.driver.Frame();
    CHECK_FALSE(dialog->LayerTransition(1120, &opacity, &offset));
    CHECK_FALSE(rig.window.Animating());

    Rig still(WindowSize, true);
    still.window.ShowDialog("Title", "Body", still.Two());
    CHECK_FALSE(still.window.OpenDialog()->LayerTransition(0, &opacity, &offset));
    CHECK_FALSE(still.window.Animating());
}

TEST_CASE("ui dialog: painting only the damage in mid-motion gives the picture of a full repaint",
          "[ui][dialog][paint]")
{
    Rig partial(WindowSize, false);
    Rig whole(WindowSize, false);
    for (Rig* rig : {&partial, &whole})
    {
        // The focus ring of the primary button is part of the moving picture.
        rig->driver.Tap(KeyTab);
        rig->window.ShowDialog("Replace notes.txt?", "A file with this name exists.", rig->Two());
        rig->driver.Settle();
        REQUIRE(rig->window.FocusRingShown());
    }
    for (const uint64_t step : {1000, 30, 30, 30, 29, 1, 60})
    {
        partial.driver.Advance(step);
        whole.driver.Advance(step);
        whole.window.GetRoot().InvalidateAll();
        partial.driver.Frame();
        whole.driver.Frame();
        INFO("step " << step << " to " << partial.driver.now);
        CHECK(PixelsOf(partial) == PixelsOf(whole));
    }
    CHECK_FALSE(partial.window.Animating());
}

TEST_CASE("ui dialog: a dialog opened while a menu is open closes the menu", "[ui][dialog][menu]")
{
    Rig rig;
    UI::MenuModel model;
    model.AddItem("Item", {});
    rig.window.OpenMenu(std::move(model), *rig.button);
    REQUIRE(rig.window.MenuOpen());
    rig.window.ShowDialog("Title", "Body", rig.Two());
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.window.DialogOpen());
}

namespace
{

// The pins are in the order of UI::ThemeId: Dusk, Airy, Ink, Paper, Ember, Terracotta,
// ContrastDark, ContrastLight.
constexpr uint32_t DialogPins[UI::ThemeCount] = {0x979cc4b6, 0xdeae0f8e, 0x079b9844, 0x74d1110f, 0x1f52435b, 0x29949cd6, 0xf620d1bb, 0xa677d07c};
constexpr uint32_t ToastPins[UI::ThemeCount] = {0x41091b65, 0x7005cfab, 0xa1c9ea41, 0x84c3afb1, 0xc41d30ee, 0xce3369f7, 0x7409d9cb, 0x9dc6c2f3};

// A window of `size` with a page behind and, when `keyboard`, the focus having come by a key, so
// that the dialog's button shows its ring; `show` brings the dialog or the toasts up.
UITest::SheetCell OverlayCell(const std::string& name, UI::Size size, bool keyboard,
                              std::function<void(Driver&)> show)
{
    return {name, size,
            [=](Driver& driver)
            {
                LoadTestArt();
                driver.window.SetReduceMotion(true);
                auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
                column->SetPadding({12, 12, 12, 12});
                column->SetSpacing(8);
                column->Add(std::make_unique<UI::Label>("The page behind", UI::TypeRole::Heading));
                column->Add(std::make_unique<UI::Label>("Text under the scrim stays readable.",
                                                        UI::TypeRole::Body, UI::Tone::Muted));
                UI::LayoutParams params;
                params.align = UI::Align::Start;
                auto page_button = std::make_unique<UI::PushButton>("A page button");
                page_button->SetLayout(params);
                column->Add(std::move(page_button));
                driver.window.GetRoot().SetContent(std::move(column));
                driver.Settle();
                driver.KeyFocus(true);
                if (keyboard)
                {
                    driver.Tap(KeyTab);
                }
                show(driver);
                driver.Settle();
            }};
}

std::vector<UITest::SheetCell> DialogCells()
{
    std::vector<UITest::SheetCell> cells;
    cells.push_back(OverlayCell(
        "a dialog, the primary button with the ring", {440, 230}, true,
        [](Driver& driver)
        {
            driver.window.ShowDialog(
                "Replace notes.txt?", "A file with this name already exists in /home.",
                {{"Cancel", UI::ButtonKind::Default, {}}, {"Replace", UI::ButtonKind::Primary, {}}});
        }));
    cells.push_back(OverlayCell(
        "a destructive choice, the first button focused by a click", {440, 230}, false,
        [](Driver& driver)
        {
            driver.window.ShowDialog("Empty the Trash?",
                                     "12 items will be deleted. This can't be undone.",
                                     {{"Cancel", UI::ButtonKind::Default, {}},
                                      {"Empty Trash", UI::ButtonKind::Destructive, {}}});
        }));
    cells.push_back(OverlayCell(
        "an alert", {440, 230}, true,
        [](Driver& driver)
        {
            driver.window.ShowAlert("The disk is almost full",
                                    "Only 3% is left. Move files to the Trash or to another disk.",
                                    {{"OK", UI::ButtonKind::Primary, {}}});
        }));
    cells.push_back(OverlayCell(
        "a narrow window, a long body, three buttons", {260, 300}, true,
        [](Driver& driver)
        {
            driver.window.ShowDialog(
                "Close the window?",
                "There are unsaved changes in two documents. If you close the window now they "
                "are lost.",
                {{"Cancel", UI::ButtonKind::Default, {}},
                 {"Don't save", UI::ButtonKind::Destructive, {}},
                 {"Save all", UI::ButtonKind::Primary, {}}});
        }));
    return cells;
}

std::vector<UITest::SheetCell> ToastCells()
{
    std::vector<UITest::SheetCell> cells;
    cells.push_back(OverlayCell("one toast", {380, 150}, false,
                                [](Driver& driver)
                                {
                                    driver.window.ShowToast(UI::GlyphId::Check, "Copy finished",
                                                            "12 files to /home");
                                }));
    cells.push_back(OverlayCell(
        "three toasts, the second with a long body, the third a title only", {380, 260}, false,
        [](Driver& driver)
        {
            driver.window.ShowToast(UI::GlyphId::Check, "Saved", "notes.txt, in this page only");
            driver.window.ShowToast(UI::GlyphId::Info, "Update available",
                                    "FeatherOS 2 can be installed now; it takes a few minutes and "
                                    "a restart.");
            driver.window.ShowToast(UI::GlyphId::Trash, "Moved to Trash", "");
        }));
    cells.push_back(OverlayCell("the close button under the pointer", {380, 150}, false,
                                [](Driver& driver)
                                {
                                    driver.window.ShowToast(UI::GlyphId::Bell, "Reminder",
                                                            "Stand up and stretch");
                                    driver.Settle();
                                    const UI::Rectangle close =
                                        driver.window.ToastAt(0)->CloseButton().Bounds();
                                    driver.Enter(close.x + 3, close.y + 3);
                                }));
    cells.push_back(OverlayCell("the close button with the ring", {380, 150}, false,
                                [](Driver& driver)
                                {
                                    driver.window.ShowToast(UI::GlyphId::Bell, "Reminder",
                                                            "Stand up and stretch");
                                    driver.Tap(KeyTab);
                                    driver.Tap(KeyTab);
                                }));
    return cells;
}

} // namespace

TEST_CASE("ui dialog and alert sheets, in every theme", "[ui][dialog]")
{
    UITest::CheckSheets("dialog", DialogPins, DialogCells(), 2);
}

TEST_CASE("ui toast sheets, in every theme", "[ui][toast]")
{
    UITest::CheckSheets("toast", ToastPins, ToastCells(), 2);
}

TEST_CASE("ui toast: it sits at the top right, the next one below it", "[ui][toast]")
{
    Rig rig;
    rig.window.ShowToast(UI::GlyphId::Check, "Saved", "notes.txt");
    rig.window.ShowToast(UI::GlyphId::Info, "Second", "");
    rig.driver.Settle();
    REQUIRE(rig.window.ToastCount() == 2);
    const UI::ToastView* first = rig.window.ToastAt(0);
    const UI::ToastView* second = rig.window.ToastAt(1);
    CHECK(first->GetRole() == UI::Role::Toast);
    const int32_t body = Line(UI::TypeRole::Body);
    CHECK(first->Box().width == 290);
    CHECK(first->Box().x == WindowSize.width - 8 - 290);
    CHECK(first->Box().y == 8);
    CHECK(first->Box().height == 2 * 10 + std::max(24, 2 * body));
    CHECK(second->Box().y == first->Box().y + first->Box().height + 6);
    CHECK(second->Box().height == 2 * 10 + 24);
    CHECK(second->Above() == first);

    // A window narrower than 306 leaves 8 px on each side.
    rig.host.Resize({250, 260});
    rig.window.Resized();
    rig.driver.Settle();
    CHECK(first->Box().width == 234);
    CHECK(first->Box().x == 8);
}

TEST_CASE("ui toast: it leaves after 4.5 s, 120 ms of motion later it is gone", "[ui][toast]")
{
    Rig rig(WindowSize, false);
    rig.window.ShowToast(UI::GlyphId::Check, "Saved", "notes.txt");
    rig.driver.Frame();
    UI::ToastView* toast = rig.window.ToastAt(0);
    REQUIRE(toast != nullptr);
    uint8_t opacity = 0;
    UI::Point offset{0, 0};
    CHECK(toast->LayerTransition(0, &opacity, &offset));
    CHECK(opacity == 0);
    CHECK(offset.x == 10);
    const UI::Animation coming(0, 1000, 140, 0);
    for (const uint64_t at : {20, 70, 100})
    {
        INFO("at " << at);
        REQUIRE(toast->LayerTransition(at, &opacity, &offset));
        CHECK(opacity == (coming.Value(at) * 255 + 500) / 1000);
        CHECK(offset.x == 10 - (10 * coming.Value(at) + 500) / 1000);
        CHECK(offset.y == 0);
    }
    rig.driver.Advance(140);
    rig.driver.Frame();
    CHECK_FALSE(toast->LayerTransition(140, &opacity, &offset));
    CHECK_FALSE(rig.window.Animating());

    rig.driver.Advance(4499 - 140);
    rig.driver.Frame();
    CHECK_FALSE(toast->Leaving());
    rig.driver.Advance(1);
    CHECK(toast->Leaving());
    rig.driver.Frame();
    CHECK(rig.window.ToastCount() == 1);
    const UI::Animation going(0, 1000, 120, 4500);
    for (const uint64_t at : {4500, 4530, 4580, 4619})
    {
        INFO("at " << at);
        REQUIRE(toast->LayerTransition(at, &opacity, &offset));
        CHECK(opacity == 255 - (going.Value(at) * 255 + 500) / 1000);
        CHECK(offset.x == (8 * going.Value(at) + 500) / 1000);
    }
    rig.driver.Advance(119);
    rig.driver.Frame();
    CHECK(rig.window.ToastCount() == 1);
    rig.driver.Advance(1);
    rig.driver.Frame();
    CHECK(rig.window.ToastCount() == 0);
    CHECK(rig.window.GetRoot().LayerCount() == 0);
    CHECK_FALSE(rig.window.Animating());
}

TEST_CASE("ui toast: with reduce motion it comes and goes at once", "[ui][toast]")
{
    Rig rig;
    rig.window.ShowToast(UI::GlyphId::Check, "Saved", "");
    uint8_t opacity = 0;
    UI::Point offset{0, 0};
    CHECK_FALSE(rig.window.ToastAt(0)->LayerTransition(0, &opacity, &offset));
    CHECK_FALSE(rig.window.Animating());
    rig.driver.Advance(4499);
    CHECK(rig.window.ToastCount() == 1);
    rig.driver.Advance(1);
    CHECK(rig.window.ToastCount() == 0);
    CHECK(rig.window.GetRoot().LayerCount() == 0);
}

TEST_CASE("ui toast: a fifth toast sends the oldest away; at most four stay", "[ui][toast]")
{
    Rig rig(WindowSize, false);
    for (int number = 1; number <= 5; ++number)
    {
        rig.window.ShowToast(UI::GlyphId::Check, "Toast " + std::to_string(number), "");
        rig.driver.Advance(10);
        rig.driver.Frame();
    }
    REQUIRE(rig.window.ToastCount() == 5);
    CHECK(rig.window.ToastAt(0)->Leaving());
    for (size_t index = 1; index < 5; ++index)
    {
        CHECK_FALSE(rig.window.ToastAt(index)->Leaving());
    }
    rig.driver.Advance(120);
    rig.driver.Frame();
    REQUIRE(rig.window.ToastCount() == 4);
    CHECK(rig.window.ToastAt(0)->Title() == "Toast 2");
    CHECK(rig.window.ToastAt(3)->Title() == "Toast 5");
    // The ones that stayed moved up to the first place.
    rig.driver.Settle();
    CHECK(rig.window.ToastAt(0)->Box().y == 8);
    CHECK(rig.window.ToastAt(1)->Box().y ==
          rig.window.ToastAt(0)->Box().y + rig.window.ToastAt(0)->Box().height + 6);

    Rig still;
    for (int number = 1; number <= 6; ++number)
    {
        still.window.ShowToast(UI::GlyphId::Check, "Toast " + std::to_string(number), "");
    }
    REQUIRE(still.window.ToastCount() == 4);
    CHECK(still.window.ToastAt(0)->Title() == "Toast 3");
}

TEST_CASE("ui toast: the close button, by pointer and by key, sends it away", "[ui][toast]")
{
    Rig rig;
    rig.window.ShowToast(UI::GlyphId::Check, "One", "");
    rig.window.ShowToast(UI::GlyphId::Check, "Two", "");
    rig.driver.Settle();
    const UI::Widget& close = rig.window.ToastAt(0)->CloseButton();
    const UI::Point at = {close.Bounds().x + 4, close.Bounds().y + 4};
    rig.driver.Click(at.x, at.y);
    REQUIRE(rig.window.ToastCount() == 1);
    CHECK(rig.window.ToastAt(0)->Title() == "Two");
    rig.driver.Settle();
    CHECK(rig.window.ToastAt(0)->Box().y == 8);

    // Tab reaches the close button after the page's two buttons; Enter uses it.
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeyTab);
    CHECK(rig.window.Focus() == &rig.window.ToastAt(0)->CloseButton());
    rig.driver.Tap(KeyEnter);
    CHECK(rig.window.ToastCount() == 0);
    CHECK(rig.window.Focus() != nullptr);
}

// The "Show toast" button sits at the bottom of a scrolled page, as in the gallery.
class ScrolledToastRig
{
public:
    ScrolledToastRig() : host(WindowSize), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        LoadTestArt();
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        auto scroll = std::make_unique<UI::ScrollView>();
        scroll->SetPreferredSize({300, 200});
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->Add(std::make_unique<UI::PushButton>("Top"));
        for (int32_t row = 0; row < 40; ++row)
        {
            column->Add(std::make_unique<UI::Label>("Row " + std::to_string(row)));
        }
        auto opener = std::make_unique<UI::PushButton>("Show toast");
        opener->SetOnActivated([this] { window.ShowToast(UI::GlyphId::Check, "Saved", ""); });
        button = opener.get();
        column->Add(std::move(opener));
        scroll->SetContent(std::move(column));
        view = scroll.get();
        window.GetRoot().SetContent(std::move(scroll));
        driver.Settle();
        driver.KeyFocus(true);
        view->ScrollTo(0, 100000);
        driver.Settle();
        offset = view->OffsetY();
    }

    void ShowFromButton()
    {
        const UI::Rectangle bounds = button->Bounds();
        driver.Click(bounds.x + 4, bounds.y + 4 - view->OffsetY());
        driver.Settle();
        REQUIRE(window.ToastCount() == 1);
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::PushButton* button = nullptr;
    UI::ScrollView* view = nullptr;
    int32_t offset = 0;
};

TEST_CASE("ui toast: closing a focused toast keeps the scroll and returns the focus",
          "[ui][toast]")
{
    ScrolledToastRig rig;
    REQUIRE(rig.offset > 0);
    rig.ShowFromButton();
    const UI::Rectangle close = rig.window.ToastAt(0)->CloseButton().Bounds();
    rig.driver.Click(close.x + 4, close.y + 4);
    CHECK(rig.window.ToastCount() == 0);
    rig.driver.Settle();
    CHECK(rig.view->OffsetY() == rig.offset);
    CHECK(rig.window.Focus() == rig.button);
}

TEST_CASE("ui toast: a focused toast leaving by its timer keeps the scroll", "[ui][toast]")
{
    ScrolledToastRig rig;
    rig.ShowFromButton();
    rig.driver.Tap(KeyTab);
    REQUIRE(rig.window.Focus() == &rig.window.ToastAt(0)->CloseButton());
    rig.driver.Advance(4500);
    rig.driver.Settle();
    CHECK(rig.window.ToastCount() == 0);
    CHECK(rig.view->OffsetY() == rig.offset);
    CHECK(rig.window.Focus() == rig.button);
}

TEST_CASE("ui toast: a toast leaving while nothing has focus gives focus to nothing",
          "[ui][toast]")
{
    ScrolledToastRig rig;
    rig.window.SetFocus(nullptr);
    REQUIRE(rig.window.Focus() == nullptr);
    rig.window.ShowToast(UI::GlyphId::Check, "Saved", "");
    rig.driver.Settle();
    REQUIRE(rig.window.ToastCount() == 1);
    rig.driver.Advance(4500);
    rig.driver.Settle();
    CHECK(rig.window.ToastCount() == 0);
    CHECK(rig.view->OffsetY() == rig.offset);
    CHECK(rig.window.Focus() == nullptr);
}

TEST_CASE("ui toast: the box takes the pointer, the rest of the window does not", "[ui][toast]")
{
    Rig rig;
    rig.window.ShowToast(UI::GlyphId::Check, "A toast over the first button", "");
    rig.driver.Settle();
    const UI::Rectangle box = rig.window.ToastAt(0)->Box();
    const UI::Rectangle open = rig.button->Bounds();
    // The box covers the first button's right part (the window is 320 wide).
    REQUIRE(box.x < open.x + open.width);
    const int32_t covered_x = box.x + 2;
    const int32_t covered_y = open.y + 5;
    REQUIRE(covered_y < box.y + box.height);
    rig.driver.Click(covered_x, covered_y);
    CHECK(rig.open_activated == 0);
    CHECK(rig.window.ToastCount() == 1);
    const UI::Point other = rig.Center(*rig.second);
    rig.driver.Click(other.x, other.y);
    CHECK(rig.other_activated == 1);
}

TEST_CASE("ui toast: painting only the damage in mid-motion gives the picture of a full repaint",
          "[ui][toast][paint]")
{
    Rig partial(WindowSize, false);
    Rig whole(WindowSize, false);
    for (Rig* rig : {&partial, &whole})
    {
        rig->window.ShowToast(UI::GlyphId::Check, "Saved", "notes.txt");
        rig->driver.Settle();
    }
    for (const uint64_t step : {1000, 40, 40, 40, 20, 2000, 1500, 1000, 60, 60, 60})
    {
        partial.driver.Advance(step);
        whole.driver.Advance(step);
        whole.window.GetRoot().InvalidateAll();
        partial.driver.Frame();
        whole.driver.Frame();
        INFO("step " << step << " to " << partial.driver.now);
        CHECK(PixelsOf(partial) == PixelsOf(whole));
    }
}

TEST_CASE("ui overlays: a toast over a dialog, each in its place, and the dialog's focus kept",
          "[ui][dialog][toast]")
{
    Rig rig;
    rig.driver.Tap(KeyTab);
    rig.window.ShowDialog("Title", "Body", rig.Two());
    rig.window.ShowToast(UI::GlyphId::Check, "Saved", "");
    rig.driver.Settle();
    CHECK(rig.window.Focus() == &rig.window.OpenDialog()->ButtonAt(1));
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.window.ToastCount() == 1);
    CHECK(rig.window.Focus() == rig.button);
}

namespace
{

// The lines a gallery printed for actions, without its focus lines.
std::vector<std::string> Actions(const std::vector<std::string>& lines)
{
    std::vector<std::string> actions;
    for (const std::string& line : lines)
    {
        if (line.rfind("focus ", 0) != 0)
        {
            actions.push_back(line);
        }
    }
    return actions;
}

} // namespace

TEST_CASE("ui gallery: the dialog, alert and toast buttons, by key, with their lines",
          "[ui][dialog][toast][gallery]")
{
    UITest::UseSystemFonts();
    LoadTestArt();
    UI::OffscreenHost host(UI::GalleryWindowSize);
    UI::Window window(host);
    window.SetTextSource(&UI::KeyToCodePoint);
    window.SetReduceMotion(true);
    std::vector<std::string> lines;
    UI::GalleryOptions options;
    options.log = [&lines](const std::string& line) { lines.push_back(line); };
    UI::BuildGallery(window, options);
    Driver driver(host, window);
    driver.KeyFocus(true);
    driver.Settle();

    // The 21st Tab stop of the page (the 19th is the menu button, the 20th the tip button).
    for (int tab = 0; tab < 21; ++tab)
    {
        driver.Tap(KeyTab);
    }
    UI::Widget* opener = window.Focus();
    REQUIRE(opener != nullptr);
    CHECK(opener->Label() == "Show dialog");
    driver.Tap(KeyEnter);
    REQUIRE(window.DialogOpen());
    CHECK(Actions(lines) == std::vector<std::string>{"dialog opened"});
    CHECK(window.Focus() == &window.OpenDialog()->ButtonAt(1));
    driver.Tap(KeyEscape);
    CHECK(Actions(lines).back() == "dialog cancelled");
    CHECK(window.Focus() == opener);
    driver.Tap(KeyEnter);
    driver.Tap(KeyEnter);
    CHECK(Actions(lines).back() == "dialog chose Replace");
    CHECK(window.Focus() == opener);

    driver.Tap(KeyTab);
    REQUIRE(window.Focus()->Label() == "Show alert");
    driver.Tap(KeyEnter);
    REQUIRE(window.DialogOpen());
    CHECK(window.OpenDialog()->IsAlert());
    driver.Tap(KeyEscape);
    CHECK(window.DialogOpen());
    driver.Tap(KeyEnter);
    CHECK(Actions(lines).back() == "alert chose OK");

    driver.Tap(KeyTab);
    REQUIRE(window.Focus()->Label() == "Show notification");
    driver.Tap(KeyEnter);
    CHECK(Actions(lines).back() == "toast shown");
    CHECK(window.ToastCount() == 1);
    driver.Advance(4500);
    CHECK(window.ToastCount() == 0);
}

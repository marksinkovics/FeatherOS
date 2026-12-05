#include <catch2/catch_test_macros.hpp>

#include "../ui/render_support.h"

#include "user/desktop/shell/bar_controller.h"
#include "user/desktop/shell/bar_menus.h"
#include "user/desktop/shell/bar_model.h"
#include "user/desktop/shell/bar_tracking.h"
#include "user/desktop/shell/bar_view.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/art.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
namespace UI = FeatherOS::UI;
namespace Text = FeatherOS::Text;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;

class MemorySource final : public Session::FileSource
{
public:
    std::map<std::string, std::string> files;

    bool List(std::vector<std::string>* names, size_t limit) override
    {
        names->clear();
        for (const auto& file : files)
        {
            if (names->size() < limit)
            {
                names->push_back(file.first);
            }
        }
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t limit) override
    {
        const auto found = files.find(name);
        if (found == files.end())
        {
            return false;
        }
        *bytes = found->second.substr(0, limit + 1);
        return true;
    }
};

Session::Registry MakeRegistry(const std::vector<std::string>& ids)
{
    MemorySource source;
    for (const std::string& id : ids)
    {
        source.files[id + ".app"] = "name=App " + id + "\ncommand=/system/" + id + "\n";
    }
    Session::Registry registry;
    registry.Load(source);
    return registry;
}

void SetText(char* field, size_t size, const std::string& text)
{
    std::memset(field, 0, size);
    std::memcpy(field, text.data(), std::min(text.size(), size - 1));
}

void FocusApp(ShellMirror* mirror, uint32_t app, uint32_t window)
{
    mirror->has_state = true;
    mirror->state.workspace = 1;
    mirror->state.workspace_count = 4;
    Wire::ShellApp body = {};
    body.flags = Wire::ShellAppLaunched;
    SetText(body.app_id, sizeof(body.app_id), "win");
    mirror->apps[app] = body;
    Wire::ShellWindow win = {};
    win.app = app;
    win.workspace = 1;
    SetText(win.title, sizeof(win.title), "window");
    mirror->windows[window] = win;
    mirror->state.focused_window = window;
    mirror->state.focused_app = app;
}

// The bar as the shell builds it: the Feather, the app's name, File, Edit, Window, Help.
struct Fixture
{
    Session::Registry registry = MakeRegistry({"win"});
    ShellMirror mirror;
    BarModel bar;

    Fixture()
    {
        UITest::UseSystemFonts();
        FocusApp(&mirror, 2, 5);
        Refresh();
    }

    void Refresh()
    {
        bar.Update(mirror, registry);
        bar.SetClock(0);
        bar.Arrange(1024, &BarView::Measure);
    }
};

std::string Label(const BarRow& row)
{
    return std::string(row.label.Bytes());
}

} // namespace

TEST_CASE("bar tracking: a press opens, hover switches, a press on the open item closes",
          "[menus]")
{
    Fixture fixture;
    BarTracking tracking(fixture.bar);
    const std::vector<size_t> items = fixture.bar.MenuItems();
    REQUIRE(items.size() == 6); // Feather, app name, File, Edit, Window, Help
    CHECK(tracking.Mode() == BarMode::Idle);
    CHECK(tracking.Item() == NoBarItem);

    CHECK_FALSE(tracking.Hover(items[2]));
    CHECK(tracking.Mode() == BarMode::Idle);

    CHECK(tracking.Press(items[2]));
    CHECK(tracking.Mode() == BarMode::Open);
    CHECK(tracking.Item() == items[2]);

    CHECK(tracking.Hover(items[3]));
    CHECK(tracking.Item() == items[3]);
    CHECK_FALSE(tracking.Hover(items[3]));
    // The status items open nothing: the hover leaves the open menu alone.
    CHECK_FALSE(tracking.Hover(fixture.bar.Items().size() - 1));
    CHECK(tracking.Item() == items[3]);

    CHECK(tracking.Press(items[3]));
    CHECK(tracking.Mode() == BarMode::Idle);

    CHECK(tracking.Press(items[0]));
    CHECK(tracking.Press(fixture.bar.Items().size() - 1));
    CHECK(tracking.Mode() == BarMode::Idle);
    CHECK_FALSE(tracking.MenuClosed());
}

TEST_CASE("bar tracking: Left and Right wrap among the titles, Escape leaves", "[menus]")
{
    Fixture fixture;
    BarTracking tracking(fixture.bar);
    const std::vector<size_t> items = fixture.bar.MenuItems();
    REQUIRE(items.size() == 6);

    CHECK_FALSE(tracking.Move(1));
    CHECK_FALSE(tracking.Enter());
    CHECK(tracking.Focus());
    CHECK(tracking.Mode() == BarMode::Focused);
    CHECK(tracking.Item() == items[0]);
    CHECK_FALSE(tracking.Focus());

    CHECK(tracking.Move(-1));
    CHECK(tracking.Item() == items[5]);
    CHECK(tracking.Move(1));
    CHECK(tracking.Item() == items[0]);
    CHECK(tracking.Move(1));
    CHECK(tracking.Item() == items[1]);

    CHECK(tracking.Enter());
    CHECK(tracking.Mode() == BarMode::Open);
    CHECK(tracking.Item() == items[1]);
    CHECK_FALSE(tracking.Move(1));

    CHECK(tracking.Edge(true));
    CHECK(tracking.Item() == items[2]);
    CHECK(tracking.Edge(false));
    CHECK(tracking.Edge(false));
    CHECK(tracking.Item() == items[0]);
    CHECK(tracking.Edge(false));
    CHECK(tracking.Item() == items[5]);

    // The menu closing by itself ends the tracking; Super+F2 from an open menu keeps the title.
    CHECK(tracking.Focus());
    CHECK(tracking.Mode() == BarMode::Focused);
    CHECK(tracking.Item() == items[5]);
    CHECK(tracking.Leave());
    CHECK(tracking.Mode() == BarMode::Idle);
    CHECK_FALSE(tracking.Leave());

    CHECK(tracking.Press(items[4]));
    CHECK(tracking.MenuClosed());
    CHECK(tracking.Mode() == BarMode::Idle);
}

TEST_CASE("bar tracking: the Feather's key opens it or closes it, a lost item ends the tracking",
          "[menus]")
{
    Fixture fixture;
    BarTracking tracking(fixture.bar);
    const std::vector<size_t> items = fixture.bar.MenuItems();
    CHECK(tracking.ToggleFeather());
    CHECK(tracking.Mode() == BarMode::Open);
    CHECK(tracking.Item() == items[0]);
    CHECK(tracking.ToggleFeather());
    CHECK(tracking.Mode() == BarMode::Idle);

    CHECK(tracking.Press(items[3]));
    CHECK(tracking.ToggleFeather());
    CHECK(tracking.Item() == items[0]);

    // Without a focused window the bar has the Feather, Desktop, File, View, Window and Help.
    CHECK(tracking.Press(items[5]));
    CHECK_FALSE(tracking.Reconcile());
    fixture.mirror.windows.clear();
    fixture.mirror.state.focused_window = 0;
    fixture.Refresh();
    CHECK_FALSE(tracking.Reconcile());
    for (const size_t item : fixture.bar.MenuItems())
    {
        CHECK(fixture.bar.MenuOf(item) != nullptr);
    }
    CHECK(fixture.bar.MenuItems().size() == 6);

    // A narrow bar leaves the last titles out.
    fixture.bar.Arrange(300, &BarView::Measure);
    const size_t left = fixture.bar.MenuItems().size();
    CHECK(left < 6);
    CHECK(tracking.Item() == items[5]);
    CHECK(tracking.Reconcile());
    CHECK(tracking.Mode() == BarMode::Idle);
}

TEST_CASE("bar menus: text of an app is cleaned, a disabled row shows its reason", "[menus]")
{
    CHECK(MenuText(Text::Foreign("Open")) == "Open");
    CHECK(MenuText(Text::Foreign("a\tb")) == "a\xEF\xBF\xBD" "b");
    CHECK(MenuText(Text::Foreign("x\xE2\x80\xAE" "y")) == "x\xEF\xBF\xBD" "y");
    CHECK(MenuText(Text::Foreign("\xC3\xA9")) == "\xC3\xA9");

    BarMenu menu;
    BarRow on;
    on.label = Text::Foreign("Go");
    on.keys = Text::Foreign("Ctrl+G");
    on.enabled = true;
    on.command = "go";
    on.argument = 7;
    BarRow off;
    off.label = Text::Foreign("Stop");
    off.keys = Text::Foreign("Ctrl+S");
    off.reason = "Not now";
    BarRow plain_off;
    plain_off.label = Text::Foreign("Undo");
    plain_off.keys = Text::Foreign("Ctrl+Z");
    BarRow separator;
    separator.kind = BarRowKind::Separator;
    BarRow header;
    header.kind = BarRowKind::Header;
    header.label = Text::Foreign("More");
    BarRow check;
    check.label = Text::Foreign("Wrap");
    check.check = true;
    check.checked = true;
    check.enabled = true;
    menu.rows = {on, off, separator, plain_off, header, check};

    std::vector<std::string> chosen;
    UI::MenuModel model = MakeBarMenu(
        menu, [&chosen](const BarRow& row) { chosen.push_back(Label(row) + " " +
                                                            std::to_string(row.argument)); },
        {});
    REQUIRE(model.Count() == 6);
    CHECK(model.At(0).text == "Go");
    CHECK(model.At(0).shortcut == "Ctrl+G");
    CHECK(model.At(0).enabled);
    model.At(0).action();
    CHECK(chosen == std::vector<std::string>{"Go 7"});
    CHECK_FALSE(model.At(1).enabled);
    CHECK(model.At(1).shortcut == "Not now");
    CHECK_FALSE(static_cast<bool>(model.At(1).action));
    CHECK(model.At(2).kind == UI::MenuItem::Kind::Separator);
    CHECK(model.At(3).shortcut == "Ctrl+Z");
    CHECK(model.At(4).kind == UI::MenuItem::Kind::Header);
    CHECK(model.At(5).check);
    CHECK(model.At(5).checked);
    CHECK(model.HasChecks());
}

namespace
{

// The bar in a window over an off-screen host, driven as the shell drives it.
struct Rig
{
    Fixture fixture;
    UI::OffscreenHost host{{1024, BarHeight}, {1024, 768}};
    UI::Window window{host};
    Driver driver{host, window};
    std::vector<std::string> log;
    std::vector<std::string> chosen;
    std::vector<bool> keyboard;
    std::vector<size_t> opened;
    std::unique_ptr<BarController> controller;
    BarView* view = nullptr;
    std::vector<size_t> items;

    Rig()
    {
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
        window.SetReduceMotion(true);
        BarController::Hooks hooks;
        hooks.choose = [this](const BarRow& row)
        { chosen.push_back(std::string(row.command) + " " + std::to_string(row.argument)); };
        hooks.keyboard = [this](bool on) { keyboard.push_back(on); };
        hooks.say = [this](const std::string& line) { log.push_back(line); };
        controller = std::make_unique<BarController>(fixture.bar, std::move(hooks));
        BarView::Callbacks callbacks = controller->Callbacks();
        callbacks.open = [this, open = callbacks.open](size_t item)
        {
            opened.push_back(item);
            open(item);
        };
        auto owned = std::make_unique<BarView>(fixture.bar, std::move(callbacks));
        view = owned.get();
        view->Rebuild();
        window.GetRoot().SetContent(std::move(owned));
        controller->Attach(window, *view);
        driver.Settle();
        driver.KeyFocus(true);
        items = fixture.bar.MenuItems();
    }

    UI::Point Center(size_t item) const
    {
        const BarRect& rect = fixture.bar.Items()[item].rect;
        return {rect.x + rect.width / 2, rect.y + rect.height / 2};
    }

    const BarMenu& MenuOf(size_t item) const
    {
        return *fixture.bar.MenuOf(item);
    }

    UI::Point RowPoint(size_t row) const
    {
        const UI::Menu* menu = window.OpenedMenu();
        REQUIRE(menu != nullptr);
        const auto popups = host.Popups();
        REQUIRE(popups.size() == 1);
        const UI::Rectangle rectangle = menu->RowRectangle(row);
        return {popups[0]->Placement().margin.left + rectangle.x + rectangle.width / 2,
                popups[0]->Placement().margin.top + rectangle.y + rectangle.height / 2};
    }

    void PopupEvent(UI::HostEventKind kind, UI::Point at, bool pressed)
    {
        UI::HostEvent event = Driver::Pointer(kind, at.x, at.y);
        event.surface = &host.Popups()[0]->Handle();
        event.pressed = pressed;
        event.button = UI::Button::Left;
        driver.Send(event);
    }

    void ClickRow(size_t row)
    {
        const UI::Point at = RowPoint(row);
        PopupEvent(UI::HostEventKind::PointerMove, at, false);
        PopupEvent(UI::HostEventKind::PointerButton, at, true);
        PopupEvent(UI::HostEventKind::PointerButton, at, false);
    }
};

} // namespace

TEST_CASE("bar menus: a press opens the menu, hover switches it, Escape closes it", "[menus]")
{
    Rig rig;
    REQUIRE(rig.items.size() == 6);
    const UI::Point feather = rig.Center(rig.items[0]);
    rig.driver.Enter(feather.x, feather.y);
    rig.driver.Move(feather.x, feather.y);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Idle);

    // Hover alone opens nothing; the press does, on the item's own menu.
    rig.driver.Press(feather.x, feather.y);
    rig.driver.Release(feather.x, feather.y);
    REQUIRE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Open);
    CHECK(rig.controller->MenuItem() == rig.items[0]);
    REQUIRE(rig.window.OpenedMenu() != nullptr);
    CHECK(rig.window.OpenedMenu()->Model().Count() == rig.MenuOf(rig.items[0]).rows.size());

    // The pointer reaching another title moves the menu there.
    const UI::Point file = rig.Center(rig.items[2]);
    rig.driver.Move(file.x, file.y);
    REQUIRE(rig.window.MenuOpen());
    CHECK(rig.controller->MenuItem() == rig.items[2]);
    CHECK(rig.window.OpenedMenu()->Model().Count() == rig.MenuOf(rig.items[2]).rows.size());
    CHECK(rig.controller->Mode() == BarMode::Open);
    CHECK(rig.host.Popups().size() == 1);

    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Idle);
    CHECK(rig.controller->MenuItem() == NoBarItem);
    CHECK(rig.chosen.empty());

    // With no menu open the pointer reaching a title does nothing.
    rig.driver.Move(feather.x, feather.y);
    CHECK_FALSE(rig.window.MenuOpen());
}

TEST_CASE("bar menus: a press on Quill, the workspaces or the bell opens the item, the clock's not",
          "[menus]")
{
    Rig rig;
    size_t pressed = 0;
    for (size_t item = 0; item < rig.fixture.bar.Items().size(); ++item)
    {
        const BarItemKind kind = rig.fixture.bar.Items()[item].kind;
        if (kind != BarItemKind::Quill && kind != BarItemKind::Workspaces &&
            kind != BarItemKind::Notifications && kind != BarItemKind::Clock)
        {
            continue;
        }
        CAPTURE(item);
        rig.opened.clear();
        const UI::Point at = rig.Center(item);
        rig.driver.Enter(at.x, at.y);
        rig.driver.Move(at.x, at.y);
        CHECK(rig.opened.empty());
        rig.driver.Press(at.x, at.y);
        rig.driver.Release(at.x, at.y);
        if (kind == BarItemKind::Clock)
        {
            CHECK(rig.opened.empty());
        }
        else
        {
            CHECK(rig.opened == std::vector<size_t>{item});
            ++pressed;
        }
        CHECK_FALSE(rig.window.MenuOpen());
        CHECK(rig.controller->Mode() == BarMode::Idle);
    }
    CHECK(pressed == 3);
}

TEST_CASE("bar menus: a press elsewhere closes the open menu and ends the tracking", "[menus]")
{
    Rig rig;
    const UI::Point name = rig.Center(rig.items[1]);
    rig.driver.Move(name.x, name.y);
    rig.driver.Press(name.x, name.y);
    rig.driver.Release(name.x, name.y);
    REQUIRE(rig.window.MenuOpen());

    // A press on the open title closes it, and the title does not open it again.
    rig.driver.Press(name.x, name.y);
    rig.driver.Release(name.x, name.y);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Idle);
    CHECK(rig.fixture.bar.Items()[rig.items[1]].shown);

    rig.driver.Press(name.x, name.y);
    rig.driver.Release(name.x, name.y);
    REQUIRE(rig.window.MenuOpen());
    rig.PopupEvent(UI::HostEventKind::PopupDone, {0, 0}, false);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Idle);
}

TEST_CASE("bar menus: Super+F2 focuses the Feather, the keys move, open and leave", "[menus]")
{
    Rig rig;
    rig.controller->Focus();
    CHECK(rig.controller->Mode() == BarMode::Focused);
    CHECK(rig.controller->Item() == rig.items[0]);
    CHECK(rig.keyboard == std::vector<bool>{true});
    CHECK(rig.window.Focus() == rig.view);

    rig.driver.Tap(KeyRight);
    CHECK(rig.controller->Item() == rig.items[1]);
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.controller->Item() == rig.items[5]);
    rig.driver.Tap(KeyRight);
    CHECK(rig.controller->Item() == rig.items[0]);
    CHECK_FALSE(rig.window.MenuOpen());

    rig.driver.Tap(KeyDown);
    REQUIRE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Open);
    CHECK(rig.controller->MenuItem() == rig.items[0]);
    CHECK(rig.keyboard == std::vector<bool>({true, false}));

    // Left and Right in the open menu go to the neighbour, wrapping.
    rig.driver.Tap(KeyRight);
    CHECK(rig.controller->MenuItem() == rig.items[1]);
    rig.driver.Tap(KeyLeft);
    rig.driver.Tap(KeyLeft);
    CHECK(rig.controller->MenuItem() == rig.items[5]);
    CHECK(rig.host.Popups().size() == 1);

    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Idle);

    // Focused, Escape leaves and gives the keyboard back.
    rig.controller->Focus();
    CHECK(rig.keyboard.back());
    rig.driver.Tap(KeyEscape);
    CHECK(rig.controller->Mode() == BarMode::Idle);
    CHECK_FALSE(rig.keyboard.back());
    CHECK_FALSE(rig.window.MenuOpen());
}

TEST_CASE("bar menus: Enter on a focused title opens it and Enter on a row chooses it", "[menus]")
{
    Rig rig;
    rig.controller->Focus();
    rig.driver.Tap(KeyRight);
    rig.driver.Tap(KeyRight);
    CHECK(rig.controller->Item() == rig.items[2]);
    rig.driver.Tap(KeyEnter);
    REQUIRE(rig.window.MenuOpen());
    UI::Menu* menu = rig.window.OpenedMenu();
    REQUIRE(menu != nullptr);
    // File: New Window (off), Close Window. Opened from the keyboard: the first enabled row.
    CHECK(menu->ActiveRow() == 1);
    rig.driver.Tap(KeyDown);
    REQUIRE(menu->ActiveRow() == 1);
    rig.driver.Tap(KeyEnter);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.chosen == std::vector<std::string>{"window.close 0"});
    CHECK(rig.controller->Mode() == BarMode::Idle);
}

TEST_CASE("bar menus: the pointer chooses an enabled row and not a disabled one", "[menus]")
{
    Rig rig;
    const UI::Point feather = rig.Center(rig.items[0]);
    rig.driver.Move(feather.x, feather.y);
    rig.driver.Press(feather.x, feather.y);
    rig.driver.Release(feather.x, feather.y);
    REQUIRE(rig.window.MenuOpen());
    const BarMenu& menu = rig.MenuOf(rig.items[0]);
    size_t lock = menu.rows.size();
    size_t shut_down = menu.rows.size();
    for (size_t row = 0; row < menu.rows.size(); ++row)
    {
        lock = Label(menu.rows[row]) == "Lock Screen" ? row : lock;
        shut_down = Label(menu.rows[row]) == "Shut Down…" ? row : shut_down;
    }
    REQUIRE(lock < menu.rows.size());
    REQUIRE(shut_down < menu.rows.size());

    rig.ClickRow(lock);
    CHECK(rig.window.MenuOpen());
    CHECK(rig.chosen.empty());

    rig.ClickRow(shut_down);
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.chosen == std::vector<std::string>{"session.shutdown 0"});
    CHECK(rig.controller->Mode() == BarMode::Idle);
}

TEST_CASE("bar menus: the Feather's key opens its menu, and closes it again", "[menus]")
{
    Rig rig;
    rig.controller->ToggleFeather();
    REQUIRE(rig.window.MenuOpen());
    CHECK(rig.controller->MenuItem() == rig.items[0]);
    rig.controller->ToggleFeather();
    CHECK_FALSE(rig.window.MenuOpen());
    CHECK(rig.controller->Mode() == BarMode::Idle);

    // From another open menu it moves to the Feather's.
    const UI::Point help = rig.Center(rig.items[5]);
    rig.driver.Move(help.x, help.y);
    rig.driver.Press(help.x, help.y);
    rig.driver.Release(help.x, help.y);
    CHECK(rig.controller->MenuItem() == rig.items[5]);
    rig.controller->ToggleFeather();
    CHECK(rig.controller->MenuItem() == rig.items[0]);
    CHECK(rig.host.Popups().size() == 1);
}

TEST_CASE("bar menus: the window reports a menu that closed", "[menus]")
{
    Rig rig;
    int closed = 0;
    rig.window.SetOnMenuClosed([&closed] { ++closed; });
    UI::MenuModel model;
    model.AddItem("One", [&closed] { CHECK(closed == 1); });
    REQUIRE(rig.window.OpenMenuAt(model, {20, 20}));
    CHECK(closed == 0);
    REQUIRE(rig.window.OpenMenuAt(model, {30, 20}));
    CHECK(closed == 1); // replaced
    rig.window.CloseMenu();
    CHECK(closed == 2);
    rig.window.CloseMenu();
    CHECK(closed == 2);
}

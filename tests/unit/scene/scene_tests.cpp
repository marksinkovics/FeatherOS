#include "scene/golden.h"
#include "scene/picture.h"
#include "scene/scene.h"
#include "scene/shell_fixture.h"

#include "user/desktop/compositor/seat.h"
#include "user/desktop/shell/shell_app.h"
#include "user/ui/gallery.h"
#include "user/ui/semantic.h"
#include "user/ui/tokens.h"
#include "user/ui/tooltip.h"
#include "user/ui/window.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace UI = FeatherOS::UI;
using FeatherOS::Testing::ExpectNoElement;
using FeatherOS::Testing::ExpectState;
using FeatherOS::Testing::ExpectTree;
using FeatherOS::Testing::NoHome;
using FeatherOS::Testing::Scene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyM = 50;
constexpr uint16_t KeyDown = 108;
// The page's Tab stops up to the menu button (tools/smoke/cases/elements.py).
constexpr int TabsToMenu = 20;

struct Gallery
{
    Scene scene;
    std::vector<std::string> log;
    UI::Window* window = nullptr;
    UI::Application* program = nullptr;

    explicit Gallery(int32_t width = Width, int32_t height = Height, bool still = true)
        : scene(width, height)
    {
        UI::Application& application = scene.Launch("elements");
        program = &application;
        application.SetStill(still);
        window = application.OpenWindow("UI Elements", UI::GalleryWindowSize);
        REQUIRE(window != nullptr);
        UI::GalleryOptions options;
        options.log = [this](const std::string& line) { log.push_back(line); };
        UI::BuildGallery(*window, options);
        REQUIRE(scene.WaitIdle());
        REQUIRE(scene.Windows().size() == 1);
    }

    Scene::Element Button(const char* name)
    {
        return scene.Find(std::string("elements/Button:") + name);
    }

    Scene::Element Find(const std::string& path)
    {
        return scene.Find(path);
    }

    UI::Point Centre(const std::string& path)
    {
        return scene.Find(path).Centre();
    }

    bool Focused(const std::string& path)
    {
        return scene.Find(path).Has(UI::State::Focused);
    }

    void Key(uint16_t code, uint32_t modifiers = 0)
    {
        scene.Key(code, modifiers);
        REQUIRE(scene.WaitIdle());
    }

    void OpenMenu()
    {
        for (int stop = 0; stop < TabsToMenu; ++stop)
        {
            Key(KeyTab);
        }
        REQUIRE(Focused("elements/Button:Open menu"));
        Key(KeyEnter);
        REQUIRE(Logged("menu opened"));
        REQUIRE(scene.Exists("elements/Menu"));
        REQUIRE(scene.OpenPopups().size() == 1);
    }

    bool Logged(const char* line) const
    {
        for (const std::string& entry : log)
        {
            if (entry == line)
            {
                return true;
            }
        }
        return false;
    }
};

std::vector<uint8_t> Rgb(const FeatherOS::Graphics::Surface& surface)
{
    std::vector<uint8_t> bytes;
    for (int32_t y = 0; y < surface.Height(); ++y)
    {
        for (int32_t x = 0; x < surface.Width(); ++x)
        {
            const uint32_t pixel = surface.PixelAt(x, y);
            bytes.push_back(static_cast<uint8_t>(pixel >> 16));
            bytes.push_back(static_cast<uint8_t>(pixel >> 8));
            bytes.push_back(static_cast<uint8_t>(pixel));
        }
    }
    return bytes;
}

std::vector<uint8_t> ReadFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

bool Run(const std::string& arguments)
{
    const std::string command = std::string(FEATHEROS_GUIRENDER) + " " + arguments +
                                " --system " FEATHEROS_SYSTEM_DIRECTORY " > /dev/null";
    return std::system(command.c_str()) == 0;
}

} // namespace

TEST_CASE("harness: a click through the seat works a button of the gallery", "[harness]")
{
    const auto [width, height] =
        GENERATE(std::pair{1024, 768}, std::pair{1920, 1080}, std::pair{800, 600});
    CAPTURE(width, height);
    Gallery gallery(width, height);
    CHECK_FALSE(gallery.Logged("activated Primary"));
    CHECK_FALSE(gallery.Focused("elements/Button:Primary"));
    const UI::Point at = gallery.Centre("elements/Button:Primary");
    gallery.scene.Click(at.x, at.y);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("activated Primary"));
    CHECK(gallery.Focused("elements/Button:Primary"));
}

TEST_CASE("harness: the screen is guirender's picture of the same scene", "[harness]")
{
    const auto [width, height] =
        GENERATE(std::pair{1024, 768}, std::pair{1920, 1080}, std::pair{800, 600});
    CAPTURE(width, height);
    Gallery gallery(width, height);
    const std::string folder = FEATHEROS_SCENE_OUTPUT;
    const std::string content = folder + "/scene_elements.ppm";
    const std::string scene_file = folder + "/scene.txt";
    const std::string expected = folder + "/scene_expected.ppm";
    const FeatherOS::Desktop::SceneFile described = gallery.scene.Describe();
    REQUIRE(described.windows.size() == 1);
    std::ofstream(scene_file) << FeatherOS::Desktop::FormatSceneFile(described);
    REQUIRE(Run("elements --size " + std::to_string(UI::GalleryWindowSize.width) + "x" +
                std::to_string(UI::GalleryWindowSize.height) + " --theme dusk --out " + content));
    REQUIRE(Run("desktop --size " + std::to_string(width) + "x" + std::to_string(height) +
                " --theme dusk --scene " + scene_file + " --content " +
                std::to_string(described.windows.front().id) + "," + content + " --out " +
                expected));
    const std::vector<uint8_t> wanted = ReadFile(expected);
    const std::vector<uint8_t> shown = Rgb(gallery.scene.Screen());
    REQUIRE(wanted.size() > shown.size());
    CHECK(std::memcmp(wanted.data() + (wanted.size() - shown.size()), shown.data(),
                      shown.size()) == 0);
}

TEST_CASE("harness: a button under another window is not clicked", "[harness]")
{
    Gallery gallery;
    const UI::Point at = gallery.Centre("elements/Button:Primary");
    UI::Application& other = gallery.scene.Launch("cover");
    other.SetStill(true);
    REQUIRE(other.OpenWindow("Cover", {700, 500}) != nullptr);
    REQUIRE(gallery.scene.WaitIdle());
    REQUIRE(gallery.scene.Windows().size() == 2);
    const UI::Rectangle cover = gallery.scene.Find("cover").screen;
    REQUIRE((at.x >= cover.x && at.y >= cover.y && at.x < cover.x + cover.width &&
             at.y < cover.y + cover.height));
    gallery.scene.Click(at.x, at.y);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK_FALSE(gallery.Logged("activated Primary"));
    gallery.scene.Kill(other);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.scene.Windows().size() == 1);
    // The same click, so that the one above was withheld and not lost.
    gallery.scene.Click(at.x, at.y);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("activated Primary"));
}

TEST_CASE("harness: the same run twice gives the same screen", "[harness]")
{
    const auto run = []
    {
        Gallery gallery;
        const UI::Point at = gallery.Centre("elements/Button:Primary");
        gallery.scene.Click(at.x, at.y);
        REQUIRE(gallery.scene.WaitIdle());
        return std::make_pair(Rgb(gallery.scene.Screen()), gallery.scene.Now());
    };
    const auto first = run();
    const auto second = run();
    CHECK(first == second);
}

TEST_CASE("harness: Tab and Enter work a button", "[harness]")
{
    Gallery gallery;
    gallery.Key(KeyTab);
    CHECK(gallery.Focused("elements/Button:Primary"));
    CHECK_FALSE(gallery.Logged("activated Primary"));
    gallery.Key(KeyEnter);
    CHECK(gallery.Logged("activated Primary"));
}

TEST_CASE("harness: the desk takes its shortcut before the window hears it", "[harness]")
{
    Gallery gallery;
    REQUIRE_FALSE(gallery.scene.Describe().windows.front().minimized);
    gallery.Key(KeyM, FeatherOS::Desktop::ModSuper);
    CHECK(gallery.scene.Describe().windows.front().minimized);
}

TEST_CASE("harness: a key behind a shortcut in one read sees what the shortcut did", "[harness]")
{
    Gallery gallery;
    gallery.Key(KeyTab);
    REQUIRE(gallery.Focused("elements/Button:Primary"));
    gallery.scene.Keys({{KeyM, FeatherOS::Desktop::ModSuper}, {KeyEnter}});
    REQUIRE(gallery.scene.WaitIdle());
    REQUIRE(gallery.scene.Describe().windows.front().minimized);
    CHECK_FALSE(gallery.Logged("activated Primary"));
}

TEST_CASE("harness: the wake that reads a commit shows it", "[harness]")
{
    Gallery gallery;
    const std::vector<uint8_t> before = Rgb(gallery.scene.Screen());
    gallery.window->SetTheme(UI::BaseTheme(UI::ThemeId::Paper));
    // The window paints at its first step after the clock moved.
    gallery.scene.Wake();
    gallery.program->Step();
    REQUIRE((Rgb(gallery.scene.Screen()) == before));
    gallery.scene.Wake();
    const std::vector<uint8_t> woken = Rgb(gallery.scene.Screen());
    REQUIRE(gallery.scene.WaitIdle());
    CHECK((woken != before));
    CHECK((woken == Rgb(gallery.scene.Screen())));
}

TEST_CASE("harness: a menu's row is chosen by a click in its popup", "[harness]")
{
    Gallery gallery;
    gallery.OpenMenu();
    const Scene::Popup popup = gallery.scene.OpenPopups().back();
    // The box of design M41 D14 and its shadow's margins.
    CHECK(popup.width == 256);
    CHECK(popup.height == 205);
    const UI::Point at = gallery.Centre("elements/MenuItem:Rename");
    gallery.scene.Click(at.x, at.y);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("chose Rename"));
    CHECK_FALSE(gallery.scene.Exists("elements/Menu"));
    CHECK(gallery.scene.OpenPopups().empty());
}

TEST_CASE("harness: a menu's row is chosen by the keyboard", "[harness]")
{
    Gallery gallery;
    gallery.OpenMenu();
    gallery.Key(KeyDown);
    gallery.Key(KeyEnter);
    CHECK(gallery.Logged("chose Rename"));
    CHECK_FALSE(gallery.scene.Exists("elements/Menu"));
    CHECK(gallery.scene.OpenPopups().empty());
}

TEST_CASE("harness: an open menu is the root's last child and lists its rows", "[harness]")
{
    Gallery gallery;
    const Scene::Element anchor = gallery.Button("Open menu");
    gallery.OpenMenu();

    const std::vector<UI::WalkedNode> walked = UI::WalkTree(*gallery.window);
    REQUIRE(walked.size() > 7);
    const size_t at = walked.size() - 7;
    const UI::SemanticNode& popup = walked[at].node;
    CHECK(popup.role == UI::Role::Menu);
    CHECK(popup.relation == UI::Relation::PopupOf);
    CHECK(popup.relation_node == anchor.id);
    CHECK(popup.parent.widget == gallery.window->GetRoot().Content()->Id());
    CHECK(walked[at].depth == 1);
    CHECK(popup.set_size == 6);

    const struct
    {
        UI::Role role;
        const char* name;
        const char* shortcut;
        bool enabled;
        bool selected;
        bool checked;
    } rows[] = {{UI::Role::MenuItem, "Open", "Enter", true, true, false},
                {UI::Role::MenuItem, "Rename", "F2", true, false, false},
                {UI::Role::MenuItem, "Show hidden", "", true, false, true},
                {UI::Role::Separator, "", "", true, false, false},
                {UI::Role::MenuItem, "Unavailable", "", false, false, false},
                {UI::Role::MenuItem, "Move to Trash", "", true, false, false}};
    for (size_t index = 0; index < 6; ++index)
    {
        const UI::SemanticNode& node = walked[at + 1 + index].node;
        INFO("row " << index);
        CHECK(walked[at + 1 + index].depth == 2);
        CHECK(node.role == rows[index].role);
        CHECK(node.name == rows[index].name);
        CHECK(node.shortcut == rows[index].shortcut);
        CHECK(((node.states & UI::Mask(UI::State::Enabled)) != 0) == rows[index].enabled);
        CHECK(((node.states & UI::Mask(UI::State::Selected)) != 0) == rows[index].selected);
        CHECK(((node.states & UI::Mask(UI::State::Checked)) != 0) == rows[index].checked);
        CHECK(node.parent == popup.id);
        CHECK(node.set_index == index + 1);
    }

    UI::SemanticNode described;
    REQUIRE(UI::DescribeNode(*gallery.window, {popup.id.widget, 2}, &described) == UI::AccessStatus::Ok);
    CHECK(described.name == "Rename");

    const UI::Widget& content = *gallery.window->GetRoot().Content();
    UI::NodeId last[1];
    size_t count = 0;
    size_t total = 0;
    REQUIRE(UI::ListChildren(*gallery.window, {content.Id(), 0}, 0, last, 0, &count, &total) ==
            UI::AccessStatus::Ok);
    REQUIRE(total > 0);
    REQUIRE(UI::ListChildren(*gallery.window, {content.Id(), 0}, total - 1, last, 1, &count,
                             &total) == UI::AccessStatus::Ok);
    REQUIRE(count == 1);
    CHECK(last[0] == popup.id);

    gallery.Key(KeyEnter);
    for (const UI::WalkedNode& entry : UI::WalkTree(*gallery.window))
    {
        CHECK(entry.node.role != UI::Role::Menu);
        CHECK(entry.node.role != UI::Role::MenuItem);
    }
}

TEST_CASE("harness: a shown tooltip is the root's last child, a popup of its widget", "[harness]")
{
    Gallery gallery;
    // The button is below the window's 508 px; focus scrolls it in.
    for (int stop = 0; stop <= TabsToMenu; ++stop)
    {
        gallery.Key(KeyTab);
    }
    REQUIRE(gallery.Focused("elements/Button:Hover for tip"));
    const Scene::Element target = gallery.Button("Hover for tip");
    const UI::Point at = gallery.Centre("elements/Button:Hover for tip");
    gallery.scene.MovePointer(at.x, at.y);
    for (int round = 0; round < 60 && !gallery.scene.Exists("elements/Tooltip"); ++round)
    {
        gallery.scene.Wake();
        REQUIRE(gallery.scene.WaitIdle());
    }
    REQUIRE(gallery.scene.Exists("elements/Tooltip"));

    const std::vector<UI::WalkedNode> walked = UI::WalkTree(*gallery.window);
    const UI::SemanticNode& tip = walked.back().node;
    CHECK(tip.role == UI::Role::Tooltip);
    CHECK(tip.name == "Tooltips wait 500 ms");
    CHECK(tip.relation == UI::Relation::PopupOf);
    CHECK(tip.relation_node == target.id);
    CHECK(walked.back().depth == 1);
}

TEST_CASE("harness: a path finds one element, through popups, and says when it is none or two",
          "[harness]")
{
    Gallery gallery;
    CHECK(gallery.scene.Search("elements/Button:Primary").size() == 1);
    CHECK(gallery.scene.Search("UI Elements/Button:Primary").size() == 1);
    CHECK(gallery.scene.Search("elements/Button:Nothing like it").empty());
    CHECK(gallery.scene.Search("nobody/Button:Primary").empty());
    CHECK(gallery.scene.Search("elements/Button").size() > 1);
    // A segment matches below its parent at any depth, and only there.
    CHECK(gallery.scene.Search("elements/Button:Primary/Button:Primary").empty());
    CHECK(gallery.scene.Search("elements/Button/Label").empty());
    CHECK_FALSE(gallery.scene.Exists("elements/MenuItem:Rename"));
    gallery.OpenMenu();
    CHECK(gallery.scene.Search("elements/MenuItem:Rename").size() == 1);
    CHECK(gallery.scene.Search("elements/Menu/MenuItem").size() == 5);
    CHECK(gallery.scene.Search("elements/Menu/Separator").size() == 1);
    CHECK(gallery.scene.Search("elements/Tooltip").empty());
}

TEST_CASE("harness: a popup the compositor ended is not open before its program destroys it",
          "[harness]")
{
    Gallery gallery;
    gallery.OpenMenu();
    // The program does not run until the scene is idled, so it has not destroyed the surface.
    gallery.scene.Click(Width - 5, Height - 5);
    CHECK(gallery.scene.OpenPopups().empty());
    CHECK_FALSE(gallery.scene.Exists("elements/Menu"));
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.scene.OpenPopups().empty());
}

TEST_CASE("harness: a popup's elements lie inside its buffer, which lies on the screen",
          "[harness]")
{
    Gallery gallery;
    gallery.OpenMenu();
    const Scene::Popup popup = gallery.scene.OpenPopups().back();
    const Scene::Element row = gallery.scene.Find("elements/MenuItem:Rename");
    REQUIRE(row.placed);
    CHECK(row.screen.x >= popup.x);
    CHECK(row.screen.y >= popup.y);
    CHECK(row.screen.x + row.screen.width <= popup.x + popup.width);
    CHECK(row.screen.y + row.screen.height <= popup.y + popup.height);
    CHECK(popup.x + popup.width <= Width);
    CHECK(popup.y + popup.height <= Height);
}

TEST_CASE("harness: a path by identifier finds a node that a rename does not lose", "[harness]")
{
    Gallery gallery;
    UI::Widget* content = gallery.window->GetRoot().Content();
    UI::Widget* primary = content->Find(UI::Role::Button, "Primary");
    REQUIRE(primary != nullptr);
    primary->SetIdentifier("primary");
    CHECK(gallery.scene.Search("elements/#primary").size() == 1);
    const Scene::Element before = gallery.scene.Find("elements/#primary");
    CHECK(before.role == UI::Role::Button);
    CHECK(before.name == "Primary");
    CHECK(before.id.widget == primary->Id());
    CHECK(gallery.scene.Find("elements/Button:Primary").id == before.id);

    primary->SetLabel("Save");
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.scene.Find("elements/#primary").name == "Save");
    CHECK(gallery.scene.Find("elements/#primary").id == before.id);
    CHECK_FALSE(gallery.scene.Exists("elements/Button:Primary"));
    CHECK(gallery.scene.Exists("elements/Button:Save"));

    gallery.scene.Click(gallery.scene.Find("elements/#primary"));
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("activated Primary"));
}

TEST_CASE("harness: an identifier path is missing, ambiguous or below its parent", "[harness]")
{
    Gallery gallery;
    UI::Widget* content = gallery.window->GetRoot().Content();
    UI::Widget* primary = content->Find(UI::Role::Button, "Primary");
    UI::Widget* open_menu = content->Find(UI::Role::Button, "Open menu");
    REQUIRE(primary != nullptr);
    REQUIRE(open_menu != nullptr);
    primary->SetIdentifier("one");
    CHECK(gallery.scene.Search("elements/#none").empty());
    CHECK(gallery.scene.Search("elements/#").empty());
    CHECK(gallery.scene.Search("elements/#ONE").empty());
    CHECK(gallery.scene.Search("nobody/#one").empty());
    CHECK(gallery.scene.Search("elements/Button/#one").empty());
    CHECK(gallery.scene.Search("elements/Button:Primary/#one").empty());
    CHECK(gallery.scene.Search("elements/Label/#one").empty());
    open_menu->SetIdentifier("one");
    CHECK(gallery.scene.Search("elements/#one").size() == 2);
    CHECK(gallery.scene.Search("elements/Button:Primary/#one").empty());
    CHECK_FALSE(gallery.scene.Exists("elements/#two"));
    open_menu->SetIdentifier("two");
    CHECK(gallery.scene.Search("elements/#one").size() == 1);
    CHECK(gallery.scene.Find("elements/#two").name == "Open menu");
}

TEST_CASE("harness: a menu is found by identifier and its rows are not", "[harness]")
{
    Gallery gallery;
    gallery.OpenMenu();
    const Scene::Element menu = gallery.scene.Find("elements/Menu");
    UI::Widget* widget = UI::FindWidget(*gallery.window, menu.id.widget);
    REQUIRE(widget != nullptr);
    widget->SetIdentifier("file-menu");
    CHECK(gallery.scene.Find("elements/#file-menu").id == menu.id);
    CHECK(gallery.scene.Search("elements/#file-menu/MenuItem").size() == 5);
    CHECK(gallery.scene.Search("elements/Menu/#file-menu").empty());
}

TEST_CASE("harness: a moved window is found where it is now", "[harness]")
{
    Gallery gallery;
    const UI::Rectangle content = gallery.scene.Find("elements").screen;
    const Scene::Element before = gallery.Button("Primary");
    gallery.scene.MoveWindow(before, content.x + 100, content.y + 60);
    REQUIRE(gallery.scene.WaitIdle());
    const Scene::Element after = gallery.Button("Primary");
    CHECK(after.screen.x - before.screen.x == 100);
    CHECK(after.screen.y - before.screen.y == 60);
    gallery.scene.Click(after.Centre().x, after.Centre().y);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("activated Primary"));
}

TEST_CASE("harness: a program that dies leaves the bare desktop", "[harness]")
{
    Scene scene(Width, Height);
    REQUIRE(scene.WaitIdle());
    const std::vector<uint8_t> bare = Rgb(scene.Screen());
    UI::Application& application = scene.Launch("doomed");
    application.SetStill(true);
    REQUIRE(application.OpenWindow("Doomed", {300, 200}) != nullptr);
    REQUIRE(scene.WaitIdle());
    REQUIRE(scene.Windows().size() == 1);
    REQUIRE(Rgb(scene.Screen()) != bare);
    scene.Kill(application);
    REQUIRE(scene.WaitIdle());
    CHECK(scene.Windows().empty());
    CHECK(scene.Describe().windows.empty());
    CHECK(Rgb(scene.Screen()) == bare);
}

TEST_CASE("harness: the shell's bar takes its zone and a click opens the notices", "[harness]")
{
    // The shell reads settings and the trash under $HOME.
    const NoHome no_home;
    Scene scene(Width, Height);
    UI::Application& application = scene.LaunchShell("shell");
    application.SetStill(true);
    FeatherOS::Desktop::Shell::ShellOptions options;
    options.apps = "/nonexistent-apps";
    options.clock = "2026-11-30 09:41";
    FeatherOS::Desktop::Shell::ShellApp shell(application, scene.ConnectionOf(application),
                                              options);
    REQUIRE(shell.Start());
    REQUIRE(scene.WaitIdle());
    const FeatherOS::Desktop::SceneFile before = scene.Describe();
    REQUIRE(before.layers.size() == 1);
    CHECK(before.reserve.top == 28);
    REQUIRE(application.WindowCount() == 1);
    const UI::Point item = scene.Find("shell/MenuItem:Notifications").Centre();
    scene.Click(item.x, item.y);
    REQUIRE(scene.WaitIdle());
    CHECK(application.WindowCount() == 2);
    CHECK(scene.Describe().layers.size() == 2);
}

TEST_CASE("harness: a key is named with its modifiers", "[harness]")
{
    using Stroke = Scene::Stroke;
    struct Case
    {
        const char* chord;
        uint16_t code;
        uint32_t modifiers;
    };
    const Case cases[] = {{"Tab", 15, 0},          {"Enter", 28, 0},      {"Escape", 1, 0},
                          {"Space", 57, 0},        {"Backspace", 14, 0},  {"Delete", 111, 0},
                          {"Home", 102, 0},        {"End", 107, 0},       {"Up", 103, 0},
                          {"Down", 108, 0},        {"Left", 105, 0},      {"Right", 106, 0},
                          {"A", 30, 0},            {"M", 50, 0},          {"Z", 44, 0},
                          {"Q", 16, 0},            {"1", 2, 0},           {"0", 11, 0},
                          {"F1", 59, 0},           {"F10", 68, 0},        {"F11", 87, 0},
                          {"F12", 88, 0},          {"Super+M", 50, 16},   {"Ctrl+Shift+A", 30, 3},
                          {"Alt+F4", 62, 4},       {"Ctrl+Alt+Delete", 111, 6}};
    for (const Case& expected : cases)
    {
        CAPTURE(expected.chord);
        Stroke stroke;
        REQUIRE(FeatherOS::UITestCore::ParseChord(expected.chord, &stroke));
        CHECK(stroke.code == expected.code);
        CHECK(stroke.modifiers == expected.modifiers);
    }
    for (const char* bad : {"", "Ctrl", "Ctrl+", "Hyper+A", "a", "F13", "F0", "Tab+A", "A+Ctrl",
                            "Shift+Shift", "+A"})
    {
        CAPTURE(bad);
        Stroke stroke;
        CHECK_FALSE(FeatherOS::UITestCore::ParseChord(bad, &stroke));
    }
}

TEST_CASE("harness: injected input reaches the program as the seat's own does", "[harness]")
{
    Gallery gallery;
    CHECK(gallery.scene.InjectClick(gallery.scene.Find("elements/Button:Primary")) ==
          FeatherOS::Desktop::Wire::InjectDone);
    CHECK(gallery.Logged("activated Primary"));
    CHECK(gallery.scene.Inject("Tab") == FeatherOS::Desktop::Wire::InjectDone);
    const Scene::Element window = gallery.scene.Find("elements");
    const UI::Rectangle before = gallery.scene.ScreenOf(window);
    CHECK(gallery.scene.InjectDrag(before.x + before.width / 2, before.y - 10,
                                   before.x + before.width / 2 + 24, before.y + 6) ==
          FeatherOS::Desktop::Wire::InjectDone);
    const UI::Rectangle after = gallery.scene.ScreenOf(gallery.scene.Find("elements"));
    CHECK(after.x == before.x + 24);
    CHECK(after.y == before.y + 16);
}

TEST_CASE("harness: a key by name works like its code", "[harness]")
{
    Gallery gallery;
    gallery.scene.Key("Tab");
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Focused("elements/Button:Primary"));
    gallery.scene.Key("Enter");
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("activated Primary"));
    REQUIRE_FALSE(gallery.scene.Describe().windows.front().minimized);
    gallery.scene.Key("Super+M");
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.scene.Describe().windows.front().minimized);
}

TEST_CASE("harness: a click on an element goes where the element is now", "[harness]")
{
    Gallery gallery;
    const Scene::Element button = gallery.Button("Primary");
    gallery.scene.MoveWindow(gallery.scene.Find("elements"), 300, 200);
    REQUIRE(gallery.scene.WaitIdle());
    const UI::Rectangle now = gallery.scene.ScreenOf(button);
    CHECK(now.x != button.screen.x);
    CHECK(now.y != button.screen.y);
    gallery.scene.Click(button);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("activated Primary"));
}

TEST_CASE("harness: a right click opens the page's context menu", "[harness]")
{
    Gallery gallery;
    CHECK_FALSE(gallery.scene.Exists("elements/Menu"));
    gallery.scene.RightClick(gallery.Find("elements/Heading:Sliders and progress"));
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Logged("context menu opened"));
    CHECK(gallery.scene.Exists("elements/Menu"));
    gallery.scene.Key("Escape");
    REQUIRE(gallery.scene.WaitIdle());
    CHECK_FALSE(gallery.scene.Exists("elements/Menu"));
}

TEST_CASE("harness: a drag on a slider changes its value", "[harness]")
{
    Gallery gallery;
    const auto value = [&gallery]
    {
        for (const UI::WalkedNode& walked : UI::WalkTree(*gallery.window))
        {
            if (walked.node.role == UI::Role::Slider)
            {
                return walked.node.number;
            }
        }
        return -1;
    };
    CHECK(value() == 62);
    const UI::Rectangle slider = gallery.scene.ScreenOf(gallery.Find("elements/Slider:Sample slider"));
    const int32_t y = slider.y + slider.height / 2;
    gallery.scene.Drag(slider.x + slider.width * 62 / 100, y, slider.x + 4, y);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(value() < 10);
    gallery.scene.Drag(slider.x + 4, y, slider.x + slider.width * 80 / 100, y);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(value() > 70);
}

TEST_CASE("harness: the wheel scrolls the page under the pointer", "[harness]")
{
    Gallery gallery;
    const Scene::Element page = gallery.Find("elements/ScrollView:Gallery");
    const int32_t top = gallery.Find("elements/Button:Primary").screen.y;
    gallery.scene.Scroll(page, 3);
    REQUIRE(gallery.scene.WaitIdle());
    const int32_t scrolled = gallery.Find("elements/Button:Primary").screen.y;
    CHECK(scrolled < top);
    gallery.scene.Scroll(page, -3);
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(gallery.Find("elements/Button:Primary").screen.y == top);
}

TEST_CASE("harness: a tooltip shows after its delay of virtual time", "[harness]")
{
    Gallery gallery;
    gallery.scene.Scroll(gallery.Find("elements/ScrollView:Gallery"), 3);
    REQUIRE(gallery.scene.WaitIdle());
    const Scene::Element target = gallery.Button("Hover for tip");
    const int64_t start = gallery.scene.Now();
    gallery.scene.Hover(target);
    std::string why;
    CHECK_FALSE(gallery.scene.WaitFor([&] { return gallery.scene.Exists("elements/Tooltip"); },
                                      UI::TooltipView::DelayMs / 2, &why));
    CHECK(gallery.scene.WaitFor([&] { return gallery.scene.Exists("elements/Tooltip"); },
                                UI::TooltipView::DelayMs, &why));
    const int64_t shown = gallery.scene.Now() - start;
    CHECK(shown >= UI::TooltipView::DelayMs);
    CHECK(shown < UI::TooltipView::DelayMs + 100);
}

TEST_CASE("harness: a caret that keeps blinking does not keep the wait busy", "[harness]")
{
    Scene scene(Width, Height);
    UI::Application& application = scene.Launch("elements");
    UI::Window* window = application.OpenWindow("UI Elements", UI::GalleryWindowSize);
    REQUIRE(window != nullptr);
    UI::BuildGallery(*window, {});
    REQUIRE(scene.WaitIdle());
    window->SetReduceMotion(false);
    scene.Click(scene.Find("elements/TextField:Search files"));
    std::string why;
    const int64_t start = scene.Now();
    REQUIRE(scene.WaitIdle(2000, &why));
    INFO(why);
    CHECK(scene.Now() - start < 400);
    CHECK(scene.Find("elements/TextField:Search files").Has(UI::State::Focused));
    uint64_t deadline = 0;
    CHECK(window->NextTimerDeadline(&deadline));
}

TEST_CASE("harness time: a toast ends inside Advance(4600) and not before", "[harness][time]")
{
    Gallery gallery(Width, Height, false);
    gallery.scene.Scroll(gallery.Find("elements/ScrollView:Gallery"), 10);
    REQUIRE(gallery.scene.WaitIdle());
    gallery.scene.Click(gallery.Button("Show notification"));
    gallery.scene.Advance(0);
    REQUIRE(gallery.Logged("toast shown"));
    REQUIRE(gallery.scene.Exists("elements/Toast"));
    gallery.scene.Advance(4400);
    CHECK(gallery.scene.Exists("elements/Toast"));
    gallery.scene.Advance(200);
    CHECK_FALSE(gallery.scene.Exists("elements/Toast"));
}

TEST_CASE("harness time: a caret blinks 9 times in Advance(4500)", "[harness][time]")
{
    Gallery gallery;
    gallery.window->SetReduceMotion(false);
    const Scene::Element field = gallery.Find("elements/TextField:Search files");
    gallery.scene.Click(field);
    REQUIRE(gallery.scene.WaitIdle(2000));
    REQUIRE(gallery.Find("elements/TextField:Search files").Has(UI::State::Focused));
    // The focus ring's last change comes a few hundred ms after the click.
    gallery.scene.Advance(1000);
    gallery.scene.WatchArea(field.screen);
    gallery.scene.Advance(4500);
    CHECK(gallery.scene.AreaChanges() == 9);
    gallery.scene.Advance(500);
    CHECK(gallery.scene.AreaChanges() == 10);
}

TEST_CASE("harness time: a tooltip shows after 500 ms of hover and not after 480",
          "[harness][time]")
{
    const bool long_enough = GENERATE(false, true);
    Gallery gallery;
    gallery.scene.Scroll(gallery.Find("elements/ScrollView:Gallery"), 3);
    REQUIRE(gallery.scene.WaitIdle());
    gallery.scene.Hover(gallery.Button("Hover for tip"));
    gallery.scene.Advance(long_enough ? UI::TooltipView::DelayMs : UI::TooltipView::DelayMs - 20);
    CHECK(gallery.scene.Exists("elements/Tooltip") == long_enough);
}

TEST_CASE("harness time: an Advance of 5000 ms takes little real time", "[harness][time]")
{
    Gallery gallery;
    const int64_t start = gallery.scene.Now();
    const auto wall = std::chrono::steady_clock::now();
    gallery.scene.Advance(5000);
    CHECK(gallery.scene.Now() - start == 5000);
    CHECK(std::chrono::steady_clock::now() - wall < std::chrono::seconds(1));
}

TEST_CASE("harness: a wait that ends in failure says what and prints the trees", "[harness]")
{
    Gallery gallery;
    std::string why;
    CHECK_FALSE(gallery.scene.WaitFor([] { return false; }, 300, &why));
    CHECK(why.find("did not happen within 300 ms of virtual time") != std::string::npos);
    CHECK(why.find("Button \"Primary\"") != std::string::npos);
    why.clear();
    CHECK_FALSE(gallery.scene.WaitForState("elements/Button:Primary", UI::State::Checked, 200, &why));
    CHECK(why.find("elements/Button:Primary in state") != std::string::npos);
    CHECK(gallery.scene.WaitForState("elements/Button:Primary", UI::State::Visible, 200, &why));
}

TEST_CASE("harness: a wait's limit is virtual time, not the wall clock", "[harness]")
{
    Gallery gallery;
    const int64_t start = gallery.scene.Now();
    const auto wall = std::chrono::steady_clock::now();
    std::string why;
    CHECK_FALSE(gallery.scene.WaitFor([] { return false; }, 60000, &why));
    const int64_t waited = gallery.scene.Now() - start;
    CHECK(waited >= 60000);
    CHECK(waited < 60100);
    CHECK(std::chrono::steady_clock::now() - wall < std::chrono::seconds(30));
}

TEST_CASE("harness golden: the gallery window's tree", "[harness]")
{
    Gallery gallery;
    ExpectTree(gallery.Find("elements"), "gallery");
}

TEST_CASE("harness golden: the gallery with its menu open lists the popup", "[harness]")
{
    Gallery gallery;
    gallery.OpenMenu();
    ExpectTree(*gallery.window, "gallery_menu_open");
}

TEST_CASE("harness golden: the tree after a click on a button shows its focus", "[harness]")
{
    Gallery gallery;
    ExpectState(gallery.scene, "elements/Button:Primary", UI::State::Focused, false);
    gallery.scene.Click(gallery.Button("Primary"));
    REQUIRE(gallery.scene.WaitIdle());
    ExpectState(gallery.scene, "elements/Button:Primary", UI::State::Focused);
    ExpectTree(*gallery.window, "gallery_clicked_primary");
}

TEST_CASE("harness golden: a closed menu leaves no element", "[harness]")
{
    Gallery gallery;
    gallery.OpenMenu();
    gallery.Key(KeyDown);
    gallery.Key(KeyEnter);
    ExpectNoElement(gallery.scene, "elements/Menu");
    ExpectTree(*gallery.window, "gallery_menu_closed");
}

namespace
{

std::string GuirenderFolder()
{
    const std::string folder = FeatherOS::Testing::PictureDirectory() + "/guirender";
    std::filesystem::create_directories(folder);
    return folder;
}

std::string SizeText(int32_t width, int32_t height)
{
    return std::to_string(width) + "x" + std::to_string(height);
}

} // namespace

TEST_CASE("harness: one window animation reads as one image", "[harness][picture]")
{
    // A still program keeps motion reduced whatever the desktop says.
    Gallery gallery(Width, Height, false);
    for (int stop = 0; stop < TabsToMenu; ++stop)
    {
        gallery.Key(KeyTab);
    }
    REQUIRE(gallery.Focused("elements/Button:Open menu"));
    REQUIRE(gallery.scene.ReduceMotion());
    const std::string path = FeatherOS::Testing::PictureDirectory() + "/film/menu_opens.png";
    std::filesystem::remove(path);
    const FeatherOS::Testing::Film film = FeatherOS::Testing::FilmStrip(
        gallery.scene, path, 120, 20, FeatherOS::Testing::PopupArea(gallery.scene),
        [&]
        {
            gallery.scene.Key("Enter");
            REQUIRE(gallery.scene.WaitFor([&] { return !gallery.scene.OpenPopups().empty(); }, 1000));
        });
    CHECK(film.frames.size() == 7);
    CHECK(FeatherOS::Testing::DistinctPictures(film.frames) >= 3);
    CHECK(std::filesystem::exists(path));
    CHECK(gallery.scene.ReduceMotion());
    // Motion on ends the fade: the last frames are the menu as it rests.
    REQUIRE(gallery.scene.WaitIdle());
    CHECK(FeatherOS::Testing::ComparePictures(
              film.frames.back(),
              FeatherOS::Testing::Capture(gallery.scene,
                                          FeatherOS::Testing::PopupArea(gallery.scene)()))
              .same);
}

TEST_CASE("harness: an open submenu matches its golden picture", "[harness][picture]")
{
    Gallery gallery;
    UI::MenuModel model;
    UI::MenuModel& with = model.AddSubmenu("Open With");
    with.AddItem("Notes", [] {});
    with.AddSubmenu("More").AddItem("Deep", [] {});
    model.AddItem("Plain", [] {});
    REQUIRE(gallery.window->OpenMenuAt(std::move(model), UI::Point{40, 40}));
    REQUIRE(gallery.scene.WaitIdle());
    gallery.scene.Key("Down");
    gallery.scene.Key("Right");
    REQUIRE(gallery.scene.WaitIdle());
    const std::vector<Scene::Popup> popups = gallery.scene.OpenPopups();
    REQUIRE(popups.size() == 2);
    const int32_t left = std::min(popups[0].x, popups[1].x);
    const int32_t top = std::min(popups[0].y, popups[1].y);
    const UI::Rectangle both{
        left, top,
        std::max(popups[0].x + popups[0].width, popups[1].x + popups[1].width) - left,
        std::max(popups[0].y + popups[0].height, popups[1].y + popups[1].height) - top};
    FeatherOS::Testing::ExpectGoldenPicture(FeatherOS::Testing::Capture(gallery.scene, both),
                                            "submenu_open");
}

TEST_CASE("harness: a window's screenshot is its content", "[harness][picture]")
{
    Gallery gallery;
    const std::string path = FeatherOS::Testing::PictureDirectory() + "/shots/window.png";
    std::filesystem::remove(path);
    REQUIRE(FeatherOS::Testing::Screenshot(gallery.scene, gallery.Find("elements/Button:Primary"),
                                           path));
    CHECK(std::filesystem::exists(path));
    const UI::Rectangle window = gallery.scene.ScreenOf(gallery.Find("elements"));
    CHECK(window.width == UI::GalleryWindowSize.width);
    CHECK(window.height == UI::GalleryWindowSize.height);
    CHECK(FeatherOS::Testing::Capture(gallery.scene, window).Width() == window.width);
    const std::string screen = FeatherOS::Testing::PictureDirectory() + "/shots/screen.png";
    std::filesystem::remove(screen);
    REQUIRE(FeatherOS::Testing::Screenshot(gallery.scene, screen));
    CHECK(std::filesystem::exists(screen));
}

TEST_CASE("harness: the screen with a menu open is guirender's picture", "[harness][picture]")
{
    Gallery gallery;
    gallery.OpenMenu();
    const std::string folder = GuirenderFolder();
    const std::string content = folder + "/menu_content.ppm";
    const std::string popup = folder + "/menu_popup.pam";
    const std::string scene_file = folder + "/menu_scene.txt";
    const std::string expected = folder + "/menu_expected.ppm";
    const FeatherOS::Desktop::SceneFile described = gallery.scene.Describe();
    REQUIRE(described.windows.size() == 1);
    std::ofstream(scene_file) << FeatherOS::Desktop::FormatSceneFile(described);
    std::string keys;
    for (int stop = 0; stop < TabsToMenu; ++stop)
    {
        keys += std::to_string(KeyTab) + ",";
    }
    keys += std::to_string(KeyEnter);
    REQUIRE(Run("elements --size " +
                SizeText(UI::GalleryWindowSize.width, UI::GalleryWindowSize.height) +
                " --theme dusk --keys " + keys + " --popup-out " + popup + " --out " + content));
    const Scene::Popup place = gallery.scene.OpenPopups().back();
    REQUIRE(Run("desktop --size " + SizeText(Width, Height) + " --theme dusk --scene " +
                scene_file + " --content " + std::to_string(described.windows.front().id) + "," +
                content + " --image " + std::to_string(place.x) + "," + std::to_string(place.y) +
                "," + popup + " --out " + expected));
    const std::optional<FeatherOS::Graphics::Surface> wanted =
        FeatherOS::Testing::ReadPpm(expected);
    REQUIRE(wanted.has_value());
    FeatherOS::Testing::ExpectPicture(gallery.scene.Screen(), *wanted, "menu_open_screen");
}

TEST_CASE("harness: the screen with the shell's bar is guirender's picture", "[harness][picture]")
{
    const NoHome no_home;
    Scene scene(Width, Height);
    UI::Application& application = scene.LaunchShell("shell");
    application.SetStill(true);
    FeatherOS::Desktop::Shell::ShellOptions options;
    options.apps = "/nonexistent-apps";
    options.clock = "2026-11-30 09:41";
    options.cpu = 18;
    options.net = "10.0.2.15";
    FeatherOS::Desktop::Shell::ShellApp shell(application, scene.ConnectionOf(application),
                                              options);
    REQUIRE(shell.Start());
    REQUIRE(scene.WaitIdle());
    const std::string folder = GuirenderFolder();
    const std::string bar = folder + "/bar.ppm";
    const std::string expected = folder + "/bar_expected.ppm";
    REQUIRE(Run("shell --size " + SizeText(Width, Height) +
                " --theme dusk --clock \"2026-11-30 09:41\" --out " + bar));
    REQUIRE(Run("desktop --size " + SizeText(Width, Height) + " --theme dusk --image 0,0," + bar +
                " --out " + expected));
    const std::optional<FeatherOS::Graphics::Surface> wanted =
        FeatherOS::Testing::ReadPpm(expected);
    REQUIRE(wanted.has_value());
    FeatherOS::Testing::ExpectPicture(scene.Screen(), *wanted, "bar_screen");
}

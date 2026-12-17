#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/ui/art.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/gallery.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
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
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyF10 = 68;
constexpr uint16_t KeyMenu = 127;
constexpr uint8_t Shift = 1;

// The page at the window's own size, as `elements` draws it, and the lines it prints.
class Gallery
{
public:
    explicit Gallery(UI::ThemeId theme = UI::ThemeId::Dusk, UI::Size size = UI::GalleryWindowSize,
                     int32_t scale = 1000)
        : host(size), window(host), driver(host, window)
    {
        window.GetRoot().SetScale(scale);
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        window.SetTheme(UI::BaseTheme(theme));
        UI::GalleryOptions options;
        options.log = [this](const std::string& line) { lines.push_back(line); };
        UI::BuildGallery(window, options);
        driver.KeyFocus(true);
        driver.Settle();
    }

    // The lines for actions, without the focus lines.
    std::vector<std::string> Actions() const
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

    UI::Widget* Find(UI::Role role, const std::string& label)
    {
        return window.GetRoot().Content()->Find(role, label);
    }

    // The window-relative rectangle of a widget.
    UI::Rectangle Where(const UI::Widget* widget)
    {
        return UI::ToSurface(*widget, {0, 0, widget->Bounds().width, widget->Bounds().height});
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    std::vector<std::string> lines;
};

bool Has(const UI::SemanticNode& node, UI::State state)
{
    return (node.states & UI::Mask(state)) != 0;
}

struct Stop
{
    UI::Role role;
    const char* name;
    // What operating it does: the keys, then the line it must print ("" for none).
    std::vector<uint16_t> keys;
    const char* line;
};

// Design 1.9's order, a Tab stop at a time. A radio group is one stop (the selected radio), so
// the Down key that selects the next radio also moves the focus to it.
const std::vector<Stop>& Stops()
{
    static const std::vector<Stop> stops = {
        {UI::Role::Button, "Primary", {KeySpace}, "activated Primary"},
        {UI::Role::Button, "Default", {KeySpace}, "activated Default"},
        {UI::Role::Button, "Quiet", {KeySpace}, "activated Quiet"},
        {UI::Role::Button, "Delete", {KeySpace}, "activated Delete"},
        {UI::Role::TextField, "Search files", {KeyEnter}, "entered Search files"},
        {UI::Role::TextField, "Folder name", {KeyEnter}, "entered Folder name"},
        {UI::Role::TextField, "Rename to", {KeyEnter}, "entered Rename to"},
        {UI::Role::CheckBox, "Show hidden files", {KeySpace}, "toggled Show hidden files off"},
        {UI::Role::CheckBox, "Use 24-hour clock", {KeySpace}, "toggled Use 24-hour clock on"},
        {UI::Role::RadioButton, "Sleep", {KeyDown}, "selected Shut down"},
        {UI::Role::Switch, "Wi-Fi", {KeySpace}, "toggled Wi-Fi off"},
        {UI::Role::Switch, "Do Not Disturb", {KeySpace}, "toggled Do Not Disturb on"},
        {UI::Role::SegmentedControl, "Range", {KeyRight}, "selected Week"},
        {UI::Role::Button, "Sort order", {KeyDown, KeyDown, KeyEnter}, "chose Date modified"},
        {UI::Role::Slider, "Sample slider", {KeyRight}, "changed Slider 63"},
        {UI::Role::TabList, "Sample tabs", {KeyRight}, "selected tab Sharing"},
        {UI::Role::SegmentedControl, "Tab position", {KeyRight}, "tab position 1"},
        {UI::Role::TabList, "View tabs", {KeyRight}, "selected page Sharing"},
        {UI::Role::List, "Sample list", {KeyDown}, "selected system"},
        {UI::Role::Button, "Open menu", {KeyEnter}, "menu opened"},
        {UI::Role::Button, "Hover for tip", {KeySpace}, ""},
        {UI::Role::Button, "Show dialog", {KeyEnter}, "dialog opened"},
        {UI::Role::Button, "Show alert", {KeyEnter}, "alert opened"},
        {UI::Role::Button, "Show notification", {}, ""},
        {UI::Role::SegmentedControl, "Alert type", {KeyRight}, "selected Error"},
        {UI::Role::ScrollView, "Scroll bar sample", {KeyDown}, ""},
        {UI::Role::Button, "Open file", {KeyEnter}, "open dialog opened"},
        {UI::Role::Button, "Save file", {KeyEnter}, "save dialog opened"},
        {UI::Role::Table, "Sample table", {KeyDown}, "selected wickdeep"},
        {UI::Role::IconGrid, "Sample icons", {KeyRight}, "selected Files"},
        {UI::Role::TextArea, "Sample text", {}, ""},
        {UI::Role::Button, "Open details", {}, ""},
        {UI::Role::Button, "Back", {KeySpace}, "activated Back"},
        {UI::Role::Button, "Forward", {KeySpace}, "activated Forward"},
        {UI::Role::Button, "Up", {KeySpace}, "activated Up"},
        {UI::Role::TextField, "Sample path", {KeyEnter}, "entered Sample path"},
        {UI::Role::Slider, "Sample icon size", {KeyRight}, "changed Slider 63"},
    };
    return stops;
}

std::string FocusLine(const Stop& stop)
{
    return std::string("focus ") + UI::RoleName(stop.role) + " " + stop.name;
}

std::string ReadTree(const std::string& name)
{
    std::ifstream file(std::string(FEATHEROS_TREE_DIRECTORY) + "/" + name + ".tree",
                       std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

} // namespace

TEST_CASE("ui gallery: the window has a role and a name, and its sections come in design order",
          "[ui][gallery]")
{
    Gallery gallery;
    const UI::Widget* content = gallery.window.GetRoot().Content();
    REQUIRE(content != nullptr);
    CHECK(content->GetRole() == UI::Role::Window);
    CHECK(content->Label() == "UI Elements");

    std::vector<std::string> sections;
    size_t depth = 0;
    for (const UI::WalkedNode& entry : UI::WalkTree(gallery.window))
    {
        if (entry.node.role != UI::Role::Group)
        {
            continue;
        }
        depth = depth == 0 ? entry.depth : depth;
        if (entry.depth == depth)
        {
            sections.emplace_back(entry.node.name);
        }
    }
    const std::vector<std::string> expected = {"Buttons",
                                               "Text fields",
                                               "Checks and radios",
                                               "Switches and segments",
                                               "Sliders and progress",
                                               "Tabs",
                                               "Tab view",
                                               "List",
                                               "Menu and tooltip",
                                               "Dialogs and notifications",
                                               "Cursors: hover a tile to try it",
                                               "Scroll bars",
                                               "Type: Inter and JetBrains Mono, regular only",
                                               "Table, icons and text area",
                                               "History graphs",
                                               "Navigation stack",
                                               "Toolbar and bottom bar"};
    CHECK(sections == expected);
}

TEST_CASE("ui gallery: the trial buttons are in their sections", "[ui][gallery]")
{
    Gallery gallery;
    const struct
    {
        const char* section;
        const char* button;
    } placements[] = {{"Buttons", "Primary"},
                      {"Menu and tooltip", "Open menu"},
                      {"Menu and tooltip", "Hover for tip"},
                      {"Dialogs and notifications", "Show dialog"},
                      {"Dialogs and notifications", "Show alert"},
                      {"Dialogs and notifications", "Show notification"},
                      {"Table, icons and text area", "Open file"},
                      {"Table, icons and text area", "Save file"}};
    for (const auto& placement : placements)
    {
        INFO(placement.button);
        UI::Widget* section = gallery.Find(UI::Role::Group, placement.section);
        REQUIRE(section != nullptr);
        CHECK(section->Find(UI::Role::Button, placement.button) != nullptr);
    }
}

TEST_CASE("ui gallery: every focusable control has a role and a name (I14)", "[ui][gallery]")
{
    for (const UI::Size size : {UI::GalleryWindowSize, UI::Size{1920, 1080}, UI::Size{400, 300}})
    {
        Gallery gallery(UI::ThemeId::Dusk, size);
        size_t focusable = 0;
        std::set<std::string> names;
        for (const UI::WalkedNode& entry : UI::WalkTree(gallery.window))
        {
            if (!Has(entry.node, UI::State::Focusable))
            {
                continue;
            }
            ++focusable;
            INFO(UI::RoleName(entry.node.role) << " \"" << std::string(entry.node.name) << "\"");
            CHECK(entry.node.role != UI::Role::Generic);
            CHECK_FALSE(entry.node.name.empty());
            CHECK(names.insert(std::string(entry.node.name)).second);
        }
        CHECK(focusable >= Stops().size());
    }
}

TEST_CASE("ui gallery: Tab visits every control once, in order, and says so (T24)", "[ui][gallery]")
{
    Gallery gallery;
    gallery.lines.clear();
    for (size_t index = 0; index < Stops().size(); ++index)
    {
        gallery.driver.Tap(KeyTab);
        INFO("stop " << index + 1 << " " << Stops()[index].name);
        REQUIRE(gallery.lines.size() == index + 1);
        CHECK(gallery.lines.back() == FocusLine(Stops()[index]));
    }
    // Round once more: the first again, and the page has no other stop.
    gallery.driver.Tap(KeyTab);
    CHECK(gallery.lines.back() == FocusLine(Stops()[0]));
}

TEST_CASE("ui gallery: each control is operated by key and says what it did (T24)", "[ui][gallery]")
{
    Gallery gallery;
    gallery.lines.clear();
    for (size_t index = 0; index < Stops().size(); ++index)
    {
        const Stop& stop = Stops()[index];
        INFO("stop " << index + 1 << " " << stop.name);
        gallery.driver.Tap(KeyTab);
        REQUIRE(gallery.window.Focus() != nullptr);
        CHECK(gallery.window.Focus()->Label() == stop.name);
        const size_t before = gallery.lines.size();
        for (const uint16_t key : stop.keys)
        {
            gallery.driver.Tap(key);
        }
        bool found = std::string(stop.line).empty();
        for (size_t at = before; at < gallery.lines.size(); ++at)
        {
            found = found || gallery.lines[at] == stop.line;
        }
        CHECK(found);
        // What the key opened is closed again: the menu by Escape, the dialog by Escape, the
        // alert by its button.
        if (gallery.window.MenuOpen() || gallery.window.DialogOpen())
        {
            const bool alert =
                gallery.window.DialogOpen() && gallery.window.OpenDialog()->IsAlert();
            gallery.driver.Tap(alert ? KeyEnter : KeyEscape);
            CHECK_FALSE(gallery.window.MenuOpen());
            CHECK_FALSE(gallery.window.DialogOpen());
        }
    }
    // The radio's key moved the focus on with the selection, and the text area takes typing.
    for (int back = 0; back < 6; ++back)
    {
        gallery.driver.Tap(KeyTab, Shift);
    }
    REQUIRE(gallery.window.Focus() != nullptr);
    CHECK(gallery.window.Focus()->Label() == "Sample text");
    gallery.driver.Type("x");
    CHECK(gallery.lines.back() == "edited Sample text");
    // The notification button last: a toast is a layer with a close button that Tab reaches.
    for (int back = 0; back < 7; ++back)
    {
        gallery.driver.Tap(KeyTab, Shift);
    }
    REQUIRE(gallery.window.Focus() != nullptr);
    CHECK(gallery.window.Focus()->Label() == "Show notification");
    gallery.driver.Tap(KeyEnter);
    CHECK(gallery.lines.back() == "toast shown");
    CHECK(gallery.window.ToastCount() == 1);
    gallery.driver.Advance(5000);
    CHECK(gallery.window.ToastCount() == 0);
}

TEST_CASE("ui gallery: the scroll bar sample scrolls both ways and a focused control shows",
          "[ui][gallery]")
{
    Gallery gallery;
    auto* sample =
        static_cast<UI::ScrollView*>(gallery.Find(UI::Role::ScrollView, "Scroll bar sample"));
    REQUIRE(sample != nullptr);
    CHECK(sample->ContentSize().width == 520);
    CHECK(sample->HorizontalBarShown());
    CHECK(sample->VerticalBarShown());
    CHECK(sample->ViewportSize().height + UI::ScrollView::Gutter == 114);
    // Tab back from the last stop to the text area: the page scrolls to show it.
    auto* page = static_cast<UI::ScrollView*>(gallery.Find(UI::Role::ScrollView, "Gallery"));
    REQUIRE(page != nullptr);
    CHECK(page->OffsetY() == 0);
    for (int back = 0; back < 6; ++back)
    {
        gallery.driver.Tap(KeyTab, Shift);
    }
    CHECK(gallery.window.Focus()->Label() == "Open details");
    gallery.driver.Tap(KeyTab, Shift);
    CHECK(gallery.window.Focus()->Label() == "Sample text");
    CHECK(page->OffsetY() > 0);
    const UI::Rectangle shown = gallery.Where(gallery.window.Focus());
    CHECK(shown.y + shown.height <= UI::GalleryWindowSize.height);
}

TEST_CASE("ui gallery: the page's context menu opens once, from a right press or the keyboard",
          "[ui][gallery]")
{
    Gallery gallery;
    gallery.lines.clear();
    const auto count = [&gallery]
    {
        size_t opened = 0;
        for (const std::string& line : gallery.lines)
        {
            opened += line == "context menu opened" ? 1 : 0;
        }
        return opened;
    };
    // A right press on the page's padding.
    UI::HostEvent right = Driver::Pointer(UI::HostEventKind::PointerButton, 4, 4);
    right.button = UI::Button::Right;
    right.pressed = true;
    gallery.driver.Send(right);
    CHECK(gallery.window.MenuOpen());
    CHECK(count() == 1);
    CHECK(gallery.host.Popups().size() == 1);
    right.pressed = false;
    gallery.driver.Send(right);
    // A press on the page while a menu is open closes it and opens nothing.
    right.pressed = true;
    gallery.driver.Send(right);
    CHECK_FALSE(gallery.window.MenuOpen());
    CHECK(count() == 1);
    right.pressed = false;
    gallery.driver.Send(right);

    // Shift+F10 and the Menu key on a button open the page's menu, once each.
    gallery.driver.Tap(KeyTab);
    gallery.driver.Tap(KeyF10, Shift);
    CHECK(gallery.window.MenuOpen());
    CHECK(count() == 2);
    gallery.driver.Tap(KeyEscape);
    CHECK_FALSE(gallery.window.MenuOpen());
    gallery.driver.Tap(KeyMenu);
    CHECK(gallery.window.MenuOpen());
    CHECK(count() == 3);
    CHECK(gallery.host.Popups().size() == 1);
    gallery.driver.Tap(KeyEscape);

    // A right press on a button opens the same menu there, once.
    const UI::Rectangle button = gallery.Where(gallery.Find(UI::Role::Button, "Primary"));
    UI::HostEvent on_button =
        Driver::Pointer(UI::HostEventKind::PointerButton, button.x + button.width / 2,
                        button.y + button.height / 2);
    on_button.button = UI::Button::Right;
    on_button.pressed = true;
    gallery.driver.Send(on_button);
    CHECK(gallery.window.MenuOpen());
    CHECK(count() == 4);
    CHECK(gallery.host.Popups().size() == 1);
}

TEST_CASE("ui gallery: each cursor tile asks for its pointer", "[ui][gallery]")
{
    Gallery gallery(UI::ThemeId::Dusk, {1024, 768});
    const struct
    {
        const char* name;
        UI::PointerId pointer;
    } tiles[] = {{"Arrow", UI::PointerId::Arrow},
                 {"Link", UI::PointerId::Link},
                 {"Text", UI::PointerId::Text},
                 {"Working", UI::PointerId::Working},
                 {"Busy", UI::PointerId::Busy},
                 {"Move", UI::PointerId::Move},
                 {"Moving", UI::PointerId::Moving},
                 {"Resize \xE2\x86\x95", UI::PointerId::ResizeVertical},
                 {"Resize \xE2\x86\x94", UI::PointerId::ResizeHorizontal},
                 {"Resize \xE2\x86\x98", UI::PointerId::ResizeNwse},
                 {"Resize \xE2\x86\x97", UI::PointerId::ResizeNesw},
                 {"Not allowed", UI::PointerId::NotAllowed},
                 {"Precise", UI::PointerId::Precise}};
    // Away from every tile first, so a tile that asks for the arrow is seen to.
    gallery.driver.Enter(2, 2);
    gallery.driver.Settle();
    for (const auto& tile : tiles)
    {
        INFO(tile.name);
        UI::Widget* widget = gallery.Find(UI::Role::Image, std::string(tile.name) + " pointer");
        REQUIRE(widget != nullptr);
        const UI::Rectangle area = gallery.Where(widget);
        CHECK(area.width >= 66);
        gallery.driver.Move(2, 2);
        gallery.driver.Move(area.x + area.width / 2, area.y + area.height / 2);
        gallery.driver.Settle();
        CHECK(gallery.host.Shape() == tile.pointer);
    }
    gallery.driver.Move(2, 2);
    CHECK(gallery.host.Shape() == UI::PointerId::Arrow);
}

TEST_CASE("ui gallery: a text field has no menu of its own yet, so the page's opens, once",
          "[ui][gallery]")
{
    Gallery gallery;
    gallery.lines.clear();
    for (int tab = 0; tab < 5; ++tab)
    {
        gallery.driver.Tap(KeyTab);
    }
    REQUIRE(gallery.window.Focus()->Label() == "Search files");
    gallery.driver.Tap(KeyF10, Shift);
    CHECK(gallery.window.MenuOpen());
    CHECK(gallery.Actions() == std::vector<std::string>{"context menu opened"});
    CHECK(gallery.host.Popups().size() == 1);
}

namespace
{

constexpr uint32_t GalleryPins[UI::ThemeCount] = {0x0a3163e1, 0x0a3815a1, 0x074f48df, 0x98b4745f,
                                                  0xe31c904f, 0x3f08a77e, 0x65e3ad29, 0x63d0c9fd};

} // namespace

// The first frame in each theme, as `elements --still` draws it at 760x508 (the QEMU run's T23
// compares the same pixels on the screen). FEATHEROS_UI_DUMP=dir writes the pictures.
TEST_CASE("ui gallery: the first frame in every theme", "[ui][gallery]")
{
    const char* dump = std::getenv("FEATHEROS_UI_DUMP");
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        const UI::Theme& theme = UI::BaseTheme(static_cast<UI::ThemeId>(index));
        Gallery gallery(static_cast<UI::ThemeId>(index));
        const uint32_t actual = gallery.host.Compose().Checksum();
        if (dump != nullptr || actual != GalleryPins[index])
        {
            const std::filesystem::path directory =
                dump != nullptr && dump[0] != '\0'
                    ? std::filesystem::path(dump)
                    : std::filesystem::temp_directory_path() / "featheros-ui-sheets";
            UITest::WritePng(directory / (std::string("gallery-") + theme.name + ".png"),
                             gallery.host.Compose());
        }
        INFO("theme " << theme.name << " checksum 0x" << std::hex << actual);
        CHECK(actual == GalleryPins[index]);
    }
}

namespace
{

constexpr uint32_t GalleryPins200[UI::ThemeCount] = {
    0x167aa89f, 0x54c86b73, 0x1800f4b5, 0x0610e9c2, 0xf26ee7ee, 0x3ea3ca53, 0x1d581286, 0x66770f68};

} // namespace

// The same frames at 200%, in a window of twice the size (M45 T22). Dump with FEATHEROS_UI_DUMP.
TEST_CASE("ui gallery: the first frame in every theme at 200%", "[ui][gallery][scale]")
{
    const char* dump = std::getenv("FEATHEROS_UI_DUMP");
    for (uint32_t index = 0; index < UI::ThemeCount; ++index)
    {
        const UI::Theme& theme = UI::BaseTheme(static_cast<UI::ThemeId>(index));
        Gallery gallery(static_cast<UI::ThemeId>(index),
                        {UI::GalleryWindowSize.width * 2, UI::GalleryWindowSize.height * 2}, 2000);
        const uint32_t actual = gallery.host.Compose().Checksum();
        if (dump != nullptr || actual != GalleryPins200[index])
        {
            const std::filesystem::path directory =
                dump != nullptr && dump[0] != '\0'
                    ? std::filesystem::path(dump)
                    : std::filesystem::temp_directory_path() / "featheros-ui-sheets";
            UITest::WritePng(directory / (std::string("gallery200-") + theme.name + ".png"),
                             gallery.host.Compose());
        }
        INFO("theme " << theme.name << " checksum 0x" << std::hex << actual);
        CHECK(actual == GalleryPins200[index]);
    }
}

// The tree of the `elements` window without its bounds, which follow the fonts and are pinned by
// the pictures. FEATHEROS_UI_UPDATE_TREE=1 writes the file again.
TEST_CASE("ui gallery: the tree equals the golden elements.tree", "[ui][gallery]")
{
    Gallery gallery;
    const std::string dump = UI::DumpTree(gallery.window, false);
    if (std::getenv("FEATHEROS_UI_UPDATE_TREE") != nullptr)
    {
        std::ofstream(std::string(FEATHEROS_TREE_DIRECTORY) + "/elements.tree", std::ios::binary)
            << dump;
    }
    CHECK(dump == ReadTree("elements"));
    CHECK(dump.find("Window \"UI Elements\" {Enabled,Visible}\n") == 0);
}

#include <catch2/catch_test_macros.hpp>

#include "../ui/render_support.h"

#include "user/desktop/shell/quill_state.h"
#include "user/desktop/shell/quill_view.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/art.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
namespace UI = FeatherOS::UI;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDown = 108;
const UI::Size Output{1280, 800};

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

Session::Registry MakeRegistry(const std::vector<std::string>& ids, const std::string& extra = "")
{
    MemorySource source;
    for (const std::string& id : ids)
    {
        source.files[id + ".app"] =
            "name=App " + id + "\ncommand=/system/" + id + "\ncolor=#3366CC\n" + extra;
    }
    Session::Registry registry;
    registry.Load(source);
    return registry;
}

Candidate Named(const std::string& id, const std::string& name, const std::string& description)
{
    Candidate candidate;
    candidate.id = id;
    candidate.name = name;
    candidate.description = description;
    return candidate;
}

Pools SamplePools()
{
    Pools pools;
    pools.windows.push_back(Named("7", "Notes", "Text Editor"));
    pools.apps.push_back(Named("files", "Files", "Browse folders"));
    pools.apps.push_back(Named("terminal", "Terminal", "Run commands"));
    pools.apps.push_back(Named("filmroll", "Film Roll", "Photos"));
    pools.commands.push_back(Named("window.maximize", "Maximize Window", "Fill the screen"));
    pools.terminal_installed = true;
    pools.settings_installed = true;
    return pools;
}

struct PanelRig
{
    std::unique_ptr<UI::OffscreenHost> host;
    std::unique_ptr<UI::Window> window;
    std::unique_ptr<UI::OffscreenHost> dead_host;
    std::unique_ptr<UI::Window> dead_window;
    std::vector<std::string> events;
    std::unique_ptr<QuillPanel> panel;
    UI::Size opened_size{0, 0};
    Wire::SetLayer opened_placement = {};

    PanelRig()
    {
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
        UITest::UseSystemFonts();
        QuillPanel::Hooks hooks;
        hooks.open = [this](const Wire::SetLayer& placement, UI::Size size) -> UI::Window*
        {
            opened_size = size;
            opened_placement = placement;
            host = std::make_unique<UI::OffscreenHost>(size);
            window = std::make_unique<UI::Window>(*host);
            window->SetTextSource(&UI::KeyToCodePoint);
            window->SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
            window->SetReduceMotion(true);
            events.push_back("open");
            return window.get();
        };
        hooks.close = [this](UI::Window* closed)
        {
            REQUIRE(closed == window.get());
            // Closed from inside its own key handler: destroyed later.
            dead_window = std::move(window);
            dead_host = std::move(host);
            events.push_back("close");
        };
        hooks.run = [this](const Item& item, bool alternate)
        {
            events.push_back("run " + item.name + (alternate ? " alternate" : ""));
        };
        hooks.closed = [this] { events.push_back("closed"); };
        panel = std::make_unique<QuillPanel>(std::move(hooks));
    }

    UITest::Driver Open(const std::string& text = "")
    {
        REQUIRE(panel->Open(SamplePools(), text, Output));
        UITest::Driver driver(*host, *window);
        driver.Settle();
        driver.KeyFocus(true);
        return driver;
    }

    // The first y in the box where the pointer makes row `flat` the selected one.
    int32_t RowY(UITest::Driver& driver, size_t flat)
    {
        const int32_t x = opened_size.width / 3;
        for (int32_t y = 0; y < opened_size.height; y += 2)
        {
            driver.Move(x, y);
            if (panel->State().Selected() == flat)
            {
                return y;
            }
        }
        return -1;
    }
};

} // namespace

TEST_CASE("quill state moves with wrap, completes and escapes", "[quill view]")
{
    QuillState state;
    state.SetPools(SamplePools());
    state.SetText("fil");
    REQUIRE(state.Count() >= 2);
    CHECK(state.Selected() == 0);
    state.Move(-1);
    CHECK(state.Selected() == state.Count() - 1);
    state.Move(1);
    CHECK(state.Selected() == 0);
    CHECK(state.Select(state.Count()));
    CHECK(state.Selected() == state.Count() - 1);
    CHECK(state.Select(0));

    state.SetText("files");
    REQUIRE(state.Current() != nullptr);
    CHECK(state.Current()->name == "Files");
    CHECK(state.Completion() == "Files");
    CHECK(state.PressEscape() == QuillState::Escape::Cleared);
    CHECK(state.Text().empty());
    CHECK(state.PressEscape() == QuillState::Escape::Close);

    state.SetText("files");
    CHECK(state.Verb() == "Open");
}

TEST_CASE("quill state words for an empty list", "[quill view]")
{
    QuillState state;
    state.SetPools(Pools{});
    state.SetText("z");
    CHECK(state.EmptyMessage() == "Keep typing");
    state.SetText("zzzz");
    CHECK(state.EmptyMessage() == "No result");
}

TEST_CASE("quill sources list windows in order, apps and commands", "[quill view]")
{
    ShellMirror mirror;
    Wire::ShellApp app = {};
    snprintf(app.app_id, sizeof(app.app_id), "%s", "notes");
    app.flags = Wire::ShellAppLaunched;
    mirror.apps[3] = app;
    for (const uint32_t order : {1U, 0U})
    {
        Wire::ShellWindow window = {};
        window.app = 3;
        window.order = order;
        snprintf(window.title, sizeof(window.title), "Doc %u", order);
        mirror.windows[10 + order] = window;
    }
    const Session::Registry registry = MakeRegistry({"notes", "terminal", "settings"});
    CommandContext context;
    context.trash_items = 1;
    const QuillSources sources = BuildQuillSources(mirror, registry, context, true, {"notes"});

    REQUIRE(sources.pools.windows.size() == 2);
    CHECK(sources.pools.windows[0].name == "Doc 0");
    CHECK(sources.pools.windows[0].id == "10");
    CHECK(sources.pools.windows[1].id == "11");
    CHECK(sources.pools.windows[0].has_color);
    CHECK(sources.pools.apps.size() == 3);
    CHECK(sources.pools.terminal_installed);
    CHECK(sources.pools.settings_installed);
    CHECK_FALSE(sources.pools.clipboard_available);
    REQUIRE(sources.pools.recent.size() == 1);
    REQUIRE(sources.commands.size() == sources.pools.commands.size());
    for (size_t index = 0; index < sources.commands.size(); ++index)
    {
        if (sources.commands[index].id == "trash.empty")
        {
            CHECK(sources.pools.commands[index].description == "Has items");
        }
    }

    const QuillSources bare = BuildQuillSources(mirror, MakeRegistry({"notes"}), context, false, {});
    CHECK_FALSE(bare.pools.terminal_installed);
    CHECK_FALSE(bare.pools.settings_installed);
}

TEST_CASE("quill panel geometry", "[quill view]")
{
    CHECK(QuillPanel::TopFor(800) == 104);
    CHECK(QuillPanel::TopFor(100) == 13);
    CHECK(QuillPanel::TopFor(40) == 8);
    CHECK(QuillPanel::BoxSize({1280, 800}) == UI::Size{700, 418});
    CHECK(QuillPanel::BoxSize({600, 800}).width == 576);
    CHECK(QuillPanel::BoxSize({1280, 300}).height < 418);

    PanelRig rig;
    UITest::Driver driver = rig.Open();
    CHECK(rig.panel->IsOpen());
    const Wire::SetLayer& placement = rig.panel->Placement();
    CHECK(placement.layer == Wire::LayerModal);
    CHECK(placement.edges == Wire::EdgeTop);
    CHECK(placement.margin[1] == 104);
    CHECK((placement.flags & Wire::LayerDismissable) != 0);
    CHECK((placement.flags & Wire::LayerScrim) != 0);
    CHECK(placement.scrim == QuillScrim);
    CHECK(placement.keyboard == Wire::KeyboardWhileMapped);
    const UI::Insets shadow = QuillPanel::ShadowInset();
    CHECK(rig.panel->BufferSize().width == 700 + shadow.left + shadow.right);
    CHECK(rig.panel->BufferSize().height == 418 + shadow.top + shadow.bottom);
    CHECK(rig.opened_size == rig.panel->BufferSize());
}

TEST_CASE("quill keys: type, move, complete, run, escape", "[quill view]")
{
    PanelRig rig;
    {
        UITest::Driver driver = rig.Open();
        driver.Type("fil");
        CHECK(rig.panel->State().Text() == "fil");
        const size_t count = rig.panel->State().Count();
        REQUIRE(count >= 2);
        CHECK(rig.panel->State().Selected() == 0);
        driver.Tap(KeyUp);
        CHECK(rig.panel->State().Selected() == count - 1);
        driver.Tap(KeyDown);
        CHECK(rig.panel->State().Selected() == 0);
        driver.Tap(KeyDown);
        CHECK(rig.panel->State().Selected() == 1);
        driver.Tap(KeyUp);

        driver.Tap(KeyTab);
        CHECK(rig.panel->State().Text() == rig.panel->State().Current()->name);

        driver.Tap(KeyEscape);
        CHECK(rig.panel->IsOpen());
        CHECK(rig.panel->State().Text().empty());
        driver.Tap(KeyEscape);
        CHECK_FALSE(rig.panel->IsOpen());
        CHECK(rig.events.back() == "closed");
    }

    rig.events.clear();
    {
        UITest::Driver driver = rig.Open("files");
        driver.Tap(KeyEnter);
        CHECK_FALSE(rig.panel->IsOpen());
        REQUIRE(rig.events.size() == 4);
        CHECK(rig.events[0] == "open");
        CHECK(rig.events[1] == "close");
        CHECK(rig.events[2] == "closed");
        CHECK(rig.events[3] == "run Files");
    }
}

TEST_CASE("quill runs the row and the alternate", "[quill view]")
{
    PanelRig rig;
    {
        UITest::Driver driver = rig.Open("files");
        driver.Tap(KeyEnter);
    }
    bool ran = false;
    for (const std::string& event : rig.events)
    {
        ran = ran || event == "run Files";
    }
    CHECK(ran);

    rig.events.clear();
    {
        UITest::Driver driver = rig.Open("notes");
        REQUIRE(rig.panel->State().Current() != nullptr);
        driver.Tap(KeyEnter, UI::Mask(UI::Modifier::Shift));
    }
    ran = false;
    for (const std::string& event : rig.events)
    {
        ran = ran || event == "run Notes alternate";
    }
    CHECK(ran);
}

TEST_CASE("quill hover selects and a click runs", "[quill view]")
{
    PanelRig rig;
    UITest::Driver driver = rig.Open("fil");
    REQUIRE(rig.panel->State().Count() >= 2);
    const int32_t y = rig.RowY(driver, 1);
    REQUIRE(y >= 0);
    CHECK(rig.panel->State().Selected() == 1);
    const std::string name = rig.panel->State().Current()->name;
    driver.Click(rig.opened_size.width / 3, y);
    CHECK_FALSE(rig.panel->IsOpen());
    bool ran = false;
    for (const std::string& event : rig.events)
    {
        ran = ran || event == "run " + name;
    }
    CHECK(ran);
}

TEST_CASE("quill refresh keeps the text and the layer", "[quill view]")
{
    PanelRig rig;
    UITest::Driver driver = rig.Open("fil");
    Pools fewer = SamplePools();
    fewer.apps.pop_back();
    const size_t before = rig.panel->State().Count();
    rig.panel->Refresh(fewer);
    CHECK(rig.panel->State().Text() == "fil");
    CHECK(rig.panel->State().Count() < before);
    CHECK(rig.panel->IsOpen());
    CHECK(rig.panel->BufferSize() == rig.opened_size);
}

TEST_CASE("quill closes when the layer ends", "[quill view]")
{
    PanelRig rig;
    UITest::Driver driver = rig.Open();
    UI::HostEvent event;
    event.kind = UI::HostEventKind::LayerDone;
    driver.Send(event);
    CHECK_FALSE(rig.panel->IsOpen());
}

TEST_CASE("quill sheets in dusk and the light high-contrast theme", "[quill view]")
{
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
    UITest::UseSystemFonts();

    struct Variant
    {
        std::string name;
        std::string text;
        UI::Size output;
    };
    const std::vector<Variant> variants = {{"suggested", "", {1280, 800}},
                                           {"files", "fil", {1280, 800}},
                                           {"keep typing", "z", {1280, 800}},
                                           {"narrow", "fil", {600, 700}}};
    std::vector<UITest::SheetCell> sheet;
    for (const Variant& variant : variants)
    {
        UI::Size size{0, 0};
        {
            QuillPanel::Hooks hooks;
            hooks.open = [&size](const Wire::SetLayer&, UI::Size asked) -> UI::Window*
            {
                size = asked;
                return nullptr;
            };
            QuillPanel sizing(std::move(hooks));
            sizing.Open(SamplePools(), variant.text, variant.output);
            size = {QuillPanel::BoxSize(variant.output).width + QuillPanel::ShadowInset().left +
                        QuillPanel::ShadowInset().right,
                    QuillPanel::BoxSize(variant.output).height + QuillPanel::ShadowInset().top +
                        QuillPanel::ShadowInset().bottom};
        }
        sheet.push_back({variant.name, size,
                         [variant](UITest::Driver& driver)
                         {
                             static std::unique_ptr<QuillPanel> panel;
                             UI::Window* window = &driver.window;
                             QuillPanel::Hooks hooks;
                             hooks.open = [window](const Wire::SetLayer&, UI::Size) { return window; };
                             panel = std::make_unique<QuillPanel>(std::move(hooks));
                             panel->Open(SamplePools(), variant.text, variant.output);
                             driver.window.GetRoot().Layout();
                         }});
    }

    static const uint32_t QuillSheetPins[] = {0x3f358448, 0x66a1a2b3};
    const UI::ThemeId themes[] = {UI::ThemeId::Dusk, UI::ThemeId::ContrastLight};
    for (size_t index = 0; index < 2; ++index)
    {
        const UI::Theme& theme = UI::BaseTheme(themes[index]);
        const FeatherOS::Graphics::Surface picture = UITest::RenderSheet(theme, sheet, 2);
        INFO("theme " << theme.name);
        const char* dump = std::getenv("FEATHEROS_UI_DUMP");
        if (dump != nullptr && dump[0] != '\0')
        {
            UITest::WritePng(std::filesystem::path(dump) /
                                 ("quill-" + std::to_string(index) + ".png"),
                             picture);
        }
        char actual[32];
        snprintf(actual, sizeof(actual), "0x%08x", picture.Checksum());
        INFO("checksum " << actual);
        CHECK(picture.Checksum() == QuillSheetPins[index]);
    }
}

TEST_CASE("quill panel geometry at 200%", "[quill view][scale]")
{
    CHECK(QuillPanel::TopFor(1080, 2000) == 140);
    CHECK(QuillPanel::BoxSize({1920, 1080}, 2000) == UI::Size{1400, 836});
    CHECK(QuillPanel::BoxSize({1200, 1600}, 2000).width == 1152);
}

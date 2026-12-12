#include <catch2/catch_test_macros.hpp>

#include "user/apps/settings/view.h"
#include "user/ui/art.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace SP = FeatherOS::Desktop::SettingsPanes;
using namespace FeatherOS::SettingsApp;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyRight = 106;

class Recorder final : public Link
{
public:
    bool Send(const Outgoing& ask) override
    {
        sent.push_back(ask);
        return true;
    }

    int64_t NowMs() override
    {
        return now;
    }

    Facts ReadFacts() override
    {
        ++reads;
        return facts;
    }

    std::vector<Outgoing> sent;
    int64_t now = 0;
    Facts facts;
    int reads = 0;
};

template <typename T>
T* Find(UI::Widget* widget)
{
    if (auto* found = dynamic_cast<T*>(widget))
    {
        return found;
    }
    for (size_t index = 0; index < widget->ChildCount(); ++index)
    {
        if (T* found = Find<T>(widget->ChildAt(index)))
        {
            return found;
        }
    }
    return nullptr;
}

bool HasLabel(UI::Widget* widget, std::string_view text)
{
    if (auto* label = dynamic_cast<UI::Label*>(widget); label != nullptr && label->Text() == text)
    {
        return true;
    }
    for (size_t index = 0; index < widget->ChildCount(); ++index)
    {
        if (HasLabel(widget->ChildAt(index), text))
        {
            return true;
        }
    }
    return false;
}

class Rig
{
public:
    explicit Rig(UI::ThemeId theme = UI::ThemeId::Dusk)
        : host(WindowSize), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        window.SetTheme(UI::BaseTheme(theme));
        view = std::make_unique<View>(window, model, link, [this] { ++finished; });
        driver.Settle();
        driver.KeyFocus(true);
    }

    ~Rig()
    {
        view.reset();
    }

    void Answer(const std::string& text)
    {
        view->Heard(0, text);
        driver.Settle();
    }

    void AnswerAppearance()
    {
        for (const Outgoing& ask : std::vector<Outgoing>(link.sent))
        {
            if (ask.text.find('=') == std::string::npos)
            {
                const std::string key = ask.text;
                const std::string value = key == "theme.family" ? "dusk"
                                          : key == "theme.mode"   ? "dark"
                                          : key == "theme.accent" ? "default"
                                          : key == "motion"       ? "on"
                                                                  : "left";
                view->Heard(ask.serial, key + "=" + value);
            }
        }
        driver.Settle();
    }

    void AnswerKeys(const SP::Pane& pane)
    {
        for (const Outgoing& ask : std::vector<Outgoing>(link.sent))
        {
            if (ask.text.find('=') != std::string::npos)
            {
                continue;
            }
            for (const SP::Row& row : pane.rows)
            {
                if (row.key == ask.text)
                {
                    const std::string value = row.options.empty() ? "on" : std::string(row.options[0].value);
                    view->Heard(ask.serial, ask.text + "=" + value);
                }
            }
        }
        driver.Settle();
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    Model model;
    Recorder link;
    std::unique_ptr<View> view;
    int finished = 0;
};

} // namespace

TEST_CASE("settings T17: the grid opens a pane by its cell, and All Settings comes back",
          "[settings][ui]")
{
    Rig rig;
    CHECK(rig.view->PaneId().empty());
    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    REQUIRE(grid != nullptr);
    CHECK(grid->ItemCount() == 6);
    CHECK(grid->ItemText(0) == "Appearance");
    grid->SetSelected(0);
    rig.window.SetFocus(grid);
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK(rig.view->PaneId() == "appearance");
    CHECK(Find<UI::IconGrid>(rig.window.GetRoot().Content()) == nullptr);
    rig.view->ShowGrid();
    rig.driver.Settle();
    CHECK(rig.view->PaneId().empty());
    CHECK(Find<UI::IconGrid>(rig.window.GetRoot().Content()) != nullptr);
}

TEST_CASE("settings: one click on a cell opens its pane", "[settings][ui]")
{
    Rig rig;
    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    REQUIRE(grid != nullptr);
    const UI::Rectangle cell = grid->CellRectangle(0);
    int32_t x = cell.x + cell.width / 2;
    int32_t y = cell.y + cell.height / 2;
    for (const UI::Widget* widget = grid; widget != nullptr; widget = widget->Parent())
    {
        x += widget->Bounds().x;
        y += widget->Bounds().y;
    }
    rig.driver.Click(x, y);
    rig.driver.Settle();
    CHECK(rig.view->PaneId() == "appearance");
}

TEST_CASE("settings: the Mouse pane sends the direction and the speed", "[settings][ui]")
{
    Rig rig;
    REQUIRE(rig.view->ShowPane("mouse"));
    REQUIRE(rig.view->Rows().size() == 2);
    CHECK(std::string(rig.view->Rows()[0].row->key) == "mouse.scroll");
    CHECK(std::string(rig.view->Rows()[1].row->key) == "mouse.speed");
    for (const Outgoing& ask : rig.link.sent)
    {
        rig.view->Heard(ask.serial,
                        ask.text == "mouse.scroll" ? "mouse.scroll=natural" : "mouse.speed=100");
    }
    rig.driver.Settle();
    CHECK(rig.view->Rows()[0].choice->Selected() == 0);
    CHECK(rig.view->Rows()[1].choice->Selected() == 2);
    rig.link.sent.clear();
    rig.window.SetFocus(rig.view->Rows()[0].choice);
    rig.driver.Tap(KeyRight);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "mouse.scroll=traditional");
}

TEST_CASE("settings: the Keyboard pane sends the layout and the repeat", "[settings][ui]")
{
    Rig rig;
    REQUIRE(rig.view->ShowPane("keyboard"));
    REQUIRE(rig.view->Rows().size() == 3);
    CHECK(std::string(rig.view->Rows()[0].row->key) == "keyboard.layout");
    CHECK(std::string(rig.view->Rows()[1].row->key) == "keyboard.repeat_delay");
    CHECK(std::string(rig.view->Rows()[2].row->key) == "keyboard.repeat_rate");
    for (const Outgoing& ask : rig.link.sent)
    {
        rig.view->Heard(ask.serial, ask.text == "keyboard.layout"
                                        ? "keyboard.layout=us"
                                        : ask.text == "keyboard.repeat_delay"
                                              ? "keyboard.repeat_delay=500"
                                              : "keyboard.repeat_rate=25");
    }
    rig.driver.Settle();
    CHECK(rig.view->Rows()[0].choice->Selected() == 0);
    CHECK(rig.view->Rows()[1].choice->Selected() == 1);
    CHECK(rig.view->Rows()[2].choice->Selected() == 1);
    rig.link.sent.clear();
    rig.window.SetFocus(rig.view->Rows()[0].choice);
    rig.driver.Tap(KeyRight);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "keyboard.layout=gb");
}

TEST_CASE("settings T17: a pane that is not in the table opens the grid", "[settings][ui]")
{
    Rig rig;
    CHECK_FALSE(rig.view->ShowPane("nothing"));
    CHECK(rig.view->PaneId().empty());
    CHECK(rig.link.sent.empty());
    CHECK_FALSE(rig.view->ShowPane(""));
}

TEST_CASE("settings T17: a pane that is not built shows its one sentence and sends nothing",
          "[settings][ui]")
{
    Rig rig;
    for (const SP::Pane& pane : SP::Panes())
    {
        if (!pane.rows.empty())
        {
            continue;
        }
        REQUIRE(rig.view->ShowPane(pane.id));
        rig.driver.Settle();
        CHECK(rig.view->Rows().empty());
        CHECK((pane.sentence.empty() || HasLabel(rig.window.GetRoot().Content(), pane.sentence)));
    }
    CHECK(rig.link.sent.empty());
}

TEST_CASE("settings T18: Appearance asks its five keys and shows what the shell answers",
          "[settings][ui]")
{
    Rig rig;
    REQUIRE(rig.view->ShowPane("appearance"));
    REQUIRE(rig.link.sent.size() == 5);
    for (const View::RowView& row : rig.view->Rows())
    {
        UI::Widget* control = row.choice != nullptr ? static_cast<UI::Widget*>(row.choice)
                                                    : static_cast<UI::Widget*>(row.toggle);
        CHECK_FALSE(control->Enabled());
    }
    rig.AnswerAppearance();
    const std::vector<View::RowView>& rows = rig.view->Rows();
    REQUIRE(rows.size() == 5);
    CHECK(rows[0].choice->Enabled());
    CHECK(rows[0].choice->Selected() == 0);
    CHECK(rows[1].choice->Selected() == 0);
    CHECK(rows[3].toggle->Enabled());
    rig.Answer("theme.family=ember");
    CHECK(rows[0].choice->Selected() == 2);
}

TEST_CASE("settings T18: a click on a choice sends the set, a confirmation keeps it, a refusal undoes it",
          "[settings][ui]")
{
    Rig rig;
    rig.view->ShowPane("appearance");
    rig.AnswerAppearance();
    rig.link.sent.clear();
    const View::RowView mode = rig.view->Rows()[1];
    rig.window.SetFocus(mode.choice);
    rig.driver.Tap(KeyRight);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "theme.mode=light");
    CHECK(mode.choice->Selected() == 0);
    rig.view->Heard(rig.link.sent[0].serial, "theme.mode=");
    rig.driver.Settle();
    CHECK(mode.choice->Selected() == 0);
    CHECK(mode.note->Text() == "Not changed");
    rig.link.sent.clear();
    rig.driver.Tap(KeyRight);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    rig.view->Heard(rig.link.sent[0].serial, "theme.mode=light");
    rig.driver.Settle();
    CHECK(mode.choice->Selected() == 1);
    CHECK(mode.note->Text() == std::string(SP::FindPane("appearance")->rows[1].hint));
}

TEST_CASE("settings T18: an unanswered change says Not applied and is asked again", "[settings][ui]")
{
    Rig rig;
    rig.view->ShowPane("appearance");
    rig.AnswerAppearance();
    rig.link.sent.clear();
    const View::RowView motion = rig.view->Rows()[3];
    rig.window.SetFocus(motion.toggle);
    rig.driver.Tap(57);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "motion=off");
    rig.link.now = Model::AnswerMs;
    rig.view->Tick();
    CHECK(motion.note->Text() == "Not applied");
    CHECK(motion.toggle->Checked());
    rig.link.now = Model::AnswerMs + Model::RetryMs;
    rig.view->Tick();
    REQUIRE(rig.link.sent.size() == 2);
    CHECK(rig.link.sent[1].text == "motion=off");
    rig.view->Heard(rig.link.sent[1].serial, "motion=off");
    CHECK_FALSE(motion.toggle->Checked());
    CHECK(motion.note->Text() != "Not applied");
}

TEST_CASE("settings T18: the personal panes ask their keys and disable a row without one",
          "[settings][ui]")
{
    const struct
    {
        const char* id;
        size_t asked;
    } panes[] = {{"desktop", 2}, {"dockset", 2}, {"menubar", 0}, {"workspaces", 1}, {"notify", 3}};
    for (const auto& expected : panes)
    {
        Rig rig;
        const SP::Pane* pane = SP::FindPane(expected.id);
        REQUIRE(pane != nullptr);
        REQUIRE(rig.view->ShowPane(expected.id));
        CHECK(rig.link.sent.size() == expected.asked);
        rig.AnswerKeys(*pane);
        const std::vector<View::RowView>& rows = rig.view->Rows();
        REQUIRE(rows.size() == pane->rows.size());
        for (size_t index = 0; index < rows.size(); ++index)
        {
            const View::RowView& row = rows[index];
            const UI::Widget* control = row.choice != nullptr
                                            ? static_cast<const UI::Widget*>(row.choice)
                                            : static_cast<const UI::Widget*>(row.toggle);
            if (pane->rows[index].key.empty())
            {
                CHECK_FALSE(control->Enabled());
                CHECK(row.note->Text() == std::string(SP::NotAvailableYet));
            }
            else
            {
                CHECK(control->Enabled());
            }
        }
    }
}

TEST_CASE("settings T18: a click on Dock size sends dock.size and a refusal undoes it",
          "[settings][ui]")
{
    Rig rig;
    rig.view->ShowPane("dockset");
    rig.AnswerKeys(*SP::FindPane("dockset"));
    rig.link.sent.clear();
    const View::RowView size = rig.view->Rows()[1];
    CHECK(size.choice->Selected() == 0);
    rig.window.SetFocus(size.choice);
    rig.driver.Tap(KeyRight);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "dock.size=44");
    rig.view->Heard(rig.link.sent[0].serial, "dock.size=");
    rig.driver.Settle();
    CHECK(size.choice->Selected() == 0);
    CHECK(size.note->Text() == "Not changed");
}

TEST_CASE("settings T18: every pane builds in two themes inside the window", "[settings][ui]")
{
    for (const UI::ThemeId theme : {UI::ThemeId::Dusk, UI::ThemeId::Paper})
    {
        Rig rig(theme);
        for (const SP::Pane& pane : SP::Panes())
        {
            REQUIRE(rig.view->ShowPane(pane.id));
            rig.AnswerAppearance();
            CHECK(rig.view->Rows().size() == pane.rows.size());
            for (const View::RowView& row : rig.view->Rows())
            {
                const UI::Widget* control =
                    row.choice != nullptr ? static_cast<const UI::Widget*>(row.choice)
                                          : static_cast<const UI::Widget*>(row.toggle);
                CHECK(control->Bounds().width > 0);
                CHECK(control->Bounds().width <= 560);
            }
        }
    }
}

TEST_CASE("settings: Super+W and File Close end the window", "[settings][ui]")
{
    Rig rig;
    rig.driver.Tap(17, UI::Mask(UI::Modifier::Super));
    CHECK(rig.finished == 1);
}

namespace
{

Facts MachineFacts()
{
    Facts facts;
    facts.partitions = "vda    65536 512 virtio\nvda2   32768 512 fat16\nsda    1024 512 usb removable rw\n";
    facts.mounts = "vda2 /fat fat16 rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n";
    facts.meminfo = "MemTotal:\t262144 kB\nMemFree:\t131072 kB\n";
    facts.stat = "UptimeMs:\t5\nCpus:\t2\n";
    facts.network.known = true;
    facts.network.link_up = true;
    facts.network.addresses = {"10.0.2.15/24"};
    facts.width = 1024;
    facts.height = 768;
    facts.scale = 1000;
    facts.architecture = "x86-64";
    return facts;
}

} // namespace

TEST_CASE("settings T18: the read-only panes list the facts and send nothing", "[settings][ui]")
{
    Rig rig;
    rig.link.facts = MachineFacts();
    const struct
    {
        const char* id;
        const char* label;
        const char* text;
    } panes[] = {{"display", "Resolution", "1024 x 768"},
                 {"disks", "vda2", "fat16, 32.0 MiB, mounted on /fat, read-write"},
                 {"network", "Addresses", "10.0.2.15/24"},
                 {"about", "Processors", "2"}};
    for (const auto& expected : panes)
    {
        REQUIRE(rig.view->ShowPane(expected.id));
        rig.driver.Settle();
        CHECK(rig.view->Rows().empty());
        CHECK_FALSE(rig.view->Info().empty());
        CHECK(HasLabel(rig.window.GetRoot().Content(), expected.label));
        CHECK(HasLabel(rig.window.GetRoot().Content(), expected.text));
    }
    CHECK(rig.link.sent.empty());
}

TEST_CASE("settings T18: a read-only pane reads again and shows a disk that appeared",
          "[settings][ui]")
{
    Rig rig;
    rig.link.facts = MachineFacts();
    rig.view->ShowPane("disks");
    rig.driver.Settle();
    CHECK_FALSE(HasLabel(rig.window.GetRoot().Content(), "sdb"));
    const int reads = rig.link.reads;
    rig.link.facts.partitions += "sdb    2048 512 usb removable rw\n";
    rig.driver.Advance(FactsMs);
    rig.driver.Settle();
    CHECK(rig.link.reads > reads);
    CHECK(HasLabel(rig.window.GetRoot().Content(), "sdb"));
    rig.view->ShowGrid();
    const int after = rig.link.reads;
    rig.driver.Advance(FactsMs * 3);
    CHECK(rig.link.reads == after);
}

TEST_CASE("settings: a read-only pane is not rebuilt when its rows have not changed",
          "[settings][ui]")
{
    Rig rig;
    rig.link.facts = MachineFacts();
    rig.view->ShowPane("disks");
    rig.driver.Settle();
    const UI::Widget* built = rig.window.GetRoot().Content();
    const int reads = rig.link.reads;
    rig.link.facts.stat = "UptimeMs:\t2005\nCpus:\t2\n";
    rig.link.facts.meminfo = "MemTotal:\t262144 kB\nMemFree:\t1024 kB\n";
    rig.driver.Advance(FactsMs);
    rig.driver.Settle();
    rig.driver.Advance(FactsMs);
    rig.driver.Settle();
    CHECK(rig.link.reads >= reads + 2);
    CHECK(rig.window.GetRoot().Content() == built);
}

TEST_CASE("settings window is lower where the screen cannot hold it", "[settings][scale]")
{
    CHECK(WindowSizeFor(800, 1000) == WindowSize);
    CHECK(WindowSizeFor(0, 2000) == WindowSize);
    CHECK(WindowSizeFor(1080, 2000) == UI::Size{640, 418});
}

TEST_CASE("settings: the Mode row offers Auto and shows it when the shell says so",
          "[settings][ui]")
{
    Rig rig;
    REQUIRE(rig.view->ShowPane("appearance"));
    rig.AnswerAppearance();
    const View::RowView& mode = rig.view->Rows()[1];
    REQUIRE(mode.choice != nullptr);
    CHECK(mode.choice->ItemCount() == 3);
    rig.Answer("theme.mode=auto");
    CHECK(mode.choice->Selected() == 2);
    rig.link.sent.clear();
    rig.window.SetFocus(mode.choice);
    rig.driver.Tap(105);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "theme.mode=light");
}

TEST_CASE("settings: the 24-hour clock row is disabled, with its sentence", "[settings][ui]")
{
    Rig rig;
    REQUIRE(rig.view->ShowPane("datetime"));
    const std::vector<View::RowView>& rows = rig.view->Rows();
    REQUIRE(rows.size() == 1);
    CHECK_FALSE(rows[0].toggle->Enabled());
    CHECK(rows[0].note->Text() == std::string(SP::NotAvailableYet));
    CHECK(rig.link.sent.empty());
}

TEST_CASE("settings search: typing filters the grid, Enter opens the first match and its rows",
          "[settings][ui][search]")
{
    Rig rig;
    auto* field = Find<UI::TextField>(rig.window.GetRoot().Content());
    REQUIRE(field != nullptr);
    CHECK(field->Text().empty());
    rig.window.SetFocus(field);
    constexpr uint16_t KeyW = 17;
    constexpr uint16_t KeyR = 19;
    constexpr uint16_t KeyA = 30;
    constexpr uint16_t KeyP = 25;
    constexpr uint16_t KeyZ = 44;
    for (const uint16_t key : {KeyW, KeyR, KeyA, KeyP})
    {
        rig.driver.Tap(key);
    }
    rig.driver.Settle();
    CHECK(field->Text() == "wrap");
    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    REQUIRE(grid != nullptr);
    CHECK(grid->ItemCount() == 1);
    CHECK(grid->ItemText(0) == "Workspaces");
    CHECK_FALSE(HasLabel(rig.window.GetRoot().Content(), "No settings match"));
    CHECK(HasLabel(rig.window.GetRoot().Content(), "Personal"));
    CHECK_FALSE(HasLabel(rig.window.GetRoot().Content(), "Hardware"));

    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK(rig.view->PaneId() == "workspaces");
    REQUIRE(rig.view->Rows().size() == 1);
    CHECK(rig.view->Rows()[0].row->id == "wrap");

    rig.view->ShowGrid();
    rig.driver.Settle();
    field = Find<UI::TextField>(rig.window.GetRoot().Content());
    REQUIRE(field != nullptr);
    CHECK(field->Text() == "wrap");
    rig.window.SetFocus(field);
    rig.driver.Tap(KeyZ);
    rig.driver.Settle();
    CHECK(Find<UI::IconGrid>(rig.window.GetRoot().Content()) == nullptr);
    CHECK(HasLabel(rig.window.GetRoot().Content(), "No settings match"));
}

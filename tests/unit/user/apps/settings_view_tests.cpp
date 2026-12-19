#include <catch2/catch_test_macros.hpp>

#include "user/apps/settings/view.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/art.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/navigation_stack.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/dialog.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <string.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace SP = FeatherOS::Desktop::SettingsPanes;
using namespace FeatherOS::SettingsApp;
using UITest::Driver;
namespace Init = FeatherOS::User::Init;
using FeatherOS::Desktop::Session::PasswordFeed;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyDown = 108;

UI::Widget* ControlOf(const FeatherOS::SettingsApp::View::RowView& row)
{
    if (row.dropdown != nullptr)
    {
        return row.dropdown;
    }
    return row.choice != nullptr ? static_cast<UI::Widget*>(row.choice)
                                 : static_cast<UI::Widget*>(row.toggle);
}

ssize_t Take(void* context, const void* bytes, size_t length)
{
    static_cast<std::string*>(context)->append(static_cast<const char*>(bytes), length);
    return static_cast<ssize_t>(length);
}

class FakeRunner final : public UI::AdminRunner
{
public:
    bool Start(const std::vector<std::string>& command, PasswordFeed& feed) override
    {
        ++started;
        argv = command;
        feed.Send(Take, &sent);
        return true;
    }

    bool Finished(int* out_status, std::string* out_output) override
    {
        if (!finish)
        {
            return false;
        }
        *out_status = status;
        *out_output = output;
        return true;
    }

    void Cancel() override
    {
        ++cancelled;
    }

    std::vector<std::string> argv;
    std::string sent;
    int started = 0;
    int cancelled = 0;
    bool finish = false;
    int status = 0;
    std::string output;
};

class FakeLister final : public Init::Lister
{
public:
    void Begin(uint64_t) override
    {
        ++begins;
    }

    Init::ListStatus Poll(uint64_t, std::vector<Init::Entry>* entries) override
    {
        ++polls;
        if (fail)
        {
            return Init::ListStatus::Failed;
        }
        *entries = answer;
        return Init::ListStatus::Done;
    }

    void Cancel() override
    {
        ++cancels;
    }

    std::vector<Init::Entry> answer;
    bool fail = false;
    int begins = 0;
    int polls = 0;
    int cancels = 0;
};

enum class Wired
{
    None,
    Both,
    RunnerOnly,
    ListerOnly,
};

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

    bool MayEject() override
    {
        return may_eject;
    }

    int Eject(const std::string& disk) override
    {
        ejected.push_back(disk);
        return eject_result;
    }

    bool may_eject = false;
    int eject_result = 0;
    std::vector<std::string> ejected;

    PrivacyState ReadPrivacy() override
    {
        ++privacy_reads;
        return privacy;
    }

    bool ChangeGrant(const FeatherOS::Desktop::Session::GrantChange& change) override
    {
        grant_changes.push_back(change);
        return grant_works;
    }

    void ConfirmGrant(const std::string& title, const std::string& /*text*/,
                      const std::function<void(bool)>& done) override
    {
        confirmations.push_back(title);
        done(confirm_answer);
    }

    bool RequestModes() override
    {
        ++mode_requests;
        return true;
    }

    bool SetMode(uint32_t width, uint32_t height) override
    {
        mode_sets.push_back({width, height});
        return true;
    }

    bool AnswerMode(bool keep) override
    {
        mode_answers.push_back(keep);
        return true;
    }

    void ConfirmMode(const std::string& text, const std::function<void(bool)>& done) override
    {
        mode_prompt = text;
        mode_done = done;
    }

    void EndConfirmMode() override
    {
        ++mode_ends;
        mode_done = nullptr;
    }

    int mode_requests = 0;
    std::vector<FeatherOS::Desktop::Wire::ModeEntry> mode_sets;
    std::vector<bool> mode_answers;
    std::string mode_prompt;
    std::function<void(bool)> mode_done;
    int mode_ends = 0;

    PrivacyState privacy;
    int privacy_reads = 0;
    bool confirm_answer = true;
    std::vector<std::string> confirmations;
    bool grant_works = true;
    std::vector<FeatherOS::Desktop::Session::GrantChange> grant_changes;

    Facts ReadFacts() override
    {
        ++reads;
        return facts;
    }

    Init::Lister* Services() override
    {
        return wired == Wired::Both || wired == Wired::ListerOnly ? &lister : nullptr;
    }

    std::vector<std::string> ZoneNames() override
    {
        return zones;
    }

    UI::AdminRunner* Runner() override
    {
        return wired == Wired::Both || wired == Wired::RunnerOnly ? &runner : nullptr;
    }

    std::vector<Outgoing> sent;
    int64_t now = 0;
    Facts facts;
    std::vector<std::string> zones;
    int reads = 0;
    Wired wired = Wired::None;
    FakeLister lister;
    FakeRunner runner;
};

template <typename T> T* Find(UI::Widget* widget)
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
    explicit Rig(UI::ThemeId theme = UI::ThemeId::Dusk, Wired wired = Wired::None)
        : host(WindowSize), window(host), driver(host, window)
    {
        link.wired = wired;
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
                const std::string value = key == "theme.family"   ? "dusk"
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
        // By index: an answer can send the next ask.
        for (size_t index = 0; index < link.sent.size(); ++index)
        {
            const Outgoing ask = link.sent[index];
            if (ask.text.find('=') != std::string::npos)
            {
                continue;
            }
            for (const SP::Row& row : pane.rows)
            {
                if (row.key == ask.text)
                {
                    const std::string value =
                        row.options.empty() ? "on" : std::string(row.options[0].value);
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

TEST_CASE("settings T17: the grid opens a pane by its cell, and Back comes back", "[settings][ui]")
{
    Rig rig;
    CHECK(rig.view->PaneId().empty());
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    REQUIRE(stack != nullptr);
    CHECK(stack->Depth() == 1);
    CHECK(stack->TopTitle() == "Settings");
    CHECK_FALSE(stack->BackButton().Visible());
    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    REQUIRE(grid != nullptr);
    CHECK(grid->ItemCount() == 6);
    CHECK(grid->ItemText(0) == "Appearance");
    grid->SetSelected(0);
    rig.window.SetFocus(grid);
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK(rig.view->PaneId() == "appearance");
    CHECK(stack->Depth() == 2);
    CHECK(stack->TopTitle() == "Appearance");
    CHECK(stack->BackButton().Visible());
    CHECK(stack->BackButton().Text() == "Settings");
    CHECK(Find<UI::IconGrid>(stack->TopScreen()) == nullptr);
    rig.driver.Tap(KeyEscape);
    rig.driver.Settle();
    CHECK(rig.view->PaneId().empty());
    CHECK(stack->Depth() == 1);
    CHECK(grid->Visible());
    CHECK(rig.view->Rows().empty());
}

TEST_CASE("settings: a pane has no All Settings button or title row of its own", "[settings][ui]")
{
    Rig rig;
    REQUIRE(rig.view->ShowPane("mouse"));
    UI::Widget* page = Find<UI::NavigationStack>(rig.window.GetRoot().Content())->TopScreen();
    REQUIRE(page != nullptr);
    CHECK_FALSE(HasLabel(page, "All Settings"));
    CHECK_FALSE(HasLabel(page, "Mouse"));
}

TEST_CASE("settings: ShowPane and ShowGrid jump, a grid cell slides", "[settings][ui]")
{
    Rig rig;
    rig.window.SetReduceMotion(false);
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    REQUIRE(stack != nullptr);
    REQUIRE(rig.view->ShowPane("mouse"));
    CHECK(stack->Depth() == 2);
    CHECK_FALSE(stack->Sliding());
    rig.view->ShowGrid();
    CHECK(stack->Depth() == 1);
    CHECK_FALSE(stack->Sliding());
    CHECK(rig.view->PaneId().empty());

    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    grid->SetSelected(0);
    rig.window.SetFocus(grid);
    rig.driver.Tap(KeyEnter);
    CHECK(stack->Depth() == 2);
    CHECK(stack->Sliding());
    for (int frame = 0; frame < 30 && stack->Sliding(); ++frame)
    {
        rig.driver.Advance(20);
        rig.driver.Frame();
    }
    CHECK_FALSE(stack->Sliding());
    CHECK(rig.view->PaneId() == "appearance");
}

TEST_CASE("settings: a second pane replaces the first instead of stacking", "[settings][ui]")
{
    Rig rig;
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    REQUIRE(rig.view->ShowPane("mouse"));
    REQUIRE(rig.view->ShowPane("keyboard"));
    CHECK(stack->Depth() == 2);
    CHECK(stack->TopTitle() == "Keyboard");
    CHECK(rig.view->PaneId() == "keyboard");
    CHECK_FALSE(rig.view->ShowPane("no-such-pane"));
    CHECK(stack->Depth() == 1);
}

TEST_CASE("settings: the All Settings menu item pops to the grid", "[settings][ui]")
{
    Rig rig;
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    REQUIRE(rig.view->ShowPane("mouse"));
    const UI::MenuBarModel& menus = rig.view->Menus();
    REQUIRE(menus.Title(1) == "Go");
    CHECK(menus.Choose(menus.IdOf(1, 0)));
    rig.driver.Settle();
    CHECK(stack->Depth() == 1);
    CHECK(rig.view->PaneId().empty());
}

TEST_CASE("settings: the Back menu item follows the depth, pops and sends the menus again",
          "[settings][ui]")
{
    Rig rig;
    int resent = 0;
    rig.view->SetOnMenusChanged([&resent] { ++resent; });
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    const UI::MenuBarModel& menus = rig.view->Menus();
    REQUIRE(menus.Title(1) == "Go");
    const uint32_t back = menus.IdOf(1, 1);
    REQUIRE(back != 0);
    const auto enabled = [&]
    {
        uint32_t flags = 0;
        return menus.FlagsOf(back, &flags) && (flags & FeatherOS::Desktop::Wire::MenuEnabled) != 0;
    };
    CHECK(menus.MenuAt(1).At(1).text == "Back");
    CHECK(menus.MenuAt(1).At(1).shortcut == "Super+[");
    CHECK_FALSE(enabled());
    CHECK_FALSE(menus.Choose(back));

    REQUIRE(rig.view->ShowPane("mouse"));
    rig.driver.Settle();
    CHECK(stack->Depth() == 2);
    CHECK(enabled());
    CHECK(resent == 1);

    CHECK(menus.Choose(back));
    rig.driver.Settle();
    CHECK(stack->Depth() == 1);
    CHECK_FALSE(enabled());
    CHECK(resent == 2);
}

TEST_CASE("settings: the search field is part of the root page and Enter pushes the match",
          "[settings][ui]")
{
    Rig rig;
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    REQUIRE(stack != nullptr);
    auto* search = Find<UI::TextField>(stack->TopScreen());
    REQUIRE(search != nullptr);
    CHECK(Find<UI::TextField>(rig.window.GetRoot().Content()) == search);
    rig.window.SetFocus(search);
    rig.driver.Type("keyboard");
    rig.driver.Settle();
    CHECK(stack->Depth() == 1);
    CHECK(rig.window.Focus() == search);
    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    REQUIRE(grid != nullptr);
    CHECK(grid->ItemCount() == 1);
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK(stack->Depth() == 2);
    CHECK(rig.view->PaneId() == "keyboard");
    CHECK(Find<UI::TextField>(stack->TopScreen()) == nullptr);
    CHECK(search->Text() == "keyboard");

    CHECK(stack->Pop(false));
    rig.driver.Settle();
    CHECK(rig.window.Focus() == search);
}

TEST_CASE("settings: the search field scrolls with the grid and is absent in panes",
          "[settings][ui]")
{
    Rig rig;
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    auto* search = Find<UI::TextField>(rig.window.GetRoot().Content());
    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    REQUIRE(search != nullptr);
    REQUIRE(grid != nullptr);
    CHECK(search->Bounds().y < grid->Bounds().y);
    rig.driver.Tap(UI::KeyTab);
    CHECK(rig.window.Focus() == search);
    REQUIRE(rig.view->ShowPane("mouse"));
    rig.driver.Settle();
    CHECK(Find<UI::TextField>(stack->TopScreen()) == nullptr);
}

TEST_CASE("settings: no title in the grid breaks a word onto a second line", "[settings][ui]")
{
    Rig rig;
    auto* grid = Find<UI::IconGrid>(rig.window.GetRoot().Content());
    REQUIRE(grid != nullptr);
    for (size_t index = 0; index < grid->ItemCount(); ++index)
    {
        const Graphics::Rectangle cell = grid->CellRectangle(index);
        std::string first;
        std::string second;
        UI::IconGrid::SplitLabel(grid->ItemText(index), cell.width - 2 * UI::IconGrid::CellPaddingX,
                                 &first, &second);
        INFO(grid->ItemText(index) << " in " << cell.width << " px");
        CHECK(second.empty());
    }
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
    REQUIRE(rig.view->Rows().size() == 4);
    CHECK(std::string(rig.view->Rows()[0].row->key) == "mouse.scroll");
    CHECK(std::string(rig.view->Rows()[1].row->key) == "mouse.speed");
    CHECK(std::string(rig.view->Rows()[2].row->key) == "mouse.primary");
    CHECK(std::string(rig.view->Rows()[3].row->key) == "mouse.size");
    for (const Outgoing& ask : rig.link.sent)
    {
        rig.view->Heard(ask.serial,
                        ask.text == "mouse.scroll" ? "mouse.scroll=natural" : "mouse.speed=100");
    }
    rig.driver.Settle();
    CHECK(rig.view->Rows()[0].choice->Selected() == 0);
    CHECK(rig.view->Rows()[1].dropdown->Selected() == 2);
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
        rig.view->Heard(ask.serial, ask.text == "keyboard.layout" ? "keyboard.layout=us"
                                    : ask.text == "keyboard.repeat_delay"
                                        ? "keyboard.repeat_delay=500"
                                        : "keyboard.repeat_rate=25");
    }
    rig.driver.Settle();
    CHECK(rig.view->Rows()[0].choice->Selected() == 0);
    CHECK(rig.view->Rows()[1].dropdown->Selected() == 1);
    CHECK(rig.view->Rows()[2].dropdown->Selected() == 1);
    CHECK(rig.view->Rows()[0].dropdown == nullptr);
    rig.link.sent.clear();
    rig.window.SetFocus(rig.view->Rows()[0].choice);
    rig.driver.Tap(KeyRight);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "keyboard.layout=gb");
    rig.link.sent.clear();
    rig.window.SetFocus(rig.view->Rows()[1].dropdown);
    rig.driver.Tap(KeyDown);
    REQUIRE(rig.window.MenuOpen());
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    CHECK_FALSE(rig.window.MenuOpen());
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "keyboard.repeat_delay=800");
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
        CHECK_FALSE(ControlOf(row)->Enabled());
    }
    rig.AnswerAppearance();
    const std::vector<View::RowView>& rows = rig.view->Rows();
    REQUIRE(rows.size() == 5);
    CHECK(rows[0].dropdown->Enabled());
    CHECK(rows[0].dropdown->Selected() == 0);
    CHECK(rows[1].choice->Selected() == 0);
    CHECK(rows[3].toggle->Enabled());
    rig.Answer("theme.family=ember");
    CHECK(rows[0].dropdown->Selected() == 2);
}

TEST_CASE(
    "settings T18: a click on a choice sends the set, a confirmation keeps it, a refusal undoes it",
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

TEST_CASE("settings T18: an unanswered change says Not applied and is asked again",
          "[settings][ui]")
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
    } panes[] = {{"desktop", 2}, {"dockset", 3}, {"menubar", 9}, {"workspaces", 3}, {"notify", 3}};
    for (const auto& expected : panes)
    {
        Rig rig;
        const SP::Pane* pane = SP::FindPane(expected.id);
        REQUIRE(pane != nullptr);
        REQUIRE(rig.view->ShowPane(expected.id));
        CHECK(rig.link.sent.size() == std::min<size_t>(expected.asked, 8));
        rig.AnswerKeys(*pane);
        CHECK(rig.link.sent.size() == expected.asked);
        const std::vector<View::RowView>& rows = rig.view->Rows();
        REQUIRE(rows.size() == pane->rows.size());
        for (size_t index = 0; index < rows.size(); ++index)
        {
            const View::RowView& row = rows[index];
            const UI::Widget* control = ControlOf(row);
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
    CHECK(size.dropdown->Selected() == 0);
    rig.window.SetFocus(size.dropdown);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyEnter);
    rig.driver.Settle();
    REQUIRE(rig.link.sent.size() == 1);
    CHECK(rig.link.sent[0].text == "dock.size=44");
    rig.view->Heard(rig.link.sent[0].serial, "dock.size=");
    rig.driver.Settle();
    CHECK(size.dropdown->Selected() == 0);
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
                    row.dropdown != nullptr ? static_cast<const UI::Widget*>(row.dropdown)
                    : row.choice != nullptr ? static_cast<const UI::Widget*>(row.choice)
                    : row.toggle != nullptr ? static_cast<const UI::Widget*>(row.toggle)
                    : row.entry != nullptr  ? static_cast<const UI::Widget*>(row.entry)
                    : row.slider != nullptr ? static_cast<const UI::Widget*>(row.slider)
                                            : static_cast<const UI::Widget*>(row.button);
                REQUIRE(control != nullptr);
                CHECK(control->Bounds().width > 0);
                CHECK(control->Bounds().width <= 560);
            }
        }
    }
}

TEST_CASE("settings: the Sound pane works with a device", "[settings][ui]")
{
    Rig rig;
    rig.link.facts.sound = {true, 100, false, {}};
    REQUIRE(rig.view->ShowPane("sound"));
    rig.driver.Settle();
    rig.AnswerAppearance();
    rig.driver.Settle();
    REQUIRE(rig.view->Rows().size() == 3);
    CHECK(rig.view->Rows()[0].slider->Enabled());
    CHECK(rig.view->Rows()[2].button->Enabled());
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
    facts.partitions =
        "vda    65536 512 virtio\nvda2   32768 512 fat16\nsda    1024 512 usb removable rw\n";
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
                 {"about", "Processors", "2"}};
    for (const auto& expected : panes)
    {
        REQUIRE(rig.view->ShowPane(expected.id));
        rig.driver.Settle();
        CHECK(rig.view->Rows().size() == (std::string_view(expected.id) == "display" ? 2 : 0));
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

namespace
{

constexpr uint16_t KeySpace = 57;

constexpr SP::Row AdminRows[] = {
    {"dhcp", "DHCP", "Gets an address", SP::Control::Switch, {}, {}, {}, "dhcp"},
    {"dns", "DNS server", "From DHCP when empty", SP::Control::Entry, {}, {}, {}, "dns"},
    {"httpd", "Web server", "Serves /srv/www", SP::Control::Switch, {}, {}, {}, "httpd"},
    {"password", "Change Password", "Your own", SP::Control::Action, {}, {}, {}, "password"},
    {"later", "Remote shell", "Planned", SP::Control::Switch, {}, {}, "Planned", {}},
};
constexpr SP::Pane AdminPane{"admintest", "Admin Test",     SP::Group::System,
                             AdminRows,   "After the rows", SP::Info::Network};

Init::Entry Service(const char* name, uint8_t flags)
{
    Init::Entry entry;
    strncpy(entry.name, name, sizeof(entry.name) - 1);
    entry.flags = flags;
    return entry;
}

Facts SystemFactsText(const char* mounts = "/dev/sda2 / ext4 rw 0 0\n")
{
    Facts facts;
    facts.mounts = mounts;
    facts.passwd = "feather:x:1000:100:Feather Person:/home/feather:/bin/sh\n";
    facts.group = "admin:x:100:feather\n";
    facts.resolv_conf = "nameserver 198.51.100.1\n";
    facts.uid = 1000;
    return facts;
}

struct AdminRig : Rig
{
    explicit AdminRig(const char* mounts = "/dev/sda2 / ext4 rw 0 0\n", Wired wired = Wired::Both)
        : Rig(UI::ThemeId::Dusk, wired)
    {
        link.facts = SystemFactsText(mounts);
        link.lister.answer = {Service("dhcp", Init::FlagEnabledAtBoot), Service("httpd", 0)};
    }

    // The page's first frame reads and asks init, then the list's poll answers.
    void Open(const char* id = nullptr)
    {
        if (id != nullptr)
        {
            REQUIRE(view->ShowPane(id));
        }
        else
        {
            view->ShowPane(AdminPane);
        }
        driver.Settle();
        driver.Frame();
        driver.Run(100, 50);
        driver.Settle();
    }

    void Press(UI::Widget* control)
    {
        window.SetFocus(control);
        driver.Tap(KeySpace);
        driver.Settle();
    }

    // A disabled control takes no focus, and Space would then act on the one that has it.
    void Click(const UI::Widget* control)
    {
        int32_t x = control->Bounds().width / 2;
        int32_t y = control->Bounds().height / 2;
        for (const UI::Widget* widget = control; widget != nullptr; widget = widget->Parent())
        {
            x += widget->Bounds().x;
            y += widget->Bounds().y;
        }
        driver.Click(x, y);
        driver.Settle();
    }

    const View::RowView& Row(size_t index) const
    {
        return view->Rows()[index];
    }

    void EnterPassword(const std::string& text = "feather")
    {
        driver.Type(text);
        driver.Tap(KeyEnter);
        driver.Run(100, 50);
    }

    // Ends the finished request: the dialog's poll sees it.
    void Finish(int status = 0, const std::string& output = {})
    {
        link.runner.status = status;
        link.runner.output = output;
        link.runner.finish = true;
        driver.Run(200, 50);
    }
};

} // namespace

TEST_CASE("settings T9: an administrator's row reads nothing and asks init only after a frame (I6)",
          "[settings][admin]")
{
    AdminRig rig;
    rig.view->ShowPane(AdminPane);
    CHECK(rig.link.lister.begins == 0);
    CHECK(rig.link.runner.started == 0);
    CHECK(rig.Row(0).toggle->Enabled() == false);
    rig.driver.Advance(FactsMs * 3);
    CHECK(rig.link.lister.begins == 0);
    rig.driver.Frame();
    CHECK(rig.link.lister.begins == 1);
    rig.driver.Run(100, 50);
    CHECK(rig.Row(0).toggle->Enabled());
    rig.view->ShowGrid();
    const int begins = rig.link.lister.begins;
    rig.driver.Advance(FactsMs * 3);
    rig.driver.Frame();
    CHECK(rig.link.lister.begins == begins);
}

TEST_CASE("settings T9: facts first, then the rows, then the sentence", "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    CHECK(rig.view->Rows().size() == 5);
    CHECK(HasLabel(rig.window.GetRoot().Content(), "After the rows"));
    CHECK_FALSE(rig.view->Info().empty());
    CHECK(rig.link.sent.empty());
}

TEST_CASE("settings T9: a switch asks the dialog, shows the asked value only while it runs and "
          "then what init says",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    CHECK(rig.Row(0).toggle->Checked());
    CHECK_FALSE(rig.Row(2).toggle->Checked());
    CHECK(rig.Row(2).toggle->Enabled());

    rig.Press(rig.Row(2).toggle);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.Row(2).toggle->Checked());
    // I3: one request at a time, every control disabled meanwhile.
    CHECK_FALSE(rig.Row(0).toggle->Enabled());
    CHECK_FALSE(rig.Row(2).toggle->Enabled());
    CHECK_FALSE(rig.Row(1).apply->Enabled());
    CHECK_FALSE(rig.Row(3).button->Enabled());

    rig.EnterPassword();
    REQUIRE(rig.link.runner.started == 1);
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/service", "on", "httpd"});
    CHECK(rig.link.runner.sent == "feather\n");
    CHECK(rig.Row(2).toggle->Checked());

    rig.link.lister.answer[1].flags = Init::FlagEnabledAtBoot;
    const int begins = rig.link.lister.begins;
    rig.Finish();
    CHECK(rig.link.lister.begins == begins + 1);
    rig.driver.Run(2300, 50);
    CHECK(rig.link.lister.begins == begins + 2);
    CHECK(rig.Row(2).toggle->Checked());
    CHECK(rig.Row(2).toggle->Enabled());
}

TEST_CASE("settings T9: Cancel restores the switch and starts nothing", "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    rig.Press(rig.Row(2).toggle);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.Row(2).toggle->Checked());
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.link.runner.started == 0);
    CHECK_FALSE(rig.Row(2).toggle->Checked());
    CHECK(rig.Row(2).toggle->Enabled());
}

TEST_CASE("settings T9: a failed change shows Not changed and then what init says",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    rig.Press(rig.Row(0).toggle);
    REQUIRE(rig.window.DialogOpen());
    CHECK_FALSE(rig.Row(0).toggle->Checked());
    rig.EnterPassword("wrong");
    rig.Finish(1, "sudo: wrong password\n");
    UI::DialogBox* box = rig.window.OpenDialog();
    REQUIRE(box != nullptr);
    CHECK(box->Title() == "Not changed");
    CHECK_FALSE(rig.Row(0).toggle->Checked());
    box->ButtonAt(1).Perform(0, UI::Action::Press, 0, {});
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.Row(0).toggle->Checked());
    CHECK(rig.Row(0).toggle->Enabled());
}

TEST_CASE("settings T9: a service the list lacks is disabled with its sentence, a failed list "
          "disables all",
          "[settings][admin]")
{
    AdminRig rig;
    rig.link.lister.answer = {Service("dhcp", Init::FlagEnabledAtBoot)};
    rig.Open();
    CHECK(rig.Row(0).toggle->Enabled());
    CHECK_FALSE(rig.Row(2).toggle->Enabled());
    CHECK(rig.Row(2).note->Text() == "The service httpd is not installed.");
    rig.Press(rig.Row(2).toggle);
    CHECK_FALSE(rig.window.DialogOpen());

    AdminRig failing;
    failing.link.lister.fail = true;
    failing.Open();
    CHECK_FALSE(failing.Row(0).toggle->Enabled());
    CHECK(failing.Row(0).note->Text() == "init did not answer.");
    CHECK(failing.Row(2).note->Text() == "init did not answer.");
    CHECK(failing.Row(1).apply->Enabled());
    failing.Press(failing.Row(0).toggle);
    CHECK_FALSE(failing.window.DialogOpen());
    CHECK(failing.link.runner.started == 0);
}

TEST_CASE("settings T10: a bad DNS value shows the field's error and opens no dialog (I1)",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    UI::TextField* field = rig.Row(1).entry;
    CHECK(field->Text() == "198.51.100.1");
    field->SetText("1.2.3");
    rig.Press(rig.Row(1).apply);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(field->Error() == "Not an IPv4 or IPv6 address.");
    CHECK(rig.link.runner.started == 0);
    CHECK(field->Text() == "1.2.3");
    rig.window.SetFocus(field);
    rig.driver.Type("4");
    CHECK(field->Error().empty());
}

TEST_CASE("settings T10: DNS asks for the value, and an empty field asks for automatic",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    rig.Row(1).entry->SetText("192.0.2.53");
    rig.Press(rig.Row(1).apply);
    REQUIRE(rig.window.DialogOpen());
    CHECK_FALSE(rig.Row(1).entry->Enabled());
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "dns", "192.0.2.53"});
    rig.link.facts.resolv_conf = "nameserver 192.0.2.53\n";
    rig.Finish();
    CHECK(rig.Row(1).entry->Text() == "192.0.2.53");

    rig.link.runner.finish = false;
    rig.Row(1).entry->SetText("");
    rig.Press(rig.Row(1).apply);
    REQUIRE(rig.window.DialogOpen());
    rig.EnterPassword();
    CHECK(rig.link.runner.started == 2);
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "dns", "auto"});
    rig.link.facts.resolv_conf.clear();
    rig.Finish();
    CHECK(rig.Row(1).entry->Text().empty());
}

TEST_CASE(
    "settings T10: Cancel puts the field back to what the file says, typing is kept otherwise",
    "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    rig.Row(1).entry->SetText("9.9.9.9");
    rig.driver.Advance(FactsMs);
    rig.driver.Frame();
    CHECK(rig.Row(1).entry->Text() == "9.9.9.9");
    rig.Press(rig.Row(1).apply);
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(100, 50);
    CHECK(rig.Row(1).entry->Text() == "198.51.100.1");
    CHECK(rig.link.runner.started == 0);

    rig.link.facts.resolv_conf = "nameserver 203.0.113.7\n";
    rig.driver.Advance(FactsMs);
    rig.driver.Frame();
    CHECK(rig.Row(1).entry->Text() == "203.0.113.7");
}

TEST_CASE("settings T11: a read-only root disables the rows kept in a file and starts nothing (I9)",
          "[settings][admin]")
{
    AdminRig rig("/dev/sda2 / ext4 ro 0 0\n");
    rig.Open();
    const char* refused = "The system disk is read only, so the change is refused.";
    for (const size_t index : {size_t{0}, size_t{2}})
    {
        CHECK_FALSE(rig.Row(index).toggle->Enabled());
        CHECK(rig.Row(index).note->Text() == refused);
    }
    CHECK_FALSE(rig.Row(1).apply->Enabled());
    CHECK_FALSE(rig.Row(1).entry->Enabled());
    CHECK(rig.Row(1).note->Text() == refused);
    rig.Click(rig.Row(2).toggle);
    rig.Click(rig.Row(1).apply);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.link.runner.started == 0);
}

TEST_CASE("settings T11: a RAM root keeps the rows and adds a note", "[settings][admin]")
{
    AdminRig rig("tmpfs / tmpfs rw 0 0\n");
    rig.Open();
    CHECK(rig.Row(0).toggle->Enabled());
    CHECK(rig.Row(0).note->Text() ==
          "Gets an address The change is lost when the computer restarts.");
    // Change Password writes /etc/shadow, so it is a kept change too.
    CHECK(rig.Row(3).note->Text() == "Your own The change is lost when the computer restarts.");
}

TEST_CASE(
    "settings T11: without a runner or a lister every administrator's control is disabled (I10)",
    "[settings][admin]")
{
    for (const Wired wired : {Wired::None, Wired::RunnerOnly, Wired::ListerOnly})
    {
        AdminRig rig("/dev/sda2 / ext4 rw 0 0\n", wired);
        rig.Open();
        for (const size_t index : {size_t{0}, size_t{2}})
        {
            CHECK_FALSE(rig.Row(index).toggle->Enabled());
            rig.Click(rig.Row(index).toggle);
        }
        CHECK(rig.link.runner.started == 0);
        CHECK_FALSE(rig.window.DialogOpen());
        if (wired == Wired::RunnerOnly)
        {
            CHECK(rig.link.lister.begins == 0);
        }
        else if (wired == Wired::None)
        {
            CHECK(rig.link.lister.begins == 0);
            CHECK_FALSE(rig.Row(1).apply->Enabled());
            CHECK_FALSE(rig.Row(3).button->Enabled());
        }
    }
}

TEST_CASE("settings T11: the password button opens its form and a row without a control stays off",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    CHECK(rig.Row(3).button->Enabled());
    rig.Press(rig.Row(3).button);
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Change Password");
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.link.runner.started == 0);
    CHECK_FALSE(rig.Row(4).toggle->Enabled());
    CHECK(rig.Row(4).note->Text() == "Planned");
}

TEST_CASE("settings T11: leaving the pane cancels a list in flight and drops the dialog's rows",
          "[settings][admin]")
{
    AdminRig rig;
    rig.view->ShowPane(AdminPane);
    rig.driver.Frame();
    CHECK(rig.link.lister.begins == 1);
    rig.view->ShowGrid();
    CHECK(rig.link.lister.cancels == 1);
    const int polls = rig.link.lister.polls;
    rig.driver.Run(300, 50);
    CHECK(rig.link.lister.polls == polls);
    CHECK(rig.view->Rows().empty());
}

namespace
{

constexpr const char* Refused = "The system disk is read only, so the change is refused.";

Init::Entry Running(const char* name, uint8_t flags, Init::State state = Init::State::Running)
{
    Init::Entry entry = Service(name, flags);
    entry.state = state;
    return entry;
}

} // namespace

TEST_CASE("settings T9: the real panes have facts, then their rows, then the sentence",
          "[settings][admin]")
{
    const struct
    {
        const char* id;
        size_t rows;
        bool info;
        const char* sentence;
    } panes[] = {{"network", 2, true, "A fixed address is not available yet"},
                 {"sharing", 2, false, ""},
                 {"datetime", 2, true, ""}};
    for (const auto& expected : panes)
    {
        AdminRig rig;
        rig.Open(expected.id);
        CHECK(rig.view->Rows().size() == expected.rows);
        CHECK(rig.view->Info().empty() != expected.info);
        if (*expected.sentence != 0)
        {
            CHECK(HasLabel(rig.window.GetRoot().Content(), expected.sentence));
        }
        CHECK(rig.link.sent.empty());
    }
}

TEST_CASE("settings T9: Web server on asks service on httpd and Cancel restores the switch",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open("sharing");
    CHECK(rig.Row(0).row->admin == "httpd");
    CHECK_FALSE(rig.Row(0).toggle->Checked());
    CHECK(rig.Row(0).toggle->Enabled());
    CHECK(rig.Row(0).note->Text() ==
          "Serves /srv/www on port 80. Needs an administrator's password.");

    rig.Press(rig.Row(0).toggle);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.Row(0).toggle->Checked());
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.Row(0).toggle->Checked());
    CHECK(rig.link.runner.started == 0);

    rig.Press(rig.Row(0).toggle);
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/service", "on", "httpd"});
    rig.link.lister.answer[1].flags = Init::FlagEnabledAtBoot;
    rig.Finish();
    CHECK(rig.Row(0).toggle->Checked());
}

TEST_CASE("settings T9: a list that says at boot turns the switch on, a missing entry disables it",
          "[settings][admin]")
{
    AdminRig rig;
    rig.link.lister.answer = {Service("httpd", Init::FlagEnabledAtBoot), Service("ntp", 0)};
    rig.Open("sharing");
    CHECK(rig.Row(0).toggle->Checked());
    // The planned row has no control behind it.
    CHECK_FALSE(rig.Row(1).toggle->Enabled());
    CHECK(rig.Row(1).note->Text() == "Planned");

    AdminRig missing;
    missing.link.lister.answer = {Service("dhcp", 0)};
    missing.Open("sharing");
    CHECK_FALSE(missing.Row(0).toggle->Enabled());
    CHECK(missing.Row(0).note->Text() == "The service httpd is not installed.");
    missing.Press(missing.Row(0).toggle);
    CHECK_FALSE(missing.window.DialogOpen());

    AdminRig failed;
    failed.link.lister.fail = true;
    failed.Open("sharing");
    CHECK_FALSE(failed.Row(0).toggle->Enabled());
    CHECK(failed.Row(0).note->Text() == "init did not answer.");
}

TEST_CASE("settings T9: Date and Time has the time sync switch for ntp", "[settings][admin]")
{
    AdminRig rig;
    rig.link.lister.answer = {Service("ntp", Init::FlagEnabledAtBoot)};
    rig.Open("datetime");
    REQUIRE(rig.view->Rows().size() == 2);
    CHECK(rig.Row(0).toggle->Checked());
    CHECK(rig.Row(0).note->Text() ==
          "Asks pool.ntp.org every hour. Needs an administrator's password.");
    rig.Press(rig.Row(0).toggle);
    REQUIRE(rig.window.DialogOpen());
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/service", "off", "ntp"});
}

TEST_CASE("settings: the zone list is searched and only a listed name is asked for",
          "[settings][admin]")
{
    AdminRig rig;
    rig.link.zones = {"Europe/Berlin", "Europe/Budapest", "America/New_York"};
    rig.Open("datetime");
    REQUIRE(rig.view->Rows().size() == 2);
    const View::RowView& row = rig.Row(1);
    CHECK(row.list->ItemCount() == 0);
    CHECK_FALSE(row.apply->Enabled());

    row.entry->Perform(0, UI::Action::SetText, 0, "new york");
    CHECK(row.list->ItemCount() == 1);
    row.entry->Perform(0, UI::Action::SetText, 0, "europe/");
    REQUIRE(row.list->ItemCount() == 2);
    CHECK_FALSE(row.apply->Enabled());
    row.entry->Perform(0, UI::Action::SetText, 0, "Europe/Nowhere");
    CHECK(row.list->ItemCount() == 0);
    CHECK(row.count->Text() == "No time zone matches.");
    CHECK_FALSE(row.apply->Enabled());

    row.entry->Perform(0, UI::Action::SetText, 0, "buda");
    REQUIRE(row.apply->Enabled());
    rig.Press(row.apply);
    REQUIRE(rig.window.DialogOpen());
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/timezone", "Europe/Budapest"});
    rig.Finish();
    CHECK(row.entry->Text().empty());
    CHECK(row.list->ItemCount() == 0);
}

TEST_CASE("settings T10: the Network pane's DHCP switch and DNS field ask the right commands",
          "[settings][admin]")
{
    AdminRig rig;
    rig.link.lister.answer = {Service("dhcp", Init::FlagEnabledAtBoot)};
    rig.Open("network");
    REQUIRE(rig.view->Rows().size() == 2);
    CHECK(rig.Row(0).toggle->Checked());
    CHECK(rig.Row(1).entry->Text() == "198.51.100.1");

    rig.Row(1).entry->SetText("1.2.3");
    rig.Press(rig.Row(1).apply);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.Row(1).entry->Error() == "Not an IPv4 or IPv6 address.");
    CHECK(rig.link.runner.started == 0);

    rig.Row(1).entry->SetText("192.0.2.53");
    rig.Press(rig.Row(1).apply);
    REQUIRE(rig.window.DialogOpen());
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "dns", "192.0.2.53"});
    rig.link.facts.resolv_conf = "nameserver 192.0.2.53\n";
    rig.Finish();
    CHECK(rig.Row(1).entry->Text() == "192.0.2.53");

    rig.link.runner.finish = false;
    rig.Row(1).entry->SetText("");
    rig.Press(rig.Row(1).apply);
    REQUIRE(rig.window.DialogOpen());
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "dns", "auto"});
    rig.link.facts.resolv_conf.clear();
    rig.Finish();
    rig.link.runner.finish = false;

    rig.Press(rig.Row(0).toggle);
    REQUIRE(rig.window.DialogOpen());
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/service", "off", "dhcp"});
}

TEST_CASE("settings T11: a read-only root disables every persistent row of the real panes (I9)",
          "[settings][admin]")
{
    for (const char* id : {"network", "sharing", "datetime"})
    {
        AdminRig rig("/dev/sda2 / ext4 ro 0 0\n");
        rig.link.lister.answer = {Service("dhcp", 0), Service("httpd", 0), Service("ntp", 0)};
        rig.Open(id);
        for (const View::RowView& row : rig.view->Rows())
        {
            if (row.row->admin.empty())
            {
                continue;
            }
            // The service rows only say the disk is read only once the list names the service.
            if (row.toggle != nullptr)
            {
                CHECK_FALSE(row.toggle->Enabled());
            }
            if (row.entry != nullptr)
            {
                CHECK_FALSE(row.entry->Enabled());
                CHECK_FALSE(row.apply->Enabled());
            }
            CHECK(row.note->Text() == Refused);
        }
        rig.Press(rig.Row(0).toggle != nullptr ? static_cast<UI::Widget*>(rig.Row(0).toggle)
                                               : static_cast<UI::Widget*>(rig.Row(0).apply));
        CHECK_FALSE(rig.window.DialogOpen());
        CHECK(rig.link.runner.started == 0);
    }
}

TEST_CASE("settings T11: a RAM root notes that the Network change is lost, and a standard user "
          "keeps the rows",
          "[settings][admin]")
{
    AdminRig ram("tmpfs / tmpfs rw 0 0\n");
    ram.link.lister.answer = {Service("dhcp", 0)};
    ram.Open("network");
    CHECK(ram.Row(0).toggle->Enabled());
    CHECK(ram.Row(0).note->Text().ends_with("The change is lost when the computer restarts."));

    AdminRig standard;
    standard.link.facts.passwd = "visitor:x:1001:101:Visitor::/home/visitor:/bin/sh\n";
    standard.link.facts.group = "admin:x:100:feather\n";
    standard.link.facts.uid = 1001;
    standard.link.lister.answer = {Service("dhcp", 0)};
    standard.Open("network");
    CHECK(standard.Row(0).toggle->Enabled());
    CHECK(standard.Row(1).apply->Enabled());
}

TEST_CASE("settings T11: Services lists a row per entry, and a core entry has no control",
          "[settings][admin]")
{
    AdminRig rig;
    rig.link.lister.answer = {Running("login", Init::FlagCore),
                              Running("dhcp", Init::FlagEnabledAtBoot),
                              Running("httpd", 0, Init::State::Stopped)};
    rig.Open("services");
    REQUIRE(rig.view->Rows().size() == 3);
    const View::RowView& core = rig.Row(0);
    CHECK(core.row->admin == "service:login");
    CHECK(core.toggle == nullptr);
    CHECK(core.button == nullptr);
    CHECK(core.entry == nullptr);
    CHECK(core.note->Text() == "Running. Needed by the system.");

    CHECK(rig.Row(1).toggle->Checked());
    CHECK(rig.Row(1).toggle->Enabled());
    CHECK(rig.Row(1).note->Text() == "Running");
    CHECK_FALSE(rig.Row(2).toggle->Checked());
    CHECK(rig.Row(2).note->Text() == "Stopped");

    rig.Press(rig.Row(2).toggle);
    REQUIRE(rig.window.DialogOpen());
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/service", "on", "httpd"});
    CHECK_FALSE(rig.Row(1).toggle->Enabled());
}

TEST_CASE(
    "settings T11: Services follows the list when a name appears and says when init is silent",
    "[settings][admin]")
{
    AdminRig rig;
    rig.link.lister.answer = {Running("dhcp", Init::FlagEnabledAtBoot)};
    rig.Open("services");
    REQUIRE(rig.view->Rows().size() == 1);

    rig.link.lister.answer.push_back(Running("ntp", 0, Init::State::Disabled));
    rig.driver.Advance(FactsMs);
    rig.driver.Frame();
    rig.driver.Run(300, 50);
    REQUIRE(rig.view->Rows().size() == 2);
    CHECK(rig.Row(1).note->Text() == "Off");

    rig.link.lister.fail = true;
    rig.driver.Advance(FactsMs);
    rig.driver.Frame();
    rig.driver.Run(300, 50);
    CHECK(rig.view->Rows().empty());
    CHECK(HasLabel(rig.window.GetRoot().Content(), "init did not answer."));

    rig.view->ShowGrid();
    CHECK(rig.view->Rows().empty());
}

TEST_CASE("settings T9: Users shows the person and three rows, and never asks init (I6)",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open("users");
    rig.driver.Advance(FactsMs * 3);
    rig.driver.Frame();
    CHECK(rig.link.lister.begins == 0);
    const std::vector<InfoRow>& info = rig.view->Info();
    REQUIRE(info.size() == 3);
    CHECK(info[0].value == "feather");
    CHECK(info[1].value == "Feather Person");
    CHECK(info[2].value == "Administrator");
    REQUIRE(rig.view->Rows().size() == 3);
    CHECK(rig.Row(0).button->Enabled());
    CHECK(rig.Row(0).note->Text() == "Asks for your current password.");
    CHECK(rig.Row(1).toggle->Enabled());
    CHECK_FALSE(rig.Row(1).toggle->Checked());
    CHECK_FALSE(rig.Row(2).button->Enabled());
    CHECK(rig.Row(2).note->Text() == "Use sudo useradd in Terminal");
}

TEST_CASE("settings T9: Change Password runs passwd -S with the two lines", "[settings][admin]")
{
    AdminRig rig;
    rig.Open("users");
    rig.Press(rig.Row(0).button);
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Change Password");
    rig.EnterPassword("feather");
    rig.EnterPassword("feather2");
    rig.EnterPassword("feather2");
    REQUIRE(rig.link.runner.started == 1);
    CHECK(rig.link.runner.argv == std::vector<std::string>{"/system/passwd", "-S"});
    CHECK(rig.link.runner.sent == "feather\nfeather2\n");
    CHECK_FALSE(rig.Row(0).button->Enabled());
    rig.Finish();
    CHECK(rig.Row(0).button->Enabled());
    CHECK(rig.link.lister.begins == 0);
}

TEST_CASE("settings T9: the automatic login switch asks for the person and then for off",
          "[settings][admin]")
{
    AdminRig rig;
    rig.Open("users");
    rig.Press(rig.Row(1).toggle);
    rig.EnterPassword();
    CHECK(rig.link.runner.argv == std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf",
                                                           "autologin", "feather"});
    rig.link.facts.session = "autologin=feather\n";
    rig.Finish();
    CHECK(rig.Row(1).toggle->Checked());
    rig.link.runner.finish = false;
    rig.Press(rig.Row(1).toggle);
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "autologin", "off"});
    rig.link.facts.session = "autologin=off\n";
    rig.Finish();
    CHECK_FALSE(rig.Row(1).toggle->Checked());
    CHECK(rig.link.lister.begins == 0);
}

TEST_CASE("settings T9: Cancel restores the automatic login switch", "[settings][admin]")
{
    AdminRig rig;
    rig.Open("users");
    rig.Press(rig.Row(1).toggle);
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(200, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK_FALSE(rig.Row(1).toggle->Checked());
    CHECK(rig.Row(1).toggle->Enabled());
    CHECK(rig.link.runner.started == 0);
}

namespace
{

UI::PushButton* ButtonNamed(UI::Widget* widget, std::string_view text)
{
    if (auto* button = dynamic_cast<UI::PushButton*>(widget);
        button != nullptr && button->Text() == text)
    {
        return button;
    }
    for (size_t index = 0; widget != nullptr && index < widget->ChildCount(); ++index)
    {
        if (UI::PushButton* found = ButtonNamed(widget->ChildAt(index), text))
        {
            return found;
        }
    }
    return nullptr;
}

constexpr const char* StickPartitions = "vda    65536 512 virtio\n"
                                        "sdb    2048 512 usb removable rw\n";

} // namespace

TEST_CASE("settings eject: with the right the disk is ejected directly, and only a removable one "
          "has a button",
          "[settings][eject][ui]")
{
    AdminRig rig;
    rig.link.may_eject = true;
    rig.link.facts.partitions = StickPartitions;
    rig.Open("disks");
    CHECK(ButtonNamed(rig.window.GetRoot().Content(), "Eject vda") == nullptr);
    UI::PushButton* button = ButtonNamed(rig.window.GetRoot().Content(), "Eject sdb");
    REQUIRE(button != nullptr);
    rig.link.eject_result = EBUSY;
    rig.Press(button);
    rig.driver.Run(40, 4);
    CHECK(rig.link.ejected == std::vector<std::string>{"sdb"});
    CHECK(HasLabel(rig.window.GetRoot().Content(), "sdb is in use by another program"));
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.link.runner.started == 0);
}

TEST_CASE("settings eject: without the right the administrator's dialog runs sudo eject",
          "[settings][eject][ui]")
{
    AdminRig rig;
    rig.link.facts.partitions = StickPartitions;
    rig.Open("disks");
    UI::PushButton* button = ButtonNamed(rig.window.GetRoot().Content(), "Eject sdb");
    REQUIRE(button != nullptr);
    rig.Press(button);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.link.runner.started == 0);
    rig.EnterPassword();
    CHECK(rig.link.runner.argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/eject", "sdb"});
    rig.Finish();
    CHECK(rig.link.ejected.empty());
    CHECK(HasLabel(rig.window.GetRoot().Content(), "sdb can be unplugged"));
}

TEST_CASE("settings eject: a disk that is no longer listed is not named to anything",
          "[settings][eject][ui]")
{
    for (const bool may_eject : {true, false})
    {
        AdminRig rig;
        rig.link.may_eject = may_eject;
        rig.link.facts.partitions = StickPartitions;
        rig.Open("disks");
        UI::PushButton* button = ButtonNamed(rig.window.GetRoot().Content(), "Eject sdb");
        REQUIRE(button != nullptr);
        rig.link.facts.partitions = "vda    65536 512 virtio\n";
        rig.Press(button);
        CHECK_FALSE(rig.window.DialogOpen());
        CHECK(rig.link.ejected.empty());
        CHECK(rig.link.runner.started == 0);
    }
}

namespace
{

template <typename T> T* FindLabelled(UI::Widget* widget, std::string_view label)
{
    if (auto* found = dynamic_cast<T*>(widget); found != nullptr && found->Label() == label)
    {
        return found;
    }
    for (size_t index = 0; index < widget->ChildCount(); ++index)
    {
        if (T* found = FindLabelled<T>(widget->ChildAt(index), label))
        {
            return found;
        }
    }
    return nullptr;
}

PrivacyState NotesPrivacy()
{
    PrivacyState state;
    state.home = "/home/mark";
    PrivacyApp notes;
    notes.id = "notes";
    notes.name = "Notes";
    notes.folders.push_back({"/home/mark/Projects", false});
    state.apps.push_back(notes);
    return state;
}

} // namespace

TEST_CASE("settings privacy: the pane lists each confined app and sends its changes",
          "[settings][ui][grants]")
{
    namespace S = FeatherOS::Desktop::Session;
    Rig rig;
    rig.link.privacy = NotesPrivacy();
    REQUIRE(rig.view->ShowPane("privacy"));
    rig.driver.Settle();
    UI::Widget* root = rig.window.GetRoot().Content();
    CHECK(rig.link.privacy_reads == 1);
    CHECK(HasLabel(root, "Notes"));
    CHECK(HasLabel(root, "/home/mark/Projects"));

    auto* changes = Find<UI::Switch>(root);
    REQUIRE(changes != nullptr);
    changes->Perform(0, UI::Action::Toggle, 0, {});
    rig.driver.Run(40, 4);
    REQUIRE(rig.link.grant_changes.size() == 1);
    CHECK(rig.link.grant_changes[0].kind == static_cast<uint32_t>(S::GrantChangeKind::SetChanges));
    CHECK(rig.link.grant_changes[0].changes == 1);
    CHECK(std::string(rig.link.grant_changes[0].app_id) == "notes");
    CHECK(std::string(rig.link.grant_changes[0].path) == "/home/mark/Projects");
    // Allowing changes widens the grant: it was confirmed in the guarded window first.
    CHECK(rig.link.confirmations ==
          std::vector<std::string>{"Allow \u201cNotes\u201d more access?"});
    // The pane is read again after the answer.
    CHECK(rig.link.privacy_reads == 2);
    root = rig.window.GetRoot().Content();
    CHECK(HasLabel(root, "Saved."));

    auto* remove = FindLabelled<UI::PushButton>(root, "Remove /home/mark/Projects");
    REQUIRE(remove != nullptr);
    rig.link.grant_works = false;
    remove->Perform(0, UI::Action::Press, 0, {});
    rig.driver.Run(40, 4);
    REQUIRE(rig.link.grant_changes.size() == 2);
    CHECK(rig.link.grant_changes[1].kind ==
          static_cast<uint32_t>(S::GrantChangeKind::RemoveFolder));
    // A narrowing is not confirmed.
    CHECK(rig.link.confirmations.size() == 1);
    root = rig.window.GetRoot().Content();
    CHECK(HasLabel(root, "The change was refused."));

    // A folder D3 refuses is not sent.
    rig.link.grant_works = true;
    auto* field = FindLabelled<UI::TextField>(root, "Folder for Notes");
    REQUIRE(field != nullptr);
    field->SetText("/home/mark/Library/other");
    FindLabelled<UI::PushButton>(root, "Add Folder for Notes")
        ->Perform(0, UI::Action::Press, 0, {});
    rig.driver.Run(40, 4);
    CHECK(rig.link.grant_changes.size() == 2);
    root = rig.window.GetRoot().Content();
    field = FindLabelled<UI::TextField>(root, "Folder for Notes");
    REQUIRE(field != nullptr);
    field->SetText("/home/mark/Music");
    FindLabelled<UI::PushButton>(root, "Add Folder for Notes")
        ->Perform(0, UI::Action::Press, 0, {});
    rig.driver.Run(40, 4);
    REQUIRE(rig.link.grant_changes.size() == 3);
    CHECK(rig.link.grant_changes[2].kind == static_cast<uint32_t>(S::GrantChangeKind::AddFolder));
    CHECK(std::string(rig.link.grant_changes[2].path) == "/home/mark/Music");
    CHECK(rig.link.confirmations.size() == 2);

    // Denied in the guarded window: nothing is sent.
    rig.link.confirm_answer = false;
    root = rig.window.GetRoot().Content();
    field = FindLabelled<UI::TextField>(root, "Folder for Notes");
    REQUIRE(field != nullptr);
    field->SetText("/home/mark/Films");
    FindLabelled<UI::PushButton>(root, "Add Folder for Notes")
        ->Perform(0, UI::Action::Press, 0, {});
    rig.driver.Run(40, 4);
    CHECK(rig.link.confirmations.size() == 3);
    CHECK(rig.link.grant_changes.size() == 3);
    root = rig.window.GetRoot().Content();
    CHECK(HasLabel(root, "Not changed."));

    // Full Disk Access: read and write, then off (the revocation).
    root = rig.window.GetRoot().Content();
    auto* level = FindLabelled<UI::SegmentedControl>(root, "Full Disk Access for Notes");
    REQUIRE(level != nullptr);
    CHECK(level->Selected() == 0);
}

TEST_CASE("settings: a pane that rebuilds itself keeps one screen", "[settings][admin]")
{
    AdminRig rig;
    rig.Open();
    auto* stack = Find<UI::NavigationStack>(rig.window.GetRoot().Content());
    REQUIRE(stack != nullptr);
    CHECK(stack->Depth() == 2);
    CHECK(rig.view->Rows().size() >= 4);
    rig.link.lister.answer = {Service("dhcp", Init::FlagEnabledAtBoot), Service("httpd", 0),
                              Service("sshd", 0)};
    rig.driver.Advance(FactsMs);
    rig.driver.Run(500, 50);
    rig.driver.Settle();
    CHECK(stack->Depth() == 2);
    CHECK(rig.view->PaneId() == AdminPane.id);
}

namespace
{

FeatherOS::Desktop::Wire::Modes ModeList(bool changeable, size_t count)
{
    FeatherOS::Desktop::Wire::Modes modes = {};
    const FeatherOS::Desktop::Wire::ModeEntry all[] = {{1280, 800}, {1024, 768}, {800, 600}};
    modes.width = 1280;
    modes.height = 800;
    modes.flags = changeable ? FeatherOS::Desktop::Wire::ModesChangeable : 0;
    modes.count = static_cast<uint32_t>(count);
    for (size_t at = 0; at < count; ++at)
    {
        modes.modes[at] = all[at];
    }
    return modes;
}

const View::RowView& ModeRow(const Rig& rig)
{
    for (const View::RowView& row : rig.view->Rows())
    {
        if (row.row->control == SP::Control::Mode)
        {
            return row;
        }
    }
    FAIL("no resolution row");
    return rig.view->Rows().front();
}

} // namespace

TEST_CASE("settings A4: the resolution row waits for the list, then is disabled with one mode",
          "[settings][ui][display]")
{
    namespace W = FeatherOS::Desktop::Wire;
    Rig rig;
    rig.link.facts = MachineFacts();
    rig.view->ShowPane("display");
    rig.driver.Settle();
    CHECK(rig.link.mode_requests == 1);
    CHECK_FALSE(ModeRow(rig).dropdown->Enabled());
    CHECK(HasLabel(rig.window.GetRoot().Content(), "Reading the display's modes."));

    rig.view->HeardModes(ModeList(false, 1));
    rig.driver.Settle();
    CHECK_FALSE(ModeRow(rig).dropdown->Enabled());
    CHECK_FALSE(ModeRow(rig).apply->Enabled());
    CHECK(HasLabel(rig.window.GetRoot().Content(), "This display has one resolution."));
    CHECK(rig.link.mode_requests == 1);
    CHECK(rig.link.mode_sets.empty());
}

TEST_CASE("settings A4: a mode is applied for a trial, then kept or reverted", "[settings][ui][display]")
{
    namespace W = FeatherOS::Desktop::Wire;
    Rig rig;
    rig.link.facts = MachineFacts();
    rig.view->ShowPane("display");
    rig.view->HeardModes(ModeList(true, 3));
    rig.driver.Settle();
    REQUIRE(ModeRow(rig).dropdown->Enabled());
    CHECK(ModeRow(rig).dropdown->ItemCount() == 3);
    CHECK(ModeRow(rig).dropdown->Selected() == 0);
    CHECK_FALSE(ModeRow(rig).apply->Enabled());

    ModeRow(rig).dropdown->SetSelected(1);
    rig.view->Tick();
    REQUIRE(ModeRow(rig).apply->Enabled());
    rig.window.SetFocus(ModeRow(rig).apply);
    rig.driver.Tap(KeySpace);
    rig.driver.Settle();
    REQUIRE(rig.link.mode_sets.size() == 1);
    CHECK(rig.link.mode_sets[0].width == 1024);

    rig.view->HeardModeResult({W::ModeTrial, 1024, 768, 15000});
    rig.driver.Settle();
    CHECK(rig.link.mode_prompt == "Keep 1024 x 768? It goes back in 15 seconds.");
    CHECK_FALSE(ModeRow(rig).dropdown->Enabled());
    REQUIRE(static_cast<bool>(rig.link.mode_done));

    SECTION("Keep")
    {
        rig.link.mode_done(true);
        REQUIRE(rig.link.mode_answers.size() == 1);
        CHECK(rig.link.mode_answers[0]);
        rig.view->HeardModeResult({W::ModeKept, 1024, 768, 0});
        rig.driver.Settle();
        CHECK(rig.link.mode_ends == 1);
        CHECK(ModeRow(rig).dropdown->Enabled());
        CHECK(ModeRow(rig).dropdown->Selected() == 1);
        CHECK(HasLabel(rig.window.GetRoot().Content(), "Using 1024 x 768."));
    }
    SECTION("Revert, or no answer: the compositor puts the old mode back")
    {
        rig.link.mode_done(false);
        CHECK_FALSE(rig.link.mode_answers[0]);
        rig.view->HeardModeResult({W::ModeReverted, 1280, 800, 0});
        rig.driver.Settle();
        CHECK(ModeRow(rig).dropdown->Selected() == 0);
        CHECK(HasLabel(rig.window.GetRoot().Content(), "Went back to 1280 x 800."));
        CHECK(rig.link.mode_ends == 1);
    }
    SECTION("the compositor's timeout closes the question")
    {
        rig.view->HeardModeResult({W::ModeReverted, 1280, 800, 0});
        CHECK(rig.link.mode_ends == 1);
        CHECK(ModeRow(rig).dropdown->Enabled());
    }
}

TEST_CASE("settings A4: a refused or failed change says so", "[settings][ui][display]")
{
    namespace W = FeatherOS::Desktop::Wire;
    Rig rig;
    rig.link.facts = MachineFacts();
    rig.view->ShowPane("display");
    rig.view->HeardModes(ModeList(true, 3));
    rig.view->HeardModeResult({W::ModeRefused, 1280, 800, 0});
    rig.driver.Settle();
    CHECK(HasLabel(rig.window.GetRoot().Content(), "This display cannot use that resolution."));
    CHECK(ModeRow(rig).dropdown->Enabled());
    rig.view->HeardModeResult({W::ModeFailed, 1280, 800, 0});
    rig.driver.Settle();
    CHECK(HasLabel(rig.window.GetRoot().Content(), "The display did not change."));
}

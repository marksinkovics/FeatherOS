#include <catch2/catch_test_macros.hpp>

#include "user/apps/tasks/end_task.h"
#include "user/apps/tasks/feed.h"
#include "user/apps/tasks/services.h"
#include "user/apps/tasks/view.h"
#include "user/ui/art.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/dialog.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <errno.h>
#include <signal.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wire = FeatherOS::Desktop::Wire;
using namespace FeatherOS::TasksApp;
namespace User = FeatherOS::User;
using FeatherOS::User::ProcessInfo;
using UITest::Driver;

namespace
{

class Processes final : public Source
{
public:
    bool Read(Sample* sample) override
    {
        ++reads;
        const uint64_t uptime = 10000 + reads * 1000;
        sample->time_milliseconds = uptime;
        sample->system.uptime_milliseconds = uptime;
        sample->system.cpus = 1;
        sample->system.busy_milliseconds[0] = reads * 100;
        sample->memory = {2048 * 1024, 1024 * 1024};
        for (const ProcessInfo& process : processes)
        {
            sample->processes.push_back(process);
        }
        return true;
    }

    static ProcessInfo Process(uint64_t pid, uint64_t user, const char* name)
    {
        ProcessInfo info = {};
        info.pid = pid;
        info.cpu_milliseconds = pid;
        info.start_milliseconds = 100 + pid;
        info.user = user;
        info.real_user = user;
        info.pages = 256;
        info.threads = 1;
        info.state = 'S';
        std::string(name).copy(info.name, sizeof(info.name) - 1);
        return info;
    }

    uint64_t reads = 0;
    std::vector<ProcessInfo> processes = {Process(1, 0, "init"), Process(7, 1000, "busy"),
                                          Process(8, 0, "daemon")};
};

constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyEscape = 1;

ssize_t Take(void* context, const void* bytes, size_t length)
{
    static_cast<std::string*>(context)->append(static_cast<const char*>(bytes), length);
    return static_cast<ssize_t>(length);
}

User::Init::Entry EntryOf(const char* name, User::Init::State state, uint8_t flags)
{
    User::Init::Entry entry;
    std::string(name).copy(entry.name, sizeof(entry.name) - 1);
    entry.state = state;
    entry.flags = flags;
    return entry;
}

class FakeLister final : public User::Init::Lister
{
public:
    void Begin(uint64_t now_ms) override
    {
        ++begins;
        began.push_back(now_ms);
    }

    User::Init::ListStatus Poll(uint64_t, std::vector<User::Init::Entry>* out) override
    {
        if (fail)
        {
            return User::Init::ListStatus::Failed;
        }
        *out = entries;
        return User::Init::ListStatus::Done;
    }

    void Cancel() override {}

    int begins = 0;
    bool fail = false;
    std::vector<uint64_t> began;
    std::vector<User::Init::Entry> entries = {
        EntryOf("init", User::Init::State::Running, User::Init::FlagCore),
        EntryOf("dhcp", User::Init::State::Running, User::Init::FlagEnabledAtBoot),
        EntryOf("echo", User::Init::State::Finished, User::Init::FlagEnabledAtBoot),
        EntryOf("httpd", User::Init::State::Disabled, 0)};
};

class FakeRunner final : public UI::AdminRunner
{
public:
    bool Start(const std::vector<std::string>& command,
               FeatherOS::Desktop::Session::PasswordFeed& feed) override
    {
        ++started;
        argv = command;
        feed.Send(Take, &sent);
        return true;
    }

    bool Finished(int* out_status, std::string* out_output) override
    {
        *out_status = status;
        *out_output = output;
        return true;
    }

    void Cancel() override {}

    std::vector<std::string> argv;
    std::string sent;
    int started = 0;
    int status = 0;
    std::string output;
};

bool HasLabel(UI::Widget* widget, std::string_view text)
{
    if (auto* label = dynamic_cast<UI::Label*>(widget);
        label != nullptr && label->Text().find(text) != std::string::npos)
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

class FakeSystem final : public System
{
public:
    uint64_t UserId() override
    {
        return 1000;
    }

    int Signal(uint64_t pid, int signal) override
    {
        sent.emplace_back(pid, signal);
        return fail;
    }

    bool Running(uint64_t pid, uint64_t start_ms) override
    {
        return alive && pid == 7 && start_ms == 107;
    }

    User::Init::Lister* Services() override
    {
        return has_lister ? &lister : nullptr;
    }

    UI::AdminRunner* Runner() override
    {
        return has_runner ? &runner : nullptr;
    }

    std::vector<std::pair<uint64_t, int>> sent;
    int fail = 0;
    bool alive = true;
    bool has_lister = true;
    bool has_runner = true;
    FakeLister lister;
    FakeRunner runner;
};

std::string Name(uint64_t user)
{
    return user == 0 ? "root" : "user";
}

class Rig
{
public:
    explicit Rig(bool with_runner = true) : host({600, 430}), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        system.has_runner = with_runner;
        view = std::make_unique<View>(window, source, Name, [] {}, &system);
        driver.now = 100;
        window.Frame(driver.now);
        driver.Advance(1000);
        window.Frame(driver.now);
    }

    void Pick(uint64_t pid)
    {
        UI::TableView& table = view->Table();
        for (size_t row = 0; row < table.RowCount(); ++row)
        {
            if (table.Cell(row, 1) == std::to_string(pid))
            {
                table.SetSelected(row);
            }
        }
        view->Choose(pid);
    }

    // Shows the Services tab and lets the list come back.
    void ShowServices()
    {
        view->Tabs().SetSelected(View::ServicesTab);
        // The sampler's timer brings the frame that asks for the list.
        driver.Advance(1000);
        window.Frame(driver.now);
        driver.Run(100, 50);
        window.Frame(driver.now);
        driver.Settle();
        driver.KeyFocus(true);
    }

    void Frames(uint64_t ms)
    {
        for (uint64_t done = 0; done < ms; done += 50)
        {
            driver.Advance(50);
            window.Frame(driver.now);
        }
    }

    UI::Widget* DialogButton(const char* text)
    {
        return window.OpenDialog() == nullptr ? nullptr
                                              : window.OpenDialog()->Find(UI::Role::Button, text);
    }

    static void Press(UI::Widget* button)
    {
        REQUIRE(button != nullptr);
        button->Perform(0, UI::Action::Press, 0, {});
    }

    Processes source;
    FakeSystem system;
    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    std::unique_ptr<View> view;
};

Row RowOf(uint64_t pid, uint64_t user)
{
    Row row = {};
    row.pid = pid;
    row.user_id = user;
    row.name = "x";
    return row;
}

} // namespace

TEST_CASE("tasks end T26: who may be ended", "[tasks]")
{
    const Row own = RowOf(7, 1000);
    CHECK(DecideEnd(&own, 1000).allowed);
    CHECK(DecideEnd(&own, 1000).reason.empty());
    CHECK_FALSE(DecideEnd(nullptr, 1000).allowed);
    CHECK_FALSE(DecideEnd(nullptr, 1000).reason.empty());
    const Row init = RowOf(1, 1000);
    CHECK_FALSE(DecideEnd(&init, 1000).allowed);
    CHECK_FALSE(DecideEnd(&init, 0).allowed);
    CHECK(DecideEnd(&init, 1000).reason == "The first process cannot be ended.");
    const Row other = RowOf(8, 0);
    CHECK_FALSE(DecideEnd(&other, 1000).allowed);
    CHECK(DecideEnd(&other, 1000).reason.find("Owned by") == 0);
    Row portal = RowOf(9, 1000);
    portal.file_portal = true;
    CHECK_FALSE(DecideEnd(&portal, 1000).allowed);
    CHECK(DecideEnd(&portal, 1000).reason == "Apps need this service to open and save files.");
}

TEST_CASE("tasks end T26: the question comes before any signal (I23)", "[tasks]")
{
    Rig rig;
    rig.Pick(7);
    UI::PushButton& end = rig.view->EndButton();
    REQUIRE(end.Enabled());
    Rig::Press(&end);
    CHECK(rig.window.DialogOpen());
    CHECK(rig.system.sent.empty());
    // Escape and Cancel send nothing either.
    rig.driver.Tap(1);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.system.sent.empty());
    Rig::Press(&end);
    Rig::Press(rig.DialogButton("Cancel"));
    CHECK(rig.system.sent.empty());
    rig.driver.Run(5000, 500);
    CHECK(rig.system.sent.empty());
}

TEST_CASE("tasks end T26: End Task signals the one selected process, then kills after 2 s",
          "[tasks]")
{
    Rig rig;
    rig.Pick(7);
    Rig::Press(&rig.view->EndButton());
    Rig::Press(rig.DialogButton("End Task"));
    REQUIRE(rig.system.sent.size() == 1);
    CHECK(rig.system.sent[0] == std::pair<uint64_t, int>{7, SIGTERM});
    CHECK(rig.view->NoteText() == Ending("busy"));
    rig.driver.Advance(1900);
    CHECK(rig.system.sent.size() == 1);
    rig.driver.Advance(100);
    REQUIRE(rig.system.sent.size() == 2);
    CHECK(rig.system.sent[1] == std::pair<uint64_t, int>{7, SIGKILL});
}

TEST_CASE("tasks end T26: a process that left is not killed", "[tasks]")
{
    Rig rig;
    rig.Pick(7);
    Rig::Press(&rig.view->EndButton());
    Rig::Press(rig.DialogButton("End Task"));
    rig.system.alive = false;
    rig.driver.Run(5000, 500);
    CHECK(rig.system.sent.size() == 1);
}

TEST_CASE("tasks end T26: a refused signal says so and stops there", "[tasks]")
{
    Rig rig;
    rig.Pick(7);
    Rig::Press(&rig.view->EndButton());
    rig.system.fail = EPERM;
    Rig::Press(rig.DialogButton("End Task"));
    CHECK(rig.view->NoteText() == SignalFailure("busy", EPERM));
    rig.driver.Run(5000, 500);
    CHECK(rig.system.sent.size() == 1);
    CHECK(SignalFailure("busy", ESRCH) != SignalFailure("busy", EPERM));
    CHECK(SignalFailure("busy", EIO).find("The disk stopped answering") != std::string::npos);
}

TEST_CASE("tasks end T26: init and rows of another user stay disabled, with the reason", "[tasks]")
{
    Rig rig;
    rig.Pick(1);
    CHECK_FALSE(rig.view->EndButton().Enabled());
    CHECK(rig.view->NoteText() == "The first process cannot be ended.");
    Rig::Press(&rig.view->EndButton());
    CHECK_FALSE(rig.window.DialogOpen());
    rig.Pick(8);
    CHECK_FALSE(rig.view->EndButton().Enabled());
    CHECK(rig.view->NoteText() == "Owned by root.");
    Rig::Press(&rig.view->EndButton());
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.system.sent.empty());
}

TEST_CASE("tasks end: the question names the app, and an app that hangs says so", "[tasks]")
{
    Rig rig;
    FeatherOS::TasksApp::Feed feed(*rig.view, [](const std::string& id)
                                   { return id == "notes" ? std::string("Notes") : id; });
    Wire::TaskApp body = {};
    body.process_low = 7;
    body.flags = Wire::ShellAppUnresponsive;
    std::string("notes").copy(body.app_id, sizeof(body.app_id) - 1);
    feed.OnTaskApp(3, body);
    rig.driver.Advance(1000);
    rig.window.Frame(rig.driver.now);
    UI::TableView& table = rig.view->Table();
    size_t found = table.RowCount();
    for (size_t row = 0; row < table.RowCount(); ++row)
    {
        if (table.Cell(row, 1) == "7")
        {
            found = row;
        }
    }
    REQUIRE(found < table.RowCount());
    CHECK(table.Cell(found, 0) == "Notes");
    CHECK(table.Cell(found, 5) == "Not responding");
    rig.Pick(7);
    Rig::Press(&rig.view->EndButton());
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == QuestionTitle("Notes"));
    feed.OnTaskAppGone(3);
    CHECK(table.Cell(found, 0) == "busy");
}

TEST_CASE("tasks services T6: the buttons for each kind of row, and never for a core row",
          "[tasks]")
{
    using State = FeatherOS::User::Init::State;
    const auto buttons = [](State state, bool core)
    {
        ServiceInfo info;
        info.name = "x";
        info.state = state;
        info.core = core;
        return ButtonsFor(&info);
    };
    const Buttons none = ButtonsFor(nullptr);
    CHECK_FALSE((none.start || none.stop || none.restart));
    CHECK(none.reason == "Select a service.");
    const Buttons running = buttons(State::Running, false);
    CHECK_FALSE(running.start);
    CHECK(running.stop);
    CHECK(running.restart);
    CHECK(running.reason.empty());
    for (const State state : {State::Stopped, State::Finished, State::Failed, State::Disabled})
    {
        const Buttons idle = buttons(state, false);
        CHECK(idle.start);
        CHECK_FALSE(idle.stop);
        CHECK_FALSE(idle.restart);
    }
    for (const State state :
         {State::Running, State::Stopped, State::Finished, State::Failed, State::Disabled})
    {
        const Buttons core = buttons(state, true);
        CHECK_FALSE((core.start || core.stop || core.restart));
        CHECK(core.reason == "Needed by the system.");
    }
}

TEST_CASE("tasks services T6: the list shows state words and at boot, and the view follows the row",
          "[tasks]")
{
    Rig rig;
    rig.ShowServices();
    UI::TableView& table = rig.view->ServicesTable();
    REQUIRE(table.RowCount() == 4);
    CHECK(table.ColumnTitle(1) == "State");
    CHECK(table.ColumnTitle(2) == "At boot");
    CHECK(table.Cell(0, 2) == "Needed by the system");
    CHECK(table.Cell(1, 1) == "Running");
    CHECK(table.Cell(1, 2) == "Yes");
    CHECK(table.Cell(2, 1) == "Ran at start");
    CHECK(table.Cell(3, 1) == "Off");
    CHECK(table.Cell(3, 2) == "No");

    rig.view->ChooseService("init");
    CHECK_FALSE((rig.view->StartButton().Enabled() || rig.view->StopButton().Enabled() ||
                 rig.view->RestartButton().Enabled()));
    CHECK(rig.view->ServicesReason() == "Needed by the system.");
    rig.view->ChooseService("dhcp");
    CHECK_FALSE(rig.view->StartButton().Enabled());
    CHECK(rig.view->StopButton().Enabled());
    CHECK(rig.view->RestartButton().Enabled());
    rig.view->ChooseService("httpd");
    CHECK(rig.view->StartButton().Enabled());
    CHECK_FALSE(rig.view->StopButton().Enabled());
}

TEST_CASE("tasks services T6: the selection stays on its name when the list changes", "[tasks]")
{
    Rig rig;
    rig.ShowServices();
    rig.view->ChooseService("dhcp");
    rig.system.lister.entries.insert(rig.system.lister.entries.begin(),
                                     EntryOf("aaa", FeatherOS::User::Init::State::Stopped, 0));
    rig.Frames(View::ServicesPeriodMs + 100);
    UI::TableView& table = rig.view->ServicesTable();
    REQUIRE(table.RowCount() == 5);
    REQUIRE(table.Selected() < table.RowCount());
    CHECK(table.Cell(table.Selected(), 0) == "dhcp");
    CHECK(rig.view->StopButton().Enabled());
}

TEST_CASE("tasks services T6: without a runner every button stays disabled and nothing starts",
          "[tasks]")
{
    Rig rig(false);
    rig.ShowServices();
    rig.view->ChooseService("dhcp");
    CHECK_FALSE((rig.view->StartButton().Enabled() || rig.view->StopButton().Enabled() ||
                 rig.view->RestartButton().Enabled()));
    Rig::Press(&rig.view->StopButton());
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.system.runner.started == 0);
}

TEST_CASE("tasks services T7: Stop asks, runs the exact command, then lists at once and at 2200 ms",
          "[tasks]")
{
    Rig rig;
    rig.ShowServices();
    rig.view->ChooseService("dhcp");
    const int before = rig.system.lister.begins;
    Rig::Press(&rig.view->StopButton());
    UI::DialogBox* box = rig.window.OpenDialog();
    REQUIRE(box != nullptr);
    CHECK(HasLabel(box, "Stop the service dhcp"));
    CHECK(rig.system.runner.started == 0);
    CHECK(rig.view->ServicesReason() == "Waiting for the administrator's answer.");
    CHECK_FALSE((rig.view->StartButton().Enabled() || rig.view->StopButton().Enabled() ||
                 rig.view->RestartButton().Enabled()));

    rig.driver.Type("feather");
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(100, 50);
    using Argv = std::vector<std::string>;
    CHECK(rig.system.runner.argv == Argv{"/system/sudo", "-S", "/system/service", "stop", "dhcp"});
    CHECK(rig.system.runner.sent == "feather\n");
    CHECK_FALSE(rig.window.DialogOpen());
    rig.window.Frame(rig.driver.now);
    CHECK(rig.system.lister.begins == before + 1);
    rig.driver.Run(100, 50);
    CHECK(rig.view->StopButton().Enabled());

    rig.Frames(2200);
    CHECK(rig.system.lister.begins == before + 2);
}

TEST_CASE("tasks services T7: a refused command shows Not changed and lists nothing", "[tasks]")
{
    Rig rig;
    rig.ShowServices();
    rig.view->ChooseService("dhcp");
    rig.system.runner.status = 1;
    rig.system.runner.output = "sudo: wrong password\n";
    const int before = rig.system.lister.begins;
    Rig::Press(&rig.view->StopButton());
    rig.driver.Type("wrong");
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(100, 50);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->Title() == "Not changed");
    CHECK(HasLabel(rig.window.OpenDialog(), "sudo: wrong password"));
    Rig::Press(rig.DialogButton("OK"));
    rig.Frames(2500);
    CHECK(rig.system.lister.begins == before);
    CHECK(rig.view->StopButton().Enabled());
}

TEST_CASE("tasks services T7: Cancel spawns nothing and frees the buttons", "[tasks]")
{
    Rig rig;
    rig.ShowServices();
    rig.view->ChooseService("dhcp");
    Rig::Press(&rig.view->StopButton());
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.system.runner.started == 0);
    CHECK(rig.view->StopButton().Enabled());
    CHECK(rig.view->ServicesReason().empty());
}

TEST_CASE("tasks services T8: a list that fails disables every button", "[tasks]")
{
    Rig rig;
    rig.ShowServices();
    rig.view->ChooseService("dhcp");
    REQUIRE(rig.view->StopButton().Enabled());
    rig.system.lister.fail = true;
    rig.Frames(View::ServicesPeriodMs + 100);
    CHECK_FALSE((rig.view->StartButton().Enabled() || rig.view->StopButton().Enabled() ||
                 rig.view->RestartButton().Enabled()));
    CHECK(rig.view->ServicesReason() == "init did not answer.");
    Rig::Press(&rig.view->StopButton());
    CHECK_FALSE(rig.window.DialogOpen());
    rig.system.lister.fail = false;
    rig.Frames(View::ServicesPeriodMs + 100);
    CHECK(rig.view->StopButton().Enabled());
}

TEST_CASE("tasks services T8: a hidden tab, or no frame, asks init nothing (I6)", "[tasks]")
{
    Rig rig;
    CHECK(rig.system.lister.begins == 0);
    rig.Frames(3 * View::ServicesPeriodMs);
    CHECK(rig.system.lister.begins == 0);
    rig.driver.Advance(3 * View::ServicesPeriodMs);
    CHECK(rig.system.lister.begins == 0);

    rig.ShowServices();
    CHECK(rig.system.lister.begins == 1);
    rig.view->Tabs().SetSelected(View::PerformanceTab);
    rig.Frames(3 * View::ServicesPeriodMs);
    CHECK(rig.system.lister.begins == 1);
    // Every 5 s while shown, and no frame means no list.
    rig.view->Tabs().SetSelected(View::ServicesTab);
    rig.driver.Advance(3 * View::ServicesPeriodMs);
    CHECK(rig.system.lister.begins == 1);
    rig.window.Frame(rig.driver.now);
    CHECK(rig.system.lister.begins == 2);
}

TEST_CASE("tasks services T8: with no lister the tab is empty and nothing is asked", "[tasks]")
{
    Rig rig;
    rig.system.has_lister = false;
    rig.ShowServices();
    CHECK(rig.view->ServicesTable().RowCount() == 0);
    CHECK(rig.system.lister.begins == 0);
    CHECK(rig.view->ServicesReason() == "Select a service.");
}

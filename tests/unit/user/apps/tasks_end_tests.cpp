#include <catch2/catch_test_macros.hpp>

#include "user/apps/tasks/end_task.h"
#include "user/apps/tasks/feed.h"
#include "user/apps/tasks/services.h"
#include "user/apps/tasks/view.h"
#include "user/ui/art.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <errno.h>
#include <signal.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
namespace Wire = FeatherOS::Desktop::Wire;
using namespace FeatherOS::TasksApp;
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

class FakeSystem final : public System
{
public:
    uint64_t UserId() override { return 1000; }

    int Signal(uint64_t pid, int signal) override
    {
        sent.emplace_back(pid, signal);
        return fail;
    }

    bool Running(uint64_t pid, uint64_t start_ms) override
    {
        return alive && pid == 7 && start_ms == 107;
    }

    bool ReadServices(std::vector<ServiceInfo>* services) override
    {
        *services = listed;
        return true;
    }

    std::vector<std::pair<uint64_t, int>> sent;
    int fail = 0;
    bool alive = true;
    std::vector<ServiceInfo> listed = {{"echo", "always, console", "Running"},
                                       {"sshd", "once", "Stopped"}};
};

std::string Name(uint64_t user)
{
    return user == 0 ? "root" : "user";
}

class Rig
{
public:
    Rig() : host({600, 430}), window(host), driver(host, window)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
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
    CHECK(SignalFailure("busy", EIO).find("error 5") != std::string::npos);
}

TEST_CASE("tasks end T26: init and rows of another user stay disabled, with the reason",
          "[tasks]")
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

TEST_CASE("tasks services: a read-only list, Restart disabled with its reason", "[tasks]")
{
    Rig rig;
    rig.view->Tabs().SetSelected(View::ServicesTab);
    rig.driver.Advance(1000);
    rig.window.Frame(rig.driver.now);
    UI::TableView& table = rig.view->ServicesTable();
    REQUIRE(table.RowCount() == 2);
    CHECK(table.Cell(0, 0) == "echo");
    CHECK(table.Cell(0, 2) == "Running");
    CHECK_FALSE(rig.view->RestartButton().Enabled());
    CHECK(rig.view->RestartReason().find("administrator's actions (not built)") !=
          std::string::npos);
    rig.system.listed.push_back({"extra", "once", "Ran at start"});
    rig.driver.Advance(View::ServicesPeriodMs);
    rig.window.Frame(rig.driver.now);
    CHECK(table.RowCount() == 3);
}

TEST_CASE("tasks services: the list comes from the init files and the running names", "[tasks]")
{
    const std::vector<std::string> running = {"dhcp", "echo"};
    const std::vector<ServiceInfo> services =
        ListServices("env PATH=/bin\nonce echo starting\nrespawn dhcp\nrespawn sshd\n",
                     "sshd\n", {"respawn extra\n"}, running);
    std::vector<std::string> lines;
    for (const ServiceInfo& service : services)
    {
        lines.push_back(service.name + "/" + service.state);
    }
    CHECK(lines == std::vector<std::string>{"echo/Running", "dhcp/Running", "extra/Stopped"});
}

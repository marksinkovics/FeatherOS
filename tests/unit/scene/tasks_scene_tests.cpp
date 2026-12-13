#include "scene/golden.h"
#include "scene/picture.h"
#include "scene/shell_fixture.h"

#include "user/apps/tasks/app.h"
#include "user/apps/tasks/system.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace
{

namespace UI = FeatherOS::UI;
namespace Tasks = FeatherOS::TasksApp;
using FeatherOS::Testing::ExpectTree;
using FeatherOS::Testing::Scene;
using FeatherOS::User::ProcessInfo;

constexpr int32_t Width = 800;
constexpr int32_t Height = 600;

class FakeSource final : public Tasks::Source
{
public:
    bool Read(Tasks::Sample* sample) override
    {
        ++reads;
        const uint64_t uptime = 10000 + reads * 1000;
        sample->time_milliseconds = uptime;
        sample->system.uptime_milliseconds = uptime;
        sample->system.cpus = 4;
        const uint64_t share[4] = {300, 120, 650, 40};
        for (uint64_t cpu = 0; cpu < 4; ++cpu)
        {
            const uint64_t wave = (reads * 37 * (cpu + 1)) % 200;
            sample->system.busy_milliseconds[cpu] = reads * share[cpu] + wave * reads / 4;
        }
        sample->memory = {4096 * 1024, 4096 * 1024 - (700 + reads * 20) * 1024};
        Tasks::DiskUsage disk;
        disk.name = "disk0";
        disk.sector_bytes = 512;
        disk.read_sectors = reads * (reads % 5) * 400;
        disk.written_sectors = reads * 120;
        sample->disks.push_back(disk);
        Tasks::InterfaceUsage interface;
        interface.name = "eth0";
        interface.up = true;
        interface.rx_bytes = reads * reads * 3000;
        interface.tx_bytes = reads * 900;
        sample->interfaces.push_back(interface);
        Add(sample, 1, "init", 'S', 4, 2, 0);
        Add(sample, 20, "compositor", 'R', 24, 380, 0);
        Add(sample, 31, "desktop", 'S', 16, 90, 1000);
        Add(sample, 44, "files", 'S', 12, 30, 1000);
        Add(sample, 52, "tasks", 'R', 6, 55, 1000);
        return true;
    }

    static void Add(Tasks::Sample* sample, uint64_t pid, const char* name, char state,
                    uint64_t megabytes, uint64_t cpu_per_read, uint64_t user)
    {
        ProcessInfo info = {};
        info.pid = pid;
        info.cpu_milliseconds = cpu_per_read * (sample->time_milliseconds / 1000 - 10);
        info.start_milliseconds = 200;
        info.user = user;
        info.real_user = user;
        info.pages = megabytes * 256;
        info.threads = 1;
        info.state = state;
        std::string(name).copy(info.name, sizeof(info.name) - 1);
        sample->processes.push_back(info);
    }

    uint64_t reads = 0;
};

class Lister final : public FeatherOS::User::Init::Lister
{
public:
    void Begin(uint64_t) override {}
    FeatherOS::User::Init::ListStatus Poll(uint64_t,
                                           std::vector<FeatherOS::User::Init::Entry>* out) override
    {
        namespace Init = FeatherOS::User::Init;
        const auto entry = [](const char* name, Init::State state, uint8_t flags)
        {
            Init::Entry made;
            std::string(name).copy(made.name, sizeof(made.name) - 1);
            made.state = state;
            made.flags = flags;
            return made;
        };
        *out = {entry("echo", Init::State::Finished, Init::FlagEnabledAtBoot),
                entry("dhcp", Init::State::Running, Init::FlagEnabledAtBoot),
                entry("shell", Init::State::Running, Init::FlagCore),
                entry("httpd", Init::State::Disabled, 0)};
        return Init::ListStatus::Done;
    }
    void Cancel() override {}
};

class FakeSystem final : public Tasks::System
{
public:
    uint64_t UserId() override { return 1000; }
    int Signal(uint64_t, int) override
    {
        ++signals;
        return 0;
    }
    bool Running(uint64_t, uint64_t) override { return false; }
    FeatherOS::User::Init::Lister* Services() override { return &lister; }
    UI::AdminRunner* Runner() override { return nullptr; }
    int signals = 0;
    Lister lister;
};

std::string Names(uint64_t user)
{
    return user == 0 ? "root" : "feather";
}

void Picture(Scene& scene, const Scene::Element& window, const char* name)
{
    const char* directory = std::getenv("FEATHEROS_PICTURE_OUT");
    if (directory != nullptr)
    {
        CHECK(FeatherOS::Testing::Screenshot(scene, window, std::string(directory) + "/" + name));
    }
}

} // namespace

TEST_CASE("harness: the task manager lists processes and graphs the system", "[harness][tasks]")
{
    FakeSource source;
    std::unique_ptr<Tasks::View> view;
    Scene scene(Width, Height);
    UI::Application& application = scene.Launch("tasks");
    application.SetStill(true);
    view = Tasks::Open(application, source, Names);
    REQUIRE(view != nullptr);
    REQUIRE(scene.WaitIdle());
    CHECK(source.reads >= 1);

    for (int second = 0; second < 12; ++second)
    {
        REQUIRE(scene.Advance(1000));
        REQUIRE(scene.WaitIdle());
    }
    const uint64_t reads = source.reads;
    CHECK(reads >= 12);
    CHECK(reads <= 14);

    const Scene::Element window = scene.Find("tasks");
    ExpectTree(window, "tasks_processes");
    Picture(scene, window, "processes.png");

    scene.Click(scene.Find("tasks/Tab:Performance"));
    REQUIRE(scene.WaitIdle());
    ExpectTree(scene.Find("tasks"), "tasks_performance");
    Picture(scene, scene.Find("tasks"), "performance.png");
}

TEST_CASE("harness: End Task asks before it signals, and Services lists the state",
          "[harness][tasks]")
{
    FakeSource source;
    FakeSystem system;
    std::unique_ptr<Tasks::View> view;
    Scene scene(Width, Height);
    UI::Application& application = scene.Launch("tasks");
    application.SetStill(true);
    view = Tasks::Open(application, source, Names, &system);
    REQUIRE(view != nullptr);
    REQUIRE(scene.WaitIdle());
    for (int second = 0; second < 3; ++second)
    {
        REQUIRE(scene.Advance(1000));
        REQUIRE(scene.WaitIdle());
    }
    scene.Click(scene.Find("tasks/Table:Processes/Row:files"));
    REQUIRE(scene.WaitIdle());
    scene.Click(scene.Find("tasks/Button:End Task"));
    REQUIRE(scene.WaitIdle());
    CHECK(system.signals == 0);
    ExpectTree(scene.Find("tasks"), "tasks_end_question");
    Picture(scene, scene.Find("tasks"), "end_question.png");
    scene.Click(scene.Find("tasks/Button:Cancel"));
    REQUIRE(scene.WaitIdle());
    CHECK(system.signals == 0);

    scene.Click(scene.Find("tasks/Tab:Services"));
    REQUIRE(scene.WaitIdle());
    ExpectTree(scene.Find("tasks"), "tasks_services");
    Picture(scene, scene.Find("tasks"), "services.png");
}

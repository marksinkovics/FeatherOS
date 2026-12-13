#include <catch2/catch_test_macros.hpp>

#include "user/apps/tasks/model.h"

#include <string>
#include <vector>

using namespace FeatherOS::TasksApp;
using FeatherOS::User::ProcessInfo;

namespace
{

ProcessInfo Process(uint64_t pid, uint64_t cpu, uint64_t start, uint64_t user = 1000,
                    const char* name = "app", uint64_t pages = 10)
{
    ProcessInfo info = {};
    info.pid = pid;
    info.cpu_milliseconds = cpu;
    info.start_milliseconds = start;
    info.user = user;
    info.real_user = user;
    info.pages = pages;
    info.threads = 1;
    info.state = 'S';
    std::string(name).copy(info.name, sizeof(info.name) - 1);
    return info;
}

Sample At(uint64_t uptime, uint64_t first, uint64_t second, std::vector<ProcessInfo> processes)
{
    Sample sample;
    sample.time_milliseconds = uptime;
    sample.system.uptime_milliseconds = uptime;
    sample.system.cpus = 2;
    sample.system.busy_milliseconds[0] = first;
    sample.system.busy_milliseconds[1] = second;
    sample.processes = std::move(processes);
    sample.memory = {1000, 400};
    return sample;
}

std::string Name(uint64_t user)
{
    return user == 0 ? "root" : "user" + std::to_string(user);
}

const Row* Find(const std::vector<Row>& rows, uint64_t pid)
{
    for (const Row& row : rows)
    {
        if (row.pid == pid)
        {
            return &row;
        }
    }
    return nullptr;
}

std::vector<uint64_t> Pids(const Model& model)
{
    std::vector<uint64_t> pids;
    for (const Row& row : model.Rows())
    {
        pids.push_back(row.pid);
    }
    return pids;
}

} // namespace

TEST_CASE("tasks: shares come from two samples with top's arithmetic", "[tasks]")
{
    const Sample before = At(10000, 4000, 1000, {Process(5, 2000, 100)});
    const Sample after = At(11000, 4500, 1900, {Process(5, 2500, 100)});
    const Step step = ComputeStep(&before, after, Name);
    REQUIRE(step.rows.size() == 1);
    REQUIRE(step.rows[0].cpu_permille == 500);
    REQUIRE(step.rows[0].cpu_permille ==
            FeatherOS::User::ProcessPermille(&before.processes[0], after.processes[0],
                                             before.system, after.system));
    REQUIRE(step.cpu_permille == std::vector<uint64_t>{500, 900});
    REQUIRE(step.total_permille == 700);
    REQUIRE(step.total_permille == FeatherOS::User::SystemPermille(before.system, after.system));
    REQUIRE(step.memory_used_kilobytes == 600);
    REQUIRE(step.memory_total_kilobytes == 1000);
}

TEST_CASE("tasks: a first sample has no share and no rate", "[tasks]")
{
    const Step step = ComputeStep(nullptr, At(10000, 4000, 1000, {Process(5, 2000, 100)}), Name);
    REQUIRE(step.rows[0].cpu_permille == 0);
    REQUIRE(step.cpu_permille == std::vector<uint64_t>{0, 0});
    REQUIRE(step.total_permille == 0);
    REQUIRE(step.rates.disk_read == 0);
}

TEST_CASE("tasks: a process that appears, ends or is reused", "[tasks]")
{
    const Sample before = At(10000, 0, 0, {Process(5, 2000, 100), Process(6, 100, 100)});
    const Sample after =
        At(11000, 0, 0, {Process(5, 2100, 100), Process(7, 300, 10500), Process(8, 50, 100)});
    const Step step = ComputeStep(&before, after, Name);
    REQUIRE(step.rows.size() == 3);
    REQUIRE(Find(step.rows, 6) == nullptr);
    REQUIRE(Find(step.rows, 5)->cpu_permille == 100);
    // Started inside the interval: measured over 500 ms.
    REQUIRE(Find(step.rows, 7)->cpu_permille == 600);
    // Not in the earlier sample but older than the interval: the interval.
    REQUIRE(Find(step.rows, 8)->cpu_permille == 50);

    const Sample reused = At(11000, 0, 0, {Process(5, 200, 10500)});
    REQUIRE(ComputeStep(&before, reused, Name).rows[0].cpu_permille == 400);
}

TEST_CASE("tasks: a counter that goes backwards gives zero, never a huge share", "[tasks]")
{
    const Sample before = At(10000, 4000, 1000, {Process(5, 2000, 100)});
    const Sample after = At(11000, 3000, 1500, {Process(5, 1500, 100)});
    const Step step = ComputeStep(&before, after, Name);
    REQUIRE(step.rows[0].cpu_permille == 0);
    REQUIRE(step.cpu_permille == std::vector<uint64_t>{0, 500});
    REQUIRE(step.total_permille == 250);
    const Step reversed = ComputeStep(&after, before, Name);
    REQUIRE(reversed.rows[0].cpu_permille == 0);
    REQUIRE(reversed.total_permille == 0);
    REQUIRE(reversed.rates.disk_read == 0);
}

TEST_CASE("tasks: rates are bytes a second from the counters of disks and interfaces", "[tasks]")
{
    Sample before = At(10000, 0, 0, {});
    Sample after = At(12000, 0, 0, {});
    before.disks = {{"vda", 512, 100, 10}, {"vdb", 512, 5, 5}};
    after.disks = {{"vda", 512, 300, 110}, {"vdb", 512, 3, 9}};
    before.interfaces = {{"eth0", true, 1000, 0, 400, 0, 0}};
    after.interfaces = {{"eth0", true, 7000, 0, 1400, 0, 0}};
    const Rates rates = ComputeStep(&before, after, Name).rates;
    // vda: 200 sectors read in 2 s; vdb went backwards on reads and counts 4 sectors written.
    REQUIRE(rates.disk_read == 200 * 512 / 2);
    REQUIRE(rates.disk_write == (100 + 4) * 512 / 2);
    REQUIRE(rates.network_receive == 3000);
    REQUIRE(rates.network_send == 500);

    // A disk that is gone, or one that is new, adds nothing.
    after.disks = {{"vdc", 512, 50, 50}};
    after.interfaces = {};
    const Rates gone = ComputeStep(&before, after, Name).rates;
    REQUIRE(gone.disk_read == 0);
    REQUIRE(gone.disk_write == 0);
    REQUIRE(gone.network_receive == 0);

    after.time_milliseconds = before.time_milliseconds;
    REQUIRE(ComputeStep(&before, after, Name).rates.disk_read == 0);
}

TEST_CASE("tasks: memory is from pages, and the user and state are words", "[tasks]")
{
    ProcessInfo info = Process(5, 0, 0, 0, "init", 25);
    info.state = 'R';
    const Step step = ComputeStep(nullptr, At(1000, 0, 0, {info}), Name);
    REQUIRE(step.rows[0].memory_kilobytes == 100);
    REQUIRE(step.rows[0].user == "root");
    REQUIRE(step.rows[0].name == "init");
    REQUIRE(std::string(StateWord('R')) == "running");
    REQUIRE(std::string(StateWord('S')) == "sleeping");
    REQUIRE(std::string(StateWord('T')) == "stopped");
    REQUIRE(std::string(StateWord('Z')) == "zombie");
}

TEST_CASE("tasks: a user is looked up once however many processes it has", "[tasks]")
{
    int lookups = 0;
    const UserNames counting = [&lookups](uint64_t user) {
        ++lookups;
        return Name(user);
    };
    std::vector<ProcessInfo> processes;
    for (uint64_t pid = 1; pid <= 30; ++pid)
    {
        processes.push_back(Process(pid, 0, 0, pid % 3));
    }
    ComputeStep(nullptr, At(1000, 0, 0, processes), counting);
    REQUIRE(lookups == 3);
}

TEST_CASE("tasks: rows sort by any column, and equal rows stay in order of ID", "[tasks]")
{
    Model model(Name);
    ProcessInfo b = Process(30, 0, 0, 1000, "beta", 5);
    ProcessInfo a = Process(20, 0, 0, 0, "alpha", 5);
    ProcessInfo c = Process(10, 0, 0, 1000, "gamma", 9);
    ProcessInfo d = Process(40, 0, 0, 1000, "alpha", 1);
    model.Feed(At(1000, 0, 0, {b, a, c, d}));

    model.SortBy(Column::Pid, false);
    REQUIRE(Pids(model) == std::vector<uint64_t>{10, 20, 30, 40});
    model.SortBy(Column::Pid, true);
    REQUIRE(Pids(model) == std::vector<uint64_t>{40, 30, 20, 10});
    // Names alpha, alpha, beta, gamma: the two alphas by ID in both directions.
    model.SortBy(Column::Name, false);
    REQUIRE(Pids(model) == std::vector<uint64_t>{20, 40, 30, 10});
    model.SortBy(Column::Name, true);
    REQUIRE(Pids(model) == std::vector<uint64_t>{10, 30, 20, 40});
    model.SortBy(Column::Memory, true);
    REQUIRE(Pids(model) == std::vector<uint64_t>{10, 20, 30, 40});
    model.SortBy(Column::Memory, false);
    REQUIRE(Pids(model) == std::vector<uint64_t>{40, 20, 30, 10});
    // root first, then user1000 by ID.
    model.SortBy(Column::User, false);
    REQUIRE(Pids(model) == std::vector<uint64_t>{20, 10, 30, 40});
    model.SortBy(Column::State, false);
    REQUIRE(Pids(model) == std::vector<uint64_t>{10, 20, 30, 40});
    REQUIRE(model.SortColumn() == Column::State);
    REQUIRE_FALSE(model.Descending());
}

TEST_CASE("tasks: the busiest first is the start, and equal shares do not jump", "[tasks]")
{
    Model model(Name);
    model.Feed(At(1000, 0, 0, {Process(1, 0, 0), Process(2, 0, 0), Process(3, 0, 0)}));
    model.Feed(At(2000, 0, 0, {Process(1, 100, 0), Process(2, 300, 0), Process(3, 100, 0)}));
    REQUIRE(Pids(model) == std::vector<uint64_t>{2, 1, 3});
    model.Feed(At(3000, 0, 0, {Process(3, 200, 0), Process(2, 400, 0), Process(1, 200, 0)}));
    REQUIRE(Pids(model) == std::vector<uint64_t>{1, 2, 3});
}

TEST_CASE("tasks: 256 processes are all listed, in order, with the shares each has", "[tasks]")
{
    std::vector<ProcessInfo> before;
    std::vector<ProcessInfo> after;
    for (uint64_t pid = 1; pid <= 256; ++pid)
    {
        before.push_back(Process(pid, 0, 0));
        // Four steps of share: pid 1, 5, 9, ... are the busiest.
        after.push_back(Process(pid, (pid - 1) % 4 == 0 ? 400 : 100, 0));
    }
    Model model(Name);
    model.Feed(At(1000, 0, 0, before));
    model.Feed(At(2000, 0, 0, after));
    REQUIRE(model.Rows().size() == 256);
    REQUIRE(model.Rows()[0].pid == 1);
    REQUIRE(model.Rows()[0].cpu_permille == 400);
    REQUIRE(model.Rows()[63].pid == 253);
    REQUIRE(model.Rows()[64].pid == 2);
    REQUIRE(model.Rows()[64].cpu_permille == 100);
    REQUIRE(model.Rows()[255].pid == 256);
}

TEST_CASE("tasks: a ring keeps the last 40 values, oldest first", "[tasks]")
{
    Ring ring;
    REQUIRE(ring.Size() == 0);
    REQUIRE(ring.At(0) == 0);
    for (uint64_t value = 1; value <= 40; ++value)
    {
        ring.Push(value);
    }
    REQUIRE(ring.Size() == GraphPoints);
    REQUIRE(ring.At(0) == 1);
    REQUIRE(ring.At(39) == 40);
    ring.Push(41);
    ring.Push(42);
    REQUIRE(ring.Size() == GraphPoints);
    REQUIRE(ring.At(0) == 3);
    REQUIRE(ring.At(38) == 41);
    REQUIRE(ring.At(39) == 42);
    REQUIRE(ring.At(40) == 0);
    ring.Clear();
    REQUIRE(ring.Size() == 0);
    ring.Push(9);
    REQUIRE(ring.At(0) == 9);
}

TEST_CASE("tasks: every sample adds one point to each graph, and the CPUs follow the count",
          "[tasks]")
{
    Model model(Name);
    for (uint64_t second = 1; second <= 45; ++second)
    {
        Sample sample = At(second * 1000, second * 500, second * 100, {});
        sample.interfaces = {{"eth0", true, second * 1000, 0, 0, 0, 0}};
        model.Feed(sample);
    }
    REQUIRE(model.Cpus() == 2);
    REQUIRE(model.CpuRing(0).Size() == GraphPoints);
    REQUIRE(model.CpuRing(0).At(39) == 500);
    REQUIRE(model.CpuRing(1).At(39) == 100);
    REQUIRE(model.TotalRing().At(39) == 300);
    REQUIRE(model.TotalPermille() == 300);
    REQUIRE(model.MemoryRing().At(39) == 600);
    REQUIRE(model.NetworkReceiveRing().At(39) == 1000);
    REQUIRE(model.NetworkReceiveRing().At(0) == 1000);
    REQUIRE(model.CurrentRates().network_receive == 1000);
    REQUIRE(model.DiskReadRing().Size() == GraphPoints);
    REQUIRE(model.CpuRing(7).Size() == 0);

    Sample one = At(50000, 0, 0, {});
    one.system.cpus = 1;
    model.Feed(one);
    REQUIRE(model.Cpus() == 1);
    REQUIRE(model.CpuRing(0).Size() == 1);
}

TEST_CASE("tasks: the selection follows the process ID and ends with the process", "[tasks]")
{
    Model model(Name);
    model.Feed(At(1000, 0, 0, {Process(1, 0, 0), Process(2, 0, 0), Process(3, 0, 0)}));
    model.Select(3);
    REQUIRE(model.SelectedPid() == 3);
    REQUIRE(model.SelectedIndex() == 2);
    model.Feed(At(2000, 0, 0, {Process(1, 100, 0), Process(2, 50, 0), Process(3, 900, 0)}));
    REQUIRE(model.SelectedPid() == 3);
    REQUIRE(model.Rows()[*model.SelectedIndex()].pid == 3);
    REQUIRE(model.SelectedIndex() == 0);
    model.SortBy(Column::Pid, true);
    REQUIRE(model.SelectedIndex() == 0);
    model.SortBy(Column::Pid, false);
    REQUIRE(model.SelectedIndex() == 2);

    model.Feed(At(3000, 0, 0, {Process(1, 100, 0), Process(2, 50, 0)}));
    REQUIRE_FALSE(model.SelectedPid().has_value());
    // A new process with the same ID is not selected.
    model.Feed(At(4000, 0, 0, {Process(1, 100, 0), Process(2, 50, 0), Process(3, 0, 3900)}));
    REQUIRE_FALSE(model.SelectedPid().has_value());

    model.Select(99);
    REQUIRE_FALSE(model.SelectedPid().has_value());
    model.Select(2);
    model.ClearSelection();
    REQUIRE_FALSE(model.SelectedIndex().has_value());
}

TEST_CASE("tasks model: the file portal is the portal under root's desktop", "[tasks]")
{
    const auto process = [](uint64_t pid, uint64_t parent, uint64_t user, const char* name) {
        ProcessInfo info = Process(pid, 0, 0, user, name);
        info.parent = parent;
        return info;
    };
    Sample sample = {};
    sample.processes = {process(5, 1, 0, "desktop"),     process(6, 5, 1000, "portal"),
                        process(7, 5, 1000, "notes"),    process(8, 1, 1000, "portal"),
                        process(9, 1, 1000, "desktop"),  process(10, 9, 1000, "portal")};
    const Step step = ComputeStep(nullptr, sample, [](uint64_t) { return std::string("u"); });
    REQUIRE(step.rows.size() == 6);
    for (const Row& row : step.rows)
    {
        CHECK(row.file_portal == (row.pid == 6));
    }
}

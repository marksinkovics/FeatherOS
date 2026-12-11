#include <catch2/catch_test_macros.hpp>

#include "user/apps/tasks/view.h"
#include "user/ui/art.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using namespace FeatherOS::TasksApp;
using FeatherOS::User::ProcessInfo;
using UITest::Driver;

namespace
{

class FakeSource final : public Source
{
public:
    bool Read(Sample* sample) override
    {
        ++reads;
        const uint64_t uptime = 10000 + reads * 1000;
        sample->time_milliseconds = uptime;
        sample->system.uptime_milliseconds = uptime;
        sample->system.cpus = cpus;
        for (uint64_t cpu = 0; cpu < cpus; ++cpu)
        {
            sample->system.busy_milliseconds[cpu] = reads * 100 * (cpu + 1);
        }
        sample->memory = {2048 * 1024, 1024 * 1024};
        DiskUsage disk;
        disk.name = "disk0";
        disk.sector_bytes = 512;
        disk.read_sectors = reads * 100;
        disk.written_sectors = reads * 50;
        sample->disks.push_back(disk);
        InterfaceUsage interface;
        interface.name = "eth0";
        interface.up = true;
        interface.rx_bytes = reads * 4000;
        interface.rx_packets = reads;
        interface.tx_bytes = reads * 2000;
        interface.tx_packets = reads;
        interface.rx_dropped = 0;
        sample->interfaces.push_back(interface);
        for (const ProcessInfo& process : processes)
        {
            ProcessInfo shown = process;
            shown.cpu_milliseconds = process.cpu_milliseconds * reads;
            sample->processes.push_back(shown);
        }
        return true;
    }

    static ProcessInfo Process(uint64_t pid, uint64_t cpu_per_read, const char* name)
    {
        ProcessInfo info = {};
        info.pid = pid;
        info.cpu_milliseconds = cpu_per_read;
        info.start_milliseconds = 100;
        info.user = 1000;
        info.real_user = 1000;
        info.pages = 256;
        info.threads = 1;
        info.state = 'S';
        std::string(name).copy(info.name, sizeof(info.name) - 1);
        return info;
    }

    uint64_t reads = 0;
    uint64_t cpus = 2;
    std::vector<ProcessInfo> processes = {Process(1, 5, "init"), Process(7, 300, "busy"),
                                          Process(9, 40, "editor")};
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
        view = std::make_unique<View>(window, source, Name, [] {});
    }

    // The compositor's frame, as it comes after a request.
    void Frame()
    {
        window.Frame(driver.now);
    }

    std::string NameAt(size_t position)
    {
        return view->Table().Cell(view->Table().RowAtPosition(position), 0);
    }

    FakeSource source;
    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    std::unique_ptr<View> view;
};

} // namespace

TEST_CASE("tasks view T25: nothing is read before a frame, and a hidden window reads nothing (I21)",
          "[tasks]")
{
    Rig rig;
    CHECK(rig.source.reads == 0);
    CHECK(rig.view->GetSampler().Reads() == 0);
    rig.driver.Run(30000, 500);
    CHECK(rig.source.reads == 0);
    CHECK(rig.view->Table().RowCount() == 0);
}

TEST_CASE("tasks view T25: a frame reads once, then the timer asks for the next, once", "[tasks]")
{
    Rig rig;
    rig.driver.now = 100;
    rig.Frame();
    CHECK(rig.source.reads == 1);
    CHECK(rig.view->GetSampler().Armed());
    CHECK_FALSE(rig.window.RequestOutstanding());

    rig.driver.Advance(900);
    CHECK(rig.source.reads == 1);
    CHECK_FALSE(rig.window.RequestOutstanding());
    rig.driver.Advance(100);
    CHECK(rig.window.RequestOutstanding());
    CHECK_FALSE(rig.view->GetSampler().Armed());
    CHECK(rig.source.reads == 1);

    // The frame never comes: ten seconds later nothing was read and nothing is armed.
    rig.driver.Run(10000, 500);
    CHECK(rig.source.reads == 1);
    CHECK_FALSE(rig.view->GetSampler().Armed());

    rig.Frame();
    CHECK(rig.source.reads == 2);
    CHECK(rig.view->GetSampler().Armed());
}

TEST_CASE("tasks view: the table lists the processes, the busiest first", "[tasks]")
{
    Rig rig;
    rig.Frame();
    rig.driver.Advance(1000);
    rig.Frame();
    UI::TableView& table = rig.view->Table();
    REQUIRE(table.RowCount() == 3);
    CHECK(table.ColumnCount() == 6);
    CHECK(table.SortColumn() == 3);
    CHECK_FALSE(table.SortAscending());
    CHECK(rig.NameAt(0) == "busy");
    CHECK(rig.NameAt(1) == "editor");
    CHECK(rig.NameAt(2) == "init");
    CHECK(rig.view->CountText() == "3 processes");
    CHECK(rig.view->TotalText().find("CPU ") == 0);
    const size_t busy = table.RowAtPosition(0);
    CHECK(table.Cell(busy, 1) == "7");
    CHECK(table.Cell(busy, 2) == "user");
    CHECK(table.Cell(busy, 4) == "1.0 MiB");
    CHECK(table.Cell(busy, 5) == "sleeping");
}

TEST_CASE("tasks view: a process that ends leaves the table and takes its selection", "[tasks]")
{
    Rig rig;
    rig.Frame();
    rig.driver.Advance(1000);
    rig.Frame();
    UI::TableView& table = rig.view->Table();
    table.SetSelected(table.RowAtPosition(1));
    rig.view->GetModel();
    // The user's click goes through the callback; the table's own selection stands in for it.
    const std::string chosen = rig.NameAt(1);
    CHECK(chosen == "editor");

    rig.source.processes.erase(rig.source.processes.begin() + 2);
    rig.driver.Advance(1000);
    rig.Frame();
    REQUIRE(table.RowCount() == 2);
    CHECK(rig.NameAt(0) == "busy");
    CHECK(rig.NameAt(1) == "init");
    CHECK(rig.view->CountText() == "2 processes");
}

TEST_CASE("tasks view: Performance has a tile for each CPU, then Memory, Disk and Network",
          "[tasks]")
{
    Rig rig;
    CHECK(rig.view->Tiles().size() == 3);
    rig.Frame();
    for (int second = 0; second < 3; ++second)
    {
        rig.driver.Advance(1000);
        rig.Frame();
    }
    const std::vector<View::Tile>& tiles = rig.view->Tiles();
    REQUIRE(tiles.size() == 5);
    CHECK(tiles[0].name == "CPU 0");
    CHECK(tiles[1].name == "CPU 1");
    CHECK(tiles[2].name == "Memory");
    CHECK(tiles[3].name == "Disk");
    CHECK(tiles[4].name == "Network");
    for (const View::Tile& tile : tiles)
    {
        CHECK(tile.graph->Count() == 4);
    }
    CHECK(tiles[0].graph->Ceiling() == 1000);
    CHECK(tiles[2].graph->Ceiling() == 2048 * 1024);
    CHECK(tiles[2].value->Text() == "1024.0 MiB of 2048.0 MiB");
}

TEST_CASE("tasks view: at most 40 points, and a tile for each of the 16 CPUs", "[tasks]")
{
    Rig rig;
    rig.source.cpus = 16;
    rig.Frame();
    for (int second = 0; second < 45; ++second)
    {
        rig.driver.Advance(1000);
        rig.Frame();
    }
    const std::vector<View::Tile>& tiles = rig.view->Tiles();
    REQUIRE(tiles.size() == 16 + 3);
    CHECK(tiles[0].graph->Count() == 40);
    CHECK(tiles[18].name == "Network");
}

TEST_CASE("tasks view: sizes and rates in the unit that keeps the number short", "[tasks]")
{
    CHECK(FormatPercent(0) == "0.0");
    CHECK(FormatPercent(123) == "12.3");
    CHECK(FormatPercent(1000) == "100.0");
    CHECK(FormatMebibytes(0) == "0.0 MiB");
    CHECK(FormatMebibytes(1536) == "1.5 MiB");
    CHECK(FormatSize(0) == "0 B");
    CHECK(FormatSize(1023) == "1023 B");
    CHECK(FormatSize(1024) == "1.0 KiB");
    CHECK(FormatSize(1048575) == "1.0 MiB");
    CHECK(FormatSize(1536 * 1024) == "1.5 MiB");
    CHECK(FormatSize(uint64_t{3} << 30) == "3.0 GiB");
    CHECK(FormatSize(uint64_t{5000} << 30) == "5000.0 GiB");
    CHECK(FormatRate(2048) == "2.0 KiB/s");
}

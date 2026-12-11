#include <catch2/catch_test_macros.hpp>

#include "kernel/network/ethernet.h"
#include "user/apps/tasks/samples.h"

#include <string>
#include <vector>

using namespace FeatherOS::TasksApp;

TEST_CASE("tasks: memory is read from the two lines it needs", "[tasks]")
{
    MemoryUsage memory = {};
    REQUIRE(ParseMemory("MemTotal:\t262144 kB\nMemFree:\t100000 kB\nKernelHeap:\t5 kB\n", &memory));
    REQUIRE(memory.total_kilobytes == 262144);
    REQUIRE(memory.free_kilobytes == 100000);
    REQUIRE_FALSE(ParseMemory("MemTotal:\t262144 kB\n", &memory));
    REQUIRE_FALSE(ParseMemory("MemTotal:\t262144\nMemFree:\t1 kB\n", &memory));
    REQUIRE_FALSE(ParseMemory("", &memory));
}

TEST_CASE("tasks: disk lines are read, and a line that does not read is left out", "[tasks]")
{
    std::vector<DiskUsage> disks;
    ParseDiskStats("vda 512 100 20\nbad line\nvdb 4096 7 8\nvdc 512 1\nvdd 512 1 2 3\n\n", &disks);
    REQUIRE(disks.size() == 2);
    REQUIRE(disks[0].name == "vda");
    REQUIRE(disks[0].sector_bytes == 512);
    REQUIRE(disks[0].read_sectors == 100);
    REQUIRE(disks[0].written_sectors == 20);
    REQUIRE(disks[1].name == "vdb");
    REQUIRE(disks[1].sector_bytes == 4096);
    ParseDiskStats("", &disks);
    REQUIRE(disks.empty());
}

TEST_CASE("tasks: at most 16 disks are kept", "[tasks]")
{
    std::string text;
    for (int index = 0; index < 20; ++index)
    {
        text += "d" + std::to_string(index) + " 512 1 1\n";
    }
    std::vector<DiskUsage> disks;
    ParseDiskStats(text.c_str(), &disks);
    REQUIRE(disks.size() == MaximumDisks);
    REQUIRE(disks.back().name == "d15");
}

TEST_CASE("tasks: an interface line is read back as the kernel writes it", "[tasks]")
{
    FeatherOS::Network::InterfaceCounters counters = {};
    counters.rx_bytes = 4000;
    counters.rx_packets = 40;
    counters.tx_bytes = 3000;
    counters.tx_packets = 30;
    counters.rx_dropped = 2;
    char line[128];
    REQUIRE(FeatherOS::Network::FormatInterfaceLine(line, sizeof(line), "eth0", true, counters));
    std::vector<InterfaceUsage> interfaces;
    ParseNetStat(line, &interfaces);
    REQUIRE(interfaces.size() == 1);
    REQUIRE(interfaces[0].name == "eth0");
    REQUIRE(interfaces[0].up);
    REQUIRE(interfaces[0].rx_bytes == 4000);
    REQUIRE(interfaces[0].rx_packets == 40);
    REQUIRE(interfaces[0].tx_bytes == 3000);
    REQUIRE(interfaces[0].tx_packets == 30);
    REQUIRE(interfaces[0].rx_dropped == 2);
    ParseNetStat("eth0 0 1 2 3 4\nlo 0 1 2 3 4 5 6\neth1 0 1 2 3 4 5\n", &interfaces);
    REQUIRE(interfaces.size() == 1);
    REQUIRE(interfaces[0].name == "eth1");
    REQUIRE_FALSE(interfaces[0].up);
}

#include <catch2/catch_test_macros.hpp>

#include "user/apps/settings/facts.h"

using namespace FeatherOS::SettingsApp;
namespace SP = FeatherOS::Desktop::SettingsPanes;

namespace
{

std::string ValueOf(const std::vector<InfoRow>& rows, const std::string& label)
{
    for (const InfoRow& row : rows)
    {
        if (row.label == label)
        {
            return row.value;
        }
    }
    return "<missing>";
}

} // namespace

TEST_CASE(
    "settings facts T18: a disk is a heading and its volumes show file system, size and mount",
    "[settings][facts]")
{
    Facts facts;
    facts.partitions = "vda    65536 512 virtio\n"
                       "vda1   16384 512 ext4\n"
                       "vda2   32768 512 fat16\n"
                       "vda3   1024 512 -\n"
                       "sda    4096 512 usb removable ro ejected\n";
    facts.mounts = "vda1 / ext4 rw 0 0\nvda2 /fat fat16 ro,noexec 0 0\ntmpfs /tmp tmpfs rw 0 0\n";
    const std::vector<InfoRow> rows = DiskRows(facts);
    REQUIRE(rows.size() == 5);
    CHECK(rows[0].heading);
    CHECK(rows[0].value == "virtio, 64.0 MiB");
    CHECK_FALSE(rows[1].heading);
    CHECK(ValueOf(rows, "vda1") == "ext4, 16.0 MiB, mounted on /, read-write");
    CHECK(ValueOf(rows, "vda2") == "fat16, 32.0 MiB, mounted on /fat, read only");
    CHECK(ValueOf(rows, "vda3") == "unknown file system, 1.0 MiB, not mounted");
    CHECK(ValueOf(rows, "sda") == "usb, 4.0 MiB, removable, read only, ejected");
    for (const InfoRow& row : rows)
    {
        CHECK(row.eject.empty());
    }
    facts.partitions = "sdb    4096 512 usb removable rw\nsdb1   1024 512 fat16\n";
    const std::vector<InfoRow> stick = DiskRows(facts);
    REQUIRE(stick.size() == 2);
    CHECK(stick[0].eject == "sdb");
    CHECK(stick[1].eject.empty());
}

TEST_CASE("settings facts M51.1: a removable volume offers Mount, or Unmount from /media only",
          "[settings][facts][removable]")
{
    Facts facts;
    facts.partitions = "vda    65536 512 virtio\nvda1   16384 512 ext4\n"
                       "sdb    4096 512 usb removable rw\nsdb1   1024 512 fat16\n"
                       "sdb2   1024 512 ext4\nsdb3   1024 512 ext2\nsdb4   1024 512 -\n"
                       "sdc    4096 512 usb removable rw ejected\nsdc1   1024 512 fat16\n";
    facts.mounts = "vda1 / ext4 rw 0 0\nsdb2 /media/sdb2 ext4 rw 0 0\nsdb3 /mnt ext2 rw 0 0\n";
    const std::vector<InfoRow> rows = DiskRows(facts);
    REQUIRE(rows.size() == 9);
    CHECK(rows[1].mount.empty());
    CHECK(rows[3].mount == "sdb1");
    CHECK(rows[4].unmount == "sdb2");
    CHECK(rows[4].mount.empty());
    // Mounted elsewhere by the administrator, no file system, an ejected disk: nothing.
    for (const size_t index : {size_t{5}, size_t{6}, size_t{8}})
    {
        CHECK(rows[index].mount.empty());
        CHECK(rows[index].unmount.empty());
    }
}

TEST_CASE("settings facts T18: no partitions text is not available, an empty list is none",
          "[settings][facts]")
{
    Facts facts;
    CHECK(ValueOf(DiskRows(facts), "Disks") == "Not available yet");
    facts.partitions = "\n";
    CHECK(ValueOf(DiskRows(facts), "Disks") == "None found");
    facts.partitions = "garbage\nvda x 512 virtio\n";
    CHECK(ValueOf(DiskRows(facts), "Disks") == "None found");
}

TEST_CASE(
    "settings facts T18: the network pane shows the state, the addresses and the name servers",
    "[settings][facts]")
{
    Facts facts;
    CHECK(ValueOf(NetworkRows(facts), "Ethernet") == "Not available yet");
    facts.network.known = true;
    CHECK(ValueOf(NetworkRows(facts), "Ethernet") == "Not connected");
    CHECK(ValueOf(NetworkRows(facts), "Addresses") == "None");
    facts.network.link_up = true;
    facts.network.addresses = {"10.0.2.15/24", "fe80::1"};
    facts.network.gateway = "10.0.2.2";
    facts.network.name_servers = {"10.0.2.3"};
    facts.network.mac = "52:54:00:12:34:56";
    const std::vector<InfoRow> rows = NetworkRows(facts);
    CHECK(ValueOf(rows, "Ethernet") == "Connected");
    CHECK(ValueOf(rows, "Addresses") == "10.0.2.15/24, fe80::1");
    CHECK(ValueOf(rows, "Gateway") == "10.0.2.2");
    CHECK(ValueOf(rows, "DNS") == "10.0.2.3");
    CHECK(ValueOf(rows, "MAC address") == "52:54:00:12:34:56");
}

TEST_CASE("settings facts T18: display and about take their facts, a missing one is not available",
          "[settings][facts]")
{
    Facts facts;
    CHECK(ValueOf(DisplayRows(facts), "Resolution") == "Not available yet");
    CHECK(ValueOf(DisplayRows(facts), "Night tint") == "Not available yet");
    CHECK(ValueOf(AboutRows(facts), "Processors") == "Not available yet");
    CHECK(ValueOf(AboutRows(facts), "Memory") == "Not available yet");
    CHECK(ValueOf(AboutRows(facts), "Root file system") == "Not available yet");
    facts.width = 1280;
    facts.height = 800;
    facts.scale = 1500;
    facts.architecture = "AArch64";
    facts.stat = "UptimeMs:\t9\nCpus:\t4\nCpu0BusyMs:\t1\n";
    facts.meminfo = "MemTotal:\t524288 kB\nMemFree:\t262144 kB\n";
    facts.mounts = "vda1 / ext4 rw 0 0\n";
    CHECK(ValueOf(DisplayRows(facts), "Resolution") == "1280 x 800");
    CHECK(ValueOf(DisplayRows(facts), "Interface scale") == "150%");
    const std::vector<InfoRow> about = AboutRows(facts);
    CHECK(ValueOf(about, "System") == "FeatherOS");
    CHECK(ValueOf(about, "Architecture") == "AArch64");
    CHECK(ValueOf(about, "Processors") == "4");
    CHECK(ValueOf(about, "Memory") == "512.0 MiB, 256.0 MiB free");
    CHECK(ValueOf(about, "Root file system") == "vda1, ext4");
    CHECK(ValueOf(about, "Display") == "1280 x 800");
}

TEST_CASE("settings facts: FactValue reads the number after the key", "[settings][facts]")
{
    uint64_t value = 0;
    CHECK(FactValue("A:\t1\nB:\t22 kB\n", "B", &value));
    CHECK(value == 22);
    CHECK_FALSE(FactValue("A:\t1\n", "B", &value));
    CHECK_FALSE(FactValue("A:\tx\n", "A", &value));
    CHECK_FALSE(FactValue("", "A", &value));
}

TEST_CASE("settings facts: Date & Time shows the zone, its abbreviation and its offset",
          "[settings][facts]")
{
    Facts facts;
    CHECK(ValueOf(DateTimeRows(facts), "Time zone") == "Not available yet");

    facts.zone_known = true;
    CHECK(ValueOf(DateTimeRows(facts), "Time zone") == "UTC");

    facts.zone = "Europe/Berlin";
    facts.zone_abbreviation = "CEST";
    facts.zone_offset = 7200;
    const std::vector<InfoRow> rows = DateTimeRows(facts);
    CHECK(ValueOf(rows, "Time zone") == "Europe/Berlin");
    CHECK(ValueOf(rows, "Abbreviation") == "CEST");
    CHECK(ValueOf(rows, "Offset") == "UTC+02:00");

    facts.zone_offset = -(3 * 3600 + 30 * 60);
    CHECK(ValueOf(DateTimeRows(facts), "Offset") == "UTC-03:30");
    facts.zone_offset = 5 * 3600 + 45 * 60;
    CHECK(ValueOf(InfoRows(FeatherOS::Desktop::SettingsPanes::Info::DateTime, facts), "Offset") ==
          "UTC+05:45");
}

TEST_CASE("settings facts: Users shows the person and the account type", "[settings][facts]")
{
    Facts facts;
    facts.passwd = "feather:x:1000:100:Feather Person:/home/feather:/bin/sh\n"
                   "anna:x:1001:1001::/home/anna:/bin/sh\n";
    facts.group = "admin:x:100:feather\n";
    facts.uid = 1000;
    CHECK(UsersRows(facts) == std::vector<InfoRow>{{"Name", "feather", false},
                                                   {"Full name", "Feather Person", false},
                                                   {"Account type", "Administrator", false}});
    facts.uid = 1001;
    const std::vector<InfoRow> standard = InfoRows(SP::Info::Users, facts);
    CHECK(standard == std::vector<InfoRow>{{"Name", "anna", false},
                                           {"Full name", "Not set", false},
                                           {"Account type", "Standard", false}});
    facts.uid = 4242;
    for (const InfoRow& row : UsersRows(facts))
    {
        CHECK(row.value == std::string(SP::NotAvailableYet));
    }
}

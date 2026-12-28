#include "user/hardware_report.h"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <string>

namespace Report = FeatherOS::User::HardwareReport;

TEST_CASE("only FAT16 partitions of writable USB disks may take a report",
          "[hardware report]")
{
    Report::Candidate found[Report::MaximumCandidates];
    const char* text = "vda    1024 512 virtio\n"
                       "vda1   512 512 fat16\n"
                       "nvme0n1 2048 512 nvme ro\n"
                       "nvme0n1p1 1024 512 fat16\n"
                       "sda    131072 512 usb removable rw\n"
                       "sda1   65536 512 fat32\n"
                       "sda2   32768 512 fat16\n"
                       "sdb    131072 512 usb removable ro\n"
                       "sdb1   32768 512 fat16\n"
                       "sdc    131072 512 usb removable rw ejected\n"
                       "sdc1   32768 512 fat16\n"
                       "sdd    131072 512 usb ro\n"
                       "sdd1   32768 512 fat16\n"
                       "sde    131072 512 usb ejected\n"
                       "sde1   32768 512 fat16\n"
                       "sdf    131072 512 sata\n"
                       "sdf1   32768 512 fat16\n"
                       "sdg    131072 512 usb\n"
                       "sdg1   65536 512 fat32\n"
                       "sdg2   32768 512 fat16\n";
    REQUIRE(Report::FindLogCandidates(text, found, Report::MaximumCandidates) == 2);
    CHECK(std::string(found[0].disk) == "sda");
    CHECK(std::string(found[0].partition) == "sda2");
    CHECK(found[0].removable);
    CHECK(std::string(found[1].disk) == "sdg");
    CHECK(std::string(found[1].partition) == "sdg2");
    CHECK_FALSE(found[1].removable);

    CHECK(Report::FindLogCandidates("", found, Report::MaximumCandidates) == 0);
    CHECK(Report::FindLogCandidates("sda2   32768 512 fat16\n", found,
                                    Report::MaximumCandidates) == 0);
    CHECK(Report::FindLogCandidates("sda 1 512 usb removable rw\nsdb2 1 512 fat16\n", found,
                                    Report::MaximumCandidates) == 0);
    CHECK(Report::FindLogCandidates("sda 1 512 usb removable rw\nsda2 1 512 fat16", found, 0) == 0);
}

TEST_CASE("a labelled partition before the log partition is not taken for a disk",
          "[hardware report]")
{
    Report::Candidate found[Report::MaximumCandidates];
    const char* text =
        "sda 179200 512 usb removable rw\nsda1 144384 512 fat32 FEATHEROS\nsda2 32768 512 fat16\n";
    REQUIRE(Report::FindLogCandidates(text, found, Report::MaximumCandidates) == 1);
    CHECK(std::string(found[0].disk) == "sda");
    CHECK(std::string(found[0].partition) == "sda2");
    CHECK(found[0].removable);
}

TEST_CASE("the saved line says ejected only for a disk it can eject", "[hardware report]")
{
    char line[160];
    Report::FormatSaved(line, sizeof(line), "logs/report-1.txt", {"sda", "sda2", true});
    CHECK(std::string(line) == "hwreport: saved logs/report-1.txt on sda2 and ejected sda");
    Report::FormatSaved(line, sizeof(line), "logs/report-999.txt",
                        {"sdaaaaaaaaaaaa", "sdaaaaaaaaaaaa2", false});
    CHECK(std::string(line) == "hwreport: saved logs/report-999.txt on sdaaaaaaaaaaaa2 and "
                               "unmounted it; sdaaaaaaaaaaaa is not removable, so it was not "
                               "ejected");
}

TEST_CASE("the report picks the kernel log's hardware lines", "[hardware report]")
{
    for (const char* line : {"KERN/I: Display: 1920x1080, console 240x67",
                             "KERN/I: Timer calibration: LAPIC timer from HPET",
                             "KERN/W: anything", "KERN/I: USB 1-1: high-speed"})
    {
        CHECK(Report::IsHardwareLine(line, std::strlen(line)));
    }
    const char* other = "KERN/I: PCI: 00:01.0 1234:1111 class 030000";
    CHECK_FALSE(Report::IsHardwareLine(other, std::strlen(other)));
}

TEST_CASE("the report's APIC and framebuffer lines come from the log", "[hardware report]")
{
    const char* plain = "KERN/I: Limine transferred control to the kernel\n";
    CHECK(std::string(Report::ApicSummary(plain)) == "xAPIC");
    CHECK(std::string(Report::FramebufferSummary(plain)) == "the bootloader's mapping");
    CHECK(std::string(Report::ApicSummary("")) == "unknown (the start of the log is gone)");
    CHECK(std::string(Report::FramebufferSummary("")) == "unknown (the start of the log is gone)");
    CHECK(std::string(Report::ApicSummary("Local APIC: x2APIC mode kept from the firmware")) ==
          "x2APIC, kept from the firmware");
    CHECK(std::string(Report::ApicSummary("Local APIC: x2APIC mode (apic=x2apic)")) ==
          "x2APIC, asked for by apic=x2apic");
    CHECK(std::string(Report::FramebufferSummary("Framebuffer: PAT write-combining window")) ==
          "mapped write-combining through the PAT");
}

namespace
{

void AddTable(std::string& data, const char* signature, unsigned length)
{
    std::string table(length, '\0');
    table.replace(0, 4, signature, 4);
    table[4] = static_cast<char>(length & 0xFF);
    table[5] = static_cast<char>((length >> 8) & 0xFF);
    data += table;
}

} // namespace

TEST_CASE("the ACPI tables become one file each", "[hardware report]")
{
    std::string data;
    AddTable(data, "XSDT", 52);
    AddTable(data, "FACP", 276);
    AddTable(data, "SSDT", 40);
    AddTable(data, "SSDT", 36);
    AddTable(data, "T?1a", 36);
    Report::TableFile files[Report::MaximumTableFiles];
    const auto* bytes = reinterpret_cast<const unsigned char*>(data.data());
    REQUIRE(Report::SplitTables(bytes, data.size(), files, Report::MaximumTableFiles) == 5);
    CHECK(std::string(files[0].name) == "xsdt.dat");
    CHECK(std::string(files[1].name) == "facp.dat");
    CHECK(files[1].offset == 52);
    CHECK(files[1].length == 276);
    CHECK(std::string(files[2].name) == "ssdt.dat");
    CHECK(std::string(files[3].name) == "ssdt2.dat");
    CHECK(std::string(files[4].name) == "t_1a.dat");
    CHECK(Report::SplitTables(bytes, data.size(), files, 2) == 2);
}

TEST_CASE("a broken ACPI table ends the split", "[hardware report]")
{
    std::string data;
    AddTable(data, "FACP", 40);
    AddTable(data, "SSDT", 20);
    AddTable(data, "DSDT", 40);
    Report::TableFile files[Report::MaximumTableFiles];
    const auto* bytes = reinterpret_cast<const unsigned char*>(data.data());
    CHECK(Report::SplitTables(bytes, data.size(), files, Report::MaximumTableFiles) == 1);
    CHECK(Report::SplitTables(bytes, 39, files, Report::MaximumTableFiles) == 0);

    std::string tail;
    AddTable(tail, "DSDT", 400);
    tail.resize(100);
    CHECK(Report::SplitTables(reinterpret_cast<const unsigned char*>(tail.data()), tail.size(),
                              files, Report::MaximumTableFiles) == 0);
}

TEST_CASE("a running dhcp client is found by name", "[hardware report]")
{
    const char* names[] = {"init", "dhcp", nullptr};
    CHECK(Report::NameListed(names, 3, "dhcp"));
    CHECK_FALSE(Report::NameListed(names, 3, "dhc"));
    CHECK_FALSE(Report::NameListed(names, 1, "dhcp"));
    CHECK_FALSE(Report::NameListed(names, 0, "dhcp"));
}

TEST_CASE("the fault excerpt keeps three lines around each fault and marks gaps",
          "[hardware report]")
{
    std::string log;
    for (int line = 1; line <= 20; ++line)
    {
        log += "line" + std::to_string(line) + "\n";
        if (line == 6)
        {
            log += "KERN/USERFAULT pc 0x1\n";
        }
        if (line == 8)
        {
            log += "init: x ended by signal 11\n";
        }
        if (line == 18)
        {
            log += "KERN/USERFAULT #00 0x2\n";
        }
    }
    char out[1024];
    const size_t length = Report::FaultExcerpt(log.c_str(), out, sizeof(out));
    REQUIRE(length == std::strlen(out));
    const std::string text(out);
    REQUIRE(text.starts_with("line4\nline5\nline6\nKERN/USERFAULT pc 0x1\nline7\nline8\n"));
    REQUIRE(text.find("--\n") != std::string::npos);
    REQUIRE(text.find("line11\n") != std::string::npos);
    REQUIRE(text.find("line12\n") == std::string::npos);
    REQUIRE(text.find("line16\n") != std::string::npos);
    REQUIRE(text.ends_with("KERN/USERFAULT #00 0x2\nline19\nline20\n"));
    REQUIRE(text.find("line15\n") == std::string::npos);

    REQUIRE(Report::FaultExcerpt("quiet\nlog\n", out, sizeof(out)) == 0);
    char tiny[40];
    const size_t cut = Report::FaultExcerpt(log.c_str(), tiny, sizeof(tiny));
    REQUIRE(cut < sizeof(tiny));
    REQUIRE(tiny[cut] == '\0');
    REQUIRE((cut == 0 || tiny[cut - 1] == '\n'));
}

TEST_CASE("the log tail starts at a line and /proc/crashes can say none", "[hardware report]")
{
    REQUIRE(std::string(Report::TailLines("a\nb\nc\n", 2)) == "b\nc\n");
    REQUIRE(std::string(Report::TailLines("a\nb\nc", 1)) == "c");
    REQUIRE(std::string(Report::TailLines("a\nb\n", 5)) == "a\nb\n");
    REQUIRE(Report::NoCrashes("crashes 0\n"));
    REQUIRE(!Report::NoCrashes("crashes 2\ncrash 2 pid 1 x\n"));
}

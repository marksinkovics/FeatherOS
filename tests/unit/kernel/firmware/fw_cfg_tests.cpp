#include <catch2/catch_test_macros.hpp>

#include "fake_fw_cfg.h"
#include "kernel/firmware/fw_cfg.h"
#include "kernel/memory/page_allocator.h"

#include <cstdint>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Firmware;
using FeatherOS::Testing::FakeFwCfg;
using FeatherOS::Testing::PhysicalMemory;

FakeFwCfg::File MakeFile(const std::string& name, uint16_t selector, size_t size = 28)
{
    return {name, selector, std::vector<uint8_t>(size, 0)};
}

std::vector<FakeFwCfg::File> Directory(size_t before)
{
    std::vector<FakeFwCfg::File> files;
    for (size_t index = 0; index < before; ++index)
    {
        files.push_back(MakeFile("etc/file" + std::to_string(index),
                                 static_cast<uint16_t>(0x20 + index), 4));
    }
    return files;
}

} // namespace

TEST_CASE("T1 fw_cfg: Probe accepts a device with the signature and the DMA bit", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    FwCfg fw_cfg(device);
    CHECK(fw_cfg.Probe() == FwCfgStatus::Ok);

    // Little-endian: bit 1 is in the first byte; a big-endian reading would look at the last.
    device.features = 2;
    CHECK(fw_cfg.Probe() == FwCfgStatus::Ok);
    device.features = 0x0103;
    CHECK(fw_cfg.Probe() == FwCfgStatus::Ok);
}

TEST_CASE("T1 fw_cfg: Probe refuses a missing signature and a missing DMA bit", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    FwCfg fw_cfg(device);

    for (const char* signature : {"", "QEM", "QEMX", "XQEM", "qemu"})
    {
        device.signature = signature;
        CHECK(fw_cfg.Probe() == FwCfgStatus::NoDevice);
    }
    device.signature = "QEMU";

    for (const uint32_t features : {0U, 1U, 0x02000000U, 0x00020000U, 0xFFFFFFFDU})
    {
        device.features = features;
        CHECK(fw_cfg.Probe() == FwCfgStatus::NoDma);
    }
}

TEST_CASE("T1 fw_cfg: nothing but Probe runs before the device is known to have DMA", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    device.files.push_back(MakeFile("etc/ramfb", 0x25));
    FwCfg fw_cfg(device);
    FwCfgFile file = {};
    const auto staging = memory.Allocate(FeatherOS::Memory::PageSize);

    CHECK(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::NoDevice);
    CHECK(fw_cfg.Write({28, 0x25}, staging, 28) == FwCfgStatus::NoDma);

    device.features = 1;
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::NoDma);
    CHECK(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::NoDevice);
    CHECK(fw_cfg.Write({28, 0x25}, staging, 28) == FwCfgStatus::NoDma);

    device.signature = "XXXX";
    device.features = 3;
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::NoDevice);
    CHECK(fw_cfg.Write({28, 0x25}, staging, 28) == FwCfgStatus::NoDma);

    // The fake fails the test on any DMA register access made without the feature bit seen.
    CHECK(device.dma.empty());

    device.signature = "QEMU";
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
    CHECK(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
}

TEST_CASE("T1 fw_cfg: the directory is read big-endian", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    // Every byte of the size and of the selector differs and is not zero.
    device.files.push_back(MakeFile("etc/first", 0xA1B2, 4));
    device.files.back().announced_size = 0xA1B2C3D4;
    device.files.push_back(MakeFile("etc/second", 0x5C6D, 4));
    device.files.back().announced_size = 0x1E2F3A4B;
    FwCfg fw_cfg(device);
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);

    FwCfgFile file = {};
    REQUIRE(fw_cfg.Find("etc/first", &file) == FwCfgStatus::Ok);
    CHECK(file.size == 0xA1B2C3D4);
    CHECK(file.selector == 0xA1B2);
    REQUIRE(fw_cfg.Find("etc/second", &file) == FwCfgStatus::Ok);
    CHECK(file.size == 0x1E2F3A4B);
    CHECK(file.selector == 0x5C6D);
}

TEST_CASE("T2 fw_cfg: Find returns the first, a middle and the last file, and a missing one",
          "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    device.files = Directory(10);
    device.files[0].name = "first";
    device.files[4].name = "middle";
    device.files[9].name = "last";
    FwCfg fw_cfg(device);
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);

    FwCfgFile file = {99, 99};
    REQUIRE(fw_cfg.Find("first", &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x20);
    CHECK(file.size == 4);
    REQUIRE(fw_cfg.Find("middle", &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x24);
    REQUIRE(fw_cfg.Find("last", &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x29);

    file = {99, 99};
    CHECK(fw_cfg.Find("absent", &file) == FwCfgStatus::NotFound);
    CHECK(file.size == 99);
    CHECK(file.selector == 99);
    CHECK(fw_cfg.Find("", &file) == FwCfgStatus::NotFound);
}

TEST_CASE("T2 fw_cfg: a name that is a prefix of another is not the other", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    device.files.push_back(MakeFile("etc/ramfb2", 0x21));
    device.files.push_back(MakeFile("etc/ram", 0x22));
    device.files.push_back(MakeFile("etc/ramfb", 0x23));
    FwCfg fw_cfg(device);
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);

    FwCfgFile file = {};
    REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x23);
    REQUIRE(fw_cfg.Find("etc/ram", &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x22);
    CHECK(fw_cfg.Find("etc/ramf", &file) == FwCfgStatus::NotFound);
    CHECK(fw_cfg.Find("etc/ramfb22", &file) == FwCfgStatus::NotFound);
}

TEST_CASE("T2 fw_cfg: names are compared over 56 bytes and never past the entry", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    const std::string filled(55, 'a');
    const std::string unterminated(56, 'b');
    device.files.push_back(MakeFile(unterminated, 0x21));
    device.files.push_back(MakeFile(filled, 0x22));
    device.files.push_back(MakeFile("etc/ramfb", 0x23));
    FwCfg fw_cfg(device);
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);

    FwCfgFile file = {};
    // The entry that fills all 56 bytes has no NUL: it never matches, even for the same text
    // or for a longer name that starts like it, and the next entries are still found.
    CHECK(fw_cfg.Find(unterminated.c_str(), &file) == FwCfgStatus::NotFound);
    CHECK(fw_cfg.Find((unterminated + "c").c_str(), &file) == FwCfgStatus::NotFound);
    CHECK(fw_cfg.Find((unterminated + std::string(40, 'c')).c_str(), &file) ==
          FwCfgStatus::NotFound);
    REQUIRE(fw_cfg.Find(filled.c_str(), &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x22);
    REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x23);
    CHECK(fw_cfg.Find((filled + "a").c_str(), &file) == FwCfgStatus::NotFound);
}

TEST_CASE("T2 fw_cfg: the directory count is capped at 1024", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    FwCfg fw_cfg(device);

    SECTION("a count of 0 reads only the count")
    {
        device.files.clear();
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        const uint64_t before = device.data_reads;
        FwCfgFile file = {};
        CHECK(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::NotFound);
        CHECK(device.data_reads - before == 4);
    }

    SECTION("1024 files are searched to the last")
    {
        device.files = Directory(1023);
        device.files.push_back(MakeFile("etc/ramfb", 0x25));
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        FwCfgFile file = {};
        REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
        CHECK(file.selector == 0x25);
    }

    SECTION("1025 files are refused whole, even with the name in them")
    {
        device.files = Directory(1024);
        device.files.push_back(MakeFile("etc/ramfb", 0x25));
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        const uint64_t before = device.data_reads;
        FwCfgFile file = {};
        CHECK(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::NotFound);
        CHECK(device.data_reads - before == 4);
    }

    SECTION("a count of 0xFFFFFFFF reads only the count")
    {
        device.files.push_back(MakeFile("etc/ramfb", 0x25));
        device.directory_count = 0xFFFFFFFF;
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        const uint64_t before = device.data_reads;
        FwCfgFile file = {};
        CHECK(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::NotFound);
        CHECK(device.data_reads - before == 4);
    }

    SECTION("a count above the entries is read to the cap at most")
    {
        device.files.push_back(MakeFile("etc/other", 0x25));
        device.directory_count = 1024;
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        const uint64_t before = device.data_reads;
        FwCfgFile file = {};
        CHECK(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::NotFound);
        CHECK(device.data_reads - before == 4 + 1024 * 64);
    }
}

TEST_CASE("T2 fw_cfg: a selector below 0x20 is not a file", "[fw_cfg]")
{
    PhysicalMemory memory;
    FakeFwCfg device(memory);
    device.files.push_back(MakeFile("etc/low", 0x00));
    device.files.push_back(MakeFile("etc/edge", 0x1F));
    device.files.push_back(MakeFile("etc/first", 0x20));
    FwCfg fw_cfg(device);
    REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);

    FwCfgFile file = {};
    CHECK(fw_cfg.Find("etc/low", &file) == FwCfgStatus::NotFound);
    CHECK(fw_cfg.Find("etc/edge", &file) == FwCfgStatus::NotFound);
    REQUIRE(fw_cfg.Find("etc/first", &file) == FwCfgStatus::Ok);
    CHECK(file.selector == 0x20);
}

namespace
{

struct WriteRig
{
    PhysicalMemory memory;
    FakeFwCfg device{memory};
    FwCfg fw_cfg{device};
    FeatherOS::Memory::Dma::Buffer staging = memory.Allocate(FeatherOS::Memory::PageSize);
    FwCfgFile file = {};

    WriteRig()
    {
        device.files.push_back(MakeFile("etc/ramfb", 0x25));
        REQUIRE(fw_cfg.Probe() == FwCfgStatus::Ok);
        REQUIRE(fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);
        for (uint32_t index = 0; index < 28; ++index)
        {
            staging.address[StagingPayload + index] = static_cast<uint8_t>(0xC0 + index);
        }
    }
};

} // namespace

TEST_CASE("T3 fw_cfg: Write stores the exact descriptor and the payload before the DMA register",
          "[fw_cfg]")
{
    WriteRig rig;
    REQUIRE(rig.fw_cfg.Write(rig.file, rig.staging, 28) == FwCfgStatus::Ok);

    REQUIRE(rig.device.dma.size() == 1);
    const auto& record = rig.device.dma[0];
    CHECK(record.descriptor_physical == rig.staging.physical);

    const uint64_t payload = rig.staging.physical + StagingPayload;
    const uint8_t expected[16] = {
        0x00, 0x25, 0x00, 0x18,  // selector << 16, select | write, all big-endian
        0x00, 0x00, 0x00, 0x1C,  // length
        static_cast<uint8_t>(payload >> 56), static_cast<uint8_t>(payload >> 48),
        static_cast<uint8_t>(payload >> 40), static_cast<uint8_t>(payload >> 32),
        static_cast<uint8_t>(payload >> 24), static_cast<uint8_t>(payload >> 16),
        static_cast<uint8_t>(payload >> 8),  static_cast<uint8_t>(payload),
    };
    for (int index = 0; index < 16; ++index)
    {
        INFO("descriptor byte " << index);
        CHECK(record.descriptor[index] == expected[index]);
    }

    // What the device read at StartDma, not what is in memory afterwards.
    REQUIRE(record.payload.size() == 28);
    for (uint32_t index = 0; index < 28; ++index)
    {
        INFO("payload byte " << index);
        CHECK(record.payload[index] == 0xC0 + index);
        CHECK(rig.device.files[0].content[index] == 0xC0 + index);
    }
}

TEST_CASE("T3 fw_cfg: one transfer carries the whole length", "[fw_cfg]")
{
    WriteRig rig;
    rig.device.files[0].content.resize(40);
    FwCfgFile file = {};
    REQUIRE(rig.fw_cfg.Find("etc/ramfb", &file) == FwCfgStatus::Ok);

    REQUIRE(rig.fw_cfg.Write(file, rig.staging, 20) == FwCfgStatus::Ok);
    REQUIRE(rig.device.dma.size() == 1);
    CHECK(rig.device.dma[0].length == 20);
    CHECK(rig.device.dma[0].descriptor[7] == 20);
    CHECK(rig.device.dma[0].payload.size() == 20);
}

TEST_CASE("T3 fw_cfg: Write refuses what it cannot send, without touching the DMA register",
          "[fw_cfg]")
{
    WriteRig rig;

    CHECK(rig.fw_cfg.Write(rig.file, rig.staging, 0) == FwCfgStatus::Refused);
    CHECK(rig.fw_cfg.Write(rig.file, rig.staging, 29) == FwCfgStatus::Refused);
    CHECK(rig.fw_cfg.Write({28, 0x1F}, rig.staging, 28) == FwCfgStatus::Refused);
    CHECK(rig.fw_cfg.Write({28, 0}, rig.staging, 28) == FwCfgStatus::Refused);

    auto small = rig.staging;
    small.size = StagingPayload + 27;
    CHECK(rig.fw_cfg.Write(rig.file, small, 28) == FwCfgStatus::Refused);
    small.size = StagingPayload + 28;
    CHECK(rig.fw_cfg.Write(rig.file, small, 28) == FwCfgStatus::Ok);

    auto missing = rig.staging;
    missing.address = nullptr;
    CHECK(rig.fw_cfg.Write(rig.file, missing, 28) == FwCfgStatus::Refused);
    auto high = rig.staging;
    high.physical = UINT64_MAX - 8;
    CHECK(rig.fw_cfg.Write(rig.file, high, 28) == FwCfgStatus::Refused);

    CHECK(rig.device.dma.size() == 1);
}

TEST_CASE("T3 fw_cfg: a device that sets the error bit is a refusal", "[fw_cfg]")
{
    WriteRig rig;
    rig.device.dma_mode = FakeFwCfg::DmaMode::Error;
    CHECK(rig.fw_cfg.Write(rig.file, rig.staging, 28) == FwCfgStatus::Refused);
    CHECK(rig.device.dma.size() == 1);

    // QEMU leaves control at 1 for a file it does not take.
    rig.device.dma_mode = FakeFwCfg::DmaMode::Complete;
    CHECK(rig.fw_cfg.Write({28, 0x30}, rig.staging, 28) == FwCfgStatus::Refused);
}

TEST_CASE("T3 fw_cfg: a transfer that never completes times out", "[fw_cfg]")
{
    WriteRig rig;
    rig.device.dma_mode = FakeFwCfg::DmaMode::Hang;
    CHECK(rig.fw_cfg.Write(rig.file, rig.staging, 28) == FwCfgStatus::TimedOut);
    CHECK(rig.device.dma.size() == 1);
}

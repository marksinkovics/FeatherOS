#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/acpi_wake.h"

#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace
{

namespace Acpi = FeatherOS::Arch::X86_64::Acpi;

struct PortWrite
{
    uint16_t port;
    uint16_t value;
    uint8_t width;

    bool operator==(const PortWrite&) const = default;
};

class RecordingPorts final : public Acpi::WakePorts
{
public:
    void Write8(uint16_t port, uint8_t value) override
    {
        writes.push_back({port, value, 1});
    }

    void Write16(uint16_t port, uint16_t value) override
    {
        writes.push_back({port, value, 2});
    }

    uint16_t Read16(uint16_t port) override
    {
        const auto found = status.find(port);
        return found == status.end() ? 0 : found->second;
    }

    std::map<uint16_t, uint16_t> status;
    std::vector<PortWrite> writes;
};

void PutWord(std::array<uint8_t, 116>& fadt, uint32_t offset, uint32_t value)
{
    for (uint32_t index = 0; index < 4; ++index)
    {
        fadt[offset + index] = static_cast<uint8_t>(value >> (8 * index));
    }
}

bool Absent(const Acpi::EventBlock& block)
{
    return block.status == 0 && block.enable == 0 && block.bytes == 0;
}

TEST_CASE("acpi wake: an event block is split into status and enable halves", "[x86][acpi]")
{
    const Acpi::EventBlock block = Acpi::SplitEventBlock(0x1800, 4);
    REQUIRE(block.status == 0x1800);
    REQUIRE(block.enable == 0x1802);
    REQUIRE(block.bytes == 2);
    REQUIRE(Acpi::SplitEventBlock(0xFFFE, 2).enable == 0xFFFF);
}

TEST_CASE("acpi wake: an absent block or one outside port space is empty", "[x86][acpi]")
{
    REQUIRE(Absent(Acpi::SplitEventBlock(0, 4)));
    REQUIRE(Absent(Acpi::SplitEventBlock(0x1800, 0)));
    REQUIRE(Absent(Acpi::SplitEventBlock(0x1800, 1)));
    REQUIRE(Absent(Acpi::SplitEventBlock(0x10000, 4)));
    REQUIRE(Absent(Acpi::SplitEventBlock(0xFFFE, 4)));
    REQUIRE(Absent(Acpi::SplitEventBlock(0xFFFFFFFFU, 4)));
}

TEST_CASE("acpi wake: the blocks are read from their FADT fields", "[x86][acpi]")
{
    std::array<uint8_t, 116> fadt{};
    PutWord(fadt, 56, 0x1800);
    PutWord(fadt, 60, 0x1900);
    PutWord(fadt, 80, 0x1880);
    PutWord(fadt, 84, 0x18C0);
    fadt[88] = 4;
    fadt[92] = 32;
    fadt[93] = 8;
    const Acpi::WakeBlocks blocks = Acpi::ReadWakeBlocks(fadt.data(), fadt.size());
    REQUIRE(blocks.pm1a.status == 0x1800);
    REQUIRE(blocks.pm1a.enable == 0x1802);
    REQUIRE(blocks.pm1b.status == 0x1900);
    REQUIRE(blocks.pm1b.bytes == 2);
    REQUIRE(blocks.gpe0.status == 0x1880);
    REQUIRE(blocks.gpe0.enable == 0x1890);
    REQUIRE(blocks.gpe0.bytes == 16);
    REQUIRE(blocks.gpe1.status == 0x18C0);
    REQUIRE(blocks.gpe1.bytes == 4);

    REQUIRE(Acpi::ReadWakeBlocks(fadt.data(), 94).gpe1.bytes == 4);
    const Acpi::WakeBlocks short_table = Acpi::ReadWakeBlocks(fadt.data(), 93);
    REQUIRE(Absent(short_table.pm1a));
    REQUIRE(Absent(short_table.gpe0));
}

TEST_CASE("acpi wake: every event is disabled before any status is cleared", "[x86][acpi]")
{
    const Acpi::WakeBlocks blocks = {Acpi::SplitEventBlock(0x1800, 4), {},
                                     Acpi::SplitEventBlock(0x1880, 4),
                                     Acpi::SplitEventBlock(0x18C0, 2)};
    RecordingPorts ports;
    Acpi::QuietWakeEvents(blocks, ports);
    REQUIRE(ports.writes == std::vector<PortWrite>{{0x1882, 0, 1},
                                                   {0x1883, 0, 1},
                                                   {0x18C1, 0, 1},
                                                   {0x1802, 0x4000, 2},
                                                   {0x1880, 0xFF, 1},
                                                   {0x1881, 0xFF, 1},
                                                   {0x18C0, 0xFF, 1},
                                                   {0x1800, 0xC731, 2}});
}

TEST_CASE("acpi wake: no blocks, no port writes", "[x86][acpi]")
{
    RecordingPorts ports;
    Acpi::QuietWakeEvents({}, ports);
    REQUIRE(ports.writes.empty());
}

TEST_CASE("acpi wake: the power button is the one event left enabled", "[x86][acpi]")
{
    const Acpi::WakeBlocks blocks = {Acpi::SplitEventBlock(0x1800, 4), {}, {}, {}};
    RecordingPorts ports;
    Acpi::EnablePowerButtonOnly(blocks, ports);
    REQUIRE(ports.writes == std::vector<PortWrite>{{0x1802, 0x4000, 2},
                                                   {0x1800, 0xC731, 2},
                                                   {0x1802, 0x4100, 2}});
}

TEST_CASE("acpi wake: a press is taken once and only its status bits are cleared", "[x86][acpi]")
{
    const Acpi::WakeBlocks blocks = {Acpi::SplitEventBlock(0x1800, 4), {}, {}, {}};
    RecordingPorts ports;
    ports.status[0x1800] = 0x8100 | 0x0002;
    REQUIRE(Acpi::TakePowerButton(blocks, ports));
    REQUIRE(ports.writes == std::vector<PortWrite>{{0x1800, 0x8100, 2}});

    ports.writes.clear();
    ports.status[0x1800] = 0x0001;
    REQUIRE_FALSE(Acpi::TakePowerButton(blocks, ports));
    REQUIRE(ports.writes == std::vector<PortWrite>{{0x1800, 0x0001, 2}});

    ports.writes.clear();
    ports.status[0x1800] = 0;
    REQUIRE_FALSE(Acpi::TakePowerButton(blocks, ports));
    REQUIRE(ports.writes.empty());
}

TEST_CASE("acpi wake: a control-method power button is reported", "[x86][acpi]")
{
    std::array<uint8_t, 116> fadt{};
    REQUIRE_FALSE(Acpi::PowerButtonIsControlMethod(fadt.data(), fadt.size()));
    PutWord(fadt, 112, 1U << 4);
    REQUIRE(Acpi::PowerButtonIsControlMethod(fadt.data(), fadt.size()));
    REQUIRE_FALSE(Acpi::PowerButtonIsControlMethod(fadt.data(), 112));
}

} // namespace

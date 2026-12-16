#include "acpi_wake.h"

namespace FeatherOS::Arch::X86_64::Acpi
{
namespace
{

// PCIEXP_WAKE_DIS is the one PM1 enable bit that disables its event when set.
constexpr uint16_t Pm1EnableNone = 1U << 14;
// TMR, BM, GBL, PWRBTN, SLPBTN, RTC, PCIEXP_WAKE and WAK, all write-1-to-clear.
constexpr uint16_t Pm1StatusAll = 0xC731;
constexpr uint8_t GpeStatusAll = 0xFF;
constexpr uint16_t Pm1PowerButton = 1U << 8;
constexpr uint32_t FadtFlagsOffset = 112;
constexpr uint32_t PowerButtonControlMethod = 1U << 4;

uint32_t FadtWord(const uint8_t* fadt, uint32_t offset)
{
    return static_cast<uint32_t>(fadt[offset]) | (static_cast<uint32_t>(fadt[offset + 1]) << 8) |
           (static_cast<uint32_t>(fadt[offset + 2]) << 16) |
           (static_cast<uint32_t>(fadt[offset + 3]) << 24);
}

// PM1 registers are accessed as words, GPE registers as bytes.
void WritePm1(WakePorts& ports, uint16_t first, uint8_t bytes, uint16_t value)
{
    if (bytes >= 2)
    {
        ports.Write16(first, value);
    }
}

void WriteGpe(WakePorts& ports, uint16_t first, uint8_t bytes, uint8_t value)
{
    for (uint32_t index = 0; index < bytes; ++index)
    {
        ports.Write8(static_cast<uint16_t>(first + index), value);
    }
}

} // namespace

EventBlock SplitEventBlock(uint32_t address, uint8_t length)
{
    const auto half = static_cast<uint8_t>(length / 2);
    if (address == 0 || half == 0 || address > UINT16_MAX || address + length - 1 > UINT16_MAX)
    {
        return {};
    }
    return {static_cast<uint16_t>(address), static_cast<uint16_t>(address + half), half};
}

WakeBlocks ReadWakeBlocks(const uint8_t* fadt, uint32_t fadt_length)
{
    // The fields up to GPE1_BLK_LEN at 93 are in every FADT since ACPI 1.0.
    if (fadt_length < 94)
    {
        return {};
    }
    return {SplitEventBlock(FadtWord(fadt, 56), fadt[88]),
            SplitEventBlock(FadtWord(fadt, 60), fadt[88]),
            SplitEventBlock(FadtWord(fadt, 80), fadt[92]),
            SplitEventBlock(FadtWord(fadt, 84), fadt[93])};
}

void QuietWakeEvents(const WakeBlocks& blocks, WakePorts& ports)
{
    WriteGpe(ports, blocks.gpe0.enable, blocks.gpe0.bytes, 0);
    WriteGpe(ports, blocks.gpe1.enable, blocks.gpe1.bytes, 0);
    WritePm1(ports, blocks.pm1a.enable, blocks.pm1a.bytes, Pm1EnableNone);
    WritePm1(ports, blocks.pm1b.enable, blocks.pm1b.bytes, Pm1EnableNone);
    WriteGpe(ports, blocks.gpe0.status, blocks.gpe0.bytes, GpeStatusAll);
    WriteGpe(ports, blocks.gpe1.status, blocks.gpe1.bytes, GpeStatusAll);
    WritePm1(ports, blocks.pm1a.status, blocks.pm1a.bytes, Pm1StatusAll);
    WritePm1(ports, blocks.pm1b.status, blocks.pm1b.bytes, Pm1StatusAll);
}

void EnablePowerButtonOnly(const WakeBlocks& blocks, WakePorts& ports)
{
    QuietWakeEvents(blocks, ports);
    const auto enable = static_cast<uint16_t>(Pm1EnableNone | Pm1PowerButton);
    WritePm1(ports, blocks.pm1a.enable, blocks.pm1a.bytes, enable);
    WritePm1(ports, blocks.pm1b.enable, blocks.pm1b.bytes, enable);
}

bool TakePowerButton(const WakeBlocks& blocks, WakePorts& ports)
{
    bool pressed = false;
    const EventBlock* pm1[] = {&blocks.pm1a, &blocks.pm1b};
    for (const EventBlock* block : pm1)
    {
        if (block->bytes < 2)
        {
            continue;
        }
        const auto status = static_cast<uint16_t>(ports.Read16(block->status) & Pm1StatusAll);
        if (status != 0)
        {
            ports.Write16(block->status, status);
        }
        pressed = pressed || (status & Pm1PowerButton) != 0;
    }
    return pressed;
}

bool PowerButtonIsControlMethod(const uint8_t* fadt, uint32_t fadt_length)
{
    return fadt_length >= FadtFlagsOffset + 4 &&
           (FadtWord(fadt, FadtFlagsOffset) & PowerButtonControlMethod) != 0;
}

} // namespace FeatherOS::Arch::X86_64::Acpi

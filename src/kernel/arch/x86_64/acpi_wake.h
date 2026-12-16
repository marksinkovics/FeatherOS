#ifndef FEATHEROS_X86_64_ACPI_WAKE_H
#define FEATHEROS_X86_64_ACPI_WAKE_H

#include <stdint.h>

namespace FeatherOS::Arch::X86_64::Acpi
{

// A PM1 event block or GPE block: `bytes` of status registers, then as many of enable registers.
// bytes is 0 when the block is absent or not wholly in I/O port space.
struct EventBlock
{
    uint16_t status;
    uint16_t enable;
    uint8_t bytes;
};

struct WakeBlocks
{
    EventBlock pm1a;
    EventBlock pm1b;
    EventBlock gpe0;
    EventBlock gpe1;
};

class WakePorts
{
public:
    virtual void Write8(uint16_t port, uint8_t value) = 0;
    virtual void Write16(uint16_t port, uint16_t value) = 0;
    virtual uint16_t Read16(uint16_t port) = 0;

protected:
    WakePorts() = default;
    ~WakePorts() = default;
    WakePorts(const WakePorts&) = default;
    WakePorts& operator=(const WakePorts&) = default;
};

EventBlock SplitEventBlock(uint32_t address, uint8_t length);
WakeBlocks ReadWakeBlocks(const uint8_t* fadt, uint32_t fadt_length);
// Disables every fixed and general-purpose event, then clears every status. The power button
// still wakes the machine from S5.
void QuietWakeEvents(const WakeBlocks& blocks, WakePorts& ports);
// QuietWakeEvents, then the power button's fixed event alone is enabled.
void EnablePowerButtonOnly(const WakeBlocks& blocks, WakePorts& ports);
// For an SCI: clears every PM1 status bit that is set and says whether the power button's was.
bool TakePowerButton(const WakeBlocks& blocks, WakePorts& ports);
// The FADT says the power button is a control method device (PWR_BUTTON), which needs AML.
bool PowerButtonIsControlMethod(const uint8_t* fadt, uint32_t fadt_length);

} // namespace FeatherOS::Arch::X86_64::Acpi

#endif

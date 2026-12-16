#ifndef FEATHEROS_ARCH_POWER_H
#define FEATHEROS_ARCH_POWER_H

#include <stddef.h>
#include <stdint.h>

// Firmware power control: ACPI on x86-64, PSCI on AArch64.
namespace FeatherOS::Arch::Power
{

// x86-64 reads the ACPI tables from the RSDP's physical address; AArch64 finds the PSCI conduit
// in the device tree. Either argument may be unused on the other architecture.
void Initialize(uint64_t acpi_rsdp_physical, const void* device_tree);
// Each returns only if the firmware did not act.
void PowerOff();
void Reset();
// The firmware's tables one after another, whole ones that fit; returns the bytes written, or for
// a null buffer the length they all need. AArch64 has none.
uint64_t FirmwareTables(uint8_t* buffer, uint64_t capacity);
// Power button events since boot, counted in interrupt context.
uint64_t PowerButtonPresses();
void LogPowerButtonState();
// x86-64 reads a ThinkPad's battery through the embedded controller its ECDT names (read-only,
// docs/design/t480-ec.md); elsewhere there is none. Call once the timer runs.
void ProbeBattery(uint64_t acpi_rsdp_physical);
// /proc/battery's text; returns its length.
size_t FormatBattery(char* buffer, size_t capacity);

} // namespace FeatherOS::Arch::Power

#endif

#ifndef FEATHEROS_X86_64_TIMER_SOURCES_H
#define FEATHEROS_X86_64_TIMER_SOURCES_H

#include "calibration.h"

#include <stdint.h>

namespace FeatherOS::Arch::X86_64::TimerSources
{

// Finds the HPET and the ACPI PM timer once; the HPET's counter is switched on where firmware left
// it stopped.
void Probe();

// The request from the command line, what CPUID says (0 for nothing), the clocks found and the
// ones an earlier measurement found dead. `tick_hz` is the tick rate when the counter is the local
// APIC timer, else 0.
Calibration::Inputs MakeInputs(uint64_t cpuid_hz, bool cpuid_nominal, uint32_t tick_hz);
uint64_t CpuidTscHz(bool* nominal);
uint64_t CpuidLapicHz();
bool ApicTimerAlwaysRuns();

// One log line naming the source that served `what`, or why the request fell back; remembers a
// clock that did not count so no later measurement waits for it.
void Report(const char* what, const Calibration::Result& result);

void LogNoApicTick();

// One log line saying what ticks the boot CPU; `lapic_tick` also checks that the PIT is idle.
void LogTick(bool lapic_tick, bool pit_programmed, bool irq0_masked);

// Takes IRQ 0 and 8 back from an HPET left in legacy replacement mode; nothing before Probe.
void ReleaseLegacyRouting();

} // namespace FeatherOS::Arch::X86_64::TimerSources

#endif

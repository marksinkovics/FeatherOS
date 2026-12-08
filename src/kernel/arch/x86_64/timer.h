#ifndef FEATHEROS_X86_64_TIMER_H
#define FEATHEROS_X86_64_TIMER_H

#include <stdint.h>

namespace FeatherOS::Arch::X86_64
{

using TimerInterruptHandler = void (*)();

bool StartPeriodicTimer(uint32_t frequency_hz, TimerInterruptHandler handler);
void StopPeriodicTimer();
// Silences the tick sources before a restart, with interrupts off.
void QuiesceTimers();
bool PrepareSecondaryCpuTimers();
bool StartSecondaryCpuTimer();
// The rate of the TSC if a source other than the running ticks measured it.
bool MeasureTscFrequency(uint64_t* hz);

} // namespace FeatherOS::Arch::X86_64

#endif
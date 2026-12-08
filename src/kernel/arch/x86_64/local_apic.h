#ifndef FEATHEROS_X86_64_LOCAL_APIC_H
#define FEATHEROS_X86_64_LOCAL_APIC_H

#include "local_apic_registers.h"

#include <stdint.h>

namespace FeatherOS::Arch::X86_64::LocalApic
{

constexpr uint8_t IpiVector = 48;
constexpr uint8_t TimerVector = 49;
constexpr uint8_t FirstMsiVector = 50;
constexpr uint32_t MsiVectorCount = 8;
constexpr uint8_t SpuriousVector = 0xFF;

using Handler = void (*)();

bool InitializeBootCpu();
void InitializeSecondaryCpu();
void SetIpiHandler(Handler handler);
void SendIpi(uint32_t cpu_index);
bool CalibrateTimer(uint32_t calibration_ticks);
// Counting the timer against a clock: Begin starts it from its maximum with its interrupt masked,
// Elapsed is the count so far and End stops it. The rate is counts of the divided bus clock.
bool BeginTimerCount();
uint32_t TimerCountElapsed();
void EndTimerCount();
// Sets the periodic count for `frequency_hz` from a measured rate; false when it rounds to zero.
bool SetTimerRate(uint64_t counts_per_second, uint32_t frequency_hz);
void ResetTimerRate();
void StopTimer();
bool StartPeriodicTimer(Handler handler);
void HandleInterrupt(uint64_t vector);
void EndOfInterrupt();
// False before the boot CPU's local APIC is up.
bool BootCpuId(uint32_t* apic_id);
bool X2ApicActive();
// This CPU's registers and APIC base; false before the boot CPU's local APIC is up.
bool Diagnose(Snapshot* snapshot, uint64_t* base);

} // namespace FeatherOS::Arch::X86_64::LocalApic

#endif

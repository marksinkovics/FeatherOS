#ifndef FEATHEROS_KERNEL_TEST_H
#define FEATHEROS_KERNEL_TEST_H

#include "kernel/kernel_test_mode.h"

#include <stdint.h>

namespace FeatherOS::KernelTest
{

void Run(const void* platform_data);
void RunSmpTests();
void RunStorageTests(uint64_t hhdm_offset);
void RunNetworkTests();
void RunPciTests(const void* platform_data);
// Waits for the first probed USB drive, then writes and reads it through the drive interface.
void StartUsbStorageTests();
// Waits for the first NVMe namespace, then mounts its volumes and writes and reads it raw.
void StartNvmeTests();
// Waits for the first AHCI disk and runs the same checks as the NVMe test on it.
void StartAhciTests();
void StartStoragePolicyTests();
// The boot task shows the splash states of docs/design/M38.md 1.10 one by one, each as a
// KERN/SPLASH: holding line on serial, and goes on at the next byte the host sends.
void RunSplashHolds();
// Holds the finished picture at the keys hold of docs/design/M38.md 1.10, with the keyboard up, and
// goes on at the next serial byte.
void RunSplashKeysHold();
// The splash does not hand the screen to a program that waits for it until the serial byte 0x15
// arrives (docs/design/M38.md 1.10, T12); other bytes go on to the terminal.
void ArmSplashHandoverGate();
// The boot task spins, interrupts on, until the splash has ended or 12 s have passed.
void RunSplashStallSpin();
// Prints how long Smp::PanicSpinLimit spins take, then panics.
void RunPanicEarly();
// The serial byte 0x10 panics from the timer tick; any other goes on to the terminal.
void ArmLatePanic();
// Reports the shown console and each console's foreground program on serial when they change.
void StartConsoleReports();

} // namespace FeatherOS::KernelTest

#endif

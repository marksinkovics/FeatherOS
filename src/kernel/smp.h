#ifndef FEATHEROS_SMP_H
#define FEATHEROS_SMP_H

#include <stdint.h>

struct limine_smp_response;

namespace FeatherOS::Smp
{

uint32_t StartSecondaryCpus(limine_smp_response* response);
uint32_t OnlineCpuCount();
// The spins StopOtherCpus waits at most: shutdown can afford a long wait, a panic must show its
// screen soon (measured under TCG, docs/development.md).
constexpr uint64_t HaltSpinLimit = 100000000;
constexpr uint64_t PanicSpinLimit = 1000000;
// Parks every other CPU for good, with interrupts masked, for shutdown and panic. A CPU that
// never enables interrupts again is left; false if one did not stop within spin_limit spins.
bool StopOtherCpus(uint64_t spin_limit);
// Counts the calling CPU as stopped, which halts for good itself (a second panic).
void NoteParked();
#if defined(FEATHEROS_KERNEL_TESTS)
// The next IPI that reaches a CPU but CPU 0 makes it panic, for a test of two panics at once.
void TestPanicOnNextIpi();
#endif

} // namespace FeatherOS::Smp

#endif

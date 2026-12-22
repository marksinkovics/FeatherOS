#ifndef FEATHEROS_MEMORY_KERNEL_STACK_H
#define FEATHEROS_MEMORY_KERNEL_STACK_H

#include <stdint.h>

namespace FeatherOS::Memory
{

constexpr uint64_t KernelStackSize = 16384;

uint8_t* AllocateKernelStack();
void FreeKernelStack(uint8_t* stack);
// The usable range of the pool stack holding address; false for any other address. Takes no lock.
bool KernelStackBounds(uint64_t address, uint64_t* low, uint64_t* high);

} // namespace FeatherOS::Memory

#endif

#ifndef FEATHEROS_MEMORY_DEVICE_MEMORY_H
#define FEATHEROS_MEMORY_DEVICE_MEMORY_H

#include <stdint.h>

namespace FeatherOS::Memory
{

uintptr_t MapDevice(uint64_t physical_address, uint64_t size);

// Maps RAM-like device memory (a framebuffer) write-combining in a window of its own, at a fixed
// offset from its physical address; 0 where the CPU cannot, and nothing stays mapped then.
uintptr_t MapWriteCombining(uint64_t physical_address, uint64_t size);

} // namespace FeatherOS::Memory

#endif

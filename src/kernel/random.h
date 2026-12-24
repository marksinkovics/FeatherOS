#ifndef FEATHEROS_RANDOM_H
#define FEATHEROS_RANDOM_H

#include <stddef.h>
#include <stdint.h>

// The kernel's random numbers: a ChaCha20 generator (src/kernel/entropy) seeded from the best
// sources a machine has. Nothing here blocks: before the pool holds SeededBits of credited entropy
// the generator still answers, and /proc/entropy says quality "weak".
namespace FeatherOS::Random
{

enum class Source : uint8_t
{
    Hardware,
    VirtioRng,
    Jitter,
    Rtc,
    Timing,
    Count
};

// Mixes the CPU's random instructions, cycle-counter jitter, the RTC and the tick count.
void Initialize();
void AddEntropy(Source source, const void* data, size_t length, uint32_t credit_bits);
void Fill(void* buffer, size_t length);
// Like Fill, but may also pull fresh bytes from slow sources (a device); never from interrupt or
// spinlock context.
void FillMayReseed(void* buffer, size_t length);
uint64_t Next();
bool Seeded();
// One line for the boot log: sources, bits and quality.
size_t Summary(char* buffer, size_t capacity);
// The text of /proc/entropy; returns its length.
size_t Describe(char* buffer, size_t capacity);

// Installed by the virtio-rng driver: fills `length` bytes or returns false.
using DeviceReader = bool (*)(uint8_t* buffer, size_t length);
void SetDeviceReader(DeviceReader reader);

} // namespace FeatherOS::Random

#endif

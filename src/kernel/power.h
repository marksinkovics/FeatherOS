#ifndef FEATHEROS_POWER_H
#define FEATHEROS_POWER_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Power
{

enum class Action : uint8_t
{
    PowerOff,
    Restart,
};

// Stops every process except caller and its ancestors, makes the disk consistent, stops the
// other CPUs, and asks the firmware to power off or restart. Panics if the firmware does
// neither.
[[noreturn]] void Shutdown(Action action, uint64_t caller_process);
// /proc/power: "button N\n", N the power button events since boot; a new one is logged here.
size_t FormatEvents(char* buffer, size_t capacity);

} // namespace FeatherOS::Power

#endif

#ifndef FEATHEROS_USER_POWER_BUTTON_H
#define FEATHEROS_USER_POWER_BUTTON_H

#include <stddef.h>

namespace FeatherOS::User
{

// Parses /proc/power's "button N\n"; false for anything else.
bool ParsePowerButton(const char* text, size_t length, unsigned long* presses);

// The press count read from /proc/power; false when it cannot be opened or parsed.
bool ReadPowerButton(unsigned long* presses);

} // namespace FeatherOS::User

#endif

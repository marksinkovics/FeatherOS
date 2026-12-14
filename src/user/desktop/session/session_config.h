#ifndef FEATHEROS_USER_DESKTOP_SESSION_SESSION_CONFIG_H
#define FEATHEROS_USER_DESKTOP_SESSION_SESSION_CONFIG_H

#include "user/desktop/session/autologin.h"

#include <stddef.h>
#include <stdint.h>

#include <string_view>

namespace FeatherOS::Desktop::Session
{

constexpr size_t MaxSessionConfigBytes = 1024;

// The interface scale of /etc/session in thousandths: 1250, 1500 or 2000 for "scale=125",
// "scale=150" or "scale=200", else 1000.
int32_t SessionScale(std::string_view text);

// The layout of a `keymap=` line (the last one counts): Keymap::LayoutUs for none or an unknown
// name.
uint8_t SessionKeymap(std::string_view text);
uint8_t ReadSessionKeymap(const char* path);

// 1000 for a file that is missing, no regular file, not uid 0's or too long.
int32_t ReadSessionScale(const char* path);

// Absent for a file that is missing, no regular file, not uid 0's or too long.
AutologinSetting ReadSessionAutologin(const char* path);

} // namespace FeatherOS::Desktop::Session

#endif

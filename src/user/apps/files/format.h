#ifndef FEATHEROS_USER_APPS_FILES_FORMAT_H
#define FEATHEROS_USER_APPS_FILES_FORMAT_H

#include <stddef.h>
#include <stdint.h>

#include <string>

namespace FeatherOS::FilesApp
{

// "0 bytes", "1 byte", "1023 bytes", "1.0 KiB", "1.5 MiB": binary units, one decimal, cut not
// rounded, so a size is never shown larger than it is.
std::string FormatSize(uint64_t bytes);

// "1 item", "12 items", "3 of 12 selected".
std::string FormatCount(size_t total, size_t selected);

// "YYYY-MM-DD HH:MM" in the system's zone. A time before 1970 is "-".
std::string FormatDate(int64_t seconds);
#ifdef FEATHEROS_HOST_TEST
// The host's libc does not read our zone files: a test supplies the zone, nullptr is UTC.
void SetHostZone(int64_t (*zone)(int64_t epoch_seconds));
#endif

} // namespace FeatherOS::FilesApp

#endif

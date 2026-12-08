#ifndef FEATHEROS_USER_APPS_FILES_FORMAT_H
#define FEATHEROS_USER_APPS_FILES_FORMAT_H

#include <stdint.h>

#include <string>

namespace FeatherOS::FilesApp
{

// "0 bytes", "1 byte", "1023 bytes", "1.0 KiB", "1.5 MiB": binary units, one decimal, cut not
// rounded, so a size is never shown larger than it is.
std::string FormatSize(uint64_t bytes);

// "YYYY-MM-DD HH:MM" in UTC; the system has no time zone. A time before 1970 is "-".
std::string FormatDate(int64_t seconds);

} // namespace FeatherOS::FilesApp

#endif

#ifndef FEATHEROS_USER_PROC_VALUES_H
#define FEATHEROS_USER_PROC_VALUES_H

#include <stdint.h>

namespace FeatherOS::User
{

// The number after `key` in the first 1023 bytes of a /proc file, or UINT64_MAX if the file or the
// key is missing.
uint64_t ProcValue(const char* path, const char* key);
// /proc/<pid>/status for the calling process.
uint64_t StatusValueOfSelf(const char* key);
// MemFree and Shared of /proc/meminfo, in kilobytes; 0 and UINT64_MAX if unreadable.
uint64_t FreeKilobytes();
uint64_t SharedKilobytes();

} // namespace FeatherOS::User

#endif

#include "proc_values.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace FeatherOS::User
{

uint64_t ProcValue(const char* path, const char* key)
{
    char text[1024];
    const int descriptor = open(path, O_RDONLY);
    const ssize_t size = descriptor < 0 ? -1 : read(descriptor, text, sizeof(text) - 1);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    if (size <= 0)
    {
        return UINT64_MAX;
    }
    text[size] = '\0';
    const char* line = strstr(text, key);
    return line == nullptr ? UINT64_MAX : strtoull(line + strlen(key), nullptr, 10);
}

uint64_t StatusValueOfSelf(const char* key)
{
    char path[32];
    snprintf(path, sizeof(path), "/proc/%d/status", static_cast<int>(getpid()));
    return ProcValue(path, key);
}

uint64_t FreeKilobytes()
{
    const uint64_t value = ProcValue("/proc/meminfo", "MemFree:\t");
    return value == UINT64_MAX ? 0 : value;
}

uint64_t SharedKilobytes()
{
    return ProcValue("/proc/meminfo", "Shared:\t");
}

} // namespace FeatherOS::User

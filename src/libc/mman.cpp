#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <errno.h>
#include <sys/mman.h>

using FeatherOS::LibC::Check;
using FeatherOS::User::MemoryMapRequest;

void* mmap(void*, size_t length, int protection, int flags, int descriptor, off_t offset)
{
    const MemoryMapRequest request = {
        length, static_cast<uint32_t>(protection), static_cast<uint32_t>(flags), descriptor,
        0,      static_cast<uint64_t>(offset)};
    const uint64_t result = FeatherOS::User::MemoryMap(&request);
    if (FeatherOS::User::IsSyscallError(result))
    {
        errno = FeatherOS::LibC::ErrorNumber(result);
        return MAP_FAILED;
    }
    return reinterpret_cast<void*>(result);
}

int munmap(void* address, size_t length)
{
    return Check<int>(FeatherOS::User::MemoryUnmap(reinterpret_cast<uint64_t>(address), length));
}

int memfd_create(const char*, unsigned int flags)
{
    return Check<int>(FeatherOS::User::MemoryObjectCreate(flags));
}

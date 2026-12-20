#ifndef FEATHEROS_LIBC_SYS_MMAN_H
#define FEATHEROS_LIBC_SYS_MMAN_H

#include <sys/cdefs.h>
#include <sys/types.h>

__BEGIN_DECLS

#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS

#define MAP_FAILED ((void*)-1)

#define MFD_CLOEXEC 1U

#define MADV_NORMAL 0
#define MADV_RANDOM 1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED 3
#define MADV_DONTNEED 4

#define MS_ASYNC 1
#define MS_INVALIDATE 2
#define MS_SYNC 4

// Flags must be exactly MAP_PRIVATE | MAP_ANONYMOUS (descriptor -1, offset 0) or exactly MAP_SHARED
// with the descriptor of a sized memory object, and protection PROT_READ or PROT_READ | PROT_WRITE,
// else EINVAL (no PROT_NONE, PROT_EXEC or MAP_FIXED). A shared mapping starts at offset, a
// multiple of the page size, and must lie inside the object: EINVAL for an unsized object, an
// unaligned offset or a range past its end, ENODEV for a descriptor that is no memory object,
// EBADF for none. The address is chosen by the kernel and hint is ignored. The pages are zeroed
// (anonymous) and mapped at once; ENOMEM when the length passes the process's page limit, physical
// memory, the mapping window or its 256 mappings run out, and then nothing is mapped. Object pages
// are not charged to the process that maps them. A PROT_READ mapping is not writable and none is
// executable.
void* mmap(void* hint, size_t length, int protection, int flags, int descriptor, off_t offset);
// address must be page-aligned (EINVAL otherwise, as for length 0 and a range outside the mapping
// window). Pages in the range that are not mapped are skipped; unmapping the middle of a mapping
// leaves two, which fails with ENOMEM only when the process already has 256.
int munmap(void* address, size_t length);
// A descriptor for a memory object with no memory yet: size it once with ftruncate (up to 65536
// pages, 256 MiB; any later ftruncate to another size is EINVAL). name is ignored, flags may hold
// MFD_CLOEXEC (EINVAL for any other). read, write and lseek on it are EINVAL, and fstat shows a
// regular file whose size is the page count in bytes. The pages count against the process that
// called ftruncate, until the object is destroyed, which happens when its last descriptor is closed
// and its last mapping, in any process, is gone.
int memfd_create(const char* name, unsigned int flags);
// Protections cannot change after mmap, pages are not given back early and no mapping is backed
// by a file: all three fail with ENOSYS.
int mprotect(void* address, size_t length, int protection);
int madvise(void* address, size_t length, int advice);
int msync(void* address, size_t length, int flags);

__END_DECLS

#endif

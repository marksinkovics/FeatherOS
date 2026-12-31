#include "libc/heap_allocator.h"
#include "libc/lock.h"
#include "user/syscall.h"

#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace
{

using FeatherOS::LibC::HeapAllocator;

// One lock over the whole heap: threads allocate one at a time.
constinit FeatherOS::LibC::Lock heap_lock;
HeapAllocator allocator GUARDED_BY(heap_lock);
bool initialized GUARDED_BY(heap_lock) = false;

// The break stays 16-byte aligned once the first call has padded it, since every step is a
// multiple of 64 KiB, so one syscall is enough unless a program moved it by an odd amount.
void* GrowHeap(size_t bytes, void*)
{
    const uint64_t previous = FeatherOS::User::ExtendHeap(bytes);
    if (FeatherOS::User::IsSyscallError(previous))
    {
        return nullptr;
    }
    const uint64_t misalignment = previous % HeapAllocator::Alignment;
    if (misalignment == 0)
    {
        return reinterpret_cast<void*>(previous);
    }
    const uint64_t padding = HeapAllocator::Alignment - misalignment;
    const uint64_t extra = FeatherOS::User::ExtendHeap(padding);
    if (FeatherOS::User::IsSyscallError(extra) || extra != previous + bytes)
    {
        return nullptr;
    }
    return reinterpret_cast<void*>(previous + padding);
}

// A program that also called sbrk owns the memory above the allocator's, so the break is only
// lowered while it still ends where the allocator's memory does.
bool ShrinkHeap(void* end, size_t bytes, void*)
{
    if (FeatherOS::User::ExtendHeap(0) != reinterpret_cast<uint64_t>(end))
    {
        return false;
    }
    return !FeatherOS::User::IsSyscallError(FeatherOS::User::ExtendHeap(0 - bytes));
}

HeapAllocator& Heap() REQUIRES(heap_lock)
{
    if (!initialized)
    {
        allocator.Initialize(GrowHeap, nullptr, ShrinkHeap);
        initialized = true;
    }
    return allocator;
}

// Freeing memory malloc did not hand out means the heap can no longer be trusted.
[[noreturn]] void InvalidPointer(const char* function)
{
    constexpr char Message[] = ": invalid pointer\n";
    write(STDERR_FILENO, function, strlen(function));
    write(STDERR_FILENO, Message, sizeof(Message) - 1);
    abort();
}

} // namespace

void* malloc(size_t size)
{
    void* pointer = nullptr;
    {
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(heap_lock);
        pointer = Heap().Allocate(size);
    }
    if (pointer == nullptr)
    {
        errno = ENOMEM;
    }
    return pointer;
}

int posix_memalign(void** result, size_t alignment, size_t size)
{
    if (alignment < sizeof(void*) || (alignment & (alignment - 1)) != 0)
    {
        return EINVAL;
    }
    void* pointer = nullptr;
    {
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(heap_lock);
        pointer = Heap().AllocateAligned(size, alignment);
    }
    if (pointer == nullptr)
    {
        return ENOMEM;
    }
    *result = pointer;
    return 0;
}

void free(void* pointer)
{
    if (pointer == nullptr)
    {
        return;
    }
    bool freed = false;
    {
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(heap_lock);
        freed = Heap().Free(pointer);
    }
    if (!freed)
    {
        InvalidPointer("free");
    }
}

void* calloc(size_t count, size_t size)
{
    if (size != 0 && count > SIZE_MAX / size)
    {
        errno = ENOMEM;
        return nullptr;
    }
    void* pointer = malloc(count * size);
    if (pointer != nullptr)
    {
        memset(pointer, 0, count * size);
    }
    return pointer;
}

// As in glibc, a size of 0 frees the allocation and returns nullptr.
void* realloc(void* pointer, size_t size)
{
    if (pointer == nullptr)
    {
        return malloc(size);
    }
    if (size == 0)
    {
        free(pointer);
        return nullptr;
    }
    bool invalid = false;
    void* resized = nullptr;
    {
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(heap_lock);
        resized = Heap().Resize(pointer, size, &invalid);
    }
    if (invalid)
    {
        InvalidPointer("realloc");
    }
    if (resized == nullptr)
    {
        errno = ENOMEM;
    }
    return resized;
}

size_t malloc_usable_size(void* pointer)
{
    if (pointer == nullptr)
    {
        return 0;
    }
    size_t size = 0;
    {
        const FeatherOS::LibC::Guard<FeatherOS::LibC::Lock> guard(heap_lock);
        size = Heap().UsableSize(pointer);
    }
    if (size == 0)
    {
        InvalidPointer("malloc_usable_size");
    }
    return size;
}

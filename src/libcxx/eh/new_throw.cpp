#include <new>
#include <stddef.h>

// Strong definitions of the throwing operator new forms; the C library's are weak and end the
// program. They sit in their own member so only programs that allocate pull them in.

extern "C" void* FeatherOSTryAllocate(size_t size, size_t alignment);

namespace
{

void* Allocate(size_t size, size_t alignment)
{
    void* pointer = FeatherOSTryAllocate(size, alignment);
    if (pointer == nullptr)
    {
        throw std::bad_alloc();
    }
    return pointer;
}

} // namespace

void* operator new(size_t size)
{
    return Allocate(size, 0);
}

void* operator new[](size_t size)
{
    return Allocate(size, 0);
}

void* operator new(size_t size, std::align_val_t alignment)
{
    return Allocate(size, static_cast<size_t>(alignment));
}

void* operator new[](size_t size, std::align_val_t alignment)
{
    return Allocate(size, static_cast<size_t>(alignment));
}

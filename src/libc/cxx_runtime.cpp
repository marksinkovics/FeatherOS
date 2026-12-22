#include "libc/alloc_limits.h"
#include "libc/exit_handlers.h"
#include "libc/lock.h"

#include <new>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// The hooks the C++ compiler expects from its runtime (the Itanium C++ ABI, which both
// architectures use).

// Identifies this program to __cxa_atexit; shared libraries would each have their own. Global
// variables are not name-mangled, so this needs no extern "C".
void* __dso_handle __attribute__((visibility("hidden"))) = nullptr;

extern "C" int __cxa_atexit(void (*destructor)(void*), void* object, void*)
{
    return FeatherOS::LibC::AddExitHandler(destructor, object) ? 0 : -1;
}

extern "C" int __cxa_thread_atexit(void (*destructor)(void*), void* object, void*)
{
    return FeatherOS::LibC::AddThreadExitHandler(destructor, object) ? 0 : -1;
}

// Guards a function-local static's first initialization. The compiler only checks the first
// byte, which says it is done; the word at offset 4 says whether a thread is running the
// initializer (1), with others asleep waiting for it (2).
namespace
{

uint8_t* GuardDone(int64_t* guard)
{
    return reinterpret_cast<uint8_t*>(guard);
}

int* GuardState(int64_t* guard)
{
    return reinterpret_cast<int*>(guard) + 1;
}

void* AlignedAllocation(size_t size, std::align_val_t alignment)
{
    void* pointer = nullptr;
    const size_t bytes =
        FeatherOS::LibC::AlignedAllocationAlignment(static_cast<size_t>(alignment));
    posix_memalign(&pointer, bytes, size == 0 ? 1 : size);
    return pointer;
}

} // namespace

extern "C" int __cxa_guard_acquire(int64_t* guard)
{
    int* state = GuardState(guard);
    for (;;)
    {
        if (__atomic_load_n(GuardDone(guard), __ATOMIC_ACQUIRE) != 0)
        {
            return 0;
        }
        int expected = 0;
        if (__atomic_compare_exchange_n(state, &expected, 1, false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_ACQUIRE))
        {
            // Another thread may have finished just before.
            if (__atomic_load_n(GuardDone(guard), __ATOMIC_ACQUIRE) != 0)
            {
                __atomic_store_n(state, 0, __ATOMIC_RELEASE);
                return 0;
            }
            return 1;
        }
        if (expected == 1)
        {
            __atomic_compare_exchange_n(state, &expected, 2, false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_ACQUIRE);
        }
        if (expected != 0)
        {
            FeatherOS::LibC::FutexWait(state, 2);
        }
    }
}

extern "C" void __cxa_guard_release(int64_t* guard)
{
    __atomic_store_n(GuardDone(guard), 1, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(GuardState(guard), 0, __ATOMIC_RELEASE) == 2)
    {
        FeatherOS::LibC::FutexWake(GuardState(guard), INT32_MAX);
    }
}

// The initializer failed, so a waiting thread tries it instead.
extern "C" void __cxa_guard_abort(int64_t* guard)
{
    if (__atomic_exchange_n(GuardState(guard), 0, __ATOMIC_RELEASE) == 2)
    {
        FeatherOS::LibC::FutexWake(GuardState(guard), INT32_MAX);
    }
}

extern "C" void __cxa_pure_virtual()
{
    abort();
}

// What the C++ library would throw, such as optional::value() on an empty optional.
void std::__detail::LibraryAbort(const char* message) noexcept
{
    constexpr char Prefix[] = "C++ library: ";
    write(STDERR_FILENO, Prefix, sizeof(Prefix) - 1);
    write(STDERR_FILENO, message, strlen(message));
    write(STDERR_FILENO, "\n", 1);
    abort();
}

// With exceptions disabled, a failed allocation cannot throw std::bad_alloc, so it ends the
// program instead of returning nullptr to code that does not check.
namespace
{

void* CheckAllocation(void* pointer)
{
    if (pointer == nullptr)
    {
        constexpr char Message[] = "operator new: out of memory\n";
        write(STDERR_FILENO, Message, sizeof(Message) - 1);
        abort();
    }
    return pointer;
}

} // namespace

void* operator new(size_t size)
{
    return CheckAllocation(malloc(size == 0 ? 1 : size));
}

void* operator new[](size_t size)
{
    return operator new(size);
}

void* operator new(size_t size, const std::nothrow_t&) noexcept
{
    return malloc(size == 0 ? 1 : size);
}

void* operator new[](size_t size, const std::nothrow_t&) noexcept
{
    return malloc(size == 0 ? 1 : size);
}

void operator delete(void* pointer, const std::nothrow_t&) noexcept
{
    free(pointer);
}

void operator delete[](void* pointer, const std::nothrow_t&) noexcept
{
    free(pointer);
}

void operator delete(void* pointer) noexcept
{
    free(pointer);
}

void operator delete[](void* pointer) noexcept
{
    free(pointer);
}

// The sized forms C++14 compilers call when they know the object's size.
void operator delete(void* pointer, size_t) noexcept
{
    free(pointer);
}

void operator delete[](void* pointer, size_t) noexcept
{
    free(pointer);
}

// The forms for types aligned beyond what malloc guarantees, which the containers call.
void* operator new(size_t size, std::align_val_t alignment)
{
    void* pointer = AlignedAllocation(size, alignment);
    return CheckAllocation(pointer);
}

void* operator new[](size_t size, std::align_val_t alignment)
{
    return operator new(size, alignment);
}

void* operator new(size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    void* pointer = AlignedAllocation(size, alignment);
    return pointer;
}

void* operator new[](size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return operator new(size, alignment, std::nothrow);
}

void operator delete(void* pointer, std::align_val_t, const std::nothrow_t&) noexcept
{
    free(pointer);
}

void operator delete[](void* pointer, std::align_val_t, const std::nothrow_t&) noexcept
{
    free(pointer);
}

void operator delete(void* pointer, std::align_val_t) noexcept
{
    free(pointer);
}

void operator delete[](void* pointer, std::align_val_t) noexcept
{
    free(pointer);
}

void operator delete(void* pointer, size_t, std::align_val_t) noexcept
{
    free(pointer);
}

void operator delete[](void* pointer, size_t, std::align_val_t) noexcept
{
    free(pointer);
}

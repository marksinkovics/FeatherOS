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

// The handler functions are weak because the LLVM libc++abi of the lld and clang builds defines
// them too. The throwing forms end the program here. A program linked with libfeatheros_eh.a gets
// its own (strong) definitions that throw std::bad_alloc; they use the same retry loop.
namespace
{

std::new_handler CurrentNewHandler = nullptr;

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

// NOLINTBEGIN(bugprone-std-namespace-modification)
[[gnu::weak]] std::new_handler std::get_new_handler() noexcept
{
    return __atomic_load_n(&CurrentNewHandler, __ATOMIC_ACQUIRE);
}

[[gnu::weak]] std::new_handler std::set_new_handler(std::new_handler handler) noexcept
{
    return __atomic_exchange_n(&CurrentNewHandler, handler, __ATOMIC_ACQ_REL);
}
// NOLINTEND(bugprone-std-namespace-modification)

extern "C" void* FeatherOSTryAllocate(size_t size, size_t alignment)
{
    for (;;)
    {
        void* pointer = alignment == 0 ? malloc(size == 0 ? 1 : size)
                                       : AlignedAllocation(size, std::align_val_t{alignment});
        if (pointer != nullptr)
        {
            return pointer;
        }
        const std::new_handler handler = std::get_new_handler();
        if (handler == nullptr)
        {
            return nullptr;
        }
        handler();
    }
}

[[gnu::weak]] void* operator new(size_t size)
{
    return CheckAllocation(FeatherOSTryAllocate(size, 0));
}

[[gnu::weak]] void* operator new[](size_t size)
{
    return CheckAllocation(FeatherOSTryAllocate(size, 0));
}

void* operator new(size_t size, const std::nothrow_t&) noexcept
{
    return FeatherOSTryAllocate(size, 0);
}

void* operator new[](size_t size, const std::nothrow_t&) noexcept
{
    return FeatherOSTryAllocate(size, 0);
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
[[gnu::weak]] void* operator new(size_t size, std::align_val_t alignment)
{
    return CheckAllocation(FeatherOSTryAllocate(size, static_cast<size_t>(alignment)));
}

[[gnu::weak]] void* operator new[](size_t size, std::align_val_t alignment)
{
    return CheckAllocation(FeatherOSTryAllocate(size, static_cast<size_t>(alignment)));
}

void* operator new(size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return FeatherOSTryAllocate(size, static_cast<size_t>(alignment));
}

void* operator new[](size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return FeatherOSTryAllocate(size, static_cast<size_t>(alignment));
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

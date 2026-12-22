#include "panic.h"

#include "kernel/arch/interrupts.h"
#include "kernel/arch/serial.h"
#include "kernel/backtrace.h"
#include "kernel/console.h"

#include <new>

namespace FeatherOS
{

__attribute__((noreturn)) void Panic(const char* reason)
{
    // A tick must not switch away from the panic.
    Arch::Interrupts::SaveAndDisable();
    // The panicking code may already hold the serial lock.
    Serial::ForceUnlock();
    Serial::Write("KERN/PANIC: ");
    Serial::Write(reason == nullptr ? "Unknown reason" : reason);
    Serial::Write("\n");
    Backtrace::PrintCurrent();
    Console::RevealForPanic(reason == nullptr ? "Unknown reason" : reason);
    HaltCpu();
}

[[noreturn]] void HaltCpu()
{
    Arch::Interrupts::SaveAndDisable();
#if defined(ARCH_aarch64)
    // WFI returns at once on a pending interrupt even while masked, and the timer's level stays
    // asserted until it is disabled, so a parked CPU would spin at full speed.
    asm volatile("msr CNTP_CTL_EL0, xzr\n\tisb" ::: "memory");
#endif
    for (;;)
    {
#if defined(ARCH_x86_64)
        asm volatile("cli; hlt" ::: "memory");
#elif defined(ARCH_aarch64)
        asm volatile("msr daifset, #0xf; wfi" ::: "memory");
#else
#error "Unsupported architecture panic halt instruction"
#endif
    }
}

} // namespace FeatherOS

// The C++ library's headers call this where they would throw.
void std::__detail::LibraryAbort(const char* message) noexcept
{
    FeatherOS::Panic(message);
}

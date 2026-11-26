#include "process.h"
#include "syscall.h"

// Checks that a new program, and with the argument "thread" a new thread, starts with every
// register outside the entry contract zero. Each entry stub records the registers before any
// compiled code runs, since a prologue would clobber them. Exit status 0 means all are zero;
// otherwise the number of the first register that is not, from 1, plus 64 for a thread.
//
// The contract: x86-64 rip, rsp and rdi; AArch64 pc, sp and x0.

extern "C"
{
    [[gnu::used]] uint64_t entry_process_registers[32];
    [[gnu::used]] uint64_t entry_thread_registers[32];
    void entry_thread_start();
    [[gnu::used, noreturn]] void
    entry_process_main(const FeatherOS::User::ProgramArguments* arguments);
    [[gnu::used, noreturn]] void entry_thread_main(const uint64_t* block);
}

#if defined(__x86_64__)
constexpr uint64_t RegisterCount = 14;
asm(".macro RECORD array\n\t"
    "mov %rax, \\array+0(%rip)\n\t"
    "mov %rbx, \\array+8(%rip)\n\t"
    "mov %rcx, \\array+16(%rip)\n\t"
    "mov %rdx, \\array+24(%rip)\n\t"
    "mov %rsi, \\array+32(%rip)\n\t"
    "mov %rbp, \\array+40(%rip)\n\t"
    "mov %r8, \\array+48(%rip)\n\t"
    "mov %r9, \\array+56(%rip)\n\t"
    "mov %r10, \\array+64(%rip)\n\t"
    "mov %r11, \\array+72(%rip)\n\t"
    "mov %r12, \\array+80(%rip)\n\t"
    "mov %r13, \\array+88(%rip)\n\t"
    "mov %r14, \\array+96(%rip)\n\t"
    "mov %r15, \\array+104(%rip)\n\t"
    ".endm\n"
    ".text\n"
    ".global _start\n"
    ".type _start, @function\n"
    "_start:\n\t"
    "RECORD entry_process_registers\n\t"
    "and $-16, %rsp\n\t"
    "call entry_process_main\n\t"
    "ud2\n"
    ".size _start, . - _start\n"
    ".global entry_thread_start\n"
    ".type entry_thread_start, @function\n"
    "entry_thread_start:\n\t"
    "RECORD entry_thread_registers\n\t"
    "and $-16, %rsp\n\t"
    "call entry_thread_main\n\t"
    "ud2\n"
    ".size entry_thread_start, . - entry_thread_start\n");
#elif defined(__aarch64__)
constexpr uint64_t RegisterCount = 30;
// x0 is the base address and so is saved on the stack, with x1; the program's argument returns
// to x0 before the call.
asm(".macro RECORD array\n\t"
    "stp x0, x1, [sp, #-16]!\n\t"
    "adrp x0, \\array\n\t"
    "add x0, x0, :lo12:\\array\n\t"
    "ldr x1, [sp, #8]\n\t"
    "stp x1, x2, [x0, #0]\n\t"
    "stp x3, x4, [x0, #16]\n\t"
    "stp x5, x6, [x0, #32]\n\t"
    "stp x7, x8, [x0, #48]\n\t"
    "stp x9, x10, [x0, #64]\n\t"
    "stp x11, x12, [x0, #80]\n\t"
    "stp x13, x14, [x0, #96]\n\t"
    "stp x15, x16, [x0, #112]\n\t"
    "stp x17, x18, [x0, #128]\n\t"
    "stp x19, x20, [x0, #144]\n\t"
    "stp x21, x22, [x0, #160]\n\t"
    "stp x23, x24, [x0, #176]\n\t"
    "stp x25, x26, [x0, #192]\n\t"
    "stp x27, x28, [x0, #208]\n\t"
    "stp x29, x30, [x0, #224]\n\t"
    "ldp x0, x1, [sp], #16\n\t"
    ".endm\n"
    ".text\n"
    ".global _start\n"
    ".type _start, %function\n"
    "_start:\n\t"
    "RECORD entry_process_registers\n\t"
    "bl entry_process_main\n\t"
    "brk #0\n"
    ".size _start, . - _start\n"
    ".global entry_thread_start\n"
    ".type entry_thread_start, %function\n"
    "entry_thread_start:\n\t"
    "RECORD entry_thread_registers\n\t"
    "bl entry_thread_main\n\t"
    "brk #0\n"
    ".size entry_thread_start, . - entry_thread_start\n");
#endif

namespace
{

// 0 when every recorded register is zero, else the first one that is not, from 1. On AArch64 the
// slot of x0 is not recorded and x1 to x30 fill slots 0 to 29.
uint64_t FirstNonZero(const uint64_t* registers)
{
    for (uint64_t index = 0; index < RegisterCount; ++index)
    {
        if (registers[index] != 0)
        {
            return index + 1;
        }
    }
    return 0;
}

} // namespace

extern "C" void entry_process_main(const FeatherOS::User::ProgramArguments* arguments)
{
    using namespace FeatherOS::User;
    const uint64_t bad = FirstNonZero(entry_process_registers);
    if (bad != 0)
    {
        Exit(bad);
    }
    if (arguments->argument_count > 1)
    {
        const uint64_t thread =
            Syscall(SyscallNumber::ThreadCreate, reinterpret_cast<uint64_t>(&entry_thread_start));
        uint64_t value = 1;
        if (IsSyscallError(thread) || IsSyscallError(Syscall(SyscallNumber::ThreadJoin, thread,
                                                             reinterpret_cast<uint64_t>(&value))))
        {
            Exit(127);
        }
        Exit(value);
    }
    Exit(0);
}

extern "C" void entry_thread_main(const uint64_t*)
{
    using namespace FeatherOS::User;
    const uint64_t bad = FirstNonZero(entry_thread_registers);
    Syscall(SyscallNumber::ThreadExit, bad == 0 ? 0 : 64 + bad);
    __builtin_trap();
}

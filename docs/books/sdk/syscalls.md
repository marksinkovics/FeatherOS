title: System calls
lede: Programs call the C library, not the kernel. The raw interface is documented in one header.
chips: syscall_abi.h, ABI, libc

Use the C library ([C library (POSIX subset)](topic:posix)) unless the program tests the kernel itself. The library wraps the system calls, keeps `errno`, and hides the differences between x86-64 and AArch64.

## Where the interface is declared

- `src/user/syscall_abi.h`: the numbers (`SyscallNumber`), result codes (`SyscallError*`), `TraceRequest` and the structures that cross the boundary (`FileType` and others). Every number carries a comment with its arguments and result.
- `src/user/syscall.h`: the `Syscall(number, a, b, c)` wrapper that enters the kernel.
- `src/kernel/syscall.h`: the kernel side.
- `docs/development/userspace.md`, section "User Programs And Syscalls": the conventions, path resolution, virtual files, signals and the security invariants.

## Conventions

- x86-64 enters with `int 0x80`, the number in `rax` and the arguments in `rdi`, `rsi`, `rdx`; AArch64 uses `svc #0`, `x8` for the number and `x0` to `x2` for arguments. The result comes back in `rax` or `x0`.
- An error is a result in the top 4095 values (`SyscallErrorBase` is `UINT64_MAX - 4094`; `SyscallErrorFailed` is `UINT64_MAX`). The C library turns the codes into `errno`.
- A call that touches another process, a device or a path outside the program's view needs a right ([Rights and sandboxing](topic:rights)).

## Examples of what exists

- `Exit` (0), `Spawn` (3), `Wait` (4), `ReadClock` (5), `ExtendHeap` (6), `Sleep` (7), `Open` (10), `Read` (11), `Write` (12), `Close` (13), `Seek` (14), `ReadDirectory` (16): the first numbers of the table.
- `Trace` (98): attach, step, registers and memory of another process; this is what the `fdb` debugger uses.

> **Note** The syscall ABI is not a public contract. `docs/development/userspace.md` is the authority when it and this page differ.

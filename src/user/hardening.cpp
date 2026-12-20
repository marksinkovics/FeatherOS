#include "command_line.h"
#include "process.h"
#include "syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// These checks call the kernel directly, since they test the exact errors it returns.
using namespace FeatherOS::User;

// What the signal violations do to a handler's frame, and the code a doctored frame resumes at.
// The offsets are asserted next to each SignalFrame in the kernel's exceptions.cpp.
namespace
{

enum class FrameDoctor : int
{
    None,
    KernelProgramCounter,
    PrivilegedFlags,
    ZeroCheck,
};

FrameDoctor frame_doctor = FrameDoctor::None;
alignas(16) uint8_t landing_stack[4096];

#if defined(__x86_64__)
constexpr size_t ProgramCounterOffset = 144;
constexpr size_t FlagsOffset = 152;
constexpr size_t StackPointerOffset = 160;
// Bytes of the frame the kernel never fills from registers: padding before the FXSAVE area, and
// the FXSAVE bytes software may use.
constexpr size_t GapOffsets[] = {168, 640};
constexpr size_t GapSizes[] = {8, 48};
int doctored_frames = 0;
#elif defined(__aarch64__)
constexpr size_t StackPointerOffset = 264;
constexpr size_t ProgramCounterOffset = 272;
constexpr size_t FlagsOffset = 280;
#endif

void StoreFrame(uint8_t* frame, size_t offset, uint64_t value)
{
    memcpy(frame + offset, &value, sizeof(value));
}

} // namespace

extern "C"
{
    void hardening_doctor_restorer();
    void hardening_landing();
    [[gnu::used]] void hardening_doctor_frame(uint8_t* frame);
    [[gnu::used, noreturn]] void hardening_check_landing(uint64_t state);
}

#if defined(__x86_64__)
// The handler's ret popped the frame's return address, so the frame starts 8 bytes below rsp.
asm(".text\n"
    ".global hardening_doctor_restorer\n"
    ".type hardening_doctor_restorer, @function\n"
    "hardening_doctor_restorer:\n\t"
    "lea -8(%rsp), %rdi\n\t"
    "call hardening_doctor_frame\n\t"
    "mov $34, %eax\n\t"
    "int $0x80\n\t"
    "ud2\n"
    ".size hardening_doctor_restorer, . - hardening_doctor_restorer\n"
    ".global hardening_landing\n"
    ".type hardening_landing, @function\n"
    "hardening_landing:\n\t"
    "pushfq\n\t"
    "pop %rdi\n\t"
    "and $-16, %rsp\n\t"
    "call hardening_check_landing\n\t"
    "ud2\n"
    ".size hardening_landing, . - hardening_landing\n");
#elif defined(__aarch64__)
asm(".text\n"
    ".global hardening_doctor_restorer\n"
    ".type hardening_doctor_restorer, %function\n"
    "hardening_doctor_restorer:\n\t"
    "mov x0, sp\n\t"
    "bl hardening_doctor_frame\n\t"
    "mov x8, #34\n\t"
    "svc #0\n\t"
    "brk #0\n"
    ".size hardening_doctor_restorer, . - hardening_doctor_restorer\n"
    ".global hardening_landing\n"
    ".type hardening_landing, %function\n"
    "hardening_landing:\n\t"
    "mrs x0, nzcv\n\t"
    "bl hardening_check_landing\n\t"
    "brk #0\n"
    ".size hardening_landing, . - hardening_landing\n");
#endif

extern "C" void hardening_doctor_frame(uint8_t* frame)
{
    switch (frame_doctor)
    {
    case FrameDoctor::KernelProgramCounter:
        StoreFrame(frame, ProgramCounterOffset, 0x0000800000000000);
        break;
    case FrameDoctor::PrivilegedFlags:
        StoreFrame(frame, ProgramCounterOffset, reinterpret_cast<uint64_t>(&hardening_landing));
        StoreFrame(frame, StackPointerOffset,
                   reinterpret_cast<uint64_t>(landing_stack + sizeof(landing_stack)));
#if defined(__x86_64__)
        // IOPL 3, NT, TF and AC set, IF clear, CF set.
        StoreFrame(frame, FlagsOffset, 0x3000 | (1U << 14) | (1U << 8) | (1U << 18) | 1);
#elif defined(__aarch64__)
        // NZCV, DAIF and M = EL1h.
        StoreFrame(frame, FlagsOffset, 0xF00003C5);
#endif
        break;
    case FrameDoctor::ZeroCheck:
#if defined(__x86_64__)
        if (doctored_frames++ == 0)
        {
            for (size_t gap = 0; gap < 2; ++gap)
            {
                memset(frame + GapOffsets[gap], 0xA5, GapSizes[gap]);
            }
            break;
        }
        for (size_t gap = 0; gap < 2; ++gap)
        {
            for (size_t index = 0; index < GapSizes[gap]; ++index)
            {
                if (frame[GapOffsets[gap] + index] != 0)
                {
                    exit(1);
                }
            }
        }
        exit(0);
#endif
        break;
    case FrameDoctor::None:
        break;
    }
}

// Reached through a sigreturn the kernel had to sanitise: IF, IOPL, NT, TF and AC must be as
// the kernel set them (x86-64: IF on, the rest off, CF as the frame had it), or NZCV as the frame
// had it.
extern "C" void hardening_check_landing(uint64_t state)
{
#if defined(__x86_64__)
    constexpr uint64_t Forbidden = 0x3000 | (1U << 14) | (1U << 8) | (1U << 18);
    exit((state & Forbidden) == 0 && (state & (1U << 9)) != 0 && (state & 1) != 0 ? 0 : 1);
#elif defined(__aarch64__)
    exit((state & 0xF0000000) == 0xF0000000 ? 0 : 1);
#endif
}

namespace
{

#if defined(__x86_64__)
constexpr uint64_t KernelAddress = 0xFFFF800000000000;
#elif defined(__aarch64__)
constexpr uint64_t KernelAddress = 0xFFFF000000000000;
#endif

uint64_t passed_checks = 0;

void Check(bool passed, const char* name)
{
    if (!passed)
    {
        printf("hardening: failed %s\n", name);
        exit(1);
    }
    ++passed_checks;
}

bool ChildExitedCleanly(const char* command_line)
{
    const uint64_t child = Spawn(command_line);
    uint64_t status = 1;
    return !IsSyscallError(child) && !IsSyscallError(Wait(child, &status)) && status == 0;
}

bool ChildEndedWith(const char* command_line, uint64_t expected)
{
    const uint64_t child = Spawn(command_line);
    uint64_t status = 0;
    return !IsSyscallError(child) && !IsSyscallError(Wait(child, &status)) && status == expected;
}

bool ChildTerminated(const char* command_line)
{
    const uint64_t child = Spawn(command_line);
    uint64_t status = 0;
    return !IsSyscallError(child) && !IsSyscallError(Wait(child, &status)) &&
           (status == ExitStatusFault || status == ExitStatusKernelAccessFault);
}

// Writes the first size bytes of from, or size bytes of 'x' if from is null.
bool WriteFile(const char* path, const char* from, size_t size)
{
    static char buffer[4096];
    const int source = from == nullptr ? -1 : open(from, O_RDONLY);
    const int target = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    memset(buffer, 'x', sizeof(buffer));
    bool written = target >= 0 && (from == nullptr || source >= 0);
    for (size_t done = 0; written && done < size;)
    {
        const size_t part = size - done < sizeof(buffer) ? size - done : sizeof(buffer);
        const ssize_t length =
            source >= 0 ? read(source, buffer, part) : static_cast<ssize_t>(part);
        if (length == 0)
        {
            break;
        }
        written = length > 0 && write(target, buffer, static_cast<size_t>(length)) == length;
        done += static_cast<size_t>(length);
    }
    if (source >= 0)
    {
        close(source);
    }
    return target >= 0 && close(target) == 0 && written;
}

void Store(uint8_t* bytes, size_t offset, uint64_t value, size_t size)
{
    for (size_t index = 0; index < size; ++index)
    {
        bytes[offset + index] = static_cast<uint8_t>(value >> (index * 8));
    }
}

// A valid fixed-address program whose one segment needs more pages than a process may have.
bool WriteOversizedProgram(const char* path)
{
#if defined(__x86_64__)
    constexpr uint16_t Machine = 62;
#elif defined(__aarch64__)
    constexpr uint16_t Machine = 183;
#endif
    constexpr uint64_t Base = 0x400000;
    constexpr size_t HeaderSize = 64;
    constexpr size_t ProgramHeaderSize = 56;
    constexpr uint64_t SegmentSize = 1ULL << 30;
    uint8_t image[HeaderSize + ProgramHeaderSize + 16] = {0x7F, 'E', 'L', 'F', 2, 1, 1};
    Store(image, 16, 2, 2);
    Store(image, 18, Machine, 2);
    Store(image, 20, 1, 4);
    Store(image, 24, Base + HeaderSize + ProgramHeaderSize, 8);
    Store(image, 32, HeaderSize, 8);
    Store(image, 52, HeaderSize, 2);
    Store(image, 54, ProgramHeaderSize, 2);
    Store(image, 56, 1, 2);
    Store(image, HeaderSize, 1, 4);
    Store(image, HeaderSize + 4, 4 | 1, 4);
    Store(image, HeaderSize + 16, Base, 8);
    Store(image, HeaderSize + 24, Base, 8);
    Store(image, HeaderSize + 32, sizeof(image), 8);
    Store(image, HeaderSize + 40, SegmentSize, 8);
    Store(image, HeaderSize + 48, 0x1000, 8);
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    const bool written =
        file >= 0 && write(file, image, sizeof(image)) == static_cast<ssize_t>(sizeof(image));
    return file >= 0 && close(file) == 0 && written;
}

// Spawn reads only a program's segments, so bytes past them do not count against any limit.
bool WriteLongProgram(const char* path, const char* from)
{
    constexpr size_t PaddingSize = 1536 * 1024;
    static char padding[4096];
    if (!WriteFile(path, from, SIZE_MAX))
    {
        return false;
    }
    const int file = open(path, O_WRONLY | O_APPEND);
    bool written = file >= 0;
    for (size_t done = 0; written && done < PaddingSize; done += sizeof(padding))
    {
        written = write(file, padding, sizeof(padding)) == static_cast<ssize_t>(sizeof(padding));
    }
    return file >= 0 && close(file) == 0 && written;
}

// Programs from files other than the initramfs go through the same checks.
void CheckProgramFiles()
{
    Check(Spawn("/tmp/missing") == SyscallErrorNotFound, "Spawn of a missing file");
    Check(Spawn("/tmp") == SyscallErrorIsDirectory, "Spawn of a directory");
    Check(Spawn("/dev/zero") == SyscallErrorNotExecutable, "Spawn of a device");
    Check(Spawn("hello.txt") == SyscallErrorNotExecutable, "Spawn of a text file");
    Check(WriteFile("/tmp/truncated", "/system/echo", 2048) &&
              Spawn("/tmp/truncated") == SyscallErrorNotExecutable,
          "Spawn of a truncated program");
    Check(WriteFile("/tmp/badelf", "/system/badelf", SIZE_MAX), "copying the kernel-half ELF");
    const uint64_t bad_elf = Spawn("/tmp/badelf");
    Check(IsSyscallError(bad_elf) && bad_elf != SyscallErrorNotFound, "kernel-half ELF from /tmp");
    Check(WriteOversizedProgram("/tmp/huge") && Spawn("/tmp/huge") == SyscallErrorNoMemory,
          "Spawn of a program over the page limit");
    const int writer = open("/tmp/huge", O_WRONLY);
    Check(writer >= 0 && Spawn("/tmp/huge") == SyscallErrorBusy && close(writer) == 0,
          "Spawn of a program open for writing");
    uint64_t status = 1;
    const uint64_t long_program =
        WriteLongProgram("/tmp/long", "/system/sleep") ? Spawn("/tmp/long 0") : SyscallErrorFailed;
    Check(!IsSyscallError(long_program) && !IsSyscallError(Wait(long_program, &status)) &&
              status == 0,
          "Spawn of a program file over 1 MiB");
    char original[MaximumPathLength];
    char long_path[MaximumCommandLineLength - 2];
    memset(long_path, 'p', sizeof(long_path) - 1);
    long_path[0] = '.';
    long_path[1] = '/';
    long_path[sizeof(long_path) - 1] = '\0';
    Check(getcwd(original, sizeof(original)) != nullptr && chdir("/tmp") == 0 &&
              Spawn(long_path) == SyscallErrorNameTooLong && chdir(original) == 0,
          "Spawn of a path too long once resolved");
    Check(unlink("/tmp/truncated") == 0 && unlink("/tmp/badelf") == 0 && unlink("/tmp/huge") == 0 &&
              unlink("/tmp/long") == 0,
          "removing the program files");
}

volatile uint8_t* shared_page = nullptr;
int reader_started = 0;

// Keeps reading on its own CPU, so its TLB holds the page while the main thread returns it.
void* ReadSharedPage(void*)
{
    for (unsigned long sum = 0;; sum += shared_page[0])
    {
        __atomic_store_n(&reader_started, 1, __ATOMIC_RELEASE);
    }
}

// Syscall copies racing another thread that unmaps the pages they touch: each copy either
// completes or fails with EFAULT, and the kernel never faults. The reader never touches the
// pages itself; only the kernel does.
constexpr size_t CopySize = 512;
uintptr_t copy_target = 0;
int copy_stop = 0;
unsigned long copy_progress = 0;
unsigned long copy_bad = 0;
int copy_zero = -1;
int copy_null = -1;

bool CopyOutcomeAllowed(ssize_t result)
{
    return result == static_cast<ssize_t>(CopySize) || (result == -1 && errno == EFAULT);
}

void* HeapCopyReader(void*)
{
    while (__atomic_load_n(&copy_stop, __ATOMIC_ACQUIRE) == 0)
    {
        const uintptr_t base = __atomic_load_n(&copy_target, __ATOMIC_ACQUIRE);
        if (base == 0)
        {
            continue;
        }
        // The second pair starts in the page below, which stays mapped, and ends in the one that
        // comes and goes.
        const uintptr_t addresses[] = {base + 1024, base - 256};
        for (const uintptr_t address : addresses)
        {
            auto* buffer = reinterpret_cast<void*>(address);
            if (!CopyOutcomeAllowed(read(copy_zero, buffer, CopySize)) ||
                !CopyOutcomeAllowed(write(copy_null, buffer, CopySize)))
            {
                __atomic_fetch_add(&copy_bad, 1, __ATOMIC_RELAXED);
            }
        }
        __atomic_fetch_add(&copy_progress, 1, __ATOMIC_RELAXED);
    }
    return nullptr;
}

void* StackCopyReader(void*)
{
    while (__atomic_load_n(&copy_stop, __ATOMIC_ACQUIRE) == 0)
    {
        auto* buffer =
            reinterpret_cast<const void*>(__atomic_load_n(&copy_target, __ATOMIC_ACQUIRE));
        if (!CopyOutcomeAllowed(write(copy_null, buffer, CopySize)))
        {
            __atomic_fetch_add(&copy_bad, 1, __ATOMIC_RELAXED);
        }
        __atomic_fetch_add(&copy_progress, 1, __ATOMIC_RELAXED);
    }
    return nullptr;
}

uint64_t MonotonicMilliseconds()
{
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

bool StartCopyReader(void* (*reader)(void*), pthread_t* thread)
{
    copy_zero = open("/dev/zero", O_RDONLY);
    copy_null = open("/dev/null", O_WRONLY);
    return copy_zero >= 0 && copy_null >= 0 &&
           pthread_create(thread, nullptr, reader, nullptr) == 0;
}

bool FinishCopyReader(pthread_t thread)
{
    __atomic_store_n(&copy_stop, 1, __ATOMIC_RELEASE);
    pthread_join(thread, nullptr);
    return __atomic_load_n(&copy_bad, __ATOMIC_RELAXED) == 0 &&
           __atomic_load_n(&copy_progress, __ATOMIC_RELAXED) > 0;
}

bool CopiesRacingHeapShrink()
{
    pthread_t reader;
    // Thread creation, and anything else that may allocate, comes before the break is moved.
    if (!StartCopyReader(HeapCopyReader, &reader) || sbrk(4096) == reinterpret_cast<void*>(-1))
    {
        return false;
    }
    const uintptr_t top = reinterpret_cast<uintptr_t>(sbrk(0));
    const uintptr_t padding = (0 - top) & 4095;
    if (padding != 0 && sbrk(static_cast<intptr_t>(padding)) == reinterpret_cast<void*>(-1))
    {
        return false;
    }
    __atomic_store_n(&copy_target, reinterpret_cast<uintptr_t>(sbrk(0)), __ATOMIC_RELEASE);
    bool moved = true;
    const uint64_t start = MonotonicMilliseconds();
    for (int round = 0; round < 2000 && moved; ++round)
    {
        moved =
            sbrk(4096) != reinterpret_cast<void*>(-1) && sbrk(-4096) != reinterpret_cast<void*>(-1);
        if (round % 16 == 0 && MonotonicMilliseconds() - start > 3000)
        {
            break;
        }
    }
    return FinishCopyReader(reader) && moved;
}

void* PublishStackBuffer(void*)
{
    volatile char local[CopySize];
    for (volatile char& byte : local)
    {
        byte = 1;
    }
    __atomic_store_n(&copy_target, reinterpret_cast<uintptr_t>(&local[0]), __ATOMIC_RELEASE);
    // Gives the reader time to be in the middle of a copy when the thread ends.
    const unsigned long seen = __atomic_load_n(&copy_progress, __ATOMIC_RELAXED);
    for (int spin = 0; spin < 200000 && __atomic_load_n(&copy_progress, __ATOMIC_RELAXED) == seen;
         ++spin)
    {
    }
    return nullptr;
}

bool CopiesRacingStackRelease()
{
    pthread_t reader;
    if (!StartCopyReader(StackCopyReader, &reader))
    {
        return false;
    }
    bool joined = true;
    for (int round = 0; round < 200 && joined; ++round)
    {
        pthread_t thread;
        joined = pthread_create(&thread, nullptr, PublishStackBuffer, nullptr) == 0 &&
                 pthread_join(thread, nullptr) == 0;
    }
    return FinishCopyReader(reader) && joined;
}

// Large stack buffers the program has not touched yet, passed to calls that check them before
// copying: the stack grows for them as it does for the program's own accesses.
constexpr size_t StackBufferSize = 16384;

[[gnu::noinline]] bool UntouchedStackBuffers()
{
    char in[StackBufferSize];
    char out[StackBufferSize];
    const int zero = open("/dev/zero", O_RDONLY);
    const int null = open("/dev/null", O_WRONLY);
    const bool copied = zero >= 0 && null >= 0 &&
                        read(zero, in, sizeof(in)) == static_cast<ssize_t>(sizeof(in)) &&
                        write(null, out, sizeof(out)) == static_cast<ssize_t>(sizeof(out)) &&
                        in[0] == 0 && in[sizeof(in) - 1] == 0;
    close(zero);
    close(null);
    return copied;
}

// Walks down the stack a page at a time with one-byte reads: each page of the stack maps, and the
// walk ends in EFAULT at the stack's guard page, within the pages the stack may have.
bool StackLimitHolds()
{
    constexpr int Usable = static_cast<int>(FeatherOS::User::StackRegionPages) - 1;
    const int zero = open("/dev/zero", O_RDONLY);
    volatile char marker = 0;
    auto page = reinterpret_cast<uintptr_t>(&marker) & ~static_cast<uintptr_t>(4095);
    int pages = 0;
    bool stopped = false;
    while (zero >= 0 && !stopped && pages <= Usable + 1)
    {
        stopped = read(zero, reinterpret_cast<void*>(page), 1) != 1;
        pages += stopped ? 0 : 1;
        page -= 4096;
    }
    const bool refused = stopped && errno == EFAULT;
    close(zero);
    return refused && pages >= Usable / 2 && pages <= Usable;
}

void* UntouchedStackBuffersInThread(void*)
{
    return UntouchedStackBuffers() ? reinterpret_cast<void*>(1) : nullptr;
}

bool StackBuffersGrowTheStack()
{
    void* thread_result = nullptr;
    pthread_t thread;
    return UntouchedStackBuffers() &&
           pthread_create(&thread, nullptr, UntouchedStackBuffersInThread, nullptr) == 0 &&
           pthread_join(thread, &thread_result) == 0 && thread_result != nullptr &&
           StackLimitHolds();
}

// Two threads of one process wait for the same child: one reaps it, the other must get ECHILD,
// not a stale answer from a record the first freed.
uint64_t waiter_child = 0;

void* WaitForChild(void*)
{
    uint64_t status = 0;
    return reinterpret_cast<void*>(Wait(waiter_child, &status));
}

bool TwoWaitersOneChild()
{
    waiter_child = Spawn("sleep 0.3");
    pthread_t waiters[2];
    void* results[2] = {};
    if (IsSyscallError(waiter_child) ||
        pthread_create(&waiters[0], nullptr, WaitForChild, nullptr) != 0 ||
        pthread_create(&waiters[1], nullptr, WaitForChild, nullptr) != 0 ||
        pthread_join(waiters[0], &results[0]) != 0 || pthread_join(waiters[1], &results[1]) != 0)
    {
        return false;
    }
    const auto first = reinterpret_cast<uint64_t>(results[0]);
    const auto second = reinterpret_cast<uint64_t>(results[1]);
    return (!IsSyscallError(first) && second == SyscallErrorNotChild) ||
           (!IsSyscallError(second) && first == SyscallErrorNotChild);
}

// The main thread ends with pthread_exit while two threads run; the process goes on, and one
// thread joins the other for its value, whether that one still runs when the join starts or
// ended long before it.
pthread_t exit_worker;
uint64_t worker_sleep_ms = 0;
uint64_t joiner_sleep_ms = 0;

void* ReturnAfterSleep(void*)
{
    if (worker_sleep_ms != 0)
    {
        Sleep(worker_sleep_ms);
    }
    return reinterpret_cast<void*>(42);
}

void* JoinWorker(void*)
{
    if (joiner_sleep_ms != 0)
    {
        Sleep(joiner_sleep_ms);
    }
    void* value = nullptr;
    const int joined = pthread_join(exit_worker, &value);
    exit(joined == 0 && value == reinterpret_cast<void*>(42) ? 0 : 3);
}

[[noreturn]] void MainThreadExitsFirst(uint64_t worker_ms, uint64_t joiner_ms)
{
    worker_sleep_ms = worker_ms;
    joiner_sleep_ms = joiner_ms;
    pthread_t joiner;
    if (pthread_create(&exit_worker, nullptr, ReturnAfterSleep, nullptr) != 0 ||
        pthread_create(&joiner, nullptr, JoinWorker, nullptr) != 0)
    {
        exit(2);
    }
    pthread_exit(nullptr);
}

void DoctoredHandler(int) {}

// Handler for the doctored-frame modes; the restorer is the one that edits the frame.
void RaiseWithDoctoredRestorer(FrameDoctor doctor, uint64_t mask = 0)
{
    frame_doctor = doctor;
    const SignalAction action = {reinterpret_cast<uint64_t>(&DoctoredHandler), mask, 0,
                                 reinterpret_cast<uint64_t>(&hardening_doctor_restorer)};
    if (Syscall(SyscallNumber::SignalAction, SignalUser1, reinterpret_cast<uint64_t>(&action)) != 0)
    {
        exit(2);
    }
    kill(getpid(), SIGUSR1);
}

#if defined(__x86_64__)
// Raises a second signal that stays blocked until the first handler's frame is restored.
void RaisingHandler(int)
{
    kill(getpid(), SIGUSR2);
}
#endif

void RunSignalViolation(const char* name)
{
    if (strcmp(name, "signal-unmapped-handler") == 0)
    {
        struct sigaction action = {};
        action.sa_handler = reinterpret_cast<sighandler_t>(0x00007FFFFFFFF000);
        sigaction(SIGUSR1, &action, nullptr);
        kill(getpid(), SIGUSR1);
    }
    else if (strcmp(name, "signal-return-kernel-pc") == 0)
    {
        RaiseWithDoctoredRestorer(FrameDoctor::KernelProgramCounter);
    }
    else if (strcmp(name, "signal-return-flags") == 0)
    {
        RaiseWithDoctoredRestorer(FrameDoctor::PrivilegedFlags);
    }
#if defined(__x86_64__)
    else if (strcmp(name, "signal-frame-zeroed") == 0)
    {
        frame_doctor = FrameDoctor::ZeroCheck;
        const uint64_t restorer = reinterpret_cast<uint64_t>(&hardening_doctor_restorer);
        const SignalAction first = {reinterpret_cast<uint64_t>(&RaisingHandler),
                                    1ULL << SignalUser2, 0, restorer};
        const SignalAction second = {reinterpret_cast<uint64_t>(&DoctoredHandler), 0, 0, restorer};
        if (Syscall(SyscallNumber::SignalAction, SignalUser1, reinterpret_cast<uint64_t>(&first)) !=
                0 ||
            Syscall(SyscallNumber::SignalAction, SignalUser2,
                    reinterpret_cast<uint64_t>(&second)) != 0)
        {
            exit(2);
        }
        kill(getpid(), SIGUSR1);
    }
#elif defined(__aarch64__)
    else if (strcmp(name, "signal-misaligned-handler") == 0)
    {
        struct sigaction action = {};
        action.sa_handler =
            reinterpret_cast<sighandler_t>(reinterpret_cast<uintptr_t>(&DoctoredHandler) + 2);
        sigaction(SIGUSR1, &action, nullptr);
        kill(getpid(), SIGUSR1);
    }
#endif
}

// Calls a right guards, each safe to make with the right: it fails for a reason of its own, never
// reaches the hardware. A child cuts one right with Restrict, and each call must then give EPERM
// while the others still pass the gate.
uint64_t CallPower()
{
    return Shutdown(99);
}

uint64_t CallNetAdmin()
{
    return ExchangeNetworkSettings(nullptr, nullptr, 1);
}

uint64_t CallMount()
{
    return Mount("none", "/tmp/no-such-mount-point", "nosuchfs", 0);
}

uint64_t CallUnmount()
{
    return Unmount("/home/no-such-mount-point");
}

uint64_t CallEject()
{
    return Eject("nosuchdisk");
}

uint64_t CallTime()
{
    return SetClock(UINT64_MAX);
}

using RightCall = uint64_t (*)();

bool AllPass(const RightCall* calls, size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (calls[index]() == SyscallErrorNotPermitted)
        {
            return false;
        }
    }
    return true;
}

bool AllRefused(const RightCall* calls, size_t count)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (calls[index]() != SyscallErrorNotPermitted)
        {
            return false;
        }
    }
    return true;
}

bool OwnRights(uint64_t* rights)
{
    ProcessCredentials own = {};
    if (IsSyscallError(ReadCredentials(&own)))
    {
        return false;
    }
    *rights = own.rights;
    return true;
}

// Before the cut every call passes the gate and the rights are all of them; after it the guarded
// calls are refused, the others still pass, and the rights are all but the cut one.
bool CutRight(uint64_t right, const RightCall* guarded, size_t guarded_count,
              const RightCall* others, size_t other_count)
{
    uint64_t rights = 0;
    if (!AllPass(guarded, guarded_count) || !AllPass(others, other_count) || !OwnRights(&rights) ||
        rights != RightsAll)
    {
        return false;
    }
    if (Restrict(RightsAll & ~right) != 0 || !OwnRights(&rights) || rights != (RightsAll & ~right))
    {
        return false;
    }
    return AllRefused(guarded, guarded_count) && AllPass(others, other_count);
}

bool OwnIdsAre(uint32_t user, uint32_t group)
{
    ProcessCredentials own = {};
    return !IsSyscallError(ReadCredentials(&own)) && own.user == user && own.real_user == user &&
           own.saved_user == user && own.group == group && own.real_group == group &&
           own.saved_group == group && own.group_count == 0;
}

// What a process started by init's descendants has: uid 0 and gid 0 in all three, no groups, every
// right, and no flags.
bool InitialCredentials()
{
    ProcessCredentials own = {};
    return !IsSyscallError(ReadCredentials(&own)) && OwnIdsAre(0, 0) && own.rights == RightsAll &&
           own.flags == 0 && own.view_count == 0;
}

bool PowerCut()
{
    // A session leader, so that the guard of the right is the only thing between it and Shutdown.
    const RightCall guarded[] = {CallPower};
    const RightCall others[] = {CallTime};
    return setsid() > 0 && CutRight(RightPower, guarded, 1, others, 1) &&
           Shutdown(ShutdownPowerOff) == SyscallErrorNotPermitted &&
           Shutdown(ShutdownRestart) == SyscallErrorNotPermitted;
}

bool NetAdminCut()
{
    const RightCall guarded[] = {CallNetAdmin};
    const RightCall others[] = {CallTime, CallMount};
    return CutRight(RightNetAdmin, guarded, 1, others, 2);
}

bool MountCut()
{
    const RightCall guarded[] = {CallMount, CallUnmount, CallEject};
    const RightCall others[] = {CallTime, CallNetAdmin};
    return CutRight(RightMount, guarded, 3, others, 2);
}

bool TimeCut()
{
    const RightCall guarded[] = {CallTime};
    const RightCall others[] = {CallMount, CallNetAdmin};
    const uint64_t before = ReadClock();
    const bool cut = CutRight(RightTime, guarded, 1, others, 2);
    // The refused call changed nothing: the wall clock is still near where it was.
    const uint64_t after = ReadClock();
    return cut && after >= before && after - before < 60ULL * 1000000000ULL;
}

SpawnRequest IdentityRequest()
{
    SpawnRequest request = {};
    request.flags = SpawnSetIdentity;
    request.user = 1000;
    request.group = 1000;
    return request;
}

// SpawnWith to another identity passes Derive for a holder of Identity (and fails at the missing
// file), and is refused once Identity is cut, with SetUserIds and SetGroupIds, which change
// nothing.
bool IdentityCut()
{
    const SpawnRequest request = IdentityRequest();
    if (SpawnWith("no-such-hardening-program", &request) != SyscallErrorNotFound)
    {
        return false;
    }
    if (Restrict(RightsAll & ~RightIdentity) != 0)
    {
        return false;
    }
    return SpawnWith("no-such-hardening-program", &request) == SyscallErrorNotPermitted &&
           SetUserIds(1000, 1000, 1000) == SyscallErrorNotPermitted &&
           SetUserIds(0, 1000, KeepId) == SyscallErrorNotPermitted &&
           SetGroupIds(1000, 1000, 1000) == SyscallErrorNotPermitted && OwnIdsAre(0, 0);
}

// A uid 1000 process may not write on the first console, nor become uid 0 again by any call, and
// what it starts with a plain Spawn has neither Service nor Identity.
bool UserDrop()
{
    // The group first: once the uid is 1000 the gids are no longer the process's to change.
    if (SetGroupIds(100, 100, 100) != 0 || SetUserIds(1000, 1000, 1000) != 0 ||
        !OwnIdsAre(1000, 100))
    {
        return false;
    }
    return WriteCharacter('x') == SyscallErrorNotPermitted &&
           SetUserIds(0, 0, 0) == SyscallErrorNotPermitted &&
           SetUserIds(KeepId, 0, KeepId) == SyscallErrorNotPermitted &&
           SetUserIds(0, KeepId, KeepId) == SyscallErrorNotPermitted &&
           SetUserIds(KeepId, KeepId, 0) == SyscallErrorNotPermitted &&
           SetGroupIds(0, 0, 0) == SyscallErrorNotPermitted && OwnIdsAre(1000, 100) &&
           ChildExitedCleanly("hardening rights-user");
}

bool UserChild()
{
    ProcessCredentials own = {};
    return OwnIdsAre(1000, 100) && !IsSyscallError(ReadCredentials(&own)) &&
           own.rights == (RightsAll & ~(RightService | RightIdentity)) &&
           SetUserIds(0, 0, 0) == SyscallErrorNotPermitted &&
           WriteCharacter('x') == SyscallErrorNotPermitted;
}

constexpr uint64_t InheritedCut = RightPower | RightTime;

// A plain Spawn by a process that restricted itself gives the child the same cut, and the child
// cannot take any of it back, by Restrict or by asking SpawnWith for more.
bool RestrictedParent()
{
    return Restrict(RightsAll & ~InheritedCut) == 0 &&
           ChildExitedCleanly("hardening rights-inherited");
}

bool InheritedChild()
{
    uint64_t rights = 0;
    SpawnRequest all = {};
    all.flags = SpawnSetRights;
    all.rights = RightsAll;
    const RightCall power[] = {CallPower};
    const RightCall time[] = {CallTime};
    const RightCall kept[] = {CallNetAdmin, CallMount};
    return OwnRights(&rights) && rights == (RightsAll & ~InheritedCut) && setsid() > 0 &&
           AllRefused(power, 1) && AllRefused(time, 1) && AllPass(kept, 2) &&
           Restrict(RightsAll) == 0 && OwnRights(&rights) &&
           rights == (RightsAll & ~InheritedCut) &&
           SpawnWith("echo", &all) == SyscallErrorNotPermitted && AllRefused(power, 1);
}

uint64_t LiveCredentialObjects()
{
    FILE* file = fopen("/proc/stat", "r");
    if (file == nullptr)
    {
        return UINT64_MAX;
    }
    char line[64];
    uint64_t count = UINT64_MAX;
    while (fgets(line, sizeof(line), file) != nullptr)
    {
        constexpr char Key[] = "Credentials:";
        if (strncmp(line, Key, sizeof(Key) - 1) == 0)
        {
            char* end = nullptr;
            const unsigned long long value = strtoull(line + sizeof(Key) - 1, &end, 10);
            if (end != line + sizeof(Key) - 1)
            {
                count = value;
            }
        }
    }
    fclose(file);
    return count;
}

// Whatever a spawn made for a child, finished or refused, is freed once the child is reaped: the
// count of live objects is where it was. Processes of the system may come and go, so it gets a
// second to settle.
bool CredentialsDoNotLeak()
{
    const uint64_t before = LiveCredentialObjects();
    const SpawnRequest identity = IdentityRequest();
    SpawnRequest reserved = {};
    reserved.flags = SpawnSetRights;
    reserved.rights = 1ULL << 40;
    bool good = before != UINT64_MAX;
    for (int round = 0; good && round < 24; ++round)
    {
        uint64_t status = 1;
        const uint64_t child = SpawnWith("echo", &identity);
        good = !IsSyscallError(child) && !IsSyscallError(Wait(child, &status)) && status == 0;
        good = good && SpawnWith("no-such-hardening-program", &identity) == SyscallErrorNotFound;
        good = good && SpawnWith("echo", &reserved) == SyscallErrorInvalidArgument;
        good = good && ChildExitedCleanly("hardening rights-restrict-only");
        good = good && ChildEndedWith("hardening rights-user-only", 0);
    }
    for (int wait = 0; good && wait < 20; ++wait)
    {
        if (LiveCredentialObjects() == before)
        {
            return true;
        }
        Sleep(50);
    }
    return false;
}

// write-code writes to this function's own code. GCC 14 at -O2 inlines it into main and drops the
// copy whose address that takes, so the link fails unless it stays out of line.
[[noreturn, gnu::noinline]] void RunViolation(const char* name)
{
    if (strcmp(name, "exec-heap") == 0)
    {
        void* page = sbrk(4096);
        auto* code = static_cast<volatile uint32_t*>(page);
#if defined(__x86_64__)
        *code = 0xC3;
#elif defined(__aarch64__)
        *code = 0xD65F03C0;
#endif
        reinterpret_cast<void (*)()>(page)();
    }
    else if (strcmp(name, "freed-heap") == 0)
    {
        auto* page = static_cast<volatile uint8_t*>(sbrk(2 * 4096));
        page[4096] = 1;
        sbrk(-2 * 4096);
        page[4096] = 2;
    }
    else if (strcmp(name, "freed-heap-threads") == 0)
    {
        auto* pages = static_cast<volatile uint8_t*>(sbrk(2 * 4096));
        shared_page = pages + 4096;
        shared_page[0] = 1;
        pthread_t reader = 0;
        pthread_create(&reader, nullptr, ReadSharedPage, nullptr);
        while (__atomic_load_n(&reader_started, __ATOMIC_ACQUIRE) == 0)
        {
        }
        sbrk(-2 * 4096);
        // Without a shootdown the reader would go on through its stale translation.
        Sleep(500);
    }
    else if (strcmp(name, "copy-race-heap") == 0)
    {
        exit(CopiesRacingHeapShrink() ? 0 : 1);
    }
    else if (strcmp(name, "copy-race-stack") == 0)
    {
        exit(CopiesRacingStackRelease() ? 0 : 1);
    }
    else if (strcmp(name, "stack-buffers") == 0)
    {
        exit(StackBuffersGrowTheStack() ? 0 : 1);
    }
    else if (strcmp(name, "two-waiters") == 0)
    {
        exit(TwoWaitersOneChild() ? 0 : 1);
    }
    else if (strcmp(name, "main-thread-exits-running") == 0)
    {
        MainThreadExitsFirst(300, 0);
    }
    else if (strcmp(name, "main-thread-exits-ended") == 0)
    {
        MainThreadExitsFirst(0, 300);
    }
    else if (strcmp(name, "write-code") == 0)
    {
        *reinterpret_cast<volatile uint8_t*>(&RunViolation) = 0;
    }
    else if (strcmp(name, "kernel-read") == 0)
    {
        (void)*reinterpret_cast<volatile uint64_t*>(KernelAddress);
    }
    else if (strcmp(name, "bad-syscall") == 0)
    {
        Syscall(static_cast<SyscallNumber>(99));
    }
    else if (strcmp(name, "rights-initial") == 0)
    {
        exit(InitialCredentials() ? 0 : 1);
    }
    else if (strcmp(name, "rights-power") == 0)
    {
        exit(PowerCut() ? 0 : 1);
    }
    else if (strcmp(name, "rights-net-admin") == 0)
    {
        exit(NetAdminCut() ? 0 : 1);
    }
    else if (strcmp(name, "rights-mount") == 0)
    {
        exit(MountCut() ? 0 : 1);
    }
    else if (strcmp(name, "rights-time") == 0)
    {
        exit(TimeCut() ? 0 : 1);
    }
    else if (strcmp(name, "rights-identity") == 0)
    {
        exit(IdentityCut() ? 0 : 1);
    }
    else if (strcmp(name, "rights-drop") == 0)
    {
        exit(UserDrop() ? 0 : 1);
    }
    else if (strcmp(name, "rights-user") == 0)
    {
        exit(UserChild() ? 0 : 1);
    }
    else if (strcmp(name, "rights-restrict") == 0)
    {
        exit(RestrictedParent() ? 0 : 1);
    }
    else if (strcmp(name, "rights-inherited") == 0)
    {
        exit(InheritedChild() ? 0 : 1);
    }
    else if (strcmp(name, "rights-restrict-only") == 0)
    {
        exit(Restrict(RightsAll & ~RightPower) == 0 ? 0 : 1);
    }
    else if (strcmp(name, "rights-user-only") == 0)
    {
        exit(SetUserIds(1000, 1000, 1000) == 0 ? 0 : 1);
    }
    else
    {
        RunSignalViolation(name);
    }
    exit(0);
}

// sigaction refuses handlers and restorers outside user space, leaving the old action in place.
void CheckSignalActions()
{
    const uint64_t libc_restorer = reinterpret_cast<uint64_t>(&hardening_doctor_restorer);
    const uint64_t valid_handler = reinterpret_cast<uint64_t>(&DoctoredHandler);
    const SignalAction handlers[] = {
        {0x0000800000000000, 0, 0, libc_restorer},
        {KernelAddress, 0, 0, libc_restorer},
        {valid_handler, 0, 0, KernelAddress},
    };
    bool refused = true;
    for (const SignalAction& action : handlers)
    {
        refused =
            refused && Syscall(SyscallNumber::SignalAction, SignalUser1,
                               reinterpret_cast<uint64_t>(&action)) == SyscallErrorInvalidArgument;
    }
    Check(refused, "a signal handler or restorer outside user space");
    struct sigaction bad = {};
    bad.sa_handler = reinterpret_cast<sighandler_t>(0x0000800000000000);
    Check(sigaction(SIGUSR1, &bad, nullptr) == -1 && errno == EINVAL,
          "libc sigaction with a non-canonical handler");
    struct sigaction now = {};
    Check(sigaction(SIGUSR1, nullptr, &now) == 0 && now.sa_handler == SIG_DFL,
          "the signal action after refusals");
}

// Zero-length ranges are valid wherever they are, even at address 0.
void CheckZeroLengthRanges()
{
    Check(FeatherOS::User::WriteFile(1, nullptr, 0) == 0, "an empty console write");
    Check(PollDescriptors(nullptr, 0, 0) == 0, "a poll with no entries");
    uint64_t ends[2] = {};
    Check(CreatePipe(ends, 0) == 0 && FeatherOS::User::WriteFile(ends[1], nullptr, 0) == 0 &&
              ReadFile(ends[0], nullptr, 0) == 0,
          "empty pipe reads and writes");
    CloseFile(ends[1]);
    char unused;
    Check(ReadFile(ends[0], &unused, 1) == 0 && ReadFile(ends[0], nullptr, 0) == 0,
          "reading a closed pipe's end");
    CloseFile(ends[0]);
    const uint64_t file = OpenFile("/tmp/zero", OpenCreate | OpenTruncate | OpenRead | OpenWrite);
    Check(!IsSyscallError(file) && FeatherOS::User::WriteFile(file, nullptr, 0) == 0 &&
              ReadFile(file, nullptr, 0) == 0,
          "empty file reads and writes");
    CloseFile(file);
    RemoveFile("/tmp/zero");

    // An empty datagram to itself over loopback, received into no buffer.
    SocketAddress self = {.family = static_cast<uint16_t>(SocketFamilyIpv4),
                          .port = 7009,
                          .scope = 0,
                          .address = {127, 0, 0, 1}};
    const uint64_t socket = CreateSocket(SocketFamilyIpv4, SocketDatagram, 0);
    const SocketMessage empty = {.buffer = 0, .length = 0, .address = 0};
    const SocketMessage to_self = {
        .buffer = 0, .length = 0, .address = reinterpret_cast<uint64_t>(&self)};
    Check(!IsSyscallError(socket) && Bind(socket, &self) == 0 && SendTo(socket, &to_self, 0) == 0 &&
              ReceiveFrom(socket, &empty, 0) == 0,
          "an empty datagram");
    CloseFile(socket);
}

} // namespace

constexpr char Help[] =
    "usage: hardening\n"
    "Runs 94 checks that the kernel rejects bad syscalls, pointers, program files,\n"
    "and memory violations from user programs.";

int main(int argc, char** argv)
{
    if (HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc == 2)
    {
        RunViolation(argv[1]);
    }

    char buffer[16];
    const auto* kernel_text = reinterpret_cast<const char*>(KernelAddress);
    Check(ReadLine(reinterpret_cast<char*>(KernelAddress), sizeof(buffer), ">") ==
              SyscallErrorBadAddress,
          "kernel ReadLine buffer");
    Check(ReadLine(buffer, sizeof(buffer), kernel_text) == SyscallErrorBadAddress,
          "kernel ReadLine prompt");
    Check(Spawn(kernel_text) == SyscallErrorBadAddress, "kernel Spawn command line");
    Check(Spawn("echo", 0, kernel_text) == SyscallErrorBadAddress, "kernel Spawn environment");
    Check(Wait(123456, nullptr) == SyscallErrorNotChild, "Wait for a non-child");
    Check(ExtendHeap(static_cast<uint64_t>(INT64_MAX)) == SyscallErrorInvalidArgument,
          "oversized ExtendHeap");
    Check(ExtendHeap(static_cast<uint64_t>(INT64_MIN)) == SyscallErrorInvalidArgument,
          "shrinking the heap below its start");
    Check(Sleep(UINT64_MAX) == SyscallErrorInvalidArgument, "oversized Sleep");
    Check(Syscall(SyscallNumber::ThreadCreate, KernelAddress, 0, 0) == SyscallErrorInvalidArgument,
          "a thread starting in the kernel");
    Check(Syscall(SyscallNumber::ThreadJoin, 2, KernelAddress) == SyscallErrorBadAddress,
          "kernel ThreadJoin value");
    const uint64_t bad_elf = Spawn("badelf");
    Check(IsSyscallError(bad_elf) && bad_elf != SyscallErrorNotFound, "kernel-half ELF");
    Check(Spawn("stackelf") == SyscallErrorNotExecutable, "an ELF segment in the stack window");
    Check(ChildExitedCleanly("entryregs"), "a new program starting with no kernel register values");
    Check(ChildExitedCleanly("entryregs thread"),
          "a new thread starting with no kernel register values");
    CheckProgramFiles();
    CheckZeroLengthRanges();

    Check(ChildTerminated("hardening exec-heap"), "executing the heap");
    Check(ChildTerminated("hardening freed-heap"), "using a page the heap returned");
    Check(ChildTerminated("hardening freed-heap-threads"),
          "a thread on another CPU using a page the heap returned");
    Check(ChildExitedCleanly("hardening copy-race-heap"),
          "system calls copying through pages another thread's sbrk returns");
    Check(ChildExitedCleanly("hardening copy-race-stack"),
          "system calls copying through the stack of a thread being joined");
    Check(ChildExitedCleanly("hardening stack-buffers"),
          "system calls on stack buffers the program has not touched, to the stack's limit");
    Check(ChildExitedCleanly("hardening two-waiters"),
          "two threads waiting for one child: one reaps it, the other gets ECHILD");
    Check(ChildExitedCleanly("hardening main-thread-exits-running"),
          "joining a running thread from another after the main thread called pthread_exit");
    Check(ChildExitedCleanly("hardening main-thread-exits-ended"),
          "joining an ended thread from another after the main thread called pthread_exit");
    Check(ChildTerminated("hardening write-code"), "writing code");
    Check(ChildTerminated("hardening kernel-read"), "reading kernel memory");
    Check(ChildTerminated("hardening bad-syscall"), "invalid syscall number");
    CheckSignalActions();
    Check(ChildTerminated("hardening signal-unmapped-handler"),
          "a signal handler at an unmapped address");
    Check(ChildEndedWith("hardening signal-return-kernel-pc",
                         ExitStatusSignalBase + SignalSegmentationFault),
          "a sigreturn frame with a kernel program counter");
    Check(ChildExitedCleanly("hardening signal-return-flags"),
          "a sigreturn frame with privileged flags");
#if defined(__x86_64__)
    Check(ChildExitedCleanly("hardening signal-frame-zeroed"),
          "a signal frame with no stale kernel bytes");
#elif defined(__aarch64__)
    Check(ChildTerminated("hardening signal-misaligned-handler"),
          "a signal handler at a misaligned address");
#endif

    Check(ChildExitedCleanly("hardening rights-initial"),
          "a child of the shell has uid 0, gid 0, every right and no flags");
    Check(ChildExitedCleanly("hardening rights-power"),
          "Shutdown from a session leader without Power is refused and the system stays up");
    Check(ChildExitedCleanly("hardening rights-net-admin"),
          "NetworkSettings changes without NetAdmin are refused");
    Check(ChildExitedCleanly("hardening rights-mount"),
          "Mount, Unmount and Eject without Mount are refused");
    Check(ChildExitedCleanly("hardening rights-time"), "SetClock without Time is refused");
    Check(ChildExitedCleanly("hardening rights-identity"),
          "SpawnWith and SetUserIds without Identity are refused");
    Check(ChildExitedCleanly("hardening rights-drop"),
          "after SetUserIds to 1000 the console and uid 0 are out of reach");
    Check(ChildExitedCleanly("hardening rights-restrict"),
          "a plain Spawn by a process that restricted itself passes the cut on");
    Check(CredentialsDoNotLeak(), "spawns, refusals and exits leave no credentials behind");

    constexpr uint64_t ChildLimit = 16;
    uint64_t children[ChildLimit];
    for (uint64_t& child : children)
    {
        child = Spawn("sleep 0.3");
        Check(!IsSyscallError(child), "spawning up to the child limit");
    }
    Check(IsSyscallError(Spawn("sleep 0.3")), "spawning past the child limit");
    Check(Shutdown(ShutdownPowerOff) == SyscallErrorNotPermitted, "shutdown from a program");
    for (const uint64_t child : children)
    {
        uint64_t status;
        Check(!IsSyscallError(Wait(child, &status)) && status == 0, "waiting for children");
    }

    printf("hardening: %llu checks passed\n", static_cast<unsigned long long>(passed_checks));
    return 0;
}

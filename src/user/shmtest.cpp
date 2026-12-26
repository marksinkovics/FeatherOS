#include "command_line.h"
#include "proc_values.h"
#include "syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace
{

namespace User = FeatherOS::User;

// Page-cache growth (read-ahead of the spawned child's ELF) is not a leak of the shared object.
uint64_t ReclaimableKilobytes()
{
    const uint64_t cached = User::ProcValue("/proc/meminfo", "Cached:\t");
    return User::FreeKilobytes() + (cached == UINT64_MAX ? 0 : cached);
}

// The child spawn leaves bookkeeping behind (about 500 kB on AArch64); the object is 8192 kB.
constexpr uint64_t SpawnSlackKilobytes = 1024;
constexpr uint64_t PageSize = 4096;
constexpr uint64_t MebiByte = 1024 * 1024;
constexpr uint64_t ShareBytes = 8 * MebiByte;
constexpr uint64_t HalfBytes = ShareBytes / 2;
constexpr uint64_t SharePages = ShareBytes / PageSize;
constexpr uint64_t KillBytes = MebiByte;
constexpr int CycleRounds = 100;
constexpr uint64_t SyncStride = 512;

const char* command = "";

[[noreturn]] void Fail(const char* what)
{
    printf("shmtest: %s: %s (errno %d)\n", command, what, errno);
    exit(1);
}

void Require(bool condition, const char* what)
{
    if (!condition)
    {
        Fail(what);
    }
}

uint64_t NowMilliseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

// A word in shared memory, which another process stores with release ordering.
bool WaitForWord(volatile uint32_t* word, uint32_t value)
{
    const uint64_t deadline = NowMilliseconds() + 20000;
    while (__atomic_load_n(word, __ATOMIC_ACQUIRE) != value)
    {
        if (NowMilliseconds() > deadline)
        {
            return false;
        }
        usleep(500);
    }
    return true;
}

void StoreWord(volatile uint32_t* word, uint32_t value)
{
    __atomic_store_n(word, value, __ATOMIC_RELEASE);
}

// The word at byte `offset` holds seed + offset / 8, for every stride-th byte offset (a multiple
// of 8) and for the last word, so that every page of the range is touched.
void Pattern(void* memory, uint64_t length, uint64_t seed)
{
    auto* words = static_cast<volatile uint64_t*>(memory);
    for (uint64_t offset = 0; offset < length; offset += SyncStride)
    {
        words[offset / 8] = seed + offset / 8;
    }
    words[length / 8 - 1] = seed + length / 8 - 1;
}

bool PatternHolds(const void* memory, uint64_t length, uint64_t seed)
{
    const auto* words = static_cast<const volatile uint64_t*>(memory);
    for (uint64_t offset = 0; offset < length; offset += SyncStride)
    {
        if (words[offset / 8] != seed + offset / 8)
        {
            return false;
        }
    }
    return words[length / 8 - 1] == seed + length / 8 - 1;
}

bool IsZero(const void* memory, uint64_t length)
{
    const auto* words = static_cast<const volatile uint64_t*>(memory);
    for (uint64_t offset = 0; offset < length; offset += SyncStride)
    {
        if (words[offset / 8] != 0)
        {
            return false;
        }
    }
    return words[length / 8 - 1] == 0;
}

void* MapShared(uint64_t length, int protection, int descriptor, uint64_t offset)
{
    return mmap(nullptr, length, protection, MAP_SHARED, descriptor, static_cast<off_t>(offset));
}

int NewObject(uint64_t bytes)
{
    const int object = memfd_create("shmtest", 0);
    Require(object >= 0, "memfd_create failed");
    Require(ftruncate(object, static_cast<off_t>(bytes)) == 0, "ftruncate failed");
    return object;
}

uint64_t NowMicroseconds()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000 + static_cast<uint64_t>(now.tv_nsec) / 1000;
}

uint64_t SpawnChild(const char* text)
{
    const uint64_t child = User::Spawn(text);
    Require(!User::IsSyscallError(child), "could not start the child");
    return child;
}

// The child's exit status, or UINT64_MAX - 7 when waiting failed.
uint64_t WaitForChild(uint64_t child)
{
    uint64_t status = 0;
    return User::IsSyscallError(User::Wait(child, &status)) ? UINT64_MAX - 7 : status;
}

uint64_t ProcessValue(uint64_t pid, const char* file, const char* key)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%llu/%s", static_cast<unsigned long long>(pid), file);
    return User::ProcValue(path, key);
}

// How many /proc/<pid>/maps lines are objects of `pages` pages with the rights r--, rw-.
struct ObjectMaps
{
    int read_only;
    int read_write;
};

ObjectMaps CountObjectMaps(uint64_t pid, uint64_t pages)
{
    char path[48];
    snprintf(path, sizeof(path), "/proc/%llu/maps", static_cast<unsigned long long>(pid));
    char text[4096];
    const int descriptor = open(path, O_RDONLY);
    const ssize_t size = descriptor < 0 ? -1 : read(descriptor, text, sizeof(text) - 1);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    ObjectMaps counts = {0, 0};
    if (size <= 0)
    {
        return counts;
    }
    text[size] = '\0';
    for (char* line = text; line != nullptr && *line != '\0';)
    {
        char* end = strchr(line, '\n');
        if (end != nullptr)
        {
            *end = '\0';
        }
        const char* rights = strchr(line, ' ');
        const char* object = strstr(line, " object ");
        if (rights != nullptr && object != nullptr &&
            strtoull(object + sizeof(" object ") - 1, nullptr, 10) == pages)
        {
            counts.read_only += strncmp(rights + 1, "r--", 3) == 0;
            counts.read_write += strncmp(rights + 1, "rw-", 3) == 0;
        }
        line = end == nullptr ? nullptr : end + 1;
    }
    return counts;
}

[[noreturn]] void ShareChild(int object)
{
    command = "share-child";
    auto* second =
        static_cast<uint8_t*>(MapShared(HalfBytes, PROT_READ | PROT_WRITE, object, HalfBytes));
    auto* whole = static_cast<const uint8_t*>(MapShared(ShareBytes, PROT_READ, object, 0));
    Require(second != MAP_FAILED && whole != MAP_FAILED, "the child could not map the object");
    auto* turn = reinterpret_cast<volatile uint32_t*>(second);
    Require(WaitForWord(turn, 1), "the parent never wrote its half");
    Require(PatternHolds(whole + PageSize, HalfBytes - PageSize, 0xA000),
            "the parent's pattern is wrong");
    Pattern(second + PageSize, HalfBytes - PageSize, 0xB000);
    // The same pages through two mappings of this process.
    Require(PatternHolds(whole + HalfBytes + PageSize, HalfBytes - PageSize, 0xB000),
            "the read-only alias differs");
    StoreWord(turn, 2);
    Require(WaitForWord(turn, 3), "the parent never finished");
    exit(0);
}

[[noreturn]] void Share()
{
    const uint64_t shared_before = User::SharedKilobytes();
    const uint64_t free_before = ReclaimableKilobytes();
    const int object = NewObject(ShareBytes);
    Require(User::StatusValueOfSelf("ObjectPages:\t") == SharePages, "ObjectPages is not 2048");
    Require(User::SharedKilobytes() == shared_before + ShareBytes / 1024,
            "Shared did not grow by 8 MiB");
    auto* memory = static_cast<uint8_t*>(MapShared(ShareBytes, PROT_READ | PROT_WRITE, object, 0));
    Require(memory != MAP_FAILED, "mmap of the whole object failed");
    Require(IsZero(memory, ShareBytes), "the object is not zero");
    Pattern(memory + PageSize, HalfBytes - PageSize, 0xA000);
    auto* turn = reinterpret_cast<volatile uint32_t*>(memory + HalfBytes);

    char line[64];
    snprintf(line, sizeof(line), "shmtest share-child %d", object);
    const uint64_t child = SpawnChild(line);
    StoreWord(turn, 1);
    Require(WaitForWord(turn, 2), "the child never wrote its half");
    Require(PatternHolds(memory + HalfBytes + PageSize, HalfBytes - PageSize, 0xB000),
            "the child's pattern is wrong");
    Require(PatternHolds(memory + PageSize, HalfBytes - PageSize, 0xA000),
            "the first half changed");

    const ObjectMaps own = CountObjectMaps(static_cast<uint64_t>(getpid()), SharePages);
    const ObjectMaps theirs = CountObjectMaps(child, SharePages);
    Require(own.read_write == 1 && own.read_only == 0,
            "the parent's maps do not show one rw- object");
    Require(theirs.read_write == 1 && theirs.read_only == 1,
            "the child's maps do not show rw- and r-- objects");
    Require(ProcessValue(child, "status", "ObjectPages:\t") == 0,
            "a process that only maps is charged");
    StoreWord(turn, 3);
    Require(WaitForChild(child) == 0, "the child failed");
    Require(munmap(memory, ShareBytes) == 0 && close(object) == 0, "munmap or close failed");
    Require(User::SharedKilobytes() == shared_before, "Shared did not return to its value");
    Require(ReclaimableKilobytes() + SpawnSlackKilobytes >= free_before, "MemFree did not return");
    puts("shmtest: share ok, 8 MiB written and checked by two processes");
    exit(0);
}

[[noreturn]] void KillChild(int object, bool churn)
{
    command = "kill-child";
    auto* memory = static_cast<uint8_t*>(MapShared(KillBytes, PROT_READ | PROT_WRITE, object, 0));
    Require(memory != MAP_FAILED, "the child could not map the object");
    auto* word = reinterpret_cast<volatile uint32_t*>(memory);
    StoreWord(word, 1);
    for (uint64_t round = 0;; ++round)
    {
        if (churn)
        {
            auto* again =
                static_cast<uint8_t*>(MapShared(KillBytes, PROT_READ | PROT_WRITE, object, 0));
            if (again != MAP_FAILED)
            {
                *reinterpret_cast<volatile uint64_t*>(again + PageSize) = round;
                munmap(again, KillBytes);
            }
        }
        else
        {
            Pattern(memory + PageSize, KillBytes - PageSize, round);
        }
    }
}

[[noreturn]] void Kill()
{
    const uint64_t shared_before = User::SharedKilobytes();
    const uint64_t free_before = ReclaimableKilobytes();
    const int object = NewObject(KillBytes);
    auto* memory = static_cast<uint8_t*>(MapShared(KillBytes, PROT_READ | PROT_WRITE, object, 0));
    Require(memory != MAP_FAILED, "mmap failed");
    auto* word = reinterpret_cast<volatile uint32_t*>(memory);
    constexpr int Delays[] = {0, 1, 3, 10, 25, 2, 40, 7};
    int rounds = 0;
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool churn = mode == 1;
        for (const int delay : Delays)
        {
            StoreWord(word, 0);
            char line[64];
            snprintf(line, sizeof(line), "shmtest kill-child %d %d", object, churn ? 1 : 0);
            const uint64_t child = SpawnChild(line);
            // A zero delay kills a child that may not have run yet.
            if (delay > 0)
            {
                Require(WaitForWord(word, 1), "the child never started");
                usleep(static_cast<unsigned>(delay) * 1000);
            }
            Require(kill(static_cast<pid_t>(child), SIGKILL) == 0, "kill failed");
            const uint64_t status = WaitForChild(child);
            Require(status == User::ExitStatusSignalBase + SIGKILL,
                    "the child was not killed by SIGKILL");
            char path[32];
            snprintf(path, sizeof(path), "/proc/%llu/status",
                     static_cast<unsigned long long>(child));
            Require(open(path, O_RDONLY) < 0, "the killed child is still in /proc");
            // The object lives on in the parent's mapping, whatever the child was doing.
            Require(User::SharedKilobytes() == shared_before + KillBytes / 1024,
                    "Shared changed after the kill");
            Pattern(memory + PageSize, KillBytes - PageSize,
                    0xC000 + static_cast<uint64_t>(rounds));
            Require(PatternHolds(memory + PageSize, KillBytes - PageSize,
                                 0xC000 + static_cast<uint64_t>(rounds)),
                    "the parent's mapping broke");
            ++rounds;
        }
    }
    Require(munmap(memory, KillBytes) == 0 && close(object) == 0, "munmap or close failed");
    Require(User::SharedKilobytes() == shared_before, "Shared did not return to its value");
    Require(ReclaimableKilobytes() + 256 >= free_before, "MemFree did not return");
    printf("shmtest: kill ok, %d children killed while writing or mapping\n", rounds);
    exit(0);
}

[[noreturn]] void CycleChild(int object, uint64_t round)
{
    command = "cycle-child";
    const uint64_t first_page = round % 4;
    auto* memory = static_cast<uint8_t*>(
        MapShared(2 * PageSize, PROT_READ | PROT_WRITE, object, first_page * PageSize));
    Require(memory != MAP_FAILED, "the child could not map the object");
    *reinterpret_cast<volatile uint64_t*>(memory) = 0xD000 + round;
    *reinterpret_cast<volatile uint64_t*>(memory + PageSize) = 0xE000 + round;
    // Every other child leaves without unmapping or closing anything.
    if (round % 2 == 0)
    {
        Require(munmap(memory, 2 * PageSize) == 0 && close(object) == 0,
                "the child could not unmap");
    }
    exit(0);
}

[[noreturn]] void Cycle()
{
    const uint64_t shared_before = User::SharedKilobytes();
    const uint64_t free_before = ReclaimableKilobytes();
    for (int round = 0; round < CycleRounds; ++round)
    {
        const uint64_t bytes = (8 + static_cast<uint64_t>(round % 5) * 4) * PageSize;
        const int object = NewObject(bytes);
        auto* memory = static_cast<uint8_t*>(MapShared(bytes, PROT_READ | PROT_WRITE, object, 0));
        Require(memory != MAP_FAILED, "mmap failed");
        char line[64];
        snprintf(line, sizeof(line), "shmtest cycle-child %d %d", object, round);
        Require(WaitForChild(SpawnChild(line)) == 0, "a child failed");
        const uint64_t first_page = static_cast<uint64_t>(round) % 4;
        Require(*reinterpret_cast<volatile uint64_t*>(memory + first_page * PageSize) ==
                        0xD000 + static_cast<uint64_t>(round) &&
                    *reinterpret_cast<volatile uint64_t*>(memory + (first_page + 1) * PageSize) ==
                        0xE000 + static_cast<uint64_t>(round),
                "the child's writes are missing");
        Require(munmap(memory, bytes) == 0 && close(object) == 0, "munmap or close failed");
    }
    Require(User::SharedKilobytes() == shared_before, "Shared did not return to its value");
    // Other processes use some memory meanwhile; a leak in every round is far above this.
    Require(ReclaimableKilobytes() + 256 >= free_before, "MemFree did not return");
    printf("shmtest: cycle ok, %d rounds of create, map in two processes and close\n", CycleRounds);
    exit(0);
}

[[noreturn]] void ZombieChild(int object, int ready, int go, int unused_read, int unused_write)
{
    command = "zombie-child";
    // The child holds copies of the parent's other ends too; its read ends only at the parent's
    // close.
    close(unused_read);
    close(unused_write);
    auto* memory =
        static_cast<uint8_t*>(MapShared(8 * PageSize, PROT_READ | PROT_WRITE, object, 0));
    Require(memory != MAP_FAILED, "the child could not map the object");
    memory[0] = 1;
    char byte = 'r';
    Require(write(ready, &byte, 1) == 1, "the child could not tell the parent");
    // The parent closes its end of this pipe when it has looked; then the child ends, with the
    // object still mapped and its descriptor open.
    Require(read(go, &byte, 1) == 0, "the parent wrote instead of closing");
    exit(0);
}

[[noreturn]] void Zombie()
{
    const uint64_t shared_before = User::SharedKilobytes();
    int ready[2];
    int go[2];
    Require(pipe(ready) == 0 && pipe(go) == 0, "pipe failed");
    const int object = NewObject(8 * PageSize);
    char line[96];
    snprintf(line, sizeof(line), "shmtest zombie-child %d %d %d %d %d", object, ready[1], go[0],
             ready[0], go[1]);
    const uint64_t child = SpawnChild(line);
    // The child has its own copies of everything; the parent keeps none that would hold the object.
    Require(close(object) == 0 && close(ready[1]) == 0 && close(go[0]) == 0, "close failed");
    char byte = 0;
    Require(read(ready[0], &byte, 1) == 1 && byte == 'r', "the child never mapped the object");
    Require(User::SharedKilobytes() == shared_before + 8 * PageSize / 1024,
            "the object is not alive while the child maps it");
    close(go[1]);
    // The child is now a zombie until this process waits; its mapping and descriptor must be gone.
    const uint64_t deadline = NowMilliseconds() + 10000;
    while (User::SharedKilobytes() != shared_before && NowMilliseconds() < deadline)
    {
        usleep(1000);
    }
    Require(User::SharedKilobytes() == shared_before, "a child that ended still holds the object");
    Require(WaitForChild(child) == 0, "the child failed");
    close(ready[0]);
    puts("shmtest: zombie ok, a child that ended without unmapping holds nothing");
    exit(0);
}

bool Fails(const void* result, int error)
{
    return result == MAP_FAILED && errno == error;
}

[[noreturn]] void Errors()
{
    const int object = NewObject(8 * PageSize);
    const int empty = memfd_create("empty", 0);
    int pipe_ends[2];
    Require(empty >= 0 && pipe(pipe_ends) == 0, "setup failed");
    const int file = open("/proc/meminfo", O_RDONLY);
    constexpr int Rights = PROT_READ | PROT_WRITE;
    constexpr int Exec = PROT_READ | PROT_EXEC;

    errno = 0;
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, pipe_ends[0], 0), ENODEV),
            "a pipe is not ENODEV");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, file, 0), ENODEV),
            "a file is not ENODEV");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, 99, 0), EBADF),
            "a bad descriptor is not EBADF");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, -1, 0), EBADF),
            "descriptor -1 is not EBADF");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, empty, 0), EINVAL),
            "an unsized object is not EINVAL");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_PRIVATE, object, 0), EINVAL),
            "MAP_PRIVATE of an object is not EINVAL");
    Require(Fails(mmap(nullptr, PageSize, Exec, MAP_SHARED, object, 0), EINVAL),
            "PROT_EXEC is not EINVAL");
    Require(Fails(mmap(nullptr, PageSize, PROT_NONE, MAP_SHARED, object, 0), EINVAL),
            "PROT_NONE is not EINVAL");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED | MAP_FIXED, object, 0), EINVAL),
            "MAP_FIXED is not EINVAL");
    // The analyzer flags the zero length, which is the case.
    Require(Fails(mmap(nullptr, 0, Rights, MAP_SHARED, object, 0), EINVAL), // NOLINT
            "length 0 is not EINVAL");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, object, 100), EINVAL),
            "an unaligned offset is not EINVAL");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, object, -4096), EINVAL),
            "a negative offset is not EINVAL");
    Require(Fails(mmap(nullptr, PageSize, Rights, MAP_SHARED, object, 8 * PageSize), EINVAL),
            "an offset at the end is not EINVAL");
    Require(Fails(mmap(nullptr, 2 * PageSize, Rights, MAP_SHARED, object, 7 * PageSize), EINVAL),
            "a range past the end is not EINVAL");
    Require(Fails(mmap(nullptr, 9 * PageSize, Rights, MAP_SHARED, object, 0), EINVAL),
            "a range longer than the object is not EINVAL");
    Require(Fails(mmap(nullptr, SIZE_MAX - 100, Rights, MAP_SHARED, object, 4096), EINVAL),
            "a huge length is not EINVAL");
    Require(Fails(mmap(nullptr, 1 << 20, Rights, MAP_SHARED | MAP_ANONYMOUS, -1, 0), EINVAL),
            "MAP_SHARED | MAP_ANONYMOUS is not EINVAL");

    // Mapping needs no descriptor afterwards, and an object may be mapped twice.
    auto* first = static_cast<uint8_t*>(MapShared(4 * PageSize, Rights, object, 0));
    auto* second = static_cast<uint8_t*>(MapShared(2 * PageSize, PROT_READ, object, 2 * PageSize));
    Require(first != MAP_FAILED && second != MAP_FAILED, "mapping failed");
    Require(close(object) == 0, "close failed");
    first[2 * PageSize + 5] = 42;
    Require(second[5] == 42, "the read-only alias does not see the write");
    // A copy through the kernel into a shared mapping, and out of it.
    const char text[] = "shared bytes";
    char back[sizeof(text)] = {};
    Require(write(pipe_ends[1], text, sizeof(text)) == static_cast<ssize_t>(sizeof(text)),
            "pipe write failed");
    Require(read(pipe_ends[0], first + 3 * PageSize - 4, sizeof(text)) ==
                static_cast<ssize_t>(sizeof(text)),
            "read into the mapping failed");
    Require(memcmp(first + 3 * PageSize - 4, text, sizeof(text)) == 0,
            "read into the mapping changed nothing");
    Require(write(pipe_ends[1], first + 3 * PageSize - 4, sizeof(text)) ==
                    static_cast<ssize_t>(sizeof(text)) &&
                read(pipe_ends[0], back, sizeof(text)) == static_cast<ssize_t>(sizeof(text)) &&
                memcmp(back, text, sizeof(text)) == 0,
            "write from the mapping failed");
    // The kernel refuses to write into a mapping that is read-only for this process.
    Require(write(pipe_ends[1], text, sizeof(text)) == static_cast<ssize_t>(sizeof(text)),
            "pipe write failed");
    errno = 0;
    Require(read(pipe_ends[0], second, sizeof(text)) == -1 && errno == EFAULT,
            "read into a read-only mapping did not fail with EFAULT");
    Require(munmap(first, 4 * PageSize) == 0 && munmap(second, 2 * PageSize) == 0, "munmap failed");
    // The object went with its last mapping: Shared shows nothing of it.
    puts("shmtest: errors ok, bad requests refused, copies through shared mappings");
    exit(0);
}

bool ChildFaults(const char* text)
{
    const uint64_t child = SpawnChild(text);
    return WaitForChild(child) == User::ExitStatusFault;
}

[[noreturn]] void FaultChild(int object, const char* which)
{
    command = "fault-child";
    auto* memory = static_cast<volatile uint8_t*>(MapShared(
        2 * PageSize, strcmp(which, "write") == 0 ? PROT_READ : PROT_READ | PROT_WRITE, object, 0));
    Require(memory != MAP_FAILED, "the child could not map the object");
    if (strcmp(which, "write") == 0)
    {
        // A read-only mapping is not writable.
        Require(memory[0] == 0, "the object is not zero");
        memory[0] = 1;
    }
    else if (strcmp(which, "unmapped") == 0)
    {
        memory[0] = 1;
        munmap(const_cast<uint8_t*>(memory), 2 * PageSize);
        memory[0] = 2;
    }
    else
    {
        // A mapping without PROT_EXEC is not executable, whatever it holds: a return instruction.
        auto* code = const_cast<uint8_t*>(memory);
#if defined(__x86_64__)
        code[0] = 0xC3;
#else
        const uint32_t ret = 0xD65F03C0;
        memcpy(code, &ret, sizeof(ret));
#endif
        reinterpret_cast<void (*)()>(code)();
    }
    puts("shmtest: the access did not fault");
    exit(1);
}

[[noreturn]] void Faults()
{
    const int object = NewObject(2 * PageSize);
    char line[64];
    const char* const cases[] = {"write", "unmapped", "exec"};
    for (const char* which : cases)
    {
        snprintf(line, sizeof(line), "shmtest fault-child %d %s", object, which);
        Require(ChildFaults(line), "an access that must fault did not end the child");
    }
    Require(close(object) == 0, "close failed");
    puts("shmtest: faults ok, read-only, unmapped and executable accesses end the child");
    exit(0);
}

// The memory lock's hold is not visible from here; the call's whole time is. An object mapping
// allocates nothing, so its time is nearly the hold. An anonymous one first allocates and zeroes
// every page, and a size over the page limit is refused.
void Summarize(uint64_t* values, uint64_t count, uint64_t* median, uint64_t* worst)
{
    for (uint64_t i = 1; i < count; ++i)
    {
        for (uint64_t j = i; j > 0 && values[j - 1] > values[j]; --j)
        {
            const uint64_t swap = values[j];
            values[j] = values[j - 1];
            values[j - 1] = swap;
        }
    }
    *median = values[count / 2];
    *worst = values[count - 1];
}

void LockHoldOne(uint64_t pages, bool object)
{
    constexpr uint64_t Rounds = 5;
    const uint64_t bytes = pages * PageSize;
    const char* kind = object ? "object" : "anonymous";
    const int descriptor = object ? NewObject(bytes) : -1;
    uint64_t mapped[Rounds] = {};
    uint64_t unmapped[Rounds] = {};
    for (uint64_t round = 0; round < Rounds; ++round)
    {
        const uint64_t begin = NowMicroseconds();
        void* memory = object ? MapShared(bytes, PROT_READ | PROT_WRITE, descriptor, 0)
                              : mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        const uint64_t middle = NowMicroseconds();
        if (memory == MAP_FAILED)
        {
            printf("shmtest: lockhold %s %llu pages: refused, errno %d\n", kind,
                   static_cast<unsigned long long>(pages), errno);
            if (object)
            {
                close(descriptor);
            }
            return;
        }
        Require(munmap(memory, bytes) == 0, "munmap failed");
        mapped[round] = middle - begin;
        unmapped[round] = NowMicroseconds() - middle;
    }
    if (object)
    {
        close(descriptor);
    }
    uint64_t map_median = 0;
    uint64_t map_worst = 0;
    uint64_t unmap_median = 0;
    uint64_t unmap_worst = 0;
    Summarize(mapped, Rounds, &map_median, &map_worst);
    Summarize(unmapped, Rounds, &unmap_median, &unmap_worst);
    printf("shmtest: lockhold %s %llu pages: mmap median %llu max %llu us, munmap median %llu max "
           "%llu us\n",
           kind, static_cast<unsigned long long>(pages),
           static_cast<unsigned long long>(map_median), static_cast<unsigned long long>(map_worst),
           static_cast<unsigned long long>(unmap_median),
           static_cast<unsigned long long>(unmap_worst));
}

void LockHold()
{
    LockHoldOne(8192, false);
    LockHoldOne(8192, true);
    LockHoldOne(16384, false);
    LockHoldOne(16384, true);
    puts("shmtest: lockhold ok");
    exit(0);
}

} // namespace

constexpr char Help[] =
    "usage: shmtest errors|share|faults|kill|zombie|cycle|lockhold\n"
    "Checks shared memory objects mapped with mmap(MAP_SHARED): errors and copies through shared\n"
    "mappings; share, two processes writing and checking 8 MiB, /proc/<pid>/maps and ObjectPages;\n"
    "faults, a write to a read-only mapping, a touch after munmap and a jump into a mapping;\n"
    "kill, a child killed while it writes or maps; zombie, a child that ends without unmapping;\n"
    "cycle, 100 rounds of create, map in two processes and close, leaving Shared and MemFree as\n"
    "they were; lockhold, the time of mmap and munmap of 8192 and 16384 pages, anonymous and of "
    "an\n"
    "object (not part of IPC_TEST).";

int main(int argc, char** argv)
{
    if (User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc < 2)
    {
        puts("usage: shmtest errors|share|faults|kill|zombie|cycle|lockhold");
        return 1;
    }
    command = argv[1];
    const auto number = [&](int index)
    { return static_cast<int>(strtol(argv[index], nullptr, 10)); };
    if (argc == 2 && strcmp(command, "errors") == 0)
    {
        Errors();
    }
    if (argc == 2 && strcmp(command, "share") == 0)
    {
        Share();
    }
    if (argc == 2 && strcmp(command, "faults") == 0)
    {
        Faults();
    }
    if (argc == 2 && strcmp(command, "kill") == 0)
    {
        Kill();
    }
    if (argc == 2 && strcmp(command, "zombie") == 0)
    {
        Zombie();
    }
    if (argc == 2 && strcmp(command, "cycle") == 0)
    {
        Cycle();
    }
    if (argc == 2 && strcmp(command, "lockhold") == 0)
    {
        LockHold();
    }
    if (argc == 3 && strcmp(command, "share-child") == 0)
    {
        ShareChild(number(2));
    }
    if (argc == 4 && strcmp(command, "kill-child") == 0)
    {
        KillChild(number(2), number(3) != 0);
    }
    if (argc == 4 && strcmp(command, "cycle-child") == 0)
    {
        CycleChild(number(2), static_cast<uint64_t>(number(3)));
    }
    if (argc == 7 && strcmp(command, "zombie-child") == 0)
    {
        ZombieChild(number(2), number(3), number(4), number(5), number(6));
    }
    if (argc == 4 && strcmp(command, "fault-child") == 0)
    {
        FaultChild(number(2), argv[3]);
    }
    puts("usage: shmtest errors|share|faults|kill|zombie|cycle|lockhold");
    return 1;
}

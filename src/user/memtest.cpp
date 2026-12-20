#include "command_line.h"
#include "proc_values.h"
#include "syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

using FeatherOS::User::FreeKilobytes;
using FeatherOS::User::SharedKilobytes;
using FeatherOS::User::StatusValueOfSelf;

// Each call keeps 1 KiB live on the stack, so a deep chain spans many stack pages.
uint64_t FillStack(uint64_t depth)
{
    volatile uint8_t frame[1024];
    for (uint64_t index = 0; index < sizeof(frame); ++index)
    {
        frame[index] = static_cast<uint8_t>(depth + index);
    }
    const uint64_t below = depth == 0 ? 0 : FillStack(depth - 1);
    uint64_t sum = below;
    for (uint64_t index = 0; index < sizeof(frame); ++index)
    {
        sum += frame[index];
    }
    return sum;
}

void* const HeapFailed = reinterpret_cast<void*>(-1);

bool HeapWorks()
{
    constexpr uint64_t HeapBytes = 3 * 4096 + 100;
    auto* start = static_cast<uint8_t*>(sbrk(HeapBytes));
    if (start == HeapFailed || sbrk(0) != start + HeapBytes)
    {
        return false;
    }
    volatile uint8_t* bytes = start;
    for (uint64_t index = 0; index < HeapBytes; ++index)
    {
        bytes[index] = static_cast<uint8_t>(index * 7);
    }
    for (uint64_t index = 0; index < HeapBytes; ++index)
    {
        if (bytes[index] != static_cast<uint8_t>(index * 7))
        {
            return false;
        }
    }
    return true;
}

constexpr uint64_t PageSize = 4096;

uint64_t GrowUntilRefused()
{
    uint64_t pages = 0;
    while (sbrk(PageSize) != HeapFailed)
    {
        ++pages;
    }
    return pages;
}

// Grows the heap until the per-process page limit refuses more, then checks that the memory it
// already has still works. Shrinking the heap must then give every page back, so it grows as far
// a second time.
[[noreturn]] void ExhaustHeap()
{
    auto* start = static_cast<uint8_t*>(sbrk(0));
    const uint64_t pages = GrowUntilRefused();
    volatile uint8_t* bytes = start;
    for (uint64_t page = 0; page < pages; ++page)
    {
        bytes[page * PageSize] = static_cast<uint8_t>(page);
    }
    for (uint64_t page = 0; page < pages; ++page)
    {
        if (bytes[page * PageSize] != static_cast<uint8_t>(page))
        {
            puts("memtest: heap corrupted after exhaustion");
            exit(1);
        }
    }
    if (sbrk(-static_cast<intptr_t>(pages * PageSize)) == HeapFailed || sbrk(0) != start ||
        GrowUntilRefused() != pages)
    {
        puts("memtest: shrinking the heap did not return its pages");
        exit(1);
    }
    printf("memtest: page limit reached after %llu heap pages, twice\n",
           static_cast<unsigned long long>(pages));
    exit(0);
}

constexpr uint64_t MebiByte = 1024 * 1024;
constexpr int Mappers = 4;
constexpr int Readers = 4;
constexpr int MapperRounds = 1000;

void* Map(size_t length, int protection = PROT_READ | PROT_WRITE)
{
    return mmap(nullptr, length, protection, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}

// Word index i of the memory holds seed + i, for every stride-th word and for the last one.
bool IsZero(const void* memory, size_t length, size_t stride)
{
    const volatile uint64_t* words = static_cast<const volatile uint64_t*>(memory);
    const size_t count = length / sizeof(uint64_t);
    for (size_t index = 0; index < count; index += stride / sizeof(uint64_t))
    {
        if (words[index] != 0)
        {
            return false;
        }
    }
    return words[count - 1] == 0;
}

void Pattern(void* memory, size_t length, size_t stride, uint64_t seed)
{
    volatile uint64_t* words = static_cast<volatile uint64_t*>(memory);
    const size_t count = length / sizeof(uint64_t);
    for (size_t index = 0; index < count; index += stride / sizeof(uint64_t))
    {
        words[index] = seed + index;
    }
    words[count - 1] = seed + count - 1;
}

bool PatternHolds(const void* memory, size_t length, size_t stride, uint64_t seed)
{
    const volatile uint64_t* words = static_cast<const volatile uint64_t*>(memory);
    const size_t count = length / sizeof(uint64_t);
    for (size_t index = 0; index < count; index += stride / sizeof(uint64_t))
    {
        if (words[index] != seed + index)
        {
            return false;
        }
    }
    return words[count - 1] == seed + count - 1;
}

bool MapSizeWorks(size_t length, size_t stride)
{
    for (int round = 0; round < 2; ++round)
    {
        void* memory = Map(length);
        if (memory == MAP_FAILED || reinterpret_cast<uintptr_t>(memory) % PageSize != 0 ||
            !IsZero(memory, length, stride))
        {
            return false;
        }
        Pattern(memory, length, stride, 0x1000 + round);
        if (!PatternHolds(memory, length, stride, 0x1000 + round) || munmap(memory, length) != 0)
        {
            return false;
        }
    }
    return true;
}

bool MapErrors()
{
    constexpr int Anonymous = MAP_PRIVATE | MAP_ANONYMOUS;
    constexpr int Rights = PROT_READ | PROT_WRITE;
    struct Case
    {
        size_t length;
        int protection;
        int flags;
        int descriptor;
        off_t offset;
        int error;
    };
    const Case cases[] = {
        {0, Rights, Anonymous, -1, 0, EINVAL},
        {PageSize, Rights | PROT_EXEC, Anonymous, -1, 0, EINVAL},
        {PageSize, PROT_NONE, Anonymous, -1, 0, EINVAL},
        {PageSize, PROT_WRITE, Anonymous, -1, 0, EINVAL},
        {PageSize, Rights, Anonymous | MAP_FIXED, -1, 0, EINVAL},
        {PageSize, Rights, MAP_ANONYMOUS, -1, 0, EINVAL},
        {PageSize, Rights, MAP_SHARED | MAP_ANONYMOUS, -1, 0, EINVAL},
        {PageSize, Rights, MAP_SHARED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0, EINVAL},
        {PageSize, Rights, MAP_PRIVATE, -1, 0, EINVAL},
        {PageSize, Rights, Anonymous, 3, 0, EINVAL},
        {PageSize, Rights, Anonymous, -1, 4096, EINVAL},
        {1ULL << 30, Rights, Anonymous, -1, 0, ENOMEM},
        {SIZE_MAX, Rights, Anonymous, -1, 0, ENOMEM},
    };
    for (const Case& test : cases)
    {
        errno = 0;
        // The analyzer flags the zero length, which is one of the cases.
        void* refused = mmap(nullptr, test.length, test.protection, test.flags, // NOLINT
                             test.descriptor, test.offset);
        if (refused != MAP_FAILED || errno != test.error)
        {
            printf("memtest: mmap(%llu, %d, %d, %d) gave errno %d, not %d\n",
                   static_cast<unsigned long long>(test.length), test.protection, test.flags,
                   test.descriptor, errno, test.error);
            return false;
        }
    }
    // A hint is ignored.
    void* hinted = mmap(reinterpret_cast<void*>(0x1000), PageSize, PROT_READ,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    char* page = static_cast<char*>(Map(2 * PageSize));
    bool unmaps = hinted != MAP_FAILED && hinted != reinterpret_cast<void*>(0x1000) &&
                  munmap(hinted, 1) == 0 && page != MAP_FAILED;
    errno = 0;
    unmaps = unmaps && munmap(page + 1, PageSize) == -1 && errno == EINVAL;
    errno = 0;
    unmaps = unmaps && munmap(page, 0) == -1 && errno == EINVAL;
    errno = 0;
    unmaps = unmaps && munmap(reinterpret_cast<void*>(0x1000), PageSize) == -1 && errno == EINVAL;
    // Over nothing: no error. The first page goes, the second stays.
    unmaps = unmaps && munmap(page + 8 * PageSize, PageSize) == 0 && munmap(page, 1) == 0;
    return unmaps && IsZero(page + PageSize, PageSize, 8) && munmap(page, 2 * PageSize) == 0;
}

// Maps 1 MiB at a time until the page limit refuses, and gives it all back.
uint64_t MapUntilRefused()
{
    constexpr uint64_t Slots = 128;
    static void* mappings[Slots];
    uint64_t count = 0;
    while (count < Slots)
    {
        mappings[count] = Map(MebiByte);
        if (mappings[count] == MAP_FAILED)
        {
            break;
        }
        static_cast<volatile char*>(mappings[count])[0] = 1;
        ++count;
    }
    const bool refused = count < Slots && errno == ENOMEM;
    for (uint64_t index = 0; index < count; ++index)
    {
        if (munmap(mappings[index], MebiByte) != 0)
        {
            return 0;
        }
    }
    return refused ? count : 0;
}

bool WordsHold(const char* memory, size_t first_word, size_t count, uint64_t seed)
{
    const volatile uint64_t* words = reinterpret_cast<const volatile uint64_t*>(memory);
    for (size_t index = first_word; index < first_word + count; ++index)
    {
        if (words[index] != seed + index)
        {
            return false;
        }
    }
    return true;
}

// Cutting out the middle of a mapping leaves both ends, with their contents, as two mappings.
bool MapSplits()
{
    constexpr size_t PageWords = PageSize / sizeof(uint64_t);
    char* memory = static_cast<char*>(Map(5 * PageSize));
    if (memory == MAP_FAILED)
    {
        return false;
    }
    Pattern(memory, 5 * PageSize, 8, 7);
    return munmap(memory + PageSize, 2 * PageSize) == 0 && WordsHold(memory, 0, PageWords, 7) &&
           WordsHold(memory, 3 * PageWords, 2 * PageWords, 7) &&
           munmap(memory + 3 * PageSize, 2 * PageSize) == 0 && munmap(memory, PageSize) == 0;
}

struct Slot
{
    void* address;
};

Slot slots[Mappers];
int race_stop = 0;
unsigned long race_copies = 0;
unsigned long race_bad = 0;
// Failed maps, pages that were not zero, contents lost, failed unmaps.
unsigned long mapper_bad[4] = {};
int zero_descriptor = -1;
int null_descriptor = -1;

void* RaceMapper(void* argument)
{
    const int index = static_cast<int>(reinterpret_cast<uintptr_t>(argument));
    for (int round = 0; round < MapperRounds; ++round)
    {
        const size_t length = (1 + (static_cast<size_t>(round) + index) % 4) * PageSize;
        void* memory = Map(length);
        if (memory == MAP_FAILED)
        {
            __atomic_fetch_add(&mapper_bad[0], 1, __ATOMIC_RELAXED);
            continue;
        }
        const uint64_t seed = static_cast<uint64_t>(index) << 32 | static_cast<uint64_t>(round);
        if (!IsZero(memory, length, 512))
        {
            __atomic_fetch_add(&mapper_bad[1], 1, __ATOMIC_RELAXED);
        }
        Pattern(memory, length, 512, seed);
        __atomic_store_n(&slots[index].address, memory, __ATOMIC_RELEASE);
        if (!PatternHolds(memory, length, 512, seed))
        {
            __atomic_fetch_add(&mapper_bad[2], 1, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&slots[index].address, nullptr, __ATOMIC_RELEASE);
        if (munmap(memory, length) != 0)
        {
            __atomic_fetch_add(&mapper_bad[3], 1, __ATOMIC_RELAXED);
        }
    }
    return nullptr;
}

// Reads into and writes from buffers that another thread is about to unmap: a copy finishes or
// fails with EFAULT, and nothing else.
void* RaceReader(void* argument)
{
    const int index = static_cast<int>(reinterpret_cast<uintptr_t>(argument)) % Mappers;
    // The mapper's pattern has words at multiples of 512 bytes; this buffer sits between two.
    constexpr size_t Size = 256;
    while (__atomic_load_n(&race_stop, __ATOMIC_ACQUIRE) == 0)
    {
        auto* base = static_cast<char*>(__atomic_load_n(&slots[index].address, __ATOMIC_ACQUIRE));
        if (base == nullptr)
        {
            continue;
        }
        const ssize_t got = read(zero_descriptor, base + 1032, Size);
        const ssize_t put = write(null_descriptor, base + 1032, Size);
        if ((got != static_cast<ssize_t>(Size) && !(got == -1 && errno == EFAULT)) ||
            (put != static_cast<ssize_t>(Size) && !(put == -1 && errno == EFAULT)))
        {
            __atomic_fetch_add(&race_bad, 1, __ATOMIC_RELAXED);
        }
        __atomic_fetch_add(&race_copies, 1, __ATOMIC_RELAXED);
    }
    return nullptr;
}

bool MapRace()
{
    zero_descriptor = open("/dev/zero", O_RDONLY);
    null_descriptor = open("/dev/null", O_WRONLY);
    if (zero_descriptor < 0 || null_descriptor < 0)
    {
        return false;
    }
    pthread_t mappers[Mappers];
    pthread_t readers[Readers];
    int mappers_started = 0;
    int readers_started = 0;
    for (int index = 0; index < Mappers; ++index)
    {
        mappers_started +=
            pthread_create(&mappers[index], nullptr, RaceMapper,
                           reinterpret_cast<void*>(static_cast<uintptr_t>(index))) == 0;
    }
    for (int index = 0; index < Readers; ++index)
    {
        readers_started +=
            pthread_create(&readers[index], nullptr, RaceReader,
                           reinterpret_cast<void*>(static_cast<uintptr_t>(index))) == 0;
    }
    for (int index = 0; index < mappers_started; ++index)
    {
        pthread_join(mappers[index], nullptr);
    }
    __atomic_store_n(&race_stop, 1, __ATOMIC_RELEASE);
    for (int index = 0; index < readers_started; ++index)
    {
        pthread_join(readers[index], nullptr);
    }
    close(zero_descriptor);
    close(null_descriptor);
    return mappers_started == Mappers && readers_started == Readers &&
           mapper_bad[0] + mapper_bad[1] + mapper_bad[2] + mapper_bad[3] == 0 && race_bad == 0 &&
           race_copies > 0;
}

bool ChildFaults(const char* command_line)
{
    const uint64_t child = FeatherOS::User::Spawn(command_line);
    uint64_t status = 0;
    return !FeatherOS::User::IsSyscallError(child) &&
           !FeatherOS::User::IsSyscallError(FeatherOS::User::Wait(child, &status)) &&
           status == FeatherOS::User::ExitStatusFault;
}

[[noreturn]] void MapChecks()
{
    if (!MapSizeWorks(PageSize, 8) || !MapSizeWorks(MebiByte, 8) ||
        !MapSizeWorks(32 * MebiByte, 512))
    {
        puts("memtest: mapping 1 page, 1 MiB and 32 MiB failed");
        exit(1);
    }
    if (!MapErrors() || !MapSplits())
    {
        puts("memtest: mmap errors or splitting a mapping failed");
        exit(1);
    }
    const uint64_t first = MapUntilRefused();
    const uint64_t second = MapUntilRefused();
    if (first < 32 || first != second)
    {
        printf("memtest: the page limit stopped mappings after %llu and then %llu MiB\n",
               static_cast<unsigned long long>(first), static_cast<unsigned long long>(second));
        exit(1);
    }
    const uint64_t free_before = FreeKilobytes();
    const bool raced = MapRace();
    const uint64_t free_after = FreeKilobytes();
    // Other processes use some memory meanwhile; a leak of even one round is far above this.
    if (!raced || free_before == 0 || free_after + 256 < free_before)
    {
        printf("memtest: mapping while others copy failed (race %d, bad %lu %lu %lu %lu and %lu, "
               "free %llu "
               "to %llu kB)\n",
               raced, mapper_bad[0], mapper_bad[1], mapper_bad[2], mapper_bad[3], race_bad,
               static_cast<unsigned long long>(free_before),
               static_cast<unsigned long long>(free_after));
        exit(1);
    }
    if (!ChildFaults("memtest touch-unmapped") || !ChildFaults("memtest touch-hole") ||
        !ChildFaults("memtest touch-unused") || !ChildFaults("memtest touch-read-only") ||
        !ChildFaults("memtest touch-unmapped-thread"))
    {
        puts("memtest: a touch outside a mapping did not end the process");
        exit(1);
    }
    printf("memtest: anonymous mappings ok, %llu MiB to the limit, twice\n",
           static_cast<unsigned long long>(first));
    exit(0);
}

uint64_t ObjectPagesOfSelf()
{
    return StatusValueOfSelf("ObjectPages:\t");
}

bool Fails(int result, int error)
{
    return result == -1 && errno == error;
}

bool ObjectErrors(int object)
{
    char byte = 0;
    struct stat status = {};
    int pipe_ends[2];
    const int file = open("/proc/meminfo", O_RDONLY);
    const bool others = pipe(pipe_ends) == 0 && file >= 0 &&
                        Fails(ftruncate(pipe_ends[0], 4096), EINVAL) &&
                        Fails(ftruncate(file, 4096), EINVAL) && Fails(ftruncate(99, 4096), EBADF);
    if (file >= 0)
    {
        close(file);
    }
    close(pipe_ends[0]);
    close(pipe_ends[1]);
    return others && Fails(static_cast<int>(read(object, &byte, 1)), EINVAL) &&
           Fails(static_cast<int>(write(object, &byte, 1)), EINVAL) &&
           Fails(static_cast<int>(lseek(object, 0, SEEK_SET)), EINVAL) &&
           Fails(ftruncate(object, -1), EINVAL) && fstat(object, &status) == 0 &&
           S_ISREG(status.st_mode) && status.st_size == 0 && Fails(memfd_create("x", 2), EINVAL);
}

// A child that inherited the object at `descriptor` finds it sized, and the one that was
// close-on-exec at `closed` gone.
[[noreturn]] void ObjectChild(int descriptor, int closed)
{
    struct stat status = {};
    const bool inherited = fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) &&
                           status.st_size == static_cast<off_t>(2 * PageSize) &&
                           ftruncate(descriptor, 2 * PageSize) == 0 &&
                           Fails(ftruncate(descriptor, 3 * PageSize), EINVAL);
    // The child sized nothing, so it is charged nothing.
    exit(inherited && fstat(closed, &status) == -1 && errno == EBADF && ObjectPagesOfSelf() == 0
             ? 0
             : 1);
}

bool ChildExits(const char* command_line)
{
    const uint64_t child = FeatherOS::User::Spawn(command_line);
    uint64_t status = 1;
    return !FeatherOS::User::IsSyscallError(child) &&
           !FeatherOS::User::IsSyscallError(FeatherOS::User::Wait(child, &status)) && status == 0;
}

// Objects of 16 MiB until the process's limit or the system's share refuses one.
uint64_t SizeObjectsUntilRefused(int* descriptors, int capacity)
{
    int count = 0;
    while (count < capacity)
    {
        const int object = memfd_create("fill", MFD_CLOEXEC);
        if (object < 0)
        {
            break;
        }
        if (ftruncate(object, 16 * MebiByte) != 0)
        {
            const bool refused = errno == ENOMEM;
            close(object);
            return refused ? static_cast<uint64_t>(count) : UINT64_MAX;
        }
        descriptors[count++] = object;
    }
    return static_cast<uint64_t>(count);
}

[[noreturn]] void ObjectChecks()
{
    const uint64_t shared_before = SharedKilobytes();
    const uint64_t free_before = FreeKilobytes();
    const int object = memfd_create("memtest", 0);
    const int closing = memfd_create("memtest", MFD_CLOEXEC);
    if (object < 0 || closing < 0 || shared_before == UINT64_MAX || ObjectPagesOfSelf() != 0 ||
        !ObjectErrors(object))
    {
        puts("memtest: memfd_create or the checks on an empty object failed");
        exit(1);
    }

    struct stat status = {};
    if (ftruncate(object, 0) != 0 || ftruncate(object, 5000) != 0 || ftruncate(object, 8192) != 0 ||
        !Fails(ftruncate(object, 8193), EINVAL) || !Fails(ftruncate(object, 4096), EINVAL) ||
        !Fails(ftruncate(object, 0), EINVAL) || fstat(object, &status) != 0 ||
        status.st_size != static_cast<off_t>(2 * PageSize) ||
        ftruncate(closing, 4 * PageSize) != 0 || ObjectPagesOfSelf() != 6 ||
        SharedKilobytes() != shared_before + 24 || FreeKilobytes() + 24 > free_before)
    {
        puts("memtest: sizing an object or its accounting failed");
        exit(1);
    }
    if (!Fails(ftruncate(memfd_create("big", 0), (65536 + 1) * PageSize), EFBIG))
    {
        puts("memtest: an object above 256 MiB was not refused with EFBIG");
        exit(1);
    }
    char command[64];
    snprintf(command, sizeof(command), "memtest object-child %d %d", object, closing);
    if (!ChildExits(command))
    {
        puts("memtest: a child did not see the inherited object");
        exit(1);
    }
    // The object outlives the descriptor it was made with while a copy is open.
    const int copy = dup(object);
    if (copy < 0 || close(object) != 0 || ObjectPagesOfSelf() != 6 || fstat(copy, &status) != 0 ||
        status.st_size != static_cast<off_t>(2 * PageSize))
    {
        puts("memtest: a copy of the descriptor does not keep the object");
        exit(1);
    }
    if (close(copy) != 0 || close(closing) != 0 || ObjectPagesOfSelf() != 0 ||
        SharedKilobytes() != shared_before || FreeKilobytes() + 16 < free_before)
    {
        puts("memtest: closing the last descriptor did not free the object");
        exit(1);
    }

    // The limit is a count of its own: it refuses objects at the limit but not an mmap.
    int objects[16];
    const uint64_t count = SizeObjectsUntilRefused(objects, 16);
    const uint64_t pages = ObjectPagesOfSelf();
    const uint64_t limit = StatusValueOfSelf("PageLimit:\t");
    void* map = Map(PageSize);
    const bool mapped = map != MAP_FAILED && munmap(map, PageSize) == 0;
    for (uint64_t index = 0; index < count && count != UINT64_MAX; ++index)
    {
        close(objects[index]);
    }
    if (count == UINT64_MAX || count == 0 || count == 16 || pages != count * 4096 ||
        (limit != UINT64_MAX && pages > limit) || !mapped || ObjectPagesOfSelf() != 0 ||
        SharedKilobytes() != shared_before)
    {
        printf("memtest: the object limit failed (%llu objects, %llu pages)\n",
               static_cast<unsigned long long>(count), static_cast<unsigned long long>(pages));
        exit(1);
    }
    printf("memtest: memory objects ok, %llu MiB of objects at the limit\n",
           static_cast<unsigned long long>(count) * 16);
    exit(0);
}

void* TouchUnmapped(void* address)
{
    *static_cast<volatile char*>(address) = 1;
    return nullptr;
}

// Each case ends with a store that must fault.
[[noreturn]] void TouchCases(const char* name)
{
    char* memory = static_cast<char*>(Map(3 * PageSize));
    if (memory == MAP_FAILED)
    {
        exit(2);
    }
    volatile char* target = memory;
    if (strcmp(name, "touch-unmapped") == 0)
    {
        *target = 1;
        munmap(memory, 3 * PageSize);
    }
    else if (strcmp(name, "touch-hole") == 0)
    {
        target = memory + PageSize + 5;
        memory[0] = memory[2 * PageSize] = 1;
        munmap(memory + PageSize, PageSize);
        if (memory[0] != 1 || memory[2 * PageSize] != 1)
        {
            exit(2);
        }
    }
    else if (strcmp(name, "touch-unused") == 0)
    {
        target = memory + 3 * PageSize + 100;
    }
    else if (strcmp(name, "touch-unmapped-thread") == 0)
    {
        munmap(memory, 3 * PageSize);
        pthread_t thread;
        if (pthread_create(&thread, nullptr, TouchUnmapped, memory + 7) == 0)
        {
            pthread_join(thread, nullptr);
        }
        exit(3);
    }
    else
    {
        munmap(memory, 3 * PageSize);
        memory = static_cast<char*>(Map(PageSize, PROT_READ));
        if (memory == MAP_FAILED || *memory != 0)
        {
            exit(2);
        }
        target = memory;
    }
    *target = 2;
    puts("memtest: the touch did not fault");
    exit(1);
}

} // namespace

constexpr char Help[] =
    "usage: memtest [overflow|exhaust|map|object]\n"
    "Grows and checks the stack and heap. overflow recurses into the stack guard\n"
    "page and is terminated; exhaust grows the heap until the page limit refuses more,\n"
    "gives it all back, and checks that it grows as far again; map checks anonymous mmap and\n"
    "munmap: sizes, errors, the page limit, splitting, threads copying into buffers being\n"
    "unmapped, and that touching what is not mapped ends the process; object checks memfd_create\n"
    "and ftruncate: sizing once, errors, inheritance, the accounting in /proc and the limit.";

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "overflow") == 0)
    {
        FillStack(5 * FeatherOS::User::StackRegionPages);
        puts("memtest: stack overflow was not caught");
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "exhaust") == 0)
    {
        ExhaustHeap();
    }
    if (argc == 2 && strcmp(argv[1], "map") == 0)
    {
        MapChecks();
    }
    if (argc == 2 && strcmp(argv[1], "object") == 0)
    {
        ObjectChecks();
    }
    if (argc == 4 && strcmp(argv[1], "object-child") == 0)
    {
        ObjectChild(static_cast<int>(strtol(argv[2], nullptr, 10)),
                    static_cast<int>(strtol(argv[3], nullptr, 10)));
    }
    if (argc == 2 && strncmp(argv[1], "touch-", 6) == 0)
    {
        TouchCases(argv[1]);
    }
    uint64_t expected = 0;
    for (uint64_t depth = 0; depth <= 32; ++depth)
    {
        for (uint64_t index = 0; index < 1024; ++index)
        {
            expected += static_cast<uint8_t>(depth + index);
        }
    }
    if (FillStack(32) != expected || !HeapWorks())
    {
        puts("memtest: failed");
        return 1;
    }
    puts("memtest: stack and heap ok");
    return 0;
}

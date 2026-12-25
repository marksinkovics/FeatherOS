#include "proc_values.h"
#include "process.h"
#include "syscall.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{

using FeatherOS::User::FreeKilobytes;

constexpr uint64_t PageBytes = 4096;
constexpr uint64_t ChunkBytes = 896ULL << 20;
constexpr uint64_t ReserveKilobytes = 384ULL << 10;
constexpr uint64_t SlackKilobytes = 32ULL << 10;
// RLIMIT_NPROC tops out at 128; each child holds 896 MiB.
constexpr unsigned MaximumChildren = 100;
constexpr int TimeoutSeconds = 600;

void FlagPath(char* path, size_t size, const char* kind, unsigned index)
{
    snprintf(path, size, "/tmp/memfill.%u.%s", index, kind);
}

bool Exists(const char* path)
{
    struct stat status;
    return stat(path, &status) == 0;
}

void Touch(const char* path)
{
    const int descriptor = open(path, O_WRONLY | O_CREAT, 0600);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
}

[[noreturn]] void Child(unsigned index)
{
    char ready[40];
    char failed[40];
    FlagPath(ready, sizeof(ready), "ready", index);
    FlagPath(failed, sizeof(failed), "failed", index);
    auto* memory = static_cast<volatile uint64_t*>(
        mmap(nullptr, ChunkBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (memory == MAP_FAILED)
    {
        Touch(failed);
        exit(2);
    }
    constexpr uint64_t WordsPerPage = PageBytes / sizeof(uint64_t);
    constexpr uint64_t Pages = ChunkBytes / PageBytes;
    const uint64_t salt = static_cast<uint64_t>(index + 1) << 40;
    for (uint64_t page = 0; page < Pages; ++page)
    {
        memory[page * WordsPerPage] = salt ^ page;
        memory[page * WordsPerPage + WordsPerPage - 1] = ~(salt ^ page);
    }
    Touch(ready);
    for (int waited = 0; !Exists("/tmp/memfill.go") && waited < TimeoutSeconds * 50; ++waited)
    {
        usleep(20000);
    }
    for (uint64_t page = 0; page < Pages; ++page)
    {
        if (memory[page * WordsPerPage] != (salt ^ page) ||
            memory[page * WordsPerPage + WordsPerPage - 1] != ~(salt ^ page))
        {
            Touch(failed);
            exit(1);
        }
    }
    munmap(const_cast<uint64_t*>(memory), ChunkBytes);
    exit(0);
}

int Parent()
{
    const uint64_t free_before = FreeKilobytes();
    if (free_before == 0 || free_before == UINT64_MAX || free_before <= ReserveKilobytes)
    {
        puts("memfill: /proc/meminfo is unreadable or has no memory");
        return 1;
    }
    unsigned children =
        static_cast<unsigned>(((free_before - ReserveKilobytes) << 10) / ChunkBytes);
    if (children > MaximumChildren)
    {
        children = MaximumChildren;
    }
    const rlimit limit = {MaximumChildren + 8, MaximumChildren + 8};
    setrlimit(RLIMIT_NPROC, &limit);
    unlink("/tmp/memfill.go");
    uint64_t pids[MaximumChildren] = {};
    for (unsigned index = 0; index < children; ++index)
    {
        char path[40];
        FlagPath(path, sizeof(path), "ready", index);
        unlink(path);
        FlagPath(path, sizeof(path), "failed", index);
        unlink(path);
        char line[48];
        snprintf(line, sizeof(line), "memfill child %u", index);
        FeatherOS::User::SpawnRequest request = {};
        request.page_limit = static_cast<uint32_t>(FeatherOS::User::MaximumPageLimit);
        pids[index] = FeatherOS::User::SpawnWith(line, &request);
        if (FeatherOS::User::IsSyscallError(pids[index]))
        {
            printf("memfill: spawn %u failed with %llx\n", index,
                   static_cast<unsigned long long>(pids[index]));
            children = index;
            break;
        }
    }

    unsigned ready = 0;
    unsigned failed = 0;
    for (int waited = 0; ready + failed < children && waited < TimeoutSeconds * 10; ++waited)
    {
        ready = failed = 0;
        for (unsigned index = 0; index < children; ++index)
        {
            char path[40];
            FlagPath(path, sizeof(path), "ready", index);
            ready += Exists(path) ? 1 : 0;
            FlagPath(path, sizeof(path), "failed", index);
            failed += Exists(path) ? 1 : 0;
        }
        usleep(100000);
    }
    const uint64_t free_peak = FreeKilobytes();
    const uint64_t peak_mib = (free_before - free_peak) >> 10;
    printf("memfill: %u of %u children filled 896 MiB, %u failed, peak %llu MiB in use\n", ready,
           children, failed, static_cast<unsigned long long>(peak_mib));
    Touch("/tmp/memfill.go");

    unsigned bad = failed;
    for (unsigned index = 0; index < children; ++index)
    {
        uint64_t status = 0;
        if (FeatherOS::User::IsSyscallError(FeatherOS::User::Wait(pids[index], &status)) ||
            status != 0)
        {
            ++bad;
        }
    }
    unlink("/tmp/memfill.go");
    for (unsigned index = 0; index < children; ++index)
    {
        char path[40];
        FlagPath(path, sizeof(path), "ready", index);
        unlink(path);
        FlagPath(path, sizeof(path), "failed", index);
        unlink(path);
    }
    usleep(500000);
    const uint64_t free_after = FreeKilobytes();
    if (bad != 0 || ready != children || children == 0)
    {
        printf("memfill: FAILED, %u children bad\n", bad);
        return 1;
    }
    if (free_after + SlackKilobytes < free_before)
    {
        printf("memfill: FAILED, %llu KiB free before and %llu KiB after\n",
               static_cast<unsigned long long>(free_before),
               static_cast<unsigned long long>(free_after));
        return 1;
    }
    printf("memfill: ok, peak %llu MiB in use of %llu MiB free, all frames returned\n",
           static_cast<unsigned long long>(peak_mib),
           static_cast<unsigned long long>(free_before >> 10));
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc == 3 && strcmp(argv[1], "child") == 0)
    {
        Child(static_cast<unsigned>(strtoul(argv[2], nullptr, 10)));
    }
    return Parent();
}

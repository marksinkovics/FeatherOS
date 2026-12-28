#ifndef FEATHEROS_CRASH_LOG_H
#define FEATHEROS_CRASH_LOG_H

#include <stddef.h>
#include <stdint.h>

// The last user programs a CPU fault or a fatal signal ended, kept in fixed storage for
// /proc/crashes. Recording takes a spinlock and copies; it never allocates.
namespace FeatherOS::CrashLog
{

constexpr size_t MaximumRecords = 8;
constexpr size_t MaximumFrames = 16;
constexpr size_t NameBytes = 33;
// "crashes <total>" and up to eight blocks of at most 16 frame lines.
constexpr size_t MaximumFileSize = 8 * 1024;

struct Record
{
    uint64_t process_id;
    char name[NameBytes];
    int signal;
    uint64_t uptime_milliseconds;
    uint64_t program_counter;
    uint64_t stack_pointer;
    uint64_t frame_pointer;
    uint64_t link_register;
    uint64_t fault_address;
    // 0 when the program's image base is unknown.
    uint64_t image_base;
    uint32_t frame_count;
    uint64_t frames[MaximumFrames];
};

void Add(const Record& record);
// Crashes recorded since boot, including the ones the ring has dropped.
uint64_t Total();
// The newest record first, NUL-terminated, whole blocks only; returns the length.
size_t Format(char* buffer, size_t capacity);
// Forgets everything; for tests and for the boot self-tests' deliberate faults.
void Reset();

} // namespace FeatherOS::CrashLog

#endif

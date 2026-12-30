#ifndef FEATHEROS_USER_PROFILE_ABI_H
#define FEATHEROS_USER_PROFILE_ABI_H

#include <stdint.h>

namespace FeatherOS::User
{

// One timer-tick sample of a profiled process: the interrupted user program counter and its
// frame-pointer chain. The kernel writes them into a ring; ProfileRead copies them out
// (TraceRequest::ProfileRead). sequence counts from 1 and is how a reader notices that the ring
// overran; a record with sequence 0 is not valid.
constexpr uint32_t ProfileMaximumFrames = 24;

struct ProfileRecord
{
    uint64_t sequence;
    // The fine counter (/proc/perf "freq" ticks per second).
    uint64_t ticks;
    uint32_t process;
    uint32_t thread;
    // Entries in frames; frames[0] is the program counter, the rest are return addresses, all
    // absolute (subtract the image base for a file's symbols).
    uint32_t depth;
    uint32_t reserved;
    uint64_t frames[ProfileMaximumFrames];
};
static_assert(sizeof(ProfileRecord) == 224, "the kernel and fprof share ProfileRecord");

// The file `fprof record -o` writes: a header, then the records in sequence order.
constexpr char ProfileMagic[8] = {'F', 'P', 'R', 'O', 'F', '0', '0', '1'};

struct ProfileFileHeader
{
    char magic[8];
    uint64_t image_base;
    uint64_t ticks_per_second;
    uint64_t record_count;
    uint64_t dropped;
    uint64_t reserved[3];
};
static_assert(sizeof(ProfileFileHeader) == 64, "the profile file header is 64 bytes");

} // namespace FeatherOS::User

#endif

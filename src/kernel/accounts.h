#ifndef FEATHEROS_ACCOUNTS_H
#define FEATHEROS_ACCOUNTS_H

#include <stddef.h>
#include <stdint.h>

// What each user has charged and the limits on it (docs/design/security-S5.md). One innermost
// spinlock guards the table; Charge and Uncharge call nothing, allocate nothing and log nothing, so
// they may be called under process_lock, memory_lock, a pool's lock or a volume's lock (I19).
namespace FeatherOS::Accounts
{

enum class Resource : uint8_t
{
    Processes,
    UserPages,
    KernelBytes,
    LocalConnections,
    LocalNames,
    InFlight,
    PseudoTerminals,
    TmpBytes,
    TmpEntries,
    DiskFiles,
    Count,
};

constexpr size_t ResourceCount = static_cast<size_t>(Resource::Count);

// Accounts for users other than 0. uid 0 has one more, fixed, that only counts.
constexpr uint32_t MaximumUserAccounts = 32;

// Fixed at start for the life of the process: setuid never moves a charge.
struct Payer
{
    uint32_t user;
    // The process had a view when it was made.
    bool confined;
    // Started by uid 0 through SpawnWith for this user: a sixteenth more.
    bool helped;
};

struct Limits
{
    uint64_t each[ResourceCount];
};

// pool_sizes is indexed by Resource; only the pool resources (LocalConnections to DiskFiles) are
// read. Before this is called nothing is limited.
void Configure(uint64_t total_frames, uint64_t ram_bytes, const uint64_t* pool_sizes);

// False when a limit would be passed, or when the user needs an account and all are in use.
// uid 0 is always true.
bool Charge(const Payer& payer, Resource resource, uint64_t amount);

void Uncharge(const Payer& payer, Resource resource, uint64_t amount);

// False when the user has no account with something charged and all 32 are in use.
bool Open(uint32_t user);

// One "<uid> <processes> <pages> <kernel bytes>" line for uid 0, then for each account with
// something charged. Whole lines only; returns the bytes written.
uint64_t Format(char* buffer, uint64_t capacity);

// A limit of UINT64_MAX is no limit.
Limits UserLimits();
Limits TotalLimits();
uint64_t Charged(uint32_t user, Resource resource);

// Forgets every charge and every limit. For tests.
void Reset();

} // namespace FeatherOS::Accounts

#endif

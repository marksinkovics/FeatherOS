#ifndef FEATHEROS_ARCH_X86_64_PAGE_ATTRIBUTES_H
#define FEATHEROS_ARCH_X86_64_PAGE_ATTRIBUTES_H

#include <atomic>
#include <stdint.h>

// Page-attribute table (PAT) setup and the page-entry bits that select a memory type. Entry 1 of
// the PAT, reached by a page entry with only PWT set, is reprogrammed from write-through to
// write-combining; nothing in the kernel maps with PWT alone otherwise.
namespace FeatherOS::Arch::X86_64::PageAttributes
{

constexpr uint32_t PatMsr = 0x277;
constexpr uint32_t CpuidPatBit = 1U << 16;
constexpr uint64_t PageWriteThrough = 1U << 3;
constexpr uint64_t PageCacheDisable = 1U << 4;

enum class Caching
{
    WriteBack,
    Device,
    WriteCombining,
};

// What one CPU offers; the kernel's implementation runs CPUID and the MSR instructions.
class Cpu
{
public:
    virtual ~Cpu() = default;
    virtual bool ReportsPat() const = 0;
    virtual uint64_t ReadPat() const = 0;
    virtual void WritePat(uint64_t value) = 0;
};

// CPU 0's CPUID sets `available`; any CPU whose PAT does not read back as written clears it for
// good and sets `refused`, so nothing is mapped write-combining while a CPU would read it as
// write-through.
struct State
{
    std::atomic<bool> available{false};
    std::atomic<bool> refused{false};
};

uint64_t WithWriteCombining(uint64_t pat);

// Run on every CPU before it maps anything write-combining; CPU 0 must run first. False: this
// CPU's PAT is as it was, or not as written.
bool InitializeCpu(Cpu& cpu, uint32_t cpu_index, State& state);

// False for write-combining when no CPU was given the PAT entry.
bool EntryBits(Caching caching, bool write_combining_ready, uint64_t* bits);

} // namespace FeatherOS::Arch::X86_64::PageAttributes

#endif

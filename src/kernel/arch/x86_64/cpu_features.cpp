#include "kernel/arch/cpu_features.h"

#include "kernel/arch/x86_64/page_attributes.h"
#include "kernel/cpu.h"

#include <atomic>

namespace FeatherOS::Arch::CpuFeatures
{
namespace
{

constexpr uint32_t Cr4Smep = 1U << 20;
constexpr uint32_t Cr4Smap = 1U << 21;

Protections protections = {false, false, false};
bool hardware_seed = false;

void Cpuid(uint32_t leaf, uint32_t subleaf, uint32_t* eax, uint32_t* ebx, uint32_t* ecx)
{
    uint32_t edx;
    asm volatile("cpuid" : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(edx) : "a"(leaf), "c"(subleaf));
}

X86_64::PageAttributes::State pat_state;
#if defined(FEATHEROS_KERNEL_TESTS)
std::atomic<uint64_t> pat_after_init[Cpu::MaximumCpus] = {};
#endif

class HardwareCpu final : public X86_64::PageAttributes::Cpu
{
public:
    bool ReportsPat() const override
    {
        uint32_t eax;
        uint32_t ebx;
        uint32_t ecx;
        uint32_t edx;
        asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1U), "c"(0U));
        return (edx & X86_64::PageAttributes::CpuidPatBit) != 0;
    }

    uint64_t ReadPat() const override
    {
        uint32_t low;
        uint32_t high;
        asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(X86_64::PageAttributes::PatMsr));
        return (static_cast<uint64_t>(high) << 32) | low;
    }

    // Intel SDM 11.12.4: flush caches and the TLB around a memory-type change. Interrupts are
    // still off on every CPU here, so nothing maps or touches memory in between.
    void WritePat(uint64_t value) override
    {
        asm volatile("wbinvd" ::: "memory");
        asm volatile("wrmsr"
                     :
                     : "a"(static_cast<uint32_t>(value)), "d"(static_cast<uint32_t>(value >> 32)),
                       "c"(X86_64::PageAttributes::PatMsr)
                     : "memory");
        asm volatile("wbinvd" ::: "memory");
        uint64_t cr3;
        asm volatile("mov %%cr3, %0\n\tmov %0, %%cr3" : "=r"(cr3) : : "memory");
    }
};

} // namespace

} // namespace FeatherOS::Arch::CpuFeatures

// The interrupt entry stub reads this to decide whether CLAC is a valid instruction.
extern "C"
{
    uint8_t FeatherOS_x86_64_SmapEnabled = 0;
}

namespace FeatherOS::Arch::CpuFeatures
{

void InitializeCurrentCpu()
{
    // Every CPU is the same model, so the boot CPU's CPUID decides for all of them.
    if (Cpu::CurrentIndex() == 0)
    {
        uint32_t max_leaf;
        uint32_t ebx;
        uint32_t ecx;
        Cpuid(0, 0, &max_leaf, &ebx, &ecx);
        uint32_t eax;
        Cpuid(1, 0, &eax, &ebx, &ecx);
        protections.hardware_random = (ecx & (1U << 30)) != 0;
        if (max_leaf >= 7)
        {
            Cpuid(7, 0, &eax, &ebx, &ecx);
            hardware_seed = (ebx & (1U << 18)) != 0;
            protections.execute_protection = (ebx & (1U << 7)) != 0;
            protections.access_protection = (ebx & (1U << 20)) != 0;
        }
        FeatherOS_x86_64_SmapEnabled = protections.access_protection ? 1 : 0;
    }

    uint64_t cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    if (protections.execute_protection)
    {
        cr4 |= Cr4Smep;
    }
    if (protections.access_protection)
    {
        asm volatile("clac" ::: "memory");
        cr4 |= Cr4Smap;
    }
    asm volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");

    HardwareCpu cpu;
    X86_64::PageAttributes::InitializeCpu(cpu, Cpu::CurrentIndex(), pat_state);
#if defined(FEATHEROS_KERNEL_TESTS)
    pat_after_init[Cpu::CurrentIndex()].store(cpu.ReadPat(), std::memory_order_release);
#endif
}

bool WriteCombiningAvailable()
{
    return pat_state.available.load(std::memory_order_acquire);
}

bool WriteCombiningRefused()
{
    return pat_state.refused.load(std::memory_order_acquire);
}

#if defined(FEATHEROS_KERNEL_TESTS)
uint64_t PageAttributeTableOf(uint32_t cpu)
{
    return pat_after_init[cpu].load(std::memory_order_acquire);
}
#endif

Protections Enabled()
{
    return protections;
}

bool ReadHardwareSeed(uint64_t* value)
{
    if (!hardware_seed)
    {
        return false;
    }
    // RDSEED runs dry more readily than RDRAND; the loop is bounded.
    for (uint32_t attempt = 0; attempt < 100; ++attempt)
    {
        uint8_t ok;
        asm volatile("rdseed %0\n\tsetc %1" : "=r"(*value), "=qm"(ok) : : "cc");
        if (ok != 0)
        {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

const char* HardwareRandomName()
{
    return hardware_seed ? "rdseed" : protections.hardware_random ? "rdrand" : nullptr;
}

bool ReadHardwareRandom(uint64_t* value)
{
    if (!protections.hardware_random)
    {
        return false;
    }
    // RDRAND may briefly run dry; Intel recommends a handful of retries.
    for (uint32_t attempt = 0; attempt < 10; ++attempt)
    {
        uint8_t ok;
        asm volatile("rdrand %0\n\tsetc %1" : "=r"(*value), "=qm"(ok) : : "cc");
        if (ok != 0)
        {
            return true;
        }
    }
    return false;
}

void AllowUserAccess()
{
    if (protections.access_protection)
    {
        asm volatile("stac" ::: "memory");
    }
}

void ForbidUserAccess()
{
    if (protections.access_protection)
    {
        asm volatile("clac" ::: "memory");
    }
}

} // namespace FeatherOS::Arch::CpuFeatures

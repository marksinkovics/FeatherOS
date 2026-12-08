#include "page_attributes.h"

namespace FeatherOS::Arch::X86_64::PageAttributes
{
namespace
{

constexpr uint32_t WriteCombiningIndex = 1;
constexpr uint64_t WriteCombiningType = 0x01;

} // namespace

uint64_t WithWriteCombining(uint64_t pat)
{
    const uint32_t shift = WriteCombiningIndex * 8;
    return (pat & ~(0xFFULL << shift)) | (WriteCombiningType << shift);
}

bool InitializeCpu(Cpu& cpu, uint32_t cpu_index, State& state)
{
    if (cpu_index == 0)
    {
        state.available.store(cpu.ReportsPat(), std::memory_order_release);
    }
    if (!state.available.load(std::memory_order_acquire))
    {
        return false;
    }
    const uint64_t wanted = WithWriteCombining(cpu.ReadPat());
    cpu.WritePat(wanted);
    if (cpu.ReadPat() != wanted)
    {
        state.refused.store(true, std::memory_order_release);
        state.available.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

bool EntryBits(Caching caching, bool write_combining_ready, uint64_t* bits)
{
    switch (caching)
    {
    case Caching::WriteBack:
        *bits = 0;
        return true;
    case Caching::Device:
        *bits = PageCacheDisable | PageWriteThrough;
        return true;
    case Caching::WriteCombining:
        *bits = PageWriteThrough;
        return write_combining_ready;
    }
    return false;
}

} // namespace FeatherOS::Arch::X86_64::PageAttributes

#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/page_attributes.h"

#include <cstdint>

namespace
{

namespace PageAttributes = FeatherOS::Arch::X86_64::PageAttributes;

constexpr std::uint64_t PowerOnPat = 0x0007040600070406;
constexpr std::uint64_t WriteCombiningPat = 0x0007040600070106;

class FakeCpu final : public PageAttributes::Cpu
{
public:
    FakeCpu(bool has_pat, bool writes_stick = true) : has_pat_(has_pat), writes_stick_(writes_stick)
    {
    }

    bool ReportsPat() const override
    {
        return has_pat_;
    }
    std::uint64_t ReadPat() const override
    {
        return pat_;
    }
    void WritePat(std::uint64_t value) override
    {
        ++writes_;
        if (writes_stick_)
        {
            pat_ = value;
        }
    }

    std::uint64_t pat_ = PowerOnPat;
    int writes_ = 0;

private:
    bool has_pat_;
    bool writes_stick_;
};

} // namespace

TEST_CASE("paging: write-combining replaces only PAT entry 1", "[paging]")
{
    REQUIRE(PageAttributes::WithWriteCombining(PowerOnPat) == WriteCombiningPat);
    REQUIRE(PageAttributes::WithWriteCombining(0) == 0x0100);
    REQUIRE(PageAttributes::WithWriteCombining(~0ULL) == 0xFFFFFFFFFFFF01FFULL);
    REQUIRE(PageAttributes::WithWriteCombining(WriteCombiningPat) == WriteCombiningPat);
}

TEST_CASE("paging: every CPU that reports PAT is programmed", "[paging]")
{
    PageAttributes::State state;
    FakeCpu cpus[4] = {FakeCpu(true), FakeCpu(true), FakeCpu(true), FakeCpu(true)};
    for (std::uint32_t index = 0; index < 4; ++index)
    {
        REQUIRE(PageAttributes::InitializeCpu(cpus[index], index, state));
    }
    REQUIRE(state.available);
    REQUIRE_FALSE(state.refused);
    for (const FakeCpu& cpu : cpus)
    {
        REQUIRE(cpu.pat_ == WriteCombiningPat);
    }
}

TEST_CASE("paging: a CPU without PAT is never written", "[paging]")
{
    PageAttributes::State state;
    FakeCpu cpus[3] = {FakeCpu(false), FakeCpu(false), FakeCpu(false)};
    for (std::uint32_t index = 0; index < 3; ++index)
    {
        REQUIRE_FALSE(PageAttributes::InitializeCpu(cpus[index], index, state));
    }
    REQUIRE_FALSE(state.available);
    REQUIRE_FALSE(state.refused);
    for (const FakeCpu& cpu : cpus)
    {
        REQUIRE(cpu.writes_ == 0);
        REQUIRE(cpu.pat_ == PowerOnPat);
    }
}

TEST_CASE("paging: the boot CPU's answer stands for the secondary CPUs", "[paging]")
{
    PageAttributes::State state;
    FakeCpu boot(false);
    FakeCpu secondary(true);
    REQUIRE_FALSE(PageAttributes::InitializeCpu(boot, 0, state));
    REQUIRE_FALSE(PageAttributes::InitializeCpu(secondary, 1, state));
    REQUIRE(secondary.writes_ == 0);
}

TEST_CASE("paging: a PAT write that does not stick on the boot CPU leaves write-combining off",
          "[paging]")
{
    PageAttributes::State state;
    FakeCpu cpu(true, false);
    REQUIRE_FALSE(PageAttributes::InitializeCpu(cpu, 0, state));
    REQUIRE_FALSE(state.available);
    REQUIRE(state.refused);
}

TEST_CASE("paging: a secondary CPU that does not keep the PAT turns write-combining off for all",
          "[paging]")
{
    PageAttributes::State state;
    FakeCpu boot(true);
    FakeCpu good(true);
    FakeCpu bad(true, false);
    FakeCpu later(true);
    REQUIRE(PageAttributes::InitializeCpu(boot, 0, state));
    REQUIRE(PageAttributes::InitializeCpu(good, 1, state));
    REQUIRE(state.available);
    REQUIRE_FALSE(PageAttributes::InitializeCpu(bad, 2, state));
    REQUIRE_FALSE(state.available);
    REQUIRE(state.refused);
    REQUIRE_FALSE(PageAttributes::InitializeCpu(later, 3, state));
    REQUIRE(later.writes_ == 0);
    std::uint64_t bits = 0;
    REQUIRE_FALSE(PageAttributes::EntryBits(PageAttributes::Caching::WriteCombining,
                                            state.available, &bits));
}

TEST_CASE("paging: the page-entry bits of each memory type", "[paging]")
{
    std::uint64_t bits = 1;
    REQUIRE(PageAttributes::EntryBits(PageAttributes::Caching::WriteBack, false, &bits));
    REQUIRE(bits == 0);
    REQUIRE(PageAttributes::EntryBits(PageAttributes::Caching::Device, false, &bits));
    REQUIRE(bits == (PageAttributes::PageCacheDisable | PageAttributes::PageWriteThrough));
    REQUIRE(PageAttributes::EntryBits(PageAttributes::Caching::WriteCombining, true, &bits));
    REQUIRE(bits == PageAttributes::PageWriteThrough);
    REQUIRE((bits & PageAttributes::PageCacheDisable) == 0);
    REQUIRE((bits & (1U << 7)) == 0);
}

TEST_CASE("paging: write-combining is refused until the PAT is programmed", "[paging]")
{
    std::uint64_t bits = 0;
    REQUIRE_FALSE(PageAttributes::EntryBits(PageAttributes::Caching::WriteCombining, false, &bits));
    REQUIRE(PageAttributes::EntryBits(PageAttributes::Caching::Device, false, &bits));
}

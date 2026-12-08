#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/calibration.h"

#include <cstdint>

namespace
{

namespace Calibration = FeatherOS::Arch::X86_64::Calibration;
using FeatherOS::BootOptions::CalibrateSource;
using Calibration::Source;

constexpr std::uint64_t TargetHz = 3000000000ULL;
constexpr std::uint64_t HpetHz = 14318180;
constexpr std::uint64_t PmTimerHz = 3579545;
constexpr std::uint64_t ReadCostNanoseconds = 1000;

// A clock all the fakes read: every read of a reference clock costs a little time.
struct World
{
    std::uint64_t nanoseconds = 0;

    std::uint64_t Ticks(std::uint64_t hz) const
    {
        return static_cast<std::uint64_t>(static_cast<unsigned __int128>(nanoseconds) * hz /
                                          1000000000ULL);
    }
};

class FakeClock final : public Calibration::Clock
{
public:
    FakeClock(World& world, std::uint64_t claimed_hz, std::uint32_t bits, double error = 1.0)
        : world_(world), claimed_hz_(claimed_hz), bits_(bits),
          actual_hz_(static_cast<std::uint64_t>(static_cast<double>(claimed_hz) * error))
    {
    }

    std::uint64_t Frequency() const override
    {
        return claimed_hz_;
    }

    std::uint32_t Bits() const override
    {
        return bits_;
    }

    std::uint64_t Read() override
    {
        ++reads;
        if (stuck)
        {
            return start_value;
        }
        world_.nanoseconds += ReadCostNanoseconds;
        return start_value + world_.Ticks(actual_hz_);
    }

    std::uint64_t start_value = 0;
    bool stuck = false;
    unsigned reads = 0;

private:
    World& world_;
    std::uint64_t claimed_hz_;
    std::uint32_t bits_;
    std::uint64_t actual_hz_;
};

class FakeCounter final : public Calibration::Counter
{
public:
    FakeCounter(World& world, std::uint64_t hz, std::uint32_t bits)
        : world_(world), hz_(hz), bits_(bits)
    {
    }

    std::uint32_t Bits() const override
    {
        return bits_;
    }

    std::uint64_t Read() override
    {
        return world_.Ticks(hz_);
    }

private:
    World& world_;
    std::uint64_t hz_;
    std::uint32_t bits_;
};

class FakePit final : public Calibration::PitPort
{
public:
    void Start() override
    {
        ++starts;
    }

    unsigned starts = 0;
};

struct Machine
{
    World world;
    FakeCounter target{world, TargetHz, 64};
    FakeClock hpet{world, HpetHz, 64};
    FakeClock pm_timer{world, PmTimerHz, 24};
    FakePit pit;
};

Calibration::Inputs Inputs(Machine& machine, std::uint64_t cpuid_hz, bool with_hpet,
                           bool with_pm_timer, CalibrateSource request = CalibrateSource::Auto)
{
    return {request,
            cpuid_hz,
            false,
            with_hpet ? &machine.hpet : nullptr,
            false,
            with_pm_timer ? &machine.pm_timer : nullptr,
            false,
            Calibration::DefaultWindowMicroseconds,
            0};
}

bool Near(std::uint64_t value, std::uint64_t expected)
{
    const std::uint64_t difference = value > expected ? value - expected : expected - value;
    return difference * 100 <= expected;
}

} // namespace

TEST_CASE("calibration reads CPUID leaves 0x15 and 0x16", "[timer][calibration]")
{
    bool nominal = true;
    // 24 MHz crystal, TSC = crystal * 88 / 1.
    CHECK(Calibration::TscFromCpuid(1, 88, 24000000, 0, &nominal) == 2112000000ULL);
    CHECK(!nominal);
    CHECK(Calibration::TscFromCpuid(2, 176, 24000000, 0, &nominal) == 2112000000ULL);
    // No crystal in leaf 0x15: the base frequency of leaf 0x16, in MHz, which is only nominal.
    CHECK(Calibration::TscFromCpuid(1, 88, 0, 2400, &nominal) == 2400000000ULL);
    CHECK(nominal);
    CHECK(Calibration::TscFromCpuid(0, 0, 0, 0, &nominal) == 0);
    CHECK(!nominal);
    CHECK(Calibration::LapicFromCpuid(1, 88, 24000000) == 1500000);
    CHECK(Calibration::LapicFromCpuid(0, 88, 24000000) == 0);
    CHECK(Calibration::LapicFromCpuid(1, 88, 0) == 0);
}

TEST_CASE("the local APIC timer is a tick only with ARAT", "[timer][calibration]")
{
    CHECK(Calibration::ApicTimerAlwaysRuns(6, 1U << 2));
    CHECK(Calibration::ApicTimerAlwaysRuns(0x16, 0x77));
    CHECK(!Calibration::ApicTimerAlwaysRuns(6, 0x1 | 0x2 | 0x8));
    // A CPU without leaf 6 reports garbage there.
    CHECK(!Calibration::ApicTimerAlwaysRuns(5, 0xFFFFFFFF));
}

TEST_CASE("a tick count must fit 32 bits", "[timer][calibration]")
{
    std::uint32_t count = 0;
    CHECK(Calibration::TimerCount(1500000000ULL, 100, &count));
    CHECK(count == 15000000);
    CHECK(!Calibration::TimerCount(1500000000ULL, 0, &count));
    CHECK(!Calibration::TimerCount(50, 100, &count));
    CHECK(!Calibration::TimerCount(1ULL << 40, 100, &count));
}

TEST_CASE("the FADT names the PM timer only when it can be used", "[timer][calibration]")
{
    std::uint8_t fadt[276] = {};
    auto put32 = [&](unsigned offset, std::uint32_t value)
    {
        for (unsigned i = 0; i < 4; ++i)
        {
            fadt[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
        }
    };
    put32(4, 276);
    put32(76, 0x608);
    fadt[91] = 4;
    std::uint16_t port = 0;
    bool wide = true;
    CHECK(Calibration::PmTimerFromFadt(fadt, &port, &wide));
    CHECK(port == 0x608);
    CHECK(!wide);

    put32(112, 1U << 8);
    CHECK(Calibration::PmTimerFromFadt(fadt, &port, &wide));
    CHECK(wide);

    SECTION("hardware-reduced ACPI has no fixed PM timer")
    {
        put32(112, (1U << 8) | (1U << 20));
        CHECK(!Calibration::PmTimerFromFadt(fadt, &port, &wide));
        CHECK(port == 0);
    }
    SECTION("a block that is not 4 bytes long is not the timer")
    {
        fadt[91] = 0;
        CHECK(!Calibration::PmTimerFromFadt(fadt, &port, &wide));
        fadt[91] = 8;
        CHECK(!Calibration::PmTimerFromFadt(fadt, &port, &wide));
    }
    SECTION("no block, or a block above the port range")
    {
        put32(76, 0);
        CHECK(!Calibration::PmTimerFromFadt(fadt, &port, &wide));
        put32(76, 0x10000);
        CHECK(!Calibration::PmTimerFromFadt(fadt, &port, &wide));
    }
    SECTION("a short table")
    {
        put32(4, 90);
        CHECK(!Calibration::PmTimerFromFadt(fadt, &port, &wide));
    }
}

TEST_CASE("calibration reads the HPET's capabilities", "[timer][calibration]")
{
    // 69841279 fs is QEMU's 14.318180 MHz, truncated.
    CHECK(Calibration::HpetFrequency(69841279ULL << 32) == 14318179);
    CHECK(Calibration::HpetFrequency(0) == 0);
    CHECK(Calibration::HpetFrequency(99999ULL << 32) == 0);
    CHECK(Calibration::HpetFrequency(100000001ULL << 32) == 0);
    CHECK(Calibration::HpetBits((1ULL << 13) | (69841279ULL << 32)) == 64);
    CHECK(Calibration::HpetBits(69841279ULL << 32) == 32);
}

TEST_CASE("a counter is measured against a reference clock", "[timer][calibration]")
{
    Machine machine;
    const std::uint64_t hz = Calibration::Measure(machine.hpet, machine.target, 10000);
    CHECK(Near(hz, TargetHz));
    CHECK(Calibration::Measure(machine.pm_timer, machine.target, 10000) > 0);
    CHECK(Near(Calibration::Measure(machine.pm_timer, machine.target, 10000), TargetHz));
}

TEST_CASE("a 24-bit clock that wraps inside the window still measures", "[timer][calibration]")
{
    Machine machine;
    machine.pm_timer.start_value = 0xFFFFFF - 5000;
    CHECK(Near(Calibration::Measure(machine.pm_timer, machine.target, 10000), TargetHz));
}

TEST_CASE("a clock that does not advance or has no rate measures nothing", "[timer][calibration]")
{
    Machine machine;
    machine.hpet.stuck = true;
    CHECK(Calibration::Measure(machine.hpet, machine.target, 10000) == 0);
    FakeClock silent(machine.world, 0, 32);
    CHECK(Calibration::Measure(silent, machine.target, 10000) == 0);
}

TEST_CASE("two sources that agree serve and the PIT is not started", "[timer][calibration]")
{
    SECTION("HPET and the PM timer")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, 0, true, true), machine.pit);
        CHECK(result.source == Source::Hpet);
        CHECK(result.has_partner);
        CHECK(result.partner == Source::PmTimer);
        CHECK(!result.forced);
        CHECK(Near(result.hz, TargetHz));
        CHECK(machine.pit.starts == 0);
    }
    SECTION("CPUID and the HPET")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz, true, false), machine.pit);
        CHECK(result.source == Source::Cpuid);
        CHECK(result.has_partner);
        CHECK(result.partner == Source::Hpet);
        CHECK(result.hz == TargetHz);
        CHECK(machine.pit.starts == 0);
    }
}

TEST_CASE("one source alone serves", "[timer][calibration]")
{
    SECTION("CPUID")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz, false, false), machine.pit);
        CHECK(result.source == Source::Cpuid);
        CHECK(!result.has_partner);
        CHECK(machine.pit.starts == 0);
    }
    SECTION("the HPET")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, 0, true, false), machine.pit);
        CHECK(result.source == Source::Hpet);
        CHECK(!result.has_partner);
        CHECK(Near(result.hz, TargetHz));
        CHECK(machine.pit.starts == 0);
    }
    SECTION("the PM timer")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, 0, false, true), machine.pit);
        CHECK(result.source == Source::PmTimer);
        CHECK(!result.has_partner);
        CHECK(machine.pit.starts == 0);
    }
}

TEST_CASE("with no source the PIT serves", "[timer][calibration]")
{
    Machine machine;
    const auto result = Calibration::Calibrate(
        machine.target, Inputs(machine, 0, false, false), machine.pit);
    CHECK(result.source == Source::Pit);
    CHECK(result.hz == 0);
    CHECK(machine.pit.starts == 1);
}

TEST_CASE("sources that disagree are not used without a second that agrees", "[timer][calibration]")
{
    SECTION("two disagree: the PIT")
    {
        World world;
        FakeCounter target(world, TargetHz, 64);
        FakeClock hpet(world, HpetHz, 64);
        FakeClock pm_timer(world, PmTimerHz, 24, 1.05);
        FakePit pit;
        const auto result = Calibration::Calibrate(target, {CalibrateSource::Auto, 0, false, &hpet,
                                                            false, &pm_timer, false, 10000, 0},
                                                   pit);
        CHECK(result.source == Source::Pit);
        CHECK(result.hz == 0);
        CHECK(pit.starts == 1);
    }
    SECTION("CPUID is 5 percent off the HPET: the PIT")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz / 100 * 105, true, false), machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(machine.pit.starts == 1);
    }
    SECTION("CPUID is the outlier, the other two agree")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz / 100 * 105, true, true), machine.pit);
        CHECK(result.source == Source::Hpet);
        CHECK(result.has_partner);
        CHECK(result.partner == Source::PmTimer);
        CHECK(machine.pit.starts == 0);
    }
    SECTION("just inside one percent agrees")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz / 1000 * 1008, true, false), machine.pit);
        CHECK(result.source == Source::Cpuid);
        CHECK(result.has_partner);
        CHECK(machine.pit.starts == 0);
    }
    SECTION("just over one percent does not")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz / 1000 * 1015, true, false), machine.pit);
        CHECK(result.source == Source::Pit);
    }
}

TEST_CASE("calibrate= forces one source", "[timer][calibration]")
{
    SECTION("the HPET is used alone even where the PM timer disagrees")
    {
        World world;
        FakeCounter target(world, TargetHz, 64);
        FakeClock hpet(world, HpetHz, 64);
        FakeClock pm_timer(world, PmTimerHz, 24, 1.05);
        FakePit pit;
        const auto result = Calibration::Calibrate(
            target, {CalibrateSource::Hpet, 0, false, &hpet, false, &pm_timer, false, 10000, 0}, pit);
        CHECK(result.source == Source::Hpet);
        CHECK(result.forced);
        CHECK(!result.has_partner);
        CHECK(!result.request_unavailable);
        CHECK(Near(result.hz, TargetHz));
        CHECK(pit.starts == 0);
        CHECK(pm_timer.reads == 0);
    }
    SECTION("the PM timer")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz, true, true, CalibrateSource::PmTimer),
            machine.pit);
        CHECK(result.source == Source::PmTimer);
        CHECK(result.forced);
        CHECK(machine.pit.starts == 0);
        CHECK(machine.hpet.reads == 0);
    }
    SECTION("CPUID")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz, true, true, CalibrateSource::Cpuid),
            machine.pit);
        CHECK(result.source == Source::Cpuid);
        CHECK(result.forced);
        CHECK(result.hz == TargetHz);
        CHECK(machine.hpet.reads == 0);
        CHECK(machine.pm_timer.reads == 0);
    }
    SECTION("the PIT reads no other source")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz, true, true, CalibrateSource::Pit),
            machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(result.forced);
        CHECK(machine.pit.starts == 1);
        CHECK(machine.hpet.reads == 0);
        CHECK(machine.pm_timer.reads == 0);
    }
}

TEST_CASE("a forced source that is absent falls back to the usual order", "[timer][calibration]")
{
    SECTION("the HPET is absent: the PM timer alone serves")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, 0, false, true, CalibrateSource::Hpet), machine.pit);
        CHECK(result.request_unavailable);
        CHECK(!result.forced);
        CHECK(result.source == Source::PmTimer);
        CHECK(machine.pit.starts == 0);
    }
    SECTION("CPUID says nothing and no clock exists: the PIT")
    {
        Machine machine;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, 0, false, false, CalibrateSource::Cpuid), machine.pit);
        CHECK(result.request_unavailable);
        CHECK(result.source == Source::Pit);
        CHECK(machine.pit.starts == 1);
    }
    SECTION("a clock that does not advance counts as absent")
    {
        Machine machine;
        machine.hpet.stuck = true;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, 0, true, false, CalibrateSource::Hpet), machine.pit);
        CHECK(result.request_unavailable);
        CHECK(result.source == Source::Pit);
    }
}

TEST_CASE("a 32-bit HPET that wraps inside the window still measures", "[timer][calibration]")
{
    Machine machine;
    FakeClock narrow(machine.world, HpetHz, 32);
    narrow.start_value = 0xFFFFFFFFULL - 5000;
    CHECK(Near(Calibration::Measure(narrow, machine.target, 10000), TargetHz));
}

TEST_CASE("a clock that does not count stops after a few thousand reads", "[timer][calibration]")
{
    Machine machine;
    machine.hpet.stuck = true;
    CHECK(Calibration::Measure(machine.hpet, machine.target, 10000) == 0);
    CHECK(machine.hpet.reads < 20000);
}

TEST_CASE("a rate that overflows 64 bits in the product is still exact", "[timer][calibration]")
{
    Machine machine;
    // 10 GHz HPET against a 10 GHz counter, with a stall of 3 s inside the window: counted *
    // clock_hz is 3e10 * 1e10, past 2^64.
    constexpr std::uint64_t Ten = 10000000000ULL;
    FakeCounter fast(machine.world, Ten, 64);
    FakeClock clock(machine.world, Ten, 64);
    machine.world.nanoseconds += 3000000000ULL;
    CHECK(Near(Calibration::Measure(clock, fast, 10000), Ten));
}

TEST_CASE("a source that is there but fails is a disagreement", "[timer][calibration]")
{
    SECTION("CPUID without a working partner is not trusted")
    {
        Machine machine;
        machine.hpet.stuck = true;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz, true, false), machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(result.hpet_failed);
        CHECK(!result.pm_timer_failed);
        CHECK(machine.pit.starts == 1);
    }
    SECTION("a good clock with a failed one")
    {
        Machine machine;
        machine.pm_timer.stuck = true;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, 0, true, true), machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(result.pm_timer_failed);
        CHECK(machine.pit.starts == 1);
    }
    SECTION("two that agree outvote a failed third")
    {
        Machine machine;
        machine.pm_timer.stuck = true;
        const auto result = Calibration::Calibrate(
            machine.target, Inputs(machine, TargetHz, true, true), machine.pit);
        CHECK(result.source == Source::Cpuid);
        CHECK(result.partner == Source::Hpet);
        CHECK(result.pm_timer_failed);
        CHECK(machine.pit.starts == 0);
    }
}

TEST_CASE("a dead clock is not measured again", "[timer][calibration]")
{
    Machine machine;
    machine.hpet.stuck = true;
    auto inputs = Inputs(machine, 0, true, true);
    const auto first = Calibration::Calibrate(machine.target, inputs, machine.pit);
    CHECK(first.hpet_failed);
    const unsigned reads = machine.hpet.reads;
    inputs.hpet_dead = first.hpet_failed;
    const auto second = Calibration::Calibrate(machine.target, inputs, machine.pit);
    CHECK(second.hpet_failed);
    CHECK(machine.hpet.reads == reads);

    SECTION("also when it was forced")
    {
        inputs.request = CalibrateSource::Hpet;
        const auto forced = Calibration::Calibrate(machine.target, inputs, machine.pit);
        CHECK(forced.request_unavailable);
        CHECK(machine.hpet.reads == reads);
    }
}

TEST_CASE("CPUID's nominal rate confirms a measured clock but never replaces it",
          "[timer][calibration]")
{
    SECTION("it agrees with the HPET: the HPET's measured rate serves")
    {
        Machine machine;
        auto inputs = Inputs(machine, TargetHz + TargetHz / 200, true, false);
        inputs.cpuid_nominal = true;
        const auto result = Calibration::Calibrate(machine.target, inputs, machine.pit);
        CHECK(result.source == Source::Hpet);
        CHECK(result.has_partner);
        CHECK(result.partner == Source::Cpuid);
        CHECK(result.hz != inputs.cpuid_hz);
        CHECK(Near(result.hz, TargetHz));
    }
    SECTION("alone it is no source")
    {
        Machine machine;
        auto inputs = Inputs(machine, TargetHz, false, false);
        inputs.cpuid_nominal = true;
        const auto result = Calibration::Calibrate(machine.target, inputs, machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(machine.pit.starts == 1);
    }
    SECTION("forced it is no source either")
    {
        Machine machine;
        auto inputs = Inputs(machine, TargetHz, false, false, CalibrateSource::Cpuid);
        inputs.cpuid_nominal = true;
        const auto result = Calibration::Calibrate(machine.target, inputs, machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(result.request_unavailable);
    }
}

TEST_CASE("a rate that cannot make a tick falls back to the PIT", "[timer][calibration]")
{
    Machine machine;
    auto inputs = Inputs(machine, 0, true, true);
    inputs.tick_hz = 100;
    SECTION("a tick count that fits")
    {
        const auto result = Calibration::Calibrate(machine.target, inputs, machine.pit);
        CHECK(result.source == Source::Hpet);
        CHECK(machine.pit.starts == 0);
    }
    SECTION("a count that is zero")
    {
        inputs.tick_hz = 4000000000U;
        const auto result = Calibration::Calibrate(machine.target, inputs, machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(machine.pit.starts == 1);
    }
    SECTION("a forced source too")
    {
        inputs.tick_hz = 4000000000U;
        inputs.request = CalibrateSource::Hpet;
        const auto result = Calibration::Calibrate(machine.target, inputs, machine.pit);
        CHECK(result.source == Source::Pit);
        CHECK(result.forced);
        CHECK(machine.pit.starts == 1);
    }
}

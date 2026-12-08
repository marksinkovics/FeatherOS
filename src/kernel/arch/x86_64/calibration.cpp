#include "calibration.h"

namespace FeatherOS::Arch::X86_64::Calibration
{
namespace
{

using BootOptions::CalibrateSource;

constexpr uint64_t HpetFemtosecondsPerSecond = 1000000000000000ULL;
constexpr uint64_t HpetMinimumPeriod = 100000;
// The specification's largest period, 100 ns.
constexpr uint64_t HpetMaximumPeriod = 0x05F5E100;
constexpr uint64_t HpetWideCounter = 1ULL << 13;
// A clock that never reaches the window must not hang the boot; one that returns the same value
// this many reads in a row is not counting.
constexpr uint32_t MaximumReads = 5000000;
constexpr uint32_t MaximumStalledReads = 10000;
constexpr uint64_t HertzPerMegahertz = 1000000;
constexpr uint32_t Arat = 1U << 2;
constexpr uint32_t FadtPmTimerBlock = 76;
constexpr uint32_t FadtPmTimerLength = 91;
constexpr uint32_t FadtFlags = 112;
constexpr uint32_t FadtEnd = FadtFlags + 4;
constexpr uint32_t FlagTimerValueExtended = 1U << 8;
constexpr uint32_t FlagHardwareReduced = 1U << 20;

constexpr uint32_t SourceCount = 3;

uint64_t Mask(uint32_t bits)
{
    return bits >= 64 ? UINT64_MAX : (1ULL << bits) - 1;
}

bool Agree(uint64_t first, uint64_t second)
{
    const uint64_t smaller = first < second ? first : second;
    const uint64_t difference = first < second ? second - first : first - second;
    return difference * 100 <= smaller * AgreementPercent;
}

uint32_t ReadLittle32(const uint8_t* bytes)
{
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

// counted * clock_hz overflows 64 bits after a stall of seconds at 10 GHz. The kernel has no
// libgcc, so the 128-bit quotient comes from a shift-and-subtract division, not `__udivti3`.
bool MultiplyDivide(uint64_t first, uint64_t second, uint64_t divisor, uint64_t* result)
{
    const unsigned __int128 product = static_cast<unsigned __int128>(first) * second;
    const uint64_t high = static_cast<uint64_t>(product >> 64);
    const uint64_t low = static_cast<uint64_t>(product);
    if (divisor == 0 || high >= divisor)
    {
        return false;
    }
    uint64_t remainder = 0;
    uint64_t quotient = 0;
    for (int bit = 127; bit >= 0; --bit)
    {
        const uint64_t next = bit >= 64 ? (high >> (bit - 64)) & 1 : (low >> bit) & 1;
        const bool carry = (remainder >> 63) != 0;
        remainder = (remainder << 1) | next;
        quotient <<= 1;
        if (carry || remainder >= divisor)
        {
            remainder -= divisor;
            quotient |= 1;
        }
    }
    *result = quotient;
    return true;
}

// Each source is measured at most once per call.
class Estimates
{
public:
    Estimates(Counter& target, const Inputs& inputs) : target_(target), inputs_(inputs) {}

    uint64_t Get(Source source)
    {
        const uint32_t index = static_cast<uint32_t>(source);
        if (index >= SourceCount)
        {
            return 0;
        }
        if (!measured_[index])
        {
            measured_[index] = true;
            hz_[index] = Compute(source);
        }
        return hz_[index];
    }

    // Present and known not to count, from this call or an earlier one; never measures.
    bool Failed(Source source) const
    {
        switch (source)
        {
        case Source::Hpet:
            return inputs_.hpet != nullptr && (inputs_.hpet_dead || Zero(source));
        case Source::PmTimer:
            return inputs_.pm_timer != nullptr && (inputs_.pm_timer_dead || Zero(source));
        case Source::Cpuid:
        case Source::Pit:
            break;
        }
        return false;
    }

private:
    bool Zero(Source source) const
    {
        const uint32_t index = static_cast<uint32_t>(source);
        return measured_[index] && hz_[index] == 0;
    }

    uint64_t Compute(Source source)
    {
        switch (source)
        {
        case Source::Cpuid:
            return inputs_.cpuid_hz;
        case Source::Hpet:
            return inputs_.hpet == nullptr || inputs_.hpet_dead
                       ? 0
                       : Measure(*inputs_.hpet, target_, inputs_.window_microseconds);
        case Source::PmTimer:
            return inputs_.pm_timer == nullptr || inputs_.pm_timer_dead
                       ? 0
                       : Measure(*inputs_.pm_timer, target_, inputs_.window_microseconds);
        case Source::Pit:
            break;
        }
        return 0;
    }

    Counter& target_;
    const Inputs& inputs_;
    bool measured_[SourceCount] = {};
    uint64_t hz_[SourceCount] = {};
};

bool Forces(CalibrateSource request, Source* source)
{
    switch (request)
    {
    case CalibrateSource::Cpuid:
        *source = Source::Cpuid;
        return true;
    case CalibrateSource::Hpet:
        *source = Source::Hpet;
        return true;
    case CalibrateSource::PmTimer:
        *source = Source::PmTimer;
        return true;
    case CalibrateSource::Pit:
        *source = Source::Pit;
        return true;
    case CalibrateSource::Auto:
        break;
    }
    return false;
}

Result Served(Source source, bool has_partner, Source partner, bool forced, bool unavailable,
              uint64_t hz)
{
    return {source, has_partner, partner, forced, unavailable, false, false, hz};
}

Result UsePit(PitPort& pit, bool forced, bool unavailable)
{
    pit.Start();
    return Served(Source::Pit, false, Source::Pit, forced, unavailable, 0);
}

// Records which clocks were present and gave nothing, and falls back to the PIT when the rate
// cannot make a tick.
Result Finish(Result result, Estimates& estimates, const Inputs& inputs, PitPort& pit)
{
    const bool hpet_failed = estimates.Failed(Source::Hpet);
    const bool pm_timer_failed = estimates.Failed(Source::PmTimer);
    uint32_t count;
    if (result.source != Source::Pit && inputs.tick_hz != 0 &&
        !TimerCount(result.hz, inputs.tick_hz, &count))
    {
        result = UsePit(pit, result.forced, result.request_unavailable);
    }
    result.hpet_failed = hpet_failed;
    result.pm_timer_failed = pm_timer_failed;
    return result;
}

} // namespace

uint64_t Measure(Clock& clock, Counter& target, uint32_t window_microseconds)
{
    const uint64_t clock_hz = clock.Frequency();
    const uint64_t wanted = clock_hz * window_microseconds / 1000000;
    if (wanted == 0)
    {
        return 0;
    }
    const uint64_t clock_start = clock.Read();
    const uint64_t target_start = target.Read();
    uint64_t elapsed = 0;
    uint32_t stalled = 0;
    for (uint32_t reads = 0; reads < MaximumReads && elapsed < wanted; ++reads)
    {
        const uint64_t now = (clock.Read() - clock_start) & Mask(clock.Bits());
        stalled = now == elapsed ? stalled + 1 : 0;
        elapsed = now;
        if (stalled >= MaximumStalledReads)
        {
            break;
        }
    }
    const uint64_t counted = (target.Read() - target_start) & Mask(target.Bits());
    if (elapsed < wanted)
    {
        return 0;
    }
    uint64_t rate;
    return MultiplyDivide(counted, clock_hz, elapsed, &rate) ? rate : 0;
}

Result Calibrate(Counter& target, const Inputs& inputs, PitPort& pit)
{
    Estimates estimates(target, inputs);
    Source forced_source = Source::Pit;
    bool unavailable = false;
    if (Forces(inputs.request, &forced_source))
    {
        if (forced_source == Source::Pit)
        {
            return UsePit(pit, true, false);
        }
        const uint64_t hz = estimates.Get(forced_source);
        // A nominal rate is no source on its own, forced or not.
        if (hz != 0 && !(forced_source == Source::Cpuid && inputs.cpuid_nominal))
        {
            return Finish(Served(forced_source, false, forced_source, true, false, hz), estimates,
                          inputs, pit);
        }
        unavailable = true;
    }

    constexpr Source Order[SourceCount] = {Source::Cpuid, Source::Hpet, Source::PmTimer};
    Source sources[SourceCount];
    uint64_t rates[SourceCount];
    uint32_t count = 0;
    for (const Source source : Order)
    {
        const uint64_t hz = estimates.Get(source);
        if (hz != 0)
        {
            sources[count] = source;
            rates[count] = hz;
            ++count;
        }
    }
    for (uint32_t first = 0; first < count; ++first)
    {
        for (uint32_t second = first + 1; second < count; ++second)
        {
            if (!Agree(rates[first], rates[second]))
            {
                continue;
            }
            // The measured rate stands in for a nominal one.
            const bool first_nominal = sources[first] == Source::Cpuid && inputs.cpuid_nominal;
            const uint32_t used = first_nominal ? second : first;
            const uint32_t other = first_nominal ? first : second;
            return Finish(
                Served(sources[used], true, sources[other], false, unavailable, rates[used]),
                estimates, inputs, pit);
        }
    }
    // A clock that is there but did not count is a disagreement.
    const bool failed = estimates.Failed(Source::Hpet) || estimates.Failed(Source::PmTimer);
    const bool nominal_only = count == 1 && sources[0] == Source::Cpuid && inputs.cpuid_nominal;
    if (count == 1 && !failed && !nominal_only)
    {
        return Finish(Served(sources[0], false, sources[0], false, unavailable, rates[0]),
                      estimates, inputs, pit);
    }
    const Result fallback = UsePit(pit, false, unavailable);
    return Finish(fallback, estimates, inputs, pit);
}

uint64_t TscFromCpuid(uint32_t leaf15_eax, uint32_t leaf15_ebx, uint32_t leaf15_ecx,
                      uint32_t leaf16_eax, bool* nominal)
{
    *nominal = false;
    if (leaf15_eax != 0 && leaf15_ebx != 0 && leaf15_ecx != 0)
    {
        return static_cast<uint64_t>(leaf15_ecx) * leaf15_ebx / leaf15_eax;
    }
    // Leaf 0x16's base frequency is in MHz and only the processor's nominal rate.
    const uint64_t megahertz = leaf16_eax & 0xFFFF;
    *nominal = megahertz != 0;
    return megahertz * HertzPerMegahertz;
}

uint64_t LapicFromCpuid(uint32_t leaf15_eax, uint32_t leaf15_ebx, uint32_t leaf15_ecx)
{
    if (leaf15_eax == 0 || leaf15_ebx == 0)
    {
        return 0;
    }
    return leaf15_ecx / LapicDivider;
}

bool TimerCount(uint64_t counts_per_second, uint32_t frequency_hz, uint32_t* count)
{
    if (frequency_hz == 0)
    {
        return false;
    }
    const uint64_t per_tick = counts_per_second / frequency_hz;
    if (per_tick == 0 || per_tick > UINT32_MAX)
    {
        return false;
    }
    *count = static_cast<uint32_t>(per_tick);
    return true;
}

bool ApicTimerAlwaysRuns(uint32_t highest_leaf, uint32_t leaf6_eax)
{
    return highest_leaf >= 6 && (leaf6_eax & Arat) != 0;
}

bool PmTimerFromFadt(const uint8_t* fadt, uint16_t* port, bool* wide)
{
    const uint32_t length = ReadLittle32(fadt + 4);
    *port = 0;
    *wide = false;
    if (length < FadtPmTimerLength + 1 || fadt[FadtPmTimerLength] != 4)
    {
        return false;
    }
    const bool has_flags = length >= FadtEnd;
    const uint32_t flags = has_flags ? ReadLittle32(fadt + FadtFlags) : 0;
    const uint32_t block = ReadLittle32(fadt + FadtPmTimerBlock);
    if ((flags & FlagHardwareReduced) != 0 || block == 0 || block > UINT16_MAX)
    {
        return false;
    }
    *port = static_cast<uint16_t>(block);
    *wide = (flags & FlagTimerValueExtended) != 0;
    return true;
}

uint64_t HpetFrequency(uint64_t capabilities)
{
    const uint64_t period = capabilities >> 32;
    if (period < HpetMinimumPeriod || period > HpetMaximumPeriod)
    {
        return 0;
    }
    return HpetFemtosecondsPerSecond / period;
}

uint32_t HpetBits(uint64_t capabilities)
{
    return (capabilities & HpetWideCounter) != 0 ? 64 : 32;
}

const char* SourceName(Source source)
{
    switch (source)
    {
    case Source::Cpuid:
        return "CPUID";
    case Source::Hpet:
        return "HPET";
    case Source::PmTimer:
        return "ACPI PM timer";
    case Source::Pit:
        break;
    }
    return "PIT";
}

} // namespace FeatherOS::Arch::X86_64::Calibration

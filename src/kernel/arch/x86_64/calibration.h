#ifndef FEATHEROS_X86_64_CALIBRATION_H
#define FEATHEROS_X86_64_CALIBRATION_H

#include "kernel/boot_options.h"

#include <stdint.h>

namespace FeatherOS::Arch::X86_64::Calibration
{

enum class Source : uint8_t
{
    Cpuid,
    Hpet,
    PmTimer,
    Pit,
};

// The local APIC timer counts the bus clock divided by this.
constexpr uint32_t LapicDivider = 16;
// Two sources agree when they differ by at most one percent of the smaller.
constexpr uint32_t AgreementPercent = 1;
constexpr uint32_t DefaultWindowMicroseconds = 10000;

// A counter that runs at a fixed, known rate; the kernel's implementations read the HPET and the
// ACPI PM timer.
class Clock
{
public:
    virtual uint64_t Frequency() const = 0;
    virtual uint32_t Bits() const = 0;
    virtual uint64_t Read() = 0;

protected:
    // Not virtual: the kernel's instances are globals, and a destructor would pull in atexit.
    ~Clock() = default;
};

// The counter being calibrated, counting up: the TSC, or the local APIC timer's count seen
// upwards.
class Counter
{
public:
    virtual uint32_t Bits() const = 0;
    virtual uint64_t Read() = 0;

protected:
    ~Counter() = default;
};

// The 8254 as a last resort; Start programs it as the tick source.
class PitPort
{
public:
    virtual void Start() = 0;

protected:
    ~PitPort() = default;
};

struct Inputs
{
    BootOptions::CalibrateSource request;
    // What CPUID says the counter's rate is, 0 when it says nothing.
    uint64_t cpuid_hz;
    // A nominal rate (leaf 0x16's MHz) can confirm a measured source but never serves.
    bool cpuid_nominal;
    // Null when the machine has none; `dead` when an earlier measurement found it not counting.
    Clock* hpet;
    bool hpet_dead;
    Clock* pm_timer;
    bool pm_timer_dead;
    uint32_t window_microseconds;
    // The tick rate the local APIC timer is to run at; 0 when the counter is not that timer. A
    // rate that cannot be divided to a 32-bit count falls back to the PIT.
    uint32_t tick_hz;
};

struct Result
{
    Source source;
    // The second source that agreed; meaningful when `has_partner`.
    bool has_partner;
    Source partner;
    // The request named this source and it served.
    bool forced;
    // The request named a source that could not serve; the usual order ran instead.
    bool request_unavailable;
    // A clock that exists but did not count; the caller remembers it.
    bool hpet_failed;
    bool pm_timer_failed;
    // The counter's rate; 0 when the PIT is to be used.
    uint64_t hz;
};

// Measures `target` against `clock` over about `window_microseconds`; 0 when the clock does not
// advance or has no rate.
uint64_t Measure(Clock& clock, Counter& target, uint32_t window_microseconds);

// Chooses the source for `target`'s rate and starts the PIT only when no other source served.
Result Calibrate(Counter& target, const Inputs& inputs, PitPort& pit);

// Leaf 0x15's exact rate, else leaf 0x16's base MHz with `*nominal` set; 0 for neither.
uint64_t TscFromCpuid(uint32_t leaf15_eax, uint32_t leaf15_ebx, uint32_t leaf15_ecx,
                      uint32_t leaf16_eax, bool* nominal);
uint64_t LapicFromCpuid(uint32_t leaf15_eax, uint32_t leaf15_ebx, uint32_t leaf15_ecx);

// The HPET's general capabilities register: its tick rate (0 when the period is out of range) and
// the counter's width.
uint64_t HpetFrequency(uint64_t capabilities);
uint32_t HpetBits(uint64_t capabilities);

// The counts of the divided bus clock in one tick; false when that is zero or exceeds 32 bits.
bool TimerCount(uint64_t counts_per_second, uint32_t frequency_hz, uint32_t* count);

// CPUID.06H:EAX bit 2 (ARAT): the local APIC timer keeps counting in every C-state.
bool ApicTimerAlwaysRuns(uint32_t highest_leaf, uint32_t leaf6_eax);

// The FADT's PM timer port and width; false when it names none, the platform is hardware-reduced
// or the block is not 4 bytes long.
bool PmTimerFromFadt(const uint8_t* fadt, uint16_t* port, bool* wide);

const char* SourceName(Source source);

} // namespace FeatherOS::Arch::X86_64::Calibration

#endif

#include "timer_sources.h"

#include "acpi.h"
#include "port_io.h"

#include "kernel/klogger.h"
#include "kernel/memory/device_memory.h"
#include "kernel/string/format.h"

namespace FeatherOS::Arch::X86_64::TimerSources
{
namespace
{

using Calibration::Clock;
using Calibration::Source;

constexpr uint32_t HpetTableAddressOffset = 44;
constexpr uint32_t HpetRegisterSize = 0x400;
constexpr uint32_t HpetCapabilities = 0x00;
constexpr uint32_t HpetConfiguration = 0x10;
constexpr uint32_t HpetCounter = 0xF0;
constexpr uint64_t HpetEnable = 1;
// Legacy replacement routes timer 0 and 1 to IRQ 0 and 8 in place of the PIT and the RTC.
constexpr uint64_t HpetLegacyReplacement = 1ULL << 1;
constexpr uint8_t SpaceMemory = 0;
constexpr uint64_t PmTimerFrequency = 3579545;

constinit KLogger logger;

class HpetClock final : public Clock
{
public:
    bool Map(uint64_t rsdp)
    {
        const uint8_t* table = rsdp == 0 ? nullptr : Acpi::FindTable(rsdp, "HPET");
        if (table == nullptr || Acpi::Read32(table + 4) < HpetTableAddressOffset + 8 ||
            table[40] != SpaceMemory)
        {
            return false;
        }
        const uint64_t address = Acpi::Read64(table + HpetTableAddressOffset);
        const uintptr_t mapped = address == 0 ? 0 : Memory::MapDevice(address, HpetRegisterSize);
        if (mapped == 0)
        {
            return false;
        }
        base_ = mapped;
        const uint64_t capabilities = Register(HpetCapabilities);
        frequency_ = Calibration::HpetFrequency(capabilities);
        bits_ = Calibration::HpetBits(capabilities);
        if (frequency_ != 0)
        {
            Configure(HpetEnable);
        }
        return frequency_ != 0;
    }

    void ReleaseLegacyRouting()
    {
        if (base_ != 0)
        {
            Configure(0);
        }
    }

    uint64_t Frequency() const override
    {
        return frequency_;
    }

    uint32_t Bits() const override
    {
        return bits_;
    }

    uint64_t Read() override
    {
        return Register(HpetCounter);
    }

private:
    // Legacy replacement, which an earlier boot may have left on, disconnects the PIT.
    void Configure(uint64_t set)
    {
        const uint64_t old = Register(HpetConfiguration);
        const uint64_t wanted = (old | set) & ~HpetLegacyReplacement;
        if (wanted != old)
        {
            *reinterpret_cast<volatile uint64_t*>(base_ + HpetConfiguration) = wanted;
        }
    }

    uint64_t Register(uint32_t offset) const
    {
        return *reinterpret_cast<volatile uint64_t*>(base_ + offset);
    }

    uintptr_t base_ = 0;
    uint64_t frequency_ = 0;
    uint32_t bits_ = 32;
};

class PmTimerClock final : public Clock
{
public:
    bool Find()
    {
        return Acpi::PmTimer(&port_, &wide_);
    }

    uint64_t Frequency() const override
    {
        return port_ == 0 ? 0 : PmTimerFrequency;
    }

    uint32_t Bits() const override
    {
        return wide_ ? 32 : 24;
    }

    uint64_t Read() override
    {
        return PortIo::Read32(port_);
    }

private:
    uint16_t port_ = 0;
    bool wide_ = false;
};

bool probed = false;
HpetClock hpet;
PmTimerClock pm_timer;
bool have_hpet = false;
bool have_pm_timer = false;
bool hpet_dead = false;
bool pm_timer_dead = false;

struct CpuidLeaf
{
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
};

CpuidLeaf Cpuid(uint32_t leaf)
{
    CpuidLeaf out;
    asm volatile("cpuid"
                 : "=a"(out.eax), "=b"(out.ebx), "=c"(out.ecx), "=d"(out.edx)
                 : "a"(leaf), "c"(0U));
    return out;
}

const char* RequestName(BootOptions::CalibrateSource request)
{
    switch (request)
    {
    case BootOptions::CalibrateSource::Cpuid:
        return "cpuid";
    case BootOptions::CalibrateSource::Hpet:
        return "hpet";
    case BootOptions::CalibrateSource::PmTimer:
        return "pmtimer";
    case BootOptions::CalibrateSource::Pit:
        return "pit";
    case BootOptions::CalibrateSource::Auto:
        break;
    }
    return "auto";
}

const char* Name(Source source)
{
    return Calibration::SourceName(source);
}

} // namespace

void ReleaseLegacyRouting()
{
    hpet.ReleaseLegacyRouting();
}

void Probe()
{
    // Without the RSDP no clock is known and the next start probes again.
    if (probed || Acpi::RootPointer() == 0)
    {
        return;
    }
    probed = true;
    const uint8_t* fadt = Acpi::FindTable(Acpi::RootPointer(), "FACP");
    if (fadt != nullptr)
    {
        Acpi::RecordFadt(fadt);
    }
    have_hpet = hpet.Map(Acpi::RootPointer());
    have_pm_timer = pm_timer.Find();
}

Calibration::Inputs MakeInputs(uint64_t cpuid_hz, bool cpuid_nominal, uint32_t tick_hz)
{
    Probe();
    return {BootOptions::SelectedCalibrate(),
            cpuid_hz,
            cpuid_nominal,
            have_hpet ? &hpet : nullptr,
            hpet_dead,
            have_pm_timer ? &pm_timer : nullptr,
            pm_timer_dead,
            Calibration::DefaultWindowMicroseconds,
            tick_hz};
}

uint64_t CpuidTscHz(bool* nominal)
{
    *nominal = false;
    const uint32_t highest = Cpuid(0).eax;
    if (highest < 0x15)
    {
        return 0;
    }
    const CpuidLeaf crystal = Cpuid(0x15);
    const uint32_t base = highest >= 0x16 ? Cpuid(0x16).eax : 0;
    return Calibration::TscFromCpuid(crystal.eax, crystal.ebx, crystal.ecx, base, nominal);
}

uint64_t CpuidLapicHz()
{
    if (Cpuid(0).eax < 0x15)
    {
        return 0;
    }
    const CpuidLeaf crystal = Cpuid(0x15);
    return Calibration::LapicFromCpuid(crystal.eax, crystal.ebx, crystal.ecx);
}

bool ApicTimerAlwaysRuns()
{
    const uint32_t highest = Cpuid(0).eax;
    return Calibration::ApicTimerAlwaysRuns(highest, highest >= 6 ? Cpuid(6).eax : 0);
}

void Report(const char* what, const Calibration::Result& result)
{
    hpet_dead = hpet_dead || result.hpet_failed;
    pm_timer_dead = pm_timer_dead || result.pm_timer_failed;
    char line[160];
    if (result.request_unavailable)
    {
        const char* wanted = RequestName(BootOptions::SelectedCalibrate());
        if (String::FormatTo(line, sizeof(line),
                             "Timer calibration: calibrate={} is not available for the {}, using "
                             "the usual order",
                             wanted, what))
        {
            logger.Info(line);
        }
    }
    bool formatted;
    if (result.has_partner)
    {
        formatted =
            String::FormatTo(line, sizeof(line), "Timer calibration: {} from {} (agrees with {})",
                             what, Name(result.source), Name(result.partner));
    }
    else if (result.forced)
    {
        formatted = String::FormatTo(line, sizeof(line),
                                     "Timer calibration: {} from {} (calibrate= forced it)", what,
                                     Name(result.source));
    }
    else
    {
        formatted = String::FormatTo(line, sizeof(line), "Timer calibration: {} from {}", what,
                                     Name(result.source));
    }
    if (formatted)
    {
        logger.Info(line);
    }
}

void LogNoApicTick()
{
    logger.Info("Timer: the local APIC timer is not the tick (no ARAT), using the PIT");
}

void LogTick(bool lapic_tick, bool pit_programmed, bool irq0_masked)
{
    if (!lapic_tick)
    {
        return;
    }
    logger.Info(
        !pit_programmed && irq0_masked
            ? "Timer: tick from the local APIC timer, the PIT is not programmed, IRQ0 masked"
            : "Timer: tick from the local APIC timer, but the PIT or IRQ0 is live");
}

} // namespace FeatherOS::Arch::X86_64::TimerSources

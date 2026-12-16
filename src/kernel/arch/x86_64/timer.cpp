#include "timer.h"

#include "calibration.h"
#include "interrupts.h"
#include "local_apic.h"
#include "timer_sources.h"

#include "kernel/arch/fine_counter.h"
#include "kernel/klogger.h"
#include "kernel/string/format.h"

namespace FeatherOS::Arch::X86_64
{
namespace
{

TimerInterruptHandler timer_handler = nullptr;
uint32_t tick_frequency = 0;
bool pit_running = false;
// Only for the first tick's check.
uint32_t ticks_seen = 0;
const char* rate_source = "none";

constexpr uint32_t TicksProvingTheSource = 3;
// About 2 s at 2 GHz; the ticks are due within 30 ms.
constexpr uint64_t FirstTickCycles = 4'000'000'000;
// A 24 MHz crystal divided by 16, a guess that beats no tick.
constexpr uint64_t AssumedLapicHz = 1'500'000;

void OnPitInterrupt()
{
    __atomic_fetch_add(&ticks_seen, 1U, __ATOMIC_RELAXED);
    if (timer_handler != nullptr)
    {
        timer_handler();
    }
}

class LapicCounter final : public Calibration::Counter
{
public:
    uint32_t Bits() const override
    {
        return 32;
    }

    uint64_t Read() override
    {
        return LocalApic::TimerCountElapsed();
    }
};

class TscCounter final : public Calibration::Counter
{
public:
    uint32_t Bits() const override
    {
        return 64;
    }

    uint64_t Read() override
    {
        return FineCounter::Read();
    }
};

class TickPit final : public Calibration::PitPort
{
public:
    void Start() override
    {
        if (!pit_running)
        {
            pit_running = true;
            RegisterInterruptHandler(0, OnPitInterrupt);
            StartPit(tick_frequency);
        }
    }
};

// The TSC is measured against the running ticks when no other source serves, so it never starts
// the PIT itself.
class NoPit final : public Calibration::PitPort
{
public:
    void Start() override {}
};

// True when the local APIC timer, calibrated from a source other than the PIT, is the tick.
bool StartLapicTick(uint32_t frequency_hz)
{
    TickPit pit;
    LapicCounter counter;
    // Without ARAT the timer stops in deep C-states and the tick with it.
    if (!TimerSources::ApicTimerAlwaysRuns())
    {
        TimerSources::LogNoApicTick();
        pit.Start();
        return false;
    }
    if (!LocalApic::InitializeBootCpu() || !LocalApic::BeginTimerCount())
    {
        pit.Start();
        return false;
    }
    const Calibration::Result result = Calibration::Calibrate(
        counter, TimerSources::MakeInputs(TimerSources::CpuidLapicHz(), false, frequency_hz), pit);
    LocalApic::EndTimerCount();
    rate_source = Calibration::SourceName(result.source);
    TimerSources::Report("LAPIC timer", result);
    if (result.source == Calibration::Source::Pit)
    {
        return false;
    }
    if (!LocalApic::SetTimerRate(result.hz, frequency_hz))
    {
        pit.Start();
        return false;
    }
    return LocalApic::StartPeriodicTimer(OnPitInterrupt);
}

// More than one: an interrupt already pending passes without the source running.
bool FirstTickArrives()
{
    const uint64_t start = Arch::FineCounter::Read();
    __atomic_store_n(&ticks_seen, 0U, __ATOMIC_RELAXED);
    while (__atomic_load_n(&ticks_seen, __ATOMIC_RELAXED) < TicksProvingTheSource)
    {
        if (Arch::FineCounter::Read() - start > FirstTickCycles)
        {
            return false;
        }
        asm volatile("pause");
    }
    return true;
}

// For a photo of the screen: why did the tick not come?
void ShowTimerState()
{
    BootStep(pit_running ? "Timer: no tick from the PIT" : "Timer: no tick from the LAPIC timer");
    char line[128];
    uint64_t flags;
    asm volatile("pushfq; popq %0" : "=r"(flags));
    const uint32_t cpu[] = {static_cast<uint32_t>(flags), IrqMasked(0) ? 1U : 0U};
    LocalApic::FormatHexLine(line, sizeof(line), "Timer: rflags irq0-masked", cpu, 2);
    BootStep(line);
    if (String::FormatTo(line, sizeof(line), "Timer: LAPIC rate from {}", rate_source))
    {
        BootStep(line);
    }
    LocalApic::Snapshot state;
    uint64_t base;
    if (!LocalApic::Diagnose(&state, &base))
    {
        BootStep("Timer: local APIC not set up");
        return;
    }
    const uint32_t values[] = {static_cast<uint32_t>(base), state.spurious,     state.task_priority,
                               state.processor_priority,    state.timer_vector, state.lint0,
                               state.initial_count,         state.current_count};
    LocalApic::FormatHexLine(line, sizeof(line), "Timer: base svr tpr ppr lvt lint0 init now",
                             values, 8);
    BootStep(line);
    LocalApic::FormatHexLine(line, sizeof(line), "Timer: isr", state.in_service,
                             LocalApic::VectorWords);
    BootStep(line);
    LocalApic::FormatHexLine(line, sizeof(line), "Timer: irr", state.requested,
                             LocalApic::VectorWords);
    BootStep(line);
}

// The PIT when the local APIC timer ticked, and the other way round.
bool StartOtherTickSource()
{
    asm volatile("cli" ::: "memory");
    if (!pit_running)
    {
        LocalApic::StopTimer();
        // The other CPUs' timers are then calibrated against the PIT's ticks.
        LocalApic::ResetTimerRate();
        TimerSources::ReleaseLegacyRouting();
        pit_running = true;
        RegisterInterruptHandler(0, OnPitInterrupt);
        StartPit(tick_frequency);
        BootStep("Timer: trying the PIT");
    }
    else
    {
        StopPit();
        pit_running = false;
        const uint64_t hz = TimerSources::CpuidLapicHz();
        if (!LocalApic::InitializeBootCpu() ||
            !LocalApic::SetTimerRate(hz != 0 ? hz : AssumedLapicHz, tick_frequency) ||
            !LocalApic::StartPeriodicTimer(OnPitInterrupt))
        {
            return false;
        }
        BootStep("Timer: trying the LAPIC timer at an uncalibrated rate");
    }
    asm volatile("sti" ::: "memory");
    return true;
}

} // namespace

bool StartPeriodicTimer(uint32_t frequency_hz, TimerInterruptHandler handler)
{
    if (handler == nullptr || frequency_hz == 0)
    {
        return false;
    }
    timer_handler = handler;
    tick_frequency = frequency_hz;
    pit_running = false;
    LocalApic::ResetTimerRate();
    InitializeInterruptController();
    UnmaskKeptIrqs();
    const bool lapic_tick = StartLapicTick(frequency_hz);
    TimerSources::LogTick(lapic_tick, pit_running, IrqMasked(0));
    BootStep("Boot: waiting for the first tick");
    asm volatile("sti" ::: "memory");
    if (FirstTickArrives())
    {
        return true;
    }
    ShowTimerState();
    if (StartOtherTickSource())
    {
        if (FirstTickArrives())
        {
            BootStep(pit_running ? "Timer: the PIT ticks" : "Timer: the LAPIC timer ticks");
            return true;
        }
        ShowTimerState();
    }
    return false;
}

void QuiesceTimers()
{
    LocalApic::StopTimer();
    // Masks every line of the PIC.
    InitializeInterruptController();
    TimerSources::ReleaseLegacyRouting();
}

bool MeasureTscFrequency(uint64_t* hz)
{
    TscCounter counter;
    NoPit pit;
    bool nominal;
    const uint64_t cpuid_hz = TimerSources::CpuidTscHz(&nominal);
    const Calibration::Result result =
        Calibration::Calibrate(counter, TimerSources::MakeInputs(cpuid_hz, nominal, 0), pit);
    TimerSources::Report("TSC", result);
    *hz = result.hz;
    return result.source != Calibration::Source::Pit;
}

bool PrepareSecondaryCpuTimers()
{
    constexpr uint32_t CalibrationTicks = 10;
    return LocalApic::CalibrateTimer(CalibrationTicks);
}

bool StartSecondaryCpuTimer()
{
    return LocalApic::StartPeriodicTimer(OnPitInterrupt);
}

void StopPeriodicTimer()
{
    if (pit_running)
    {
        StopPit();
    }
    else
    {
        asm volatile("cli" ::: "memory");
        LocalApic::StopTimer();
    }
    LocalApic::ResetTimerRate();
    pit_running = false;
    timer_handler = nullptr;
}

} // namespace FeatherOS::Arch::X86_64

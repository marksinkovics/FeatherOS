#include "local_apic.h"
#include "local_apic_registers.h"
#include "virtual_memory.h"

#include "kernel/arch/interrupts.h"
#include "kernel/boot_options.h"
#include "kernel/cpu.h"
#include "kernel/klogger.h"
#include "kernel/memory/device_memory.h"
#include "kernel/panic.h"
#include "kernel/time/timer.h"

namespace FeatherOS::Arch::X86_64::LocalApic
{
namespace
{

constexpr uint64_t ApicBaseAddressMask = 0x000FFFFFFFFFF000;
constexpr uint64_t ApicRegisterSize = 0x1000;

constexpr uint32_t LevelAssert = 1U << 14;
constexpr uint32_t TimerPeriodic = 1U << 17;
constexpr uint32_t TimerDivideBy16 = 0x3;

class HardwareMmio final : public MmioPort
{
public:
    void Map(uintptr_t base)
    {
        base_ = base;
    }

    uint32_t Read(uint32_t offset) const override
    {
        return *reinterpret_cast<volatile uint32_t*>(base_ + offset);
    }

    void Write(uint32_t offset, uint32_t value) override
    {
        *reinterpret_cast<volatile uint32_t*>(base_ + offset) = value;
    }

private:
    uintptr_t base_ = 0;
};

class HardwareMsr final : public MsrPort
{
public:
    uint64_t Read(uint32_t msr) const override
    {
        uint32_t low;
        uint32_t high;
        asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
        return (static_cast<uint64_t>(high) << 32) | low;
    }

    void Write(uint32_t msr, uint64_t value) override
    {
        asm volatile("wrmsr"
                     :
                     : "a"(static_cast<uint32_t>(value)), "d"(static_cast<uint32_t>(value >> 32)),
                       "c"(msr)
                     : "memory");
    }

    void SerializeBeforeCommand() override
    {
        asm volatile("mfence; lfence" ::: "memory");
    }
};

constinit KLogger logger;
HardwareMmio hardware_mmio;
HardwareMsr hardware_msr;
Registers registers;
bool initialized = false;
uint32_t timer_initial_count = 0;
uint32_t apic_ids[Cpu::MaximumCpus] = {};
Handler ipi_handler = nullptr;
Handler timer_handler = nullptr;

bool CpuHasX2Apic()
{
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1U), "c"(0U));
    return (ecx & CpuidX2ApicBit) != 0;
}

} // namespace

bool InitializeBootCpu()
{
    if (initialized)
    {
        return true;
    }
    const uint64_t base = hardware_msr.Read(ApicBaseMsr);
    const ModeChoice choice = ChooseMode(
        base, CpuHasX2Apic(), BootOptions::SelectedApic() == BootOptions::ApicMode::X2Apic);
    if (choice.write_base)
    {
        hardware_msr.Write(ApicBaseMsr, choice.base_value);
    }
    if (choice.mode == Mode::X2Apic)
    {
        registers.UseMsr(&hardware_msr);
        logger.Info(choice.firmware_set ? "Local APIC: x2APIC mode kept from the firmware"
                                        : "Local APIC: x2APIC mode (apic=x2apic)");
    }
    else
    {
        const uintptr_t mapped = Memory::MapDevice(base & ApicBaseAddressMask, ApicRegisterSize);
        if (mapped == 0)
        {
            return false;
        }
        hardware_mmio.Map(mapped);
        registers.UseMmio(&hardware_mmio);
        if (choice.request_ignored)
        {
            logger.Info("Local APIC: apic=x2apic ignored, the CPU has no x2APIC");
        }
    }
    initialized = true;
    // Virtual-wire mode: the legacy PIC still reaches the boot CPU through LINT0.
    apic_ids[Cpu::CurrentIndex()] = registers.InitializeCpu(true, SpuriousVector);
    return true;
}

void InitializeSecondaryCpu()
{
    if (!initialized)
    {
        Panic("Local APIC is not mapped before secondary CPU startup");
    }
    apic_ids[Cpu::CurrentIndex()] = registers.InitializeCpu(false, SpuriousVector);
}

void SetIpiHandler(Handler handler)
{
    ipi_handler = handler;
}

void SendIpi(uint32_t cpu_index)
{
    if (cpu_index >= Cpu::MaximumCpus)
    {
        Panic("IPI target CPU index is out of range");
    }
    // The high and low writes of the xAPIC form one command; an interrupt between them could send
    // its own.
    const uint64_t flags = Interrupts::SaveAndDisable();
    const SendResult result = registers.SendCommand(apic_ids[cpu_index], LevelAssert | IpiVector);
    Interrupts::Restore(flags);
    if (result == SendResult::DestinationTooLarge)
    {
        Panic("IPI target APIC id does not fit the xAPIC");
    }
}

bool CalibrateTimer(uint32_t calibration_ticks)
{
    if (!initialized || calibration_ticks == 0)
    {
        return false;
    }
    // A clock other than the PIT has set the rate already.
    if (timer_initial_count != 0)
    {
        return true;
    }
    registers.Write(TimerDivideConfiguration, TimerDivideBy16);
    registers.Write(TimerVectorRegister, LvtMasked | TimerVector);
    Time::WaitForNextTick();
    registers.Write(TimerInitialCount, UINT32_MAX);
    for (uint32_t tick = 0; tick < calibration_ticks; ++tick)
    {
        Time::WaitForNextTick();
    }
    const uint32_t elapsed = UINT32_MAX - registers.Read(TimerCurrentCount);
    registers.Write(TimerInitialCount, 0);
    timer_initial_count = elapsed / calibration_ticks;
    return timer_initial_count != 0;
}

bool BeginTimerCount()
{
    if (!initialized)
    {
        return false;
    }
    registers.Write(TimerDivideConfiguration, TimerDivideBy16);
    registers.Write(TimerVectorRegister, LvtMasked | TimerVector);
    registers.Write(TimerInitialCount, UINT32_MAX);
    return true;
}

uint32_t TimerCountElapsed()
{
    return UINT32_MAX - registers.Read(TimerCurrentCount);
}

void EndTimerCount()
{
    registers.Write(TimerInitialCount, 0);
}

bool SetTimerRate(uint64_t counts_per_second, uint32_t frequency_hz)
{
    if (frequency_hz == 0)
    {
        return false;
    }
    const uint64_t count = counts_per_second / frequency_hz;
    if (count == 0 || count > UINT32_MAX)
    {
        return false;
    }
    timer_initial_count = static_cast<uint32_t>(count);
    return true;
}

void ResetTimerRate()
{
    timer_initial_count = 0;
}

void StopTimer()
{
    if (initialized)
    {
        registers.Write(TimerVectorRegister, LvtMasked | TimerVector);
        registers.Write(TimerInitialCount, 0);
    }
}

bool StartPeriodicTimer(Handler handler)
{
    if (timer_initial_count == 0 || handler == nullptr)
    {
        return false;
    }
    timer_handler = handler;
    registers.Write(TimerDivideConfiguration, TimerDivideBy16);
    registers.Write(TimerVectorRegister, TimerPeriodic | TimerVector);
    registers.Write(TimerInitialCount, timer_initial_count);
    return true;
}

void EndOfInterrupt()
{
    registers.EndOfInterrupt();
}

bool X2ApicActive()
{
    return initialized && registers.mode() == Mode::X2Apic;
}

bool BootCpuId(uint32_t* apic_id)
{
    if (!initialized)
    {
        return false;
    }
    *apic_id = apic_ids[0];
    return true;
}

bool Diagnose(Snapshot* snapshot, uint64_t* base)
{
    if (!initialized)
    {
        return false;
    }
    *base = hardware_msr.Read(ApicBaseMsr);
    *snapshot = registers.TakeSnapshot();
    return true;
}

void HandleInterrupt(uint64_t vector)
{
    if (vector == SpuriousVector)
    {
        return;
    }
    // Acknowledge first: the handler may switch to another task before returning.
    EndOfInterrupt();
    // A TLB shootdown also arrives as an IPI; it is served before the handler may switch tasks.
    if (vector == IpiVector)
    {
        FeatherOS::Memory::Arch::X86_64::ServiceShootDown();
    }
    const Handler handler = vector == IpiVector ? ipi_handler : timer_handler;
    if (handler != nullptr)
    {
        handler();
    }
}

} // namespace FeatherOS::Arch::X86_64::LocalApic

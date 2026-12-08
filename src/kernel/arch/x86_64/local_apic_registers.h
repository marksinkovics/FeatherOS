#ifndef FEATHEROS_ARCH_X86_64_LOCAL_APIC_REGISTERS_H
#define FEATHEROS_ARCH_X86_64_LOCAL_APIC_REGISTERS_H

#include <stddef.h>
#include <stdint.h>

// The local APIC's two register interfaces: xAPIC (memory-mapped, 8-bit ids, the interrupt command
// in two 32-bit halves) and x2APIC (MSRs, 32-bit ids, the command in one 64-bit write). Register
// offsets are the xAPIC ones; x2APIC reaches register `offset` at MSR 0x800 + (offset >> 4).
namespace FeatherOS::Arch::X86_64::LocalApic
{

constexpr uint32_t ApicBaseMsr = 0x1B;
constexpr uint64_t ApicBaseExtended = 1ULL << 10;
constexpr uint64_t ApicBaseEnable = 1ULL << 11;
constexpr uint32_t CpuidX2ApicBit = 1U << 21;
constexpr uint32_t X2ApicMsrBase = 0x800;

constexpr uint32_t IdRegister = 0x020;
constexpr uint32_t TaskPriorityRegister = 0x080;
constexpr uint32_t ProcessorPriorityRegister = 0x0A0;
constexpr uint32_t EndOfInterruptRegister = 0x0B0;
constexpr uint32_t SpuriousVectorRegister = 0x0F0;
// Eight 32-bit registers each, 0x10 apart.
constexpr uint32_t InServiceRegister = 0x100;
constexpr uint32_t InterruptRequestRegister = 0x200;
constexpr uint32_t InterruptCommandLow = 0x300;
constexpr uint32_t InterruptCommandHigh = 0x310;
constexpr uint32_t TimerVectorRegister = 0x320;
constexpr uint32_t Lint0Register = 0x350;
constexpr uint32_t Lint1Register = 0x360;
constexpr uint32_t TimerInitialCount = 0x380;
constexpr uint32_t TimerCurrentCount = 0x390;
constexpr uint32_t TimerDivideConfiguration = 0x3E0;

constexpr uint32_t ApicSoftwareEnable = 1U << 8;
constexpr uint32_t DeliveryPending = 1U << 12;
constexpr uint32_t LvtMasked = 1U << 16;
constexpr uint32_t DeliveryExtInt = 0x700;
constexpr uint32_t DeliveryNmi = 0x400;

enum class Mode : uint8_t
{
    XApic,
    X2Apic,
};

// The xAPIC's mapped register page; the kernel's implementation reads and writes the mapping.
class MmioPort
{
public:
    virtual uint32_t Read(uint32_t offset) const = 0;
    virtual void Write(uint32_t offset, uint32_t value) = 0;

protected:
    // Not virtual: the kernel's instance is a global, and a destructor would pull in atexit.
    ~MmioPort() = default;
};

// What one CPU's model-specific registers offer; the kernel's implementation runs RDMSR and WRMSR.
class MsrPort
{
public:
    virtual uint64_t Read(uint32_t msr) const = 0;
    virtual void Write(uint32_t msr, uint64_t value) = 0;
    // Orders every earlier store before the next write; MFENCE then LFENCE.
    virtual void SerializeBeforeCommand() = 0;

protected:
    ~MsrPort() = default;
};

struct ModeChoice
{
    Mode mode;
    // The boot CPU must write `base_value` to the APIC base MSR before using the MSR interface.
    bool write_base;
    uint64_t base_value;
    bool firmware_set;
    // apic=x2apic was asked on a CPU without x2APIC: the xAPIC stays.
    bool request_ignored;
};

// A local APIC the firmware left in x2APIC mode stays there: its MMIO window no longer answers.
ModeChoice ChooseMode(uint64_t apic_base, bool cpu_has_x2apic, bool requested);

// Run on every CPU of an x2APIC system; writes nothing where the CPU is already in that mode.
void EnterX2Apic(MsrPort& port);

enum class SendResult : uint8_t
{
    Sent,
    // The destination does not fit the xAPIC's 8 bits.
    DestinationTooLarge,
    // x2APIC mode, but this CPU has not entered it yet (a CPU that panics before its start-up
    // finished): its ICR is not an MSR yet, and WRMSR would fault.
    ModeNotEntered,
};

constexpr uint32_t VectorWords = 8;

struct Snapshot
{
    uint32_t spurious;
    uint32_t task_priority;
    uint32_t processor_priority;
    uint32_t timer_vector;
    uint32_t lint0;
    uint32_t initial_count;
    uint32_t current_count;
    uint32_t in_service[VectorWords];
    uint32_t requested[VectorWords];
};

// "label 1a 0 ff", cut short to fit `capacity`, which must be positive.
void FormatHexLine(char* out, size_t capacity, const char* label, const uint32_t* values,
                   size_t count);

class Registers
{
public:
    void UseMmio(MmioPort* port);
    void UseMsr(MsrPort* port);

    Mode mode() const
    {
        return mode_;
    }

    uint32_t Read(uint32_t offset) const;
    void Write(uint32_t offset, uint32_t value);
    // The whole id: 32 bits in x2APIC mode, the top 8 bits of the register in xAPIC mode.
    uint32_t Id() const;
    Snapshot TakeSnapshot() const;
    // Enters x2APIC mode where it is used, clears what an earlier boot may have left (task
    // priority, a running timer, interrupts in service), software-enables the APIC, wires LINT0
    // (the legacy PIC, on the boot CPU only) and LINT1 (NMI), and returns this CPU's id. Run on
    // every CPU, before it touches any other register.
    uint32_t InitializeCpu(bool boot_cpu, uint32_t spurious_vector);
    void EndOfInterrupt();
    // The xAPIC waits for the last command to be delivered first and writes the high half, then
    // the low half; the x2APIC has no pending bit and takes the command in one write.
    SendResult SendCommand(uint32_t destination, uint32_t command);

private:
    Mode mode_ = Mode::XApic;
    MmioPort* mmio_ = nullptr;
    MsrPort* msr_ = nullptr;
};

} // namespace FeatherOS::Arch::X86_64::LocalApic

#endif

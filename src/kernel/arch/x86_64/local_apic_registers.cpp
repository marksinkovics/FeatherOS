#include "local_apic_registers.h"

namespace FeatherOS::Arch::X86_64::LocalApic
{
namespace
{

uint32_t MsrOf(uint32_t offset)
{
    return X2ApicMsrBase + (offset >> 4);
}

} // namespace

ModeChoice ChooseMode(uint64_t apic_base, bool cpu_has_x2apic, bool requested)
{
    if ((apic_base & ApicBaseExtended) != 0)
    {
        return {Mode::X2Apic, false, apic_base, true, false};
    }
    if (requested && cpu_has_x2apic)
    {
        return {Mode::X2Apic, true, apic_base | ApicBaseEnable | ApicBaseExtended, false, false};
    }
    return {Mode::XApic, (apic_base & ApicBaseEnable) == 0, apic_base | ApicBaseEnable, false,
            requested};
}

void EnterX2Apic(MsrPort& port)
{
    const uint64_t base = port.Read(ApicBaseMsr);
    if ((base & ApicBaseExtended) == 0)
    {
        port.Write(ApicBaseMsr, base | ApicBaseEnable | ApicBaseExtended);
    }
}

void Registers::UseMmio(MmioPort* port)
{
    mode_ = Mode::XApic;
    mmio_ = port;
    msr_ = nullptr;
}

void Registers::UseMsr(MsrPort* port)
{
    mode_ = Mode::X2Apic;
    mmio_ = nullptr;
    msr_ = port;
}

uint32_t Registers::Read(uint32_t offset) const
{
    if (mode_ == Mode::X2Apic)
    {
        return static_cast<uint32_t>(msr_->Read(MsrOf(offset)));
    }
    return mmio_->Read(offset);
}

void Registers::Write(uint32_t offset, uint32_t value)
{
    if (mode_ == Mode::X2Apic)
    {
        msr_->Write(MsrOf(offset), value);
        return;
    }
    mmio_->Write(offset, value);
}

uint32_t Registers::Id() const
{
    if (mode_ == Mode::X2Apic)
    {
        return static_cast<uint32_t>(msr_->Read(MsrOf(IdRegister)));
    }
    return Read(IdRegister) >> 24;
}

uint32_t Registers::InitializeCpu(bool boot_cpu, uint32_t spurious_vector)
{
    if (mode_ == Mode::X2Apic)
    {
        EnterX2Apic(*msr_);
    }
    Write(SpuriousVectorRegister, ApicSoftwareEnable | spurious_vector);
    const uint32_t id = Id();
    Write(Lint0Register, boot_cpu ? DeliveryExtInt : LvtMasked);
    Write(Lint1Register, DeliveryNmi);
    Write(TaskPriorityRegister, 0);
    Write(TimerVectorRegister, LvtMasked | spurious_vector);
    Write(TimerInitialCount, 0);
    // An interrupt still in service blocks its priority and every lower one, the timer's too.
    for (uint32_t attempt = 0; attempt < VectorWords * 32; ++attempt)
    {
        uint32_t in_service = 0;
        for (uint32_t word = 0; word < VectorWords; ++word)
        {
            in_service |= Read(InServiceRegister + word * 0x10);
        }
        if (in_service == 0)
        {
            break;
        }
        EndOfInterrupt();
    }
    return id;
}

Snapshot Registers::TakeSnapshot() const
{
    Snapshot snapshot = {};
    snapshot.spurious = Read(SpuriousVectorRegister);
    snapshot.task_priority = Read(TaskPriorityRegister);
    snapshot.processor_priority = Read(ProcessorPriorityRegister);
    snapshot.timer_vector = Read(TimerVectorRegister);
    snapshot.lint0 = Read(Lint0Register);
    snapshot.initial_count = Read(TimerInitialCount);
    snapshot.current_count = Read(TimerCurrentCount);
    for (uint32_t word = 0; word < VectorWords; ++word)
    {
        snapshot.in_service[word] = Read(InServiceRegister + word * 0x10);
        snapshot.requested[word] = Read(InterruptRequestRegister + word * 0x10);
    }
    return snapshot;
}

void FormatHexLine(char* out, size_t capacity, const char* label, const uint32_t* values,
                   size_t count)
{
    size_t length = 0;
    auto put = [&](char character)
    {
        if (length + 1 < capacity)
        {
            out[length++] = character;
        }
    };
    for (; *label != '\0'; ++label)
    {
        put(*label);
    }
    for (size_t index = 0; index < count; ++index)
    {
        put(' ');
        int shift = 28;
        while (shift > 0 && (values[index] >> shift) == 0)
        {
            shift -= 4;
        }
        for (; shift >= 0; shift -= 4)
        {
            put("0123456789abcdef"[(values[index] >> shift) & 0xF]);
        }
    }
    out[length] = '\0';
}

void Registers::EndOfInterrupt()
{
    Write(EndOfInterruptRegister, 0);
}

SendResult Registers::SendCommand(uint32_t destination, uint32_t command)
{
    if (mode_ == Mode::X2Apic)
    {
        if ((msr_->Read(ApicBaseMsr) & ApicBaseExtended) == 0)
        {
            return SendResult::ModeNotEntered;
        }
        msr_->SerializeBeforeCommand();
        msr_->Write(MsrOf(InterruptCommandLow),
                    (static_cast<uint64_t>(destination) << 32) | command);
        return SendResult::Sent;
    }
    if (destination > 0xFF)
    {
        return SendResult::DestinationTooLarge;
    }
    while ((Read(InterruptCommandLow) & DeliveryPending) != 0)
    {
    }
    Write(InterruptCommandHigh, destination << 24);
    Write(InterruptCommandLow, command);
    return SendResult::Sent;
}

} // namespace FeatherOS::Arch::X86_64::LocalApic

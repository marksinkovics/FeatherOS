#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/x86_64/local_apic_registers.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace LocalApic = FeatherOS::Arch::X86_64::LocalApic;

constexpr std::uint64_t FirmwareXApicBase = 0xFEE00900;
constexpr std::uint64_t FirmwareX2ApicBase = FirmwareXApicBase | LocalApic::ApicBaseExtended;
// The APIC base with the enable bit clear, as a firmware that left the APIC off would show it.
constexpr std::uint64_t DisabledBase = 0xFEE00000;
constexpr std::uint64_t EnableAndExtended = LocalApic::ApicBaseEnable | LocalApic::ApicBaseExtended;
constexpr std::uint32_t IpiCommand = (1U << 14) | 48;

enum class Kind
{
    Read,
    Write,
    Fence,
};

struct Event
{
    Kind kind;
    std::uint32_t where;
    std::uint64_t value;

    bool operator==(const Event& other) const
    {
        return kind == other.kind && where == other.where && value == other.value;
    }
};

class FakeMsr final : public LocalApic::MsrPort
{
public:
    std::uint64_t Read(std::uint32_t msr) const override
    {
        events.push_back({Kind::Read, msr, 0});
        const auto found = values.find(msr);
        return found == values.end() ? 0 : found->second;
    }

    void Write(std::uint32_t msr, std::uint64_t value) override
    {
        events.push_back({Kind::Write, msr, value});
        values[msr] = value;
    }

    void SerializeBeforeCommand() override
    {
        events.push_back({Kind::Fence, 0, 0});
    }

    std::vector<Event> Writes() const
    {
        std::vector<Event> writes;
        for (const Event& event : events)
        {
            if (event.kind == Kind::Write)
            {
                writes.push_back(event);
            }
        }
        return writes;
    }

    std::map<std::uint32_t, std::uint64_t> values;
    mutable std::vector<Event> events;
};

// The xAPIC page: plain registers, except that the interrupt command's low half shows the
// delivery-pending bit for the first `pending_reads` reads.
class FakeMmio final : public LocalApic::MmioPort
{
public:
    std::uint32_t Read(std::uint32_t offset) const override
    {
        events.push_back({Kind::Read, offset, 0});
        std::uint32_t value = registers[offset];
        if (offset == LocalApic::InterruptCommandLow && pending_reads > 0)
        {
            --pending_reads;
            value |= LocalApic::DeliveryPending;
        }
        return value;
    }

    void Write(std::uint32_t offset, std::uint32_t value) override
    {
        events.push_back({Kind::Write, offset, value});
        registers[offset] = value;
    }

    mutable std::map<std::uint32_t, std::uint32_t> registers;
    mutable std::uint32_t pending_reads = 0;
    mutable std::vector<Event> events;
};

std::size_t IndexOf(const std::vector<Event>& events, const Event& wanted)
{
    for (std::size_t index = 0; index < events.size(); ++index)
    {
        if (events[index] == wanted)
        {
            return index;
        }
    }
    return events.size();
}

} // namespace

TEST_CASE("local apic: the x2APIC mode is chosen once", "[local apic]")
{
    const auto asked = LocalApic::ChooseMode(FirmwareXApicBase, true, true);
    CHECK(asked.mode == LocalApic::Mode::X2Apic);
    CHECK(asked.write_base);
    CHECK(asked.base_value == (FirmwareXApicBase | EnableAndExtended));
    CHECK_FALSE(asked.firmware_set);
    CHECK_FALSE(asked.request_ignored);

    const auto unasked = LocalApic::ChooseMode(FirmwareXApicBase, true, false);
    CHECK(unasked.mode == LocalApic::Mode::XApic);
    CHECK_FALSE(unasked.write_base);
    CHECK_FALSE(unasked.request_ignored);

    // Without the CPU's support the request changes nothing but a log line.
    const auto unsupported = LocalApic::ChooseMode(FirmwareXApicBase, false, true);
    CHECK(unsupported.mode == LocalApic::Mode::XApic);
    CHECK_FALSE(unsupported.write_base);
    CHECK(unsupported.request_ignored);
}

TEST_CASE("local apic: the enable and extended bits are written together", "[local apic]")
{
    const auto choice = LocalApic::ChooseMode(DisabledBase, true, true);
    REQUIRE(choice.write_base);
    CHECK(choice.base_value == (DisabledBase | EnableAndExtended));

    FakeMsr port;
    port.values[LocalApic::ApicBaseMsr] = DisabledBase;
    LocalApic::EnterX2Apic(port);
    const auto writes = port.Writes();
    REQUIRE(writes.size() == 1);
    CHECK(writes[0] == Event{Kind::Write, LocalApic::ApicBaseMsr, DisabledBase | EnableAndExtended});

    // Extended alone, with the enable bit clear, is not a mode a CPU may be put in.
    FakeMsr halfway;
    halfway.values[LocalApic::ApicBaseMsr] = DisabledBase | LocalApic::ApicBaseExtended;
    LocalApic::EnterX2Apic(halfway);
    CHECK(halfway.Writes().empty());
}

TEST_CASE("local apic: the firmware's x2APIC mode is kept", "[local apic]")
{
    for (const bool requested : {false, true})
    {
        const auto choice = LocalApic::ChooseMode(FirmwareX2ApicBase, true, requested);
        CHECK(choice.mode == LocalApic::Mode::X2Apic);
        CHECK(choice.firmware_set);
        CHECK_FALSE(choice.write_base);
        CHECK_FALSE(choice.request_ignored);
    }

    FakeMsr kept;
    kept.values[LocalApic::ApicBaseMsr] = FirmwareX2ApicBase;
    LocalApic::EnterX2Apic(kept);
    CHECK(kept.Writes().empty());

    FakeMsr switched;
    switched.values[LocalApic::ApicBaseMsr] = FirmwareXApicBase;
    LocalApic::EnterX2Apic(switched);
    const auto writes = switched.Writes();
    REQUIRE(writes.size() == 1);
    CHECK(writes[0] == Event{Kind::Write, LocalApic::ApicBaseMsr, FirmwareXApicBase | EnableAndExtended});
}

TEST_CASE("local apic: x2APIC registers are the MSRs 0x800 plus offset over 16", "[local apic]")
{
    FakeMsr msr;
    LocalApic::Registers registers;
    registers.UseMsr(&msr);
    REQUIRE(registers.mode() == LocalApic::Mode::X2Apic);

    registers.Write(LocalApic::SpuriousVectorRegister, 0x1FF);
    registers.Write(LocalApic::TimerInitialCount, 1234);
    msr.values[0x839] = 77;

    const auto writes = msr.Writes();
    REQUIRE(writes.size() == 2);
    CHECK(writes[0] == Event{Kind::Write, 0x80F, 0x1FF});
    CHECK(writes[1] == Event{Kind::Write, 0x838, 1234});
    CHECK(registers.Read(LocalApic::TimerCurrentCount) == 77);
}

TEST_CASE("local apic: the end of interrupt is a zero written through the back end",
          "[local apic]")
{
    FakeMsr msr;
    LocalApic::Registers x2;
    x2.UseMsr(&msr);
    x2.EndOfInterrupt();
    REQUIRE(msr.events.size() == 1);
    CHECK(msr.events[0] == Event{Kind::Write, 0x80B, 0});

    FakeMmio mmio;
    LocalApic::Registers x;
    x.UseMmio(&mmio);
    x.EndOfInterrupt();
    REQUIRE(mmio.events.size() == 1);
    CHECK(mmio.events[0] == Event{Kind::Write, 0x0B0, 0});
}

TEST_CASE("local apic: an x2APIC id has 32 bits", "[local apic]")
{
    FakeMsr msr;
    LocalApic::Registers registers;
    registers.UseMsr(&msr);

    msr.values[0x802] = 0x12345678;
    CHECK(registers.Id() == 0x12345678);
    msr.values[0x802] = 0x1FF;
    CHECK(registers.Id() == 0x1FF);
    msr.values[0x802] = 3;
    CHECK(registers.Id() == 3);
}

TEST_CASE("local apic: the x2APIC command is one 64-bit write after a fence", "[local apic]")
{
    FakeMsr msr;
    msr.values[LocalApic::ApicBaseMsr] = FirmwareX2ApicBase;
    LocalApic::Registers registers;
    registers.UseMsr(&msr);

    REQUIRE(registers.SendCommand(0x00ABCDEF, IpiCommand) == LocalApic::SendResult::Sent);
    const auto writes = msr.Writes();
    REQUIRE(writes.size() == 1);
    CHECK(writes[0] == Event{Kind::Write, 0x830, (std::uint64_t{0x00ABCDEF} << 32) | IpiCommand});
    const std::size_t fence = IndexOf(msr.events, Event{Kind::Fence, 0, 0});
    REQUIRE(fence < msr.events.size());
    CHECK(fence < IndexOf(msr.events, writes[0]));

    // An id above 8 bits is a valid destination here.
    REQUIRE(registers.SendCommand(0x100, IpiCommand) == LocalApic::SendResult::Sent);
    REQUIRE(msr.Writes().size() == 2);
    CHECK(msr.Writes()[1].value == ((std::uint64_t{0x100} << 32) | IpiCommand));
}

TEST_CASE("local apic: no command is written from a CPU that has not entered x2APIC mode",
          "[local apic]")
{
    FakeMsr msr;
    msr.values[LocalApic::ApicBaseMsr] = FirmwareXApicBase;
    LocalApic::Registers registers;
    registers.UseMsr(&msr);

    CHECK(registers.SendCommand(1, IpiCommand) == LocalApic::SendResult::ModeNotEntered);
    CHECK(msr.Writes().empty());
}

TEST_CASE("local apic: a CPU enters x2APIC mode before its first register access", "[local apic]")
{
    FakeMsr msr;
    msr.values[LocalApic::ApicBaseMsr] = FirmwareXApicBase;
    msr.values[0x802] = 0x1234;
    LocalApic::Registers registers;
    registers.UseMsr(&msr);

    CHECK(registers.InitializeCpu(false, 0xFF) == 0x1234);

    const std::size_t base_write = IndexOf(
        msr.events, Event{Kind::Write, LocalApic::ApicBaseMsr, FirmwareXApicBase | EnableAndExtended});
    REQUIRE(base_write < msr.events.size());
    for (std::size_t index = 0; index < base_write; ++index)
    {
        CHECK(msr.events[index].where < 0x800);
    }
    CHECK(msr.values[0x80F] == (LocalApic::ApicSoftwareEnable | 0xFF));
    CHECK(msr.values[0x835] == LocalApic::LvtMasked);
    CHECK(msr.values[0x836] == LocalApic::DeliveryNmi);
}

TEST_CASE("local apic: the boot CPU keeps the firmware's x2APIC mode and wires LINT0",
          "[local apic]")
{
    FakeMsr msr;
    msr.values[LocalApic::ApicBaseMsr] = FirmwareX2ApicBase;
    msr.values[0x802] = 0;
    LocalApic::Registers registers;
    registers.UseMsr(&msr);

    CHECK(registers.InitializeCpu(true, 0xFF) == 0);
    for (const Event& write : msr.Writes())
    {
        CHECK(write.where >= 0x800);
    }
    CHECK(msr.values[0x835] == LocalApic::DeliveryExtInt);
}

TEST_CASE("local apic: the xAPIC registers are memory", "[local apic]")
{
    FakeMmio mmio;
    LocalApic::Registers registers;
    registers.UseMmio(&mmio);
    REQUIRE(registers.mode() == LocalApic::Mode::XApic);

    registers.Write(LocalApic::SpuriousVectorRegister, 0x1FF);
    CHECK(mmio.registers[0x0F0] == 0x1FF);
    mmio.registers[0x390] = 99;
    CHECK(registers.Read(LocalApic::TimerCurrentCount) == 99);

    // The id is in the register's top 8 bits.
    mmio.registers[LocalApic::IdRegister] = 0x05000000;
    CHECK(registers.Id() == 5);
    mmio.registers[LocalApic::IdRegister] = 0xFF000000;
    CHECK(registers.Id() == 0xFF);
}

TEST_CASE("local apic: an xAPIC CPU is set up through memory only", "[local apic]")
{
    FakeMmio mmio;
    mmio.registers[LocalApic::IdRegister] = 0x03000000;
    LocalApic::Registers registers;
    registers.UseMmio(&mmio);

    CHECK(registers.InitializeCpu(true, 0xFF) == 3);
    CHECK(mmio.registers[0x0F0] == (LocalApic::ApicSoftwareEnable | 0xFF));
    CHECK(mmio.registers[0x350] == LocalApic::DeliveryExtInt);
    CHECK(mmio.registers[0x360] == LocalApic::DeliveryNmi);
}

TEST_CASE("local apic: the xAPIC command waits, then writes the high half and the low half",
          "[local apic]")
{
    FakeMmio mmio;
    mmio.pending_reads = 3;
    LocalApic::Registers registers;
    registers.UseMmio(&mmio);

    REQUIRE(registers.SendCommand(0x7F, IpiCommand) == LocalApic::SendResult::Sent);

    // Three reads that show the pending bit and one that does not, and nothing written before.
    const Event poll{Kind::Read, LocalApic::InterruptCommandLow, 0};
    const Event high{Kind::Write, LocalApic::InterruptCommandHigh, 0x7FU << 24};
    const Event low{Kind::Write, LocalApic::InterruptCommandLow, IpiCommand};
    REQUIRE(mmio.events.size() == 6);
    for (std::size_t index = 0; index < 4; ++index)
    {
        CHECK(mmio.events[index] == poll);
    }
    CHECK(mmio.events[4] == high);
    CHECK(mmio.events[5] == low);
    CHECK(mmio.pending_reads == 0);
}

TEST_CASE("local apic: an xAPIC destination of more than 8 bits is refused", "[local apic]")
{
    FakeMmio mmio;
    LocalApic::Registers registers;
    registers.UseMmio(&mmio);

    CHECK(registers.SendCommand(0x100, IpiCommand) == LocalApic::SendResult::DestinationTooLarge);
    CHECK(mmio.events.empty());
}

TEST_CASE("local apic: setup clears what an earlier boot left", "[local apic]")
{
    FakeMmio mmio;
    mmio.registers[LocalApic::TaskPriorityRegister] = 0xF0;
    mmio.registers[LocalApic::TimerInitialCount] = 1000;
    LocalApic::Registers registers;
    registers.UseMmio(&mmio);
    registers.InitializeCpu(true, 0xFF);
    CHECK(mmio.registers[LocalApic::TaskPriorityRegister] == 0);
    CHECK(mmio.registers[LocalApic::TimerInitialCount] == 0);
    CHECK((mmio.registers[LocalApic::TimerVectorRegister] & LocalApic::LvtMasked) != 0);
    CHECK(IndexOf(mmio.events, {Kind::Write, LocalApic::EndOfInterruptRegister, 0}) ==
          mmio.events.size());
}

TEST_CASE("local apic: setup ends interrupts left in service, a bounded number", "[local apic]")
{
    FakeMmio mmio;
    // The fake never clears the bit.
    mmio.registers[LocalApic::InServiceRegister + 0x10] = 1;
    LocalApic::Registers registers;
    registers.UseMmio(&mmio);
    registers.InitializeCpu(true, 0xFF);
    std::size_t ends = 0;
    for (const Event& event : mmio.events)
    {
        ends += event.kind == Kind::Write && event.where == LocalApic::EndOfInterruptRegister;
    }
    CHECK(ends == 256);
}

TEST_CASE("local apic: a disabled APIC is enabled in xAPIC mode", "[local apic]")
{
    const auto choice = LocalApic::ChooseMode(DisabledBase, true, false);
    CHECK(choice.mode == LocalApic::Mode::XApic);
    CHECK(choice.write_base);
    CHECK(choice.base_value == (DisabledBase | LocalApic::ApicBaseEnable));
    CHECK_FALSE(LocalApic::ChooseMode(FirmwareXApicBase, true, false).write_base);
}

TEST_CASE("local apic: register values format as short hex", "[local apic]")
{
    const std::uint32_t values[] = {0, 0x1FF, 0xFEE00900};
    char line[64];
    LocalApic::FormatHexLine(line, sizeof(line), "Timer:", values, 3);
    CHECK(std::string(line) == "Timer: 0 1ff fee00900");
    LocalApic::FormatHexLine(line, 9, "Timer:", values, 3);
    CHECK(std::string(line) == "Timer: 0");
}

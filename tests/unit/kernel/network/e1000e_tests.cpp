#include <catch2/catch_test_macros.hpp>

#include "kernel/network/e1000e/controller.h"
#include "kernel/network/e1000e/registers.h"
#include "kernel/network/e1000e/rings.h"
#include "kernel/storage/storage_rig.h"
#include "kernel/support/physical_memory.h"

#include <cstring>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::Network::E1000e;
using FeatherOS::Memory::Dma::Buffer;
using FeatherOS::Storage::InterruptKind;
using FeatherOS::Storage::Testing::PumpEnvironment;
using FeatherOS::Testing::PhysicalMemory;

namespace
{

constexpr uint64_t TestBase = 0x40'0000ULL;

struct FakeOptions
{
    Model model = Model::I82574;
    uint32_t reset_reads = 2;
    bool never_reset = false;
    bool address_loaded = true;
    bool phy_answers = true;
    // The I219 PHY in its low-power state until a LANPHYPC toggle.
    bool phy_asleep = false;
    bool software_flag_held = false;
    // FWSM as firmware leaves it; it survives a MAC reset.
    uint32_t firmware_semaphore = 0;
    // I219: page 0 also answers at address 1, and not at address 2.
    bool page0_only_at_one = false;
    // I219: the first read of this page 0 register never finishes; -1 for none.
    int time_out_register = -1;
    // I219, as a T480 did: a high page select never finishes and MDIO stays stuck until a MAC
    // reset.
    bool high_page_select_hangs = false;
    // I219, as the T480's firmware left it: the PHY forced into SMBus mode, answering MDIO only
    // while the MAC forces SMBus too.
    bool phy_smbus_forced = false;
    // I219, as the T480 did: clearing the PHY's SMBus force never reports Ready, and the PHY
    // fails cycles with the error bit while the MAC still forces SMBus.
    bool smbus_exit_drops_cycle = false;
    // I219: firmware's low-power link up and gigabit disable, in the PHY's OEM bits.
    bool oem_low_power = false;
    // PHY_CTRL as the NVM load leaves it.
    uint32_t phy_power_control = 0;
    // I219: FEXTNVM as the NVM load leaves it.
    uint32_t extended_nvm = 0;
    // I219: a PHY reset brings the PHY back forced into SMBus mode.
    bool phy_reset_forces_smbus = false;
};

// The MAC at register level, after the datasheets: reset, MDIO, EEPROM and both legacy rings.
// Faults list what real hardware would answer with a hang or corrupted memory.
class FakeE1000e final : public FeatherOS::Storage::ControllerHardware
{
public:
    explicit FakeE1000e(PhysicalMemory& memory, FakeOptions options = FakeOptions())
        : memory_(memory), options_(options)
    {
        phy_[PhyIdentifier1] = 0x0141;
        phy_[PhyIdentifier2] = 0x0CB1;
        if (options_.phy_smbus_forced)
        {
            SetHighPhy(PhyPortControlPage, PhySmbusControl, PhySmbusForce);
        }
        if (options_.oem_low_power)
        {
            phy_[PhyOemBits] = PhyOemLowPowerLinkUp | PhyOemGigabitDisable;
        }
        ApplyReset();
    }

    uint32_t Read32(uint32_t offset) override
    {
        if (offset == Control && reset_pending_ > 0 && --reset_pending_ == 0)
        {
            ApplyReset();
        }
        const uint32_t value = registers_[offset];
        if (offset >= CrcErrorCount && offset < CrcErrorCount + 0x100)
        {
            registers_[offset] = 0;
        }
        return value;
    }

    void Write32(uint32_t offset, uint32_t value) override
    {
        writes_.push_back(offset);
        switch (offset)
        {
        case Control:
            WriteControl(value);
            return;
        case MdiControl:
            WriteMdi(value);
            return;
        case EepromRead:
            registers_[offset] =
                (value & EepromReadStart) != 0
                    ? EepromReadDone | (static_cast<uint32_t>(Eeprom(value >> 2)) << 16)
                    : value;
            return;
        case InterruptCause:
            registers_[offset] &= ~value;
            return;
        case InterruptMaskSet:
            registers_[InterruptMaskSet] |= value;
            return;
        case InterruptMaskClear:
            registers_[InterruptMaskSet] &= ~value;
            return;
        case KumeranControl:
        {
            const uint32_t kumeran = (value >> KumeranOffsetShift) & 0x1F;
            if ((value & KumeranReadEnable) != 0)
            {
                registers_[offset] = (value & 0xFFFF0000U) | kumeran_[kumeran];
            }
            else
            {
                kumeran_[kumeran] = static_cast<uint16_t>(value);
                registers_[offset] = value;
            }
            return;
        }
        case HostToMe:
            registers_[offset] = value;
            if ((value & HostToMeUlp) == 0 &&
                (registers_[FirmwareSemaphore] & FirmwareUlpConfigured) != 0)
            {
                registers_[FirmwareSemaphore] &= ~FirmwareUlpConfigured;
                ++ulp_exits_;
            }
            return;
        case ExtendedConfigurationControl:
            if ((value & ExtendedConfigurationSoftwareFlag) == 0)
            {
                wedged_ = false;
            }
            registers_[offset] =
                options_.software_flag_held ? value & ~ExtendedConfigurationSoftwareFlag : value;
            return;
        case TransmitTail:
            registers_[offset] = value;
            if (value >= TransmitCount())
            {
                faults_.push_back("transmit tail outside the ring");
            }
            return;
        case ReceiveTail:
            registers_[offset] = value;
            if (value >= ReceiveCount())
            {
                faults_.push_back("receive tail outside the ring");
            }
            return;
        default:
            registers_[offset] = value;
        }
    }

    uint64_t Read64(uint32_t offset) override
    {
        return Read32(offset) | (static_cast<uint64_t>(Read32(offset + 4)) << 32);
    }

    void Write64(uint32_t offset, uint64_t value) override
    {
        Write32(offset, static_cast<uint32_t>(value));
        Write32(offset + 4, static_cast<uint32_t>(value >> 32));
    }

    uint32_t ReadConfig32(uint16_t) override
    {
        return 0;
    }

    bool AllocateDma(uint64_t bytes, uint64_t, Buffer* buffer) override
    {
        *buffer = memory_.Allocate(bytes);
        return true;
    }

    void FreeDma(const Buffer&) override {}

    InterruptKind SetUpInterrupts(void (*)(void*), void*) override
    {
        return InterruptKind::Polling;
    }

    // Sends everything from head to tail.
    void RunTransmit()
    {
        if ((registers_[TransmitControl] & TransmitEnable) == 0)
        {
            return;
        }
        while (registers_[TransmitHead] != registers_[TransmitTail])
        {
            const uint32_t head = registers_[TransmitHead];
            auto* descriptor = reinterpret_cast<volatile TransmitDescriptor*>(
                memory_.Translate(RingBase(TransmitBaseLow) + (head * sizeof(TransmitDescriptor)),
                                  sizeof(TransmitDescriptor)));
            if ((descriptor->command & TransmitEndOfPacket) == 0 || descriptor->length == 0)
            {
                faults_.push_back("transmit descriptor without a frame");
            }
            const volatile uint8_t* data =
                memory_.Translate(descriptor->address, descriptor->length);
            sent_.emplace_back(data, data + descriptor->length);
            descriptor->status = descriptor->status | DescriptorDone;
            registers_[TransmitHead] = (head + 1) % TransmitCount();
        }
    }

    // False when the device has no descriptor: the frame is lost as on the wire.
    bool Deliver(const std::vector<uint8_t>& frame, uint8_t errors = 0)
    {
        if ((registers_[ReceiveControl] & ReceiveEnable) == 0)
        {
            return false;
        }
        const uint32_t head = registers_[ReceiveHead];
        if (head == registers_[ReceiveTail])
        {
            registers_[InterruptCause] |= CauseReceiveOverrun;
            return false;
        }
        auto* descriptor = reinterpret_cast<volatile ReceiveDescriptor*>(
            memory_.Translate(RingBase(ReceiveBaseLow) + (head * sizeof(ReceiveDescriptor)),
                              sizeof(ReceiveDescriptor)));
        volatile uint8_t* data = memory_.Translate(descriptor->address, BufferSize);
        for (size_t index = 0; index < frame.size(); ++index)
        {
            data[index] = frame[index];
        }
        descriptor->length = static_cast<uint16_t>(frame.size());
        descriptor->errors = errors;
        descriptor->status = DescriptorDone | ReceiveEndOfPacket;
        registers_[ReceiveHead] = (head + 1) % ReceiveCount();
        registers_[InterruptCause] |= CauseReceiveTimer;
        return true;
    }

    uint32_t Register(uint32_t offset)
    {
        return registers_[offset];
    }

    void SetRegister(uint32_t offset, uint32_t value)
    {
        registers_[offset] = value;
    }

    std::vector<std::string> faults_;
    std::vector<std::vector<uint8_t>> sent_;
    std::vector<uint32_t> writes_;
    uint32_t resets_ = 0;
    uint32_t power_cycles_ = 0;
    uint32_t ulp_exits_ = 0;
    uint32_t timeouts_ = 0;
    uint32_t high_page_selects_ = 0;
    uint32_t phy_resets_ = 0;

    uint16_t Phy(uint32_t phy_register)
    {
        return phy_[phy_register];
    }

    void SetPhy(uint32_t phy_register, uint16_t value)
    {
        phy_[phy_register] = value;
    }

    uint16_t HighPhy(uint16_t page, uint32_t phy_register)
    {
        return high_[(static_cast<uint32_t>(page) << PhyPageShift) | phy_register];
    }

    void SetHighPhy(uint16_t page, uint32_t phy_register, uint16_t value)
    {
        high_[(static_cast<uint32_t>(page) << PhyPageShift) | phy_register] = value;
    }

    uint16_t Kumeran(uint32_t offset)
    {
        return kumeran_[offset];
    }

private:
    void ApplyReset()
    {
        const uint32_t phy_power = registers_[Control] & ControlLanPhyPcOverride;
        const uint32_t firmware = resets_ == 0 ? options_.firmware_semaphore
                                               : registers_[FirmwareSemaphore];
        registers_.clear();
        registers_[Control] = phy_power;
        registers_[FirmwareSemaphore] = firmware;
        registers_[Status] =
            StatusLinkUp | (options_.model == Model::I219 ? StatusLanInitDone : 0U);
        if (options_.address_loaded)
        {
            registers_[ReceiveAddressLow] = 0x12005452;
            registers_[ReceiveAddressHigh] = 0x5634 | ReceiveAddressValid;
        }
        registers_[ReceiveFilterControl] = ReceiveFilterExtendedStatus;
        registers_[ReceiveChecksumControl] = 0x300;
        registers_[PhyPowerControl] = options_.phy_power_control;
        registers_[FutureExtendedNvm] = options_.extended_nvm;
        registers_[FutureExtendedNvm7] =
            options_.model == Model::I219 ? FutureExtendedNvm7DisableSmbusPerst : 0U;
    }

    void WriteControl(uint32_t value)
    {
        const uint32_t before = registers_[Control];
        registers_[Control] = value;
        if ((value & ControlReset) != 0 && (before & ControlReset) == 0)
        {
            ++resets_;
            reset_pending_ = options_.never_reset ? 0 : options_.reset_reads;
            if (reset_pending_ == 0 && !options_.never_reset)
            {
                ApplyReset();
            }
        }
        if ((value & ControlPhyReset) != 0 && (before & ControlPhyReset) == 0)
        {
            ++phy_resets_;
            registers_[Status] |= StatusLanInitDone;
            if (options_.phy_reset_forces_smbus)
            {
                SetHighPhy(PhyPortControlPage, PhySmbusControl, PhySmbusForce);
                phy_left_smbus_ = false;
            }
        }
        if ((before & ControlLanPhyPcOverride) != 0 && (value & ControlLanPhyPcOverride) == 0 &&
            (before & ControlLanPhyPcValue) == 0)
        {
            ++power_cycles_;
            options_.phy_asleep = false;
        }
    }

    // The I219 as reported from a T480 (unverified): a cycle that never finishes leaves MDIO
    // stuck until the software flag is given back; the page select at address 2 is such a cycle.
    void WriteMdi(uint32_t value)
    {
        const uint32_t phy = (value >> MdiPhyShift) & 0x1F;
        const uint32_t reg = (value >> MdiRegisterShift) & 0x1F;
        const bool read = (value & MdiOpRead) != 0;
        if (options_.model == Model::I219 &&
            (registers_[ExtendedConfigurationControl] & ExtendedConfigurationSoftwareFlag) == 0)
        {
            faults_.push_back("MDIO cycle without the software flag");
        }
        const bool smbus_only = options_.model == Model::I219 &&
                                (registers_[ControlExtended] & ControlExtendedForceSmbus) == 0 &&
                                (HighPhy(PhyPortControlPage, PhySmbusControl) & PhySmbusForce) != 0;
        const bool mac_forces_smbus =
            (registers_[ControlExtended] & ControlExtendedForceSmbus) != 0;
        if (phy_left_smbus_ && mac_forces_smbus)
        {
            registers_[MdiControl] = value | MdiReady | MdiError;
            return;
        }
        if (!options_.phy_answers || options_.phy_asleep || wedged_ || smbus_only)
        {
            registers_[MdiControl] = value & ~MdiReady;
            return;
        }
        if (options_.model != Model::I219)
        {
            if (phy != 1)
            {
                registers_[MdiControl] = value | MdiReady | MdiError;
                return;
            }
            Complete(value, read, phy_[reg]);
            return;
        }
        const bool hangs = (phy == 2 && reg == PhyPageSelect && !read) ||
                           (phy == 2 && options_.page0_only_at_one) ||
                           (phy == 2 && read && static_cast<int>(reg) == options_.time_out_register);
        if (hangs)
        {
            if (static_cast<int>(reg) == options_.time_out_register)
            {
                options_.time_out_register = -1;
            }
            ++timeouts_;
            wedged_ = true;
            registers_[MdiControl] = value & ~MdiReady;
            return;
        }
        if (phy == 1 && reg == PhyPageSelect && !read &&
            (static_cast<uint16_t>(value) >> PhyPageShift) >= PhyHighPagesStart)
        {
            ++high_page_selects_;
            if (!page0_answered_)
            {
                faults_.push_back("high page selected before page 0 answered");
            }
            if (options_.high_page_select_hangs)
            {
                ++timeouts_;
                wedged_ = true;
                registers_[MdiControl] = value & ~MdiReady;
                return;
            }
        }
        if (phy == 1 && reg == PhyPageSelect)
        {
            if (!read)
            {
                page_ = static_cast<uint16_t>(value) >> PhyPageShift;
            }
            registers_[MdiControl] = (value & 0xFFFF0000U) | MdiReady;
            return;
        }
        if (options_.smbus_exit_drops_cycle && phy == 1 && page_ == PhyPortControlPage &&
            reg == PhySmbusControl && !read && (value & PhySmbusForce) == 0)
        {
            high_[(page_ << PhyPageShift) | reg] = static_cast<uint16_t>(value);
            phy_left_smbus_ = true;
            registers_[MdiControl] = value & ~MdiReady;
            return;
        }
        if (phy == 1 && page_ >= PhyHighPagesStart)
        {
            Complete(value, read, high_[(page_ << PhyPageShift) | reg]);
            return;
        }
        if (phy == 1 && !options_.page0_only_at_one)
        {
            registers_[MdiControl] = value | MdiReady | MdiError;
            return;
        }
        page0_answered_ = true;
        Complete(value, read, phy_[reg]);
    }

    void Complete(uint32_t value, bool read, uint16_t& target)
    {
        if (read)
        {
            registers_[MdiControl] = (value & 0xFFFF0000U) | MdiReady | target;
            return;
        }
        target = static_cast<uint16_t>(value);
        registers_[MdiControl] = value | MdiReady;
    }

    static uint16_t Eeprom(uint32_t word)
    {
        static constexpr uint16_t Words[] = {0x0002, 0x0403, 0x0605};
        return word < 3 ? Words[word] : 0xFFFF;
    }

    uint64_t RingBase(uint32_t low)
    {
        return registers_[low] | (static_cast<uint64_t>(registers_[low + 4]) << 32);
    }

    uint32_t TransmitCount()
    {
        return registers_[TransmitLength] / sizeof(TransmitDescriptor);
    }

    uint32_t ReceiveCount()
    {
        return registers_[ReceiveLength] / sizeof(ReceiveDescriptor);
    }

    PhysicalMemory& memory_;
    FakeOptions options_;
    std::map<uint32_t, uint32_t> registers_;
    std::map<uint32_t, uint16_t> phy_;
    std::map<uint32_t, uint16_t> kumeran_{{KumeranK1Configuration, 0x0003}};
    uint32_t reset_pending_ = 0;
    std::map<uint32_t, uint16_t> high_;
    uint16_t page_ = 0;
    bool wedged_ = false;
    bool page0_answered_ = false;
    bool phy_left_smbus_ = false;
};

// The driver's half: rings in fake DMA memory and the controller, wired like the kernel's NIC.
struct Rig
{
    explicit Rig(FakeOptions options = FakeOptions(), uint32_t count = 16)
        : device(memory, options), controller(device, environment, options.model)
    {
        receive_descriptors = memory.Allocate(count * sizeof(ReceiveDescriptor));
        transmit_descriptors = memory.Allocate(count * sizeof(TransmitDescriptor));
        receive_buffers = memory.Allocate(static_cast<uint64_t>(count) * BufferSize);
        transmit_buffers = memory.Allocate(static_cast<uint64_t>(count) * BufferSize);
        REQUIRE(receive.Attach(
            reinterpret_cast<volatile ReceiveDescriptor*>(receive_descriptors.address), count,
            receive_buffers.physical));
        REQUIRE(transmit.Attach(
            reinterpret_cast<volatile TransmitDescriptor*>(transmit_descriptors.address), count,
            transmit_buffers.physical));
    }

    bool Start()
    {
        if (!controller.Reset())
        {
            return false;
        }
        uint8_t address[6];
        if (!controller.ReadMacAddress(address))
        {
            return false;
        }
        transmit.Reset();
        const RingAddresses rings{receive_descriptors.physical, receive.Count(), receive.Fill(),
                                  transmit_descriptors.physical, transmit.Count()};
        controller.Start(address, rings);
        return true;
    }

    bool Send(const std::vector<uint8_t>& frame)
    {
        transmit.Reclaim();
        uint32_t index;
        if (!transmit.Next(&index))
        {
            return false;
        }
        std::memcpy(const_cast<uint8_t*>(transmit_buffers.address) +
                        (static_cast<size_t>(index) * BufferSize),
                    frame.data(), frame.size());
        uint32_t tail;
        if (!transmit.Post(static_cast<uint32_t>(frame.size()), &tail))
        {
            return false;
        }
        controller.SetTransmitTail(tail);
        return true;
    }

    // Empty when nothing is pending; dropped frames come back as a one-byte {0xDD}.
    std::vector<uint8_t> Receive()
    {
        uint32_t index;
        uint32_t length;
        if (!receive.Take(&index, &length))
        {
            return {};
        }
        REQUIRE(index < receive.Count());
        std::vector<uint8_t> frame{0xDD};
        if (length > 0)
        {
            const volatile uint8_t* data =
                receive_buffers.address + (static_cast<size_t>(index) * BufferSize);
            frame.assign(data, data + length);
        }
        controller.SetReceiveTail(receive.Give());
        return frame;
    }

    PhysicalMemory memory{TestBase};
    PumpEnvironment environment;
    FakeE1000e device;
    Controller controller;
    Buffer receive_descriptors{};
    Buffer transmit_descriptors{};
    Buffer receive_buffers{};
    Buffer transmit_buffers{};
    ReceiveRing receive;
    TransmitRing transmit;
};

std::vector<uint8_t> Frame(uint8_t tag, size_t length = 60)
{
    std::vector<uint8_t> frame(length, tag);
    frame[0] = tag;
    return frame;
}

} // namespace

TEST_CASE("e1000e rings refuse shapes the device cannot take", "[e1000e]")
{
    std::vector<ReceiveDescriptor> receive_storage(MaximumRingSize + 8);
    std::vector<TransmitDescriptor> transmit_storage(MaximumRingSize + 8);
    ReceiveRing receive;
    TransmitRing transmit;
    REQUIRE_FALSE(receive.Attach(nullptr, 16, 0));
    REQUIRE_FALSE(receive.Attach(receive_storage.data(), 12, 0));
    REQUIRE_FALSE(receive.Attach(receive_storage.data(), 8, 0));
    REQUIRE_FALSE(receive.Attach(receive_storage.data(), MaximumRingSize + 8, 0));
    REQUIRE_FALSE(transmit.Attach(transmit_storage.data(), 20, 0));
    REQUIRE_FALSE(transmit.Attach(transmit_storage.data(), 16, UINT64_MAX - BufferSize));
    REQUIRE(receive.Attach(receive_storage.data(), 16, 0x10000));
    REQUIRE(transmit.Attach(transmit_storage.data(), MaximumRingSize, 0x10000));

    uint32_t index;
    uint32_t length;
    REQUIRE_FALSE(receive.Take(&index, &length));
}

TEST_CASE("an e1000e receive ring keeps one descriptor back and walks around", "[e1000e]")
{
    std::vector<ReceiveDescriptor> storage(16);
    ReceiveRing ring;
    REQUIRE(ring.Attach(storage.data(), 16, 0x100000));
    REQUIRE(ring.Fill() == 15);
    for (uint32_t index = 0; index < 16; ++index)
    {
        REQUIRE(storage[index].address == 0x100000 + (index * BufferSize));
        REQUIRE(storage[index].status == 0);
    }
    for (uint32_t round = 0; round < 40; ++round)
    {
        const uint32_t slot = round % 16;
        storage[slot].length = static_cast<uint16_t>(60 + round);
        storage[slot].status = DescriptorDone | ReceiveEndOfPacket;
        storage[slot].address = 0xBAD;
        uint32_t index;
        uint32_t length;
        REQUIRE(ring.Take(&index, &length));
        REQUIRE(index == slot);
        REQUIRE(length == 60 + round);
        // A second take before the give hands nothing out twice.
        REQUIRE_FALSE(ring.Take(&index, &length));
        REQUIRE(ring.Give() == slot);
        REQUIRE(storage[slot].status == 0);
        REQUIRE(storage[slot].address == 0x100000 + (slot * BufferSize));
    }
}

TEST_CASE("an e1000e receive ring drops bad and oversized frames", "[e1000e]")
{
    std::vector<ReceiveDescriptor> storage(16);
    ReceiveRing ring;
    REQUIRE(ring.Attach(storage.data(), 16, 0));
    ring.Fill();
    uint32_t index;
    uint32_t length;

    storage[0] = {0, 64, 0, DescriptorDone | ReceiveEndOfPacket, 0x01, 0};
    REQUIRE(ring.Take(&index, &length));
    REQUIRE(length == 0);
    ring.Give();

    storage[1] = {0, 64, 0, DescriptorDone, 0, 0};
    REQUIRE(ring.Take(&index, &length));
    REQUIRE(length == 0);
    ring.Give();

    storage[2] = {0, BufferSize + 1, 0, DescriptorDone | ReceiveEndOfPacket, 0, 0};
    REQUIRE(ring.Take(&index, &length));
    REQUIRE(length == 0);
    ring.Give();

    storage[3] = {0, BufferSize, 0, DescriptorDone | ReceiveEndOfPacket, 0, 0};
    REQUIRE(ring.Take(&index, &length));
    REQUIRE(index == 3);
    REQUIRE(length == BufferSize);
    ring.Give();

    // A checksum verdict (TCPE, IPE) is not a broken frame.
    storage[4] = {0, 80, 0, DescriptorDone | ReceiveEndOfPacket, 0x60, 0};
    REQUIRE(ring.Take(&index, &length));
    REQUIRE(length == 80);
}

TEST_CASE("an e1000e transmit ring stops one short of full and reclaims in order", "[e1000e]")
{
    std::vector<TransmitDescriptor> storage(16);
    TransmitRing ring;
    REQUIRE(ring.Attach(storage.data(), 16, 0x200000));
    uint32_t index;
    uint32_t tail;
    REQUIRE_FALSE(ring.Post(0, &tail));
    REQUIRE_FALSE(ring.Post(BufferSize + 1, &tail));
    for (uint32_t sent = 0; sent < 15; ++sent)
    {
        REQUIRE(ring.Next(&index));
        REQUIRE(index == sent);
        REQUIRE(ring.Post(60, &tail));
        REQUIRE(tail == (sent + 1) % 16);
        REQUIRE(storage[sent].address == 0x200000 + (sent * BufferSize));
        REQUIRE(storage[sent].command ==
                (TransmitEndOfPacket | TransmitInsertCrc | TransmitReportStatus));
    }
    REQUIRE_FALSE(ring.Next(&index));
    REQUIRE_FALSE(ring.Post(60, &tail));

    // Done out of order: only the oldest run comes back.
    storage[1].status = DescriptorDone;
    ring.Reclaim();
    REQUIRE(ring.InFlight() == 15);
    storage[0].status = DescriptorDone;
    ring.Reclaim();
    REQUIRE(ring.InFlight() == 13);
    REQUIRE(ring.Next(&index));
    REQUIRE(index == 15);
    REQUIRE(ring.Post(60, &tail));
    REQUIRE(tail == 0);
}

TEST_CASE("the e1000e controller resets, reads its address and starts the rings", "[e1000e]")
{
    Rig rig;
    REQUIRE(rig.Start());
    REQUIRE(rig.device.resets_ == 1);
    REQUIRE(rig.controller.PhyId() == 0x01410CB1U);
    REQUIRE(rig.device.Register(ReceiveAddressHigh) == (0x5634 | ReceiveAddressValid));
    REQUIRE(rig.device.Register(ReceiveAddressLow) == 0x12005452);
    REQUIRE(rig.device.Register(ReceiveTail) == 15);
    REQUIRE(rig.device.Register(ReceiveLength) == 16 * sizeof(ReceiveDescriptor));
    REQUIRE((rig.device.Register(ReceiveFilterControl) & ReceiveFilterExtendedStatus) == 0);
    REQUIRE(rig.device.Register(ReceiveChecksumControl) == 0);
    REQUIRE((rig.device.Register(ReceiveControl) & ReceiveEnable) != 0);
    REQUIRE((rig.device.Register(TransmitControl) & TransmitEnable) != 0);
    REQUIRE((rig.device.Register(Control) & ControlSetLinkUp) != 0);
    REQUIRE((rig.device.Register(ControlExtended) & ControlExtendedDriverLoaded) != 0);
    REQUIRE(rig.device.Register(InterruptMaskSet) == 0);
    rig.controller.EnableInterrupts();
    REQUIRE(rig.device.Register(InterruptMaskSet) == ReceiveCauses);
    REQUIRE(rig.controller.LinkUp());
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("the e1000e controller gives up on a reset that never finishes", "[e1000e]")
{
    FakeOptions options;
    options.never_reset = true;
    Rig rig(options);
    REQUIRE_FALSE(rig.controller.Reset());
}

TEST_CASE("the e1000e controller refuses a silent PHY", "[e1000e]")
{
    FakeOptions options;
    options.phy_answers = false;
    Rig rig(options);
    REQUIRE_FALSE(rig.controller.Reset());
    REQUIRE(rig.device.power_cycles_ == 0);
}

TEST_CASE("the e1000e controller reads the EEPROM when the filter is empty", "[e1000e]")
{
    FakeOptions options;
    options.address_loaded = false;
    Rig rig(options);
    REQUIRE(rig.controller.Reset());
    uint8_t address[6];
    REQUIRE(rig.controller.ReadMacAddress(address));
    REQUIRE(address[0] == 0x02);
    REQUIRE(address[5] == 0x06);
}

TEST_CASE("an I219 has no EEPROM to fall back on", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.address_loaded = false;
    Rig rig(options);
    REQUIRE(rig.controller.Reset());
    uint8_t address[6];
    REQUIRE_FALSE(rig.controller.ReadMacAddress(address));
}

TEST_CASE("an I219 PHY asleep after firmware is woken by a LANPHYPC toggle", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.phy_asleep = true;
    Rig rig(options);
    REQUIRE(rig.Start());
    REQUIRE(rig.device.power_cycles_ == 1);
    REQUIRE(rig.device.faults_.empty());
    REQUIRE((rig.device.Register(ExtendedConfigurationControl) &
             ExtendedConfigurationSoftwareFlag) == 0);
}

TEST_CASE("an I219 whose MDIO semaphore stays with firmware starts without the PHY", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.software_flag_held = true;
    Rig rig(options);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.step == ResetStep::PhySilent);
    REQUIRE_FALSE(report.software_flag);
    REQUIRE_FALSE(report.phy_found);
    REQUIRE(rig.controller.PhyId() == 0);
    REQUIRE((rig.device.Register(ReceiveControl) & ReceiveEnable) != 0);
    uint16_t value;
    REQUIRE_FALSE(rig.controller.ReadPhy(PhyIdentifier1, &value));
}

TEST_CASE("an 82574 reset reports the step that failed", "[e1000e]")
{
    FakeOptions options;
    options.never_reset = true;
    Rig rig(options);
    REQUIRE_FALSE(rig.controller.Reset());
    REQUIRE(rig.controller.LastReset().step == ResetStep::ResetTimeout);
    REQUIRE((rig.controller.LastReset().control & ControlReset) != 0);
}

TEST_CASE("an I219 keeps the address firmware loaded when the reset loses it", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.address_loaded = false;
    Rig rig(options);
    rig.device.Write32(ReceiveAddressLow, 0x12005452);
    rig.device.Write32(ReceiveAddressHigh, 0x5634 | ReceiveAddressValid);
    REQUIRE(rig.Start());
    REQUIRE(rig.controller.LastReset().address_valid_before);
    REQUIRE(rig.controller.LastReset().address_restored);
    REQUIRE(rig.controller.LastReset().address_valid_after);
    REQUIRE(rig.device.Register(ReceiveAddressLow) == 0x12005452);
    REQUIRE(rig.device.Register(ReceiveAddressHigh) == (0x5634 | ReceiveAddressValid));
}

TEST_CASE("an I219 asks firmware to leave ultra-low power before the reset", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.firmware_semaphore = FirmwareValid | FirmwareUlpConfigured | FirmwarePhyResetAllowed;
    Rig rig(options);
    REQUIRE(rig.Start());
    REQUIRE(rig.device.ulp_exits_ == 1);
    REQUIRE(rig.controller.LastReset().ulp_exit_requested);
    REQUIRE(rig.controller.LastReset().phy_found);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 does not toggle a PHY that firmware keeps from resets", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.phy_asleep = true;
    options.firmware_semaphore = FirmwareValid;
    Rig rig(options);
    REQUIRE(rig.Start());
    REQUIRE(rig.device.power_cycles_ == 0);
    REQUIRE_FALSE(rig.controller.LastReset().phy_power_cycled);
    REQUIRE(rig.controller.LastReset().step == ResetStep::PhySilent);
}

TEST_CASE("an I219 whose firmware is not valid leaves ULP in the host's order", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.phy_asleep = true;
    options.firmware_semaphore = FirmwarePhyResetAllowed;
    Rig rig(options);
    rig.device.SetHighPhy(PhyPowerManagementPage, PhyPowerManagementControl, 0x0100);
    rig.device.SetHighPhy(PhyUlpPage, PhyUlpConfiguration, 0x1D74 | 0x0002);
    rig.device.SetHighPhy(PhyPortControlPage, PhyPortGeneralConfig, PhyPortHostWakeup | 0x0001);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.phy_found);
    REQUIRE(report.host_ulp_exit);
    REQUIRE(report.phy_power_cycled);
    REQUIRE(report.phy_k1_control == 0x0100);
    REQUIRE(report.phy_ulp_configuration == (0x1D74 | 0x0002));
    REQUIRE(rig.device.HighPhy(PhyPowerManagementPage, PhyPowerManagementControl) ==
            (0x0100 | PhyK1Enable));
    REQUIRE(rig.device.HighPhy(PhyUlpPage, PhyUlpConfiguration) == (0x0002 | PhyUlpStart));
    REQUIRE(rig.device.HighPhy(PhyPortControlPage, PhyPortGeneralConfig) == 0x0001);
    REQUIRE((rig.device.Register(FutureExtendedNvm7) & FutureExtendedNvm7DisableSmbusPerst) == 0);
    // With the MAC reset and after the ULP changes.
    REQUIRE(rig.device.phy_resets_ == 2);
    REQUIRE(report.phy_resets == 2);
    REQUIRE(rig.device.Kumeran(KumeranK1Configuration) == 0x0003);
    REQUIRE(rig.device.power_cycles_ == 1);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 PHY back in SMBus mode after its reset is released again", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.phy_smbus_forced = true;
    options.phy_reset_forces_smbus = true;
    options.firmware_semaphore = FirmwarePhyResetAllowed;
    Rig rig(options);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.phy_found);
    REQUIRE(report.phy_resets == 2);
    bool reapplied = false;
    for (uint32_t index = 0; index < report.stage_count; ++index)
    {
        reapplied = reapplied || (report.stages[index].stage == PhyStage::SmbusReapplied &&
                                  report.stages[index].snapshot.identifier1 == 0x0141);
    }
    REQUIRE(reapplied);
    REQUIRE(rig.device.HighPhy(PhyPortControlPage, PhySmbusControl) == 0);
    REQUIRE((rig.device.Register(ControlExtended) & ControlExtendedForceSmbus) == 0);
    REQUIRE((rig.device.Phy(PhyBasicControl) & PhyControlRestartAutonegotiation) != 0);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 PHY left powered down is powered up and autonegotiates", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    Rig rig(options);
    rig.device.SetPhy(PhyBasicControl, PhyControlPowerDown | PhyControlIsolate);
    rig.device.SetPhy(PhyAdvertisement, 0x0001);
    REQUIRE(rig.Start());
    REQUIRE(rig.controller.LastReset().phy_control == (PhyControlPowerDown | PhyControlIsolate));
    const uint16_t control = rig.device.Phy(PhyBasicControl);
    REQUIRE((control & (PhyControlPowerDown | PhyControlIsolate)) == 0);
    REQUIRE((control & (PhyControlAutonegotiation | PhyControlRestartAutonegotiation)) ==
            (PhyControlAutonegotiation | PhyControlRestartAutonegotiation));
    REQUIRE(rig.device.Phy(PhyAdvertisement) == PhyAdvertiseAll);
    REQUIRE((rig.device.Phy(PhyGigabitControl) & PhyGigabitAdvertiseAll) == PhyGigabitAdvertiseAll);
    REQUIRE(std::count(rig.device.writes_.begin(), rig.device.writes_.end(), PhyPowerControl) ==
            0);
    REQUIRE(rig.device.Phy(PhyPageSelect) == 0);
    bool restarted = true;
    REQUIRE(rig.controller.RestartAutonegotiation(&restarted) == 0);
    REQUIRE_FALSE(restarted);
    rig.device.SetPhy(PhyBasicStatus, PhyStatusAutonegotiationDone);
    REQUIRE(rig.controller.RestartAutonegotiation(&restarted) == PhyStatusAutonegotiationDone);
    REQUIRE(restarted);
    rig.device.SetPhy(PhyBasicStatus, PhyStatusAutonegotiationDone | PhyStatusLink);
    rig.device.SetPhy(PhyBasicControl, PhyControlAutonegotiation);
    rig.controller.RestartAutonegotiation(&restarted);
    REQUIRE_FALSE(restarted);
    REQUIRE(rig.device.Phy(PhyBasicControl) == PhyControlAutonegotiation);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an MDIC value decodes into operation, address and register", "[e1000e]")
{
    const MdiFields fields = DecodeMdi(0x045F0000);
    REQUIRE(fields.write);
    REQUIRE_FALSE(fields.read);
    REQUIRE(fields.phy == 2);
    REQUIRE(fields.phy_register == PhyPageSelect);
    REQUIRE(fields.data == 0);
    REQUIRE_FALSE(fields.ready);
    REQUIRE_FALSE(fields.error);
}

TEST_CASE("an I219 PHY that answers at address 2 is started with nothing else touched",
          "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.firmware_semaphore = FirmwareValid | FirmwarePhyResetAllowed;
    options.extended_nvm = FutureExtendedNvmSoftwareConfig;
    Rig rig(options);
    rig.device.SetPhy(PhyBasicControl, 0x1140);
    rig.device.SetPhy(PhyBasicStatus, 0x796D);
    rig.device.SetPhy(PhyAdvertisement, 0x0DE1);
    rig.device.SetPhy(PhyGigabitControl, 0x0300);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.phy_found);
    REQUIRE(report.phy_address == 2);
    REQUIRE_FALSE(report.phy_power_cycled);
    REQUIRE_FALSE(report.phy_scanned);
    REQUIRE_FALSE(report.host_ulp_exit);
    REQUIRE(rig.device.power_cycles_ == 0);
    REQUIRE(rig.device.phy_resets_ == 1);
    REQUIRE(report.phy_resets == 1);
    // Only BM_PORT_GEN_CFG, read after page 0 answered; the OEM bits are at page 0.
    REQUIRE(rig.device.high_page_selects_ == 1);
    REQUIRE(rig.controller.LastReset().phy_oem_bits == 0);
    REQUIRE(rig.controller.LastReset().phy_oem_bits_after == PhyOemRestartAutonegotiation);
    REQUIRE(rig.device.Kumeran(KumeranK1Configuration) == 0x0003);
    REQUIRE((rig.device.Register(ControlExtended) & ControlExtendedForceSmbus) == 0);
    REQUIRE(rig.device.Phy(PhyAdvertisement) == 0x0DE1);
    REQUIRE(rig.device.Phy(PhyGigabitControl) == 0x0200);
    REQUIRE(rig.device.Phy(PhyOemBits) == PhyOemRestartAutonegotiation);
    REQUIRE(rig.device.Phy(PhyBasicControl) ==
            (0x1140 | PhyControlRestartAutonegotiation));
    REQUIRE(report.stage_count == 3);
    REQUIRE(report.stages[0].stage == PhyStage::BeforeReset);
    REQUIRE(report.stages[1].stage == PhyStage::AfterReset);
    REQUIRE(report.stages[1].snapshot.identifier1 == 0x0141);
    REQUIRE(report.stages[1].snapshot.identifier2 == 0x0CB1);
    REQUIRE(report.stages[1].snapshot.control == 0x1140);
    REQUIRE(report.stages[1].snapshot.status == 0x796D);
    REQUIRE((report.stages[1].snapshot.mdi_control & MdiReady) != 0);
    REQUIRE(report.stages[2].stage == PhyStage::Started);
    REQUIRE(report.mdio_failure_count == 0);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 PHY that firmware left in SMBus mode is released before the MAC lets go",
          "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.phy_smbus_forced = true;
    Rig rig(options);
    rig.device.SetPhy(PhyBasicControl, 0x1040);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.phy_power_cycled);
    REQUIRE(report.phy_found);
    REQUIRE(report.phy_smbus_address == 1);
    REQUIRE(report.phy_smbus_control == PhySmbusForce);
    REQUIRE(report.phy_smbus_after == 0);
    REQUIRE(rig.device.HighPhy(PhyPortControlPage, PhySmbusControl) == 0);
    REQUIRE((rig.device.Register(ControlExtended) & ControlExtendedForceSmbus) == 0);
    REQUIRE(report.stages[1].stage == PhyStage::AfterReset);
    REQUIRE(report.stages[1].snapshot.identifier1 == 0xFFFF);
    bool released = false;
    for (uint32_t index = 0; index < report.stage_count; ++index)
    {
        released = released || (report.stages[index].stage == PhyStage::SmbusReleased &&
                                 report.stages[index].snapshot.identifier1 == 0x0141);
    }
    REQUIRE(released);
    REQUIRE(rig.device.Phy(PhyBasicControl) == (0x1040 | PhyControlRestartAutonegotiation));
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 that firmware left at low power is offered gigabit again", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.phy_smbus_forced = true;
    options.smbus_exit_drops_cycle = true;
    options.oem_low_power = true;
    options.phy_power_control = 0x0004000C;
    options.extended_nvm = FutureExtendedNvmSoftwareConfig;
    Rig rig(options);
    rig.device.SetPhy(PhyBasicControl, 0x1100);
    rig.device.SetPhy(PhyAdvertisement, 0x0061);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.phy_found);
    REQUIRE(report.phy_smbus_control == PhySmbusForce);
    REQUIRE(report.phy_smbus_after == 0);
    REQUIRE(report.phy_power_control == 0x0004000C);
    REQUIRE(report.phy_power_control_after == 0x00040000);
    REQUIRE(rig.device.Register(PhyPowerControl) == 0x00040000);
    REQUIRE(report.phy_oem_bits == (PhyOemLowPowerLinkUp | PhyOemGigabitDisable));
    REQUIRE((report.phy_oem_bits_after & (PhyOemLowPowerLinkUp | PhyOemGigabitDisable)) == 0);
    REQUIRE(rig.device.Phy(PhyOemBits) == PhyOemRestartAutonegotiation);
    REQUIRE(rig.device.Phy(PhyAdvertisement) == (0x0061 | PhyAdvertiseAll));
    REQUIRE((rig.device.Phy(PhyGigabitControl) & PhyGigabitAdvertiseAll) == PhyGigabitAdvertiseAll);
    REQUIRE((rig.device.Phy(PhyBasicControl) & PhyControlRestartAutonegotiation) != 0);
    const LinkDetails details = rig.controller.ReadLinkDetails();
    REQUIRE(details.phy_power_control == 0x00040000);
    REQUIRE(details.advertisement == (0x0061 | PhyAdvertiseAll));
    REQUIRE((details.oem_bits & PhyOemGigabitDisable) == 0);
    rig.device.SetPhy(PhySpeedStatus, 0x0200);
    REQUIRE(rig.controller.ReadLinkDetails().speed_status == 0x0200);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 page select that never finishes is not repeated and leaves MDIO usable",
          "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.phy_smbus_forced = true;
    options.high_page_select_hangs = true;
    Rig rig(options);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.phy_power_cycled);
    REQUIRE(rig.device.high_page_selects_ == 1);
    REQUIRE(rig.device.timeouts_ == 2);
    REQUIRE(report.phy_smbus_address == 0);
    REQUIRE(rig.device.HighPhy(PhyPortControlPage, PhySmbusControl) == PhySmbusForce);
    bool readable = false;
    for (uint32_t index = 0; index < report.stage_count; ++index)
    {
        readable = readable || (report.stages[index].stage == PhyStage::PhySmbusCleared &&
                                report.stages[index].snapshot.identifier1 == 0x0141);
    }
    REQUIRE(readable);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 MDIO cycle that never finishes is recovered and logged once", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.time_out_register = PhyBasicControl;
    Rig rig(options);
    rig.device.SetPhy(PhyBasicControl, PhyControlPowerDown);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(rig.device.timeouts_ == 1);
    // The scan's reads of address 1 fail with the error bit; only the timeout is at address 2.
    std::vector<MdioFailure> at_two;
    for (uint32_t index = 0; index < report.mdio_failure_count; ++index)
    {
        if (DecodeMdi(report.mdio_failures[index].mdi_control).phy == 2)
        {
            at_two.push_back(report.mdio_failures[index]);
        }
    }
    REQUIRE(at_two.size() == 1);
    const MdiFields failed = DecodeMdi(at_two[0].mdi_control);
    REQUIRE(failed.read);
    REQUIRE(failed.phy_register == PhyBasicControl);
    REQUIRE_FALSE(failed.ready);
    REQUIRE(at_two[0].recovered);
    REQUIRE(report.stages[0].snapshot.control == PhyControlPowerDown);
    REQUIRE((rig.device.Phy(PhyBasicControl) & PhyControlPowerDown) == 0);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an I219 whose page 0 answers only at address 1 is driven there", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.page0_only_at_one = true;
    options.firmware_semaphore = FirmwareValid;
    Rig rig(options);
    rig.device.SetPhy(PhyBasicControl, PhyControlIsolate);
    REQUIRE(rig.Start());
    const ResetReport& report = rig.controller.LastReset();
    REQUIRE(report.phy_found);
    REQUIRE(report.phy_scanned);
    REQUIRE(report.phy_address == 1);
    REQUIRE(rig.controller.PhyId() == 0x01410CB1);
    REQUIRE(report.phy_scan[0][PhyIdentifier1] == 0x0141);
    REQUIRE(report.phy_scan[1][PhyIdentifier1] == 0xFFFF);
    REQUIRE(report.phy_control == PhyControlIsolate);
    REQUIRE((rig.device.Phy(PhyBasicControl) & PhyControlIsolate) == 0);
    REQUIRE(rig.device.Phy(PhyPageSelect) == 0);
    REQUIRE(report.mdio_failure_count >= 1);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("an 82574 leaves K1 and the arbitration registers alone", "[e1000e]")
{
    Rig rig;
    REQUIRE(rig.Start());
    REQUIRE_FALSE(rig.controller.LastReset().host_ulp_exit);
    REQUIRE(rig.device.Kumeran(KumeranK1Configuration) == 0x0003);
    REQUIRE(rig.device.Register(TransmitArbitration0) == 0);
}

TEST_CASE("e1000e statistics add up although the registers clear when read", "[e1000e]")
{
    Rig rig;
    REQUIRE(rig.Start());
    rig.device.SetRegister(GoodPacketsTransmitted, 3);
    rig.device.SetRegister(MissedPacketCount, 1);
    REQUIRE(rig.controller.AccumulateCounters().good_transmitted == 3);
    rig.device.SetRegister(GoodPacketsTransmitted, 2);
    const Counters& counters = rig.controller.AccumulateCounters();
    REQUIRE(counters.good_transmitted == 5);
    REQUIRE(counters.missed == 1);
}

TEST_CASE("an I219 without PHY access pins the MAC to the speed the link came up with",
          "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    options.software_flag_held = true;
    Rig rig(options);
    REQUIRE(rig.Start());
    rig.device.SetRegister(Status, StatusLinkUp | StatusFullDuplex | (1U << StatusSpeedShift));
    REQUIRE(rig.controller.ForceResolvedSpeed());
    const uint32_t control = rig.device.Register(Control);
    REQUIRE((control & ControlSpeedMask) == (1U << ControlSpeedShift));
    REQUIRE((control & (ControlForceSpeed | ControlForceDuplex | ControlFullDuplex)) ==
            (ControlForceSpeed | ControlForceDuplex | ControlFullDuplex));
    rig.device.SetRegister(Status, 0);
    REQUIRE_FALSE(rig.controller.ForceResolvedSpeed());
}

TEST_CASE("an e1000e whose PHY answers keeps autonegotiated speed", "[e1000e]")
{
    FakeOptions options;
    options.model = Model::I219;
    Rig rig(options);
    REQUIRE(rig.Start());
    REQUIRE_FALSE(rig.controller.ForceResolvedSpeed());
    REQUIRE((rig.device.Register(Control) & ControlForceSpeed) == 0);
}

TEST_CASE("e1000e frames go out and come back through the rings", "[e1000e]")
{
    Rig rig;
    REQUIRE(rig.Start());
    for (uint32_t round = 0; round < 50; ++round)
    {
        REQUIRE(rig.Send(Frame(static_cast<uint8_t>(round), 60 + round)));
        rig.device.RunTransmit();
        REQUIRE(rig.device.Deliver(Frame(static_cast<uint8_t>(0x80 + round), 64 + round)));
        const std::vector<uint8_t> frame = rig.Receive();
        REQUIRE(frame == Frame(static_cast<uint8_t>(0x80 + round), 64 + round));
        REQUIRE(rig.Receive().empty());
    }
    REQUIRE(rig.device.sent_.size() == 50);
    REQUIRE(rig.device.sent_[49] == Frame(49, 109));
    REQUIRE((rig.controller.TakeCauses() & CauseReceiveTimer) != 0);
    REQUIRE(rig.controller.TakeCauses() == 0);
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("a full e1000e receive ring loses frames and recovers", "[e1000e]")
{
    Rig rig;
    REQUIRE(rig.Start());
    uint32_t delivered = 0;
    while (rig.device.Deliver(Frame(static_cast<uint8_t>(delivered))))
    {
        ++delivered;
    }
    REQUIRE(delivered == 15);
    REQUIRE((rig.controller.TakeCauses() & CauseReceiveOverrun) != 0);
    REQUIRE(rig.device.Deliver(Frame(0x77), 0x04) == false);
    for (uint32_t index = 0; index < delivered; ++index)
    {
        REQUIRE(rig.Receive() == Frame(static_cast<uint8_t>(index)));
    }
    REQUIRE(rig.device.Deliver(Frame(0x55), 0x04));
    REQUIRE(rig.Receive() == std::vector<uint8_t>{0xDD});
    REQUIRE(rig.device.Deliver(Frame(0x56)));
    REQUIRE(rig.Receive() == Frame(0x56));
    REQUIRE(rig.device.faults_.empty());
}

TEST_CASE("a stuck e1000e transmit ring fills, and a reset empties it", "[e1000e]")
{
    Rig rig;
    REQUIRE(rig.Start());
    uint32_t queued = 0;
    while (rig.Send(Frame(1)))
    {
        ++queued;
    }
    REQUIRE(queued == 15);
    REQUIRE(rig.Start());
    REQUIRE(rig.device.resets_ == 2);
    REQUIRE(rig.transmit.InFlight() == 0);
    REQUIRE(rig.Send(Frame(2)));
    rig.device.RunTransmit();
    REQUIRE(rig.device.sent_.size() == 1);
    REQUIRE(rig.device.sent_[0] == Frame(2));
    REQUIRE(rig.device.faults_.empty());
}

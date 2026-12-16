#include "controller.h"

#include "kernel/network/e1000e/registers.h"

#include <stddef.h>

namespace FeatherOS::Network::E1000e
{
namespace
{

constexpr uint32_t QuiesceMs = 10;
constexpr uint32_t ResetSettle82574Ms = 1;
// I219 (unverified): the datasheet asks for 20 ms after a MAC reset before any access.
constexpr uint32_t ResetSettleI219Ms = 20;
constexpr uint32_t ResetTimeoutMs = 100;
constexpr uint32_t LanInitTimeoutMs = 150;
constexpr uint32_t MdioTimeoutMs = 30;
constexpr uint32_t SoftwareFlagTimeoutMs = 100;
constexpr uint32_t EepromTimeoutMs = 10;
constexpr uint32_t PhyPowerCycleMs = 50;
// I219 (unverified): the LANPHYPC power cycle reports done within this, then the PHY needs 30 ms.
constexpr uint32_t PhyPowerCycleDoneMs = 100;
constexpr uint32_t PhyPowerCycleSettleMs = 30;
// I219 (unverified): a PHY coming out of a power cycle may take this long to answer MDIO.
constexpr uint32_t PhyWakeProbeMs = 1000;
// I219 (unverified): how long firmware may take to bring the PHY out of its ultra-low-power state.
constexpr uint32_t UlpExitTimeoutMs = 300;
constexpr uint16_t Phy82574Address = 1;
constexpr uint16_t PhyI219Address = 2;
// I219 (unverified): pages from 768 up, and their page select, answer only at address 1.
constexpr uint16_t PhyHighPagesAddress = 1;
// I219 (unverified): MDIO may stay stuck after a cycle that never finished until the software
// flag is given back and taken again.
constexpr uint32_t MdioRecoverMs = 10;
// I219 (unverified): after the MAC leaves SMBus mode it may still be retrying old PHY reads.
constexpr uint32_t SmbusExitSettleMs = 50;
// I219 (unverified): time for the PHY to come back after a MAC reset before the first MDIO cycle.
constexpr uint32_t PhyAfterResetMs = 250;
constexpr uint32_t PhyAfterResetProbeMs = 100;

bool UsableAddress(const uint8_t (&address)[6])
{
    uint32_t sum = 0;
    for (uint8_t byte : address)
    {
        sum |= byte;
    }
    // A multicast bit in the first byte is never a station address.
    return sum != 0 && (address[0] & 1U) == 0;
}

void UnpackAddress(uint32_t low, uint32_t high, uint8_t (&address)[6])
{
    for (uint32_t index = 0; index < 4; ++index)
    {
        address[index] = static_cast<uint8_t>(low >> (8 * index));
    }
    address[4] = static_cast<uint8_t>(high);
    address[5] = static_cast<uint8_t>(high >> 8);
}

bool ValidAddress(uint32_t low, uint32_t high)
{
    uint8_t address[6];
    UnpackAddress(low, high, address);
    return (high & ReceiveAddressValid) != 0 && UsableAddress(address);
}

} // namespace

bool ModelFor(uint16_t vendor_id, uint16_t device_id, Model* model)
{
    if (vendor_id != IntelVendorId)
    {
        return false;
    }
    if (device_id == Device82574L)
    {
        *model = Model::I82574;
        return true;
    }
    if (device_id == DeviceI219Lm)
    {
        *model = Model::I219;
        return true;
    }
    return false;
}

MdiFields DecodeMdi(uint32_t mdi_control)
{
    MdiFields fields{};
    fields.read = (mdi_control & MdiOpRead) != 0;
    fields.write = (mdi_control & MdiOpWrite) != 0;
    fields.phy = static_cast<uint16_t>((mdi_control >> MdiPhyShift) & 0x1F);
    fields.phy_register = static_cast<uint16_t>((mdi_control >> MdiRegisterShift) & 0x1F);
    fields.data = static_cast<uint16_t>(mdi_control);
    fields.ready = (mdi_control & MdiReady) != 0;
    fields.error = (mdi_control & MdiError) != 0;
    return fields;
}

const char* PhyStageName(PhyStage stage)
{
    switch (stage)
    {
    case PhyStage::BeforeReset:
        return "before reset";
    case PhyStage::AfterReset:
        return "after reset";
    case PhyStage::SmbusForced:
        return "SMBus forced";
    case PhyStage::PowerCycled:
        return "LANPHYPC toggled";
    case PhyStage::SmbusReleased:
        return "SMBus released";
    case PhyStage::PhySmbusCleared:
        return "PHY SMBus cleared";
    case PhyStage::UlpCleared:
        return "ULP cleared";
    case PhyStage::PhyReset:
        return "PHY reset";
    case PhyStage::SmbusReapplied:
        return "SMBus release reapplied";
    case PhyStage::Started:
        break;
    }
    return "started";
}

const char* ModelName(Model model)
{
    return model == Model::I219 ? "I219" : "82574";
}

Controller::Controller(Storage::ControllerHardware& hardware, Storage::Environment& environment,
                       Model model)
    : hardware_(hardware), environment_(environment), model_(model)
{
}

bool Controller::WaitFor(uint32_t offset, uint32_t mask, uint32_t value, uint32_t timeout_ms)
{
    const uint64_t deadline = environment_.NowMilliseconds() + timeout_ms;
    for (;;)
    {
        if ((hardware_.Read32(offset) & mask) == value)
        {
            return true;
        }
        if (environment_.NowMilliseconds() >= deadline)
        {
            return false;
        }
        environment_.Sleep(1);
    }
}

bool Controller::AcquireMdio()
{
    if (model_ != Model::I219)
    {
        return true;
    }
    // I219 (unverified): the flag reads back set only once the management engine let go.
    const uint64_t deadline = environment_.NowMilliseconds() + SoftwareFlagTimeoutMs;
    for (;;)
    {
        hardware_.Write32(ExtendedConfigurationControl,
                          hardware_.Read32(ExtendedConfigurationControl) |
                              ExtendedConfigurationSoftwareFlag);
        if ((hardware_.Read32(ExtendedConfigurationControl) & ExtendedConfigurationSoftwareFlag) !=
            0)
        {
            mdio_lost_ = false;
            return true;
        }
        if (environment_.NowMilliseconds() >= deadline)
        {
            return false;
        }
        environment_.Sleep(1);
    }
}

void Controller::ReleaseMdio()
{
    if (model_ == Model::I219)
    {
        hardware_.Write32(ExtendedConfigurationControl,
                          hardware_.Read32(ExtendedConfigurationControl) &
                              ~ExtendedConfigurationSoftwareFlag);
    }
}

bool Controller::MdioCycle(uint32_t operation, uint16_t phy, uint16_t phy_register, uint16_t data,
                           uint16_t* value)
{
    if (phy_register > 31)
    {
        return false;
    }
    hardware_.Write32(MdiControl, operation | (static_cast<uint32_t>(phy) << MdiPhyShift) |
                                      (static_cast<uint32_t>(phy_register) << MdiRegisterShift) |
                                      data);
    const bool ready = WaitFor(MdiControl, MdiReady, MdiReady, MdioTimeoutMs);
    const uint32_t result = hardware_.Read32(MdiControl);
    mdi_result_ = result;
    if (!ready || (result & MdiError) != 0)
    {
        return false;
    }
    if (value != nullptr)
    {
        *value = static_cast<uint16_t>(result);
    }
    return true;
}

bool Controller::RecoverMdio()
{
    ReleaseMdio();
    environment_.Sleep(MdioRecoverMs);
    mdio_lost_ = !AcquireMdio();
    return !mdio_lost_;
}

bool Controller::PhyAccess(uint32_t operation, uint16_t phy, uint16_t phy_register, uint16_t data,
                           uint16_t* value, bool retry)
{
    if (mdio_lost_)
    {
        return false;
    }
    if (MdioCycle(operation, phy, phy_register, data, value))
    {
        return true;
    }
    const uint32_t failed = mdi_result_;
    // Each distinct MDIC value is kept once, so a PHY probed in a loop does not crowd out the rest.
    MdioFailure* failure = nullptr;
    const uint32_t kept = report_.mdio_failure_count < MaximumMdioFailures
                              ? report_.mdio_failure_count
                              : MaximumMdioFailures;
    bool seen = false;
    for (uint32_t index = 0; index < kept; ++index)
    {
        if (report_.mdio_failures[index].mdi_control == failed)
        {
            seen = true;
            report_.mdio_failures[index].expected =
                report_.mdio_failures[index].expected && phy_unreachable_window_;
        }
    }
    if (!seen && kept < MaximumMdioFailures)
    {
        failure = &report_.mdio_failures[kept];
        failure->mdi_control = failed;
        failure->recovered = false;
        failure->expected = phy_unreachable_window_;
        ++report_.mdio_failure_count;
    }
    if (!retry || ((failed & MdiReady) == 0 && !RecoverMdio()))
    {
        return false;
    }
    const bool retried = MdioCycle(operation, phy, phy_register, data, value);
    if (failure != nullptr)
    {
        failure->recovered = retried;
    }
    return retried;
}

bool Controller::ReadPhyLocked(uint16_t phy_register, uint16_t* value)
{
    return PhyAccess(MdiOpRead, phy_address_, phy_register, 0, value, true);
}

bool Controller::WritePhyLocked(uint16_t phy_register, uint16_t value)
{
    return PhyAccess(MdiOpWrite, phy_address_, phy_register, value, nullptr, true);
}

// I219 (unverified): pages from 768 up are selected at address 1; address 2 is only a fallback
// for a select that failed there. A select that never finishes is not repeated at that address.
bool Controller::SelectHighPageLocked(uint16_t phy, uint16_t page)
{
    if (page < PhyHighPagesStart || high_page_timed_out_)
    {
        return false;
    }
    if (PhyAccess(MdiOpWrite, phy, PhyPageSelect, static_cast<uint16_t>(page << PhyPageShift),
                  nullptr, false))
    {
        return true;
    }
    high_page_timed_out_ = (mdi_result_ & MdiReady) == 0;
    return false;
}

void Controller::LeaveHighPageLocked(uint16_t phy)
{
    if (phy == phy_address_ && !high_page_timed_out_)
    {
        PhyAccess(MdiOpWrite, phy, PhyPageSelect, 0, nullptr, false);
    }
}

uint16_t Controller::ReadPagedLocked(uint16_t phy, uint16_t page, uint16_t phy_register)
{
    uint16_t value = 0xFFFF;
    if (!SelectHighPageLocked(phy, page))
    {
        return value;
    }
    if (!PhyAccess(MdiOpRead, phy, phy_register, 0, &value, true))
    {
        value = 0xFFFF;
    }
    LeaveHighPageLocked(phy);
    return value;
}

bool Controller::WritePagedLocked(uint16_t phy, uint16_t page, uint16_t phy_register,
                                  uint16_t value)
{
    if (!SelectHighPageLocked(phy, page))
    {
        return false;
    }
    const bool written = PhyAccess(MdiOpWrite, phy, phy_register, value, nullptr, true);
    LeaveHighPageLocked(phy);
    return written;
}

// I219 (unverified): which address answers page 0 differs between PHY generations; scanned only
// when address 2 stayed silent, and address 1 is used when it reads a valid identifier.
void Controller::ScanPhyAddresses()
{
    if (!AcquireMdio())
    {
        return;
    }
    report_.phy_scanned = true;
    for (uint16_t index = 0; index < PhyScanAddresses; ++index)
    {
        const auto phy = static_cast<uint16_t>(index + 1);
        for (uint16_t phy_register = 0; phy_register < PhyScanRegisters; ++phy_register)
        {
            uint16_t value = 0xFFFF;
            report_.phy_scan[index][phy_register] =
                PhyAccess(MdiOpRead, phy, phy_register, 0, &value, true)
                    ? value
                    : static_cast<uint16_t>(0xFFFF);
        }
    }
    ReleaseMdio();
    const uint16_t high = report_.phy_scan[PhyHighPagesAddress - 1][PhyIdentifier1];
    if (high != 0 && high != 0xFFFF)
    {
        phy_address_ = PhyHighPagesAddress;
        phy_id_ = (static_cast<uint32_t>(high) << 16) |
                  report_.phy_scan[PhyHighPagesAddress - 1][PhyIdentifier2];
        report_.phy_found = true;
    }
    report_.phy_address = phy_address_;
}

PhySnapshot Controller::ReadSnapshotLocked()
{
    PhySnapshot snapshot;
    const auto read = [this](uint16_t phy_register, uint16_t* value)
    {
        if (!ReadPhyLocked(phy_register, value))
        {
            *value = 0xFFFF;
            return false;
        }
        return true;
    };
    // A PHY that does not answer its identifier costs one recovery, not four.
    if (read(PhyIdentifier1, &snapshot.identifier1))
    {
        read(PhyIdentifier2, &snapshot.identifier2);
        read(PhyBasicControl, &snapshot.control);
        read(PhyBasicStatus, &snapshot.status);
    }
    snapshot.mdi_control = mdi_result_;
    return snapshot;
}

PhySnapshot Controller::ReadPhySnapshot()
{
    if (!AcquireMdio())
    {
        PhySnapshot snapshot;
        snapshot.mdi_control = hardware_.Read32(MdiControl);
        return snapshot;
    }
    const PhySnapshot snapshot = ReadSnapshotLocked();
    ReleaseMdio();
    return snapshot;
}

void Controller::RecordStage(PhyStage stage)
{
    if (model_ != Model::I219 || report_.stage_count >= MaximumPhyStages)
    {
        return;
    }
    PhyStageRecord& record = report_.stages[report_.stage_count++];
    record.stage = stage;
    record.snapshot = ReadPhySnapshot();
}

// I219 (unverified): the minimum that brings a readable PHY to autonegotiate, after what firmware
// or another OS may have left: power-down, isolation, a reduced advertisement, and low-power link
// up or gigabit disabled in both the MAC's PHY_CTRL and the PHY's OEM bits. The PHY does not
// follow PHY_CTRL by itself; the T480 linked at 10 Mb/s with PHY_CTRL=0004000c.
void Controller::StartPhy()
{
    if (!AcquireMdio())
    {
        return;
    }
    // I219 (unverified): a PHY reset leaves the host wakeup bit set, as Linux clears it after one.
    report_.phy_port_config =
        ReadPagedLocked(PhyHighPagesAddress, PhyPortControlPage, PhyPortGeneralConfig);
    if (report_.phy_port_config != 0xFFFF && (report_.phy_port_config & PhyPortHostWakeup) != 0)
    {
        WritePagedLocked(PhyHighPagesAddress, PhyPortControlPage, PhyPortGeneralConfig,
                         static_cast<uint16_t>(report_.phy_port_config & ~PhyPortHostWakeup));
    }
    if (high_page_timed_out_)
    {
        RecoverMdio();
    }
    high_page_timed_out_ = false;
    const auto read = [this](uint16_t phy_register)
    {
        uint16_t value = 0xFFFF;
        return ReadPhyLocked(phy_register, &value) ? value : static_cast<uint16_t>(0xFFFF);
    };
    // The T480 PHY applied its OEM low-power link up and gigabit disable at every autonegotiation
    // and linked at 10 Mb/s; they follow PHY_CTRL, already cleared, and the restart bit makes the
    // PHY take them up (unverified).
    if ((hardware_.Read32(FutureExtendedNvm) & FutureExtendedNvmSoftwareConfig) != 0)
    {
        report_.phy_oem_bits = read(PhyOemBits);
        if (report_.phy_oem_bits != 0xFFFF)
        {
            const uint32_t power = hardware_.Read32(PhyPowerControl);
            auto oem = static_cast<uint16_t>(report_.phy_oem_bits &
                                             ~(PhyOemLowPowerLinkUp | PhyOemGigabitDisable));
            if ((power & PhyPowerD0LowPowerLinkUp) != 0)
            {
                oem |= PhyOemLowPowerLinkUp;
            }
            if ((power & PhyPowerGigabitDisable) != 0)
            {
                oem |= PhyOemGigabitDisable;
            }
            WritePhyLocked(PhyOemBits, static_cast<uint16_t>(oem | PhyOemRestartAutonegotiation));
            report_.phy_oem_bits_after = read(PhyOemBits);
        }
    }
    report_.phy_control = read(PhyBasicControl);
    report_.phy_status = read(PhyBasicStatus);
    report_.phy_advertisement = read(PhyAdvertisement);
    report_.phy_gigabit_control = read(PhyGigabitControl);
    report_.phy_link_partner = read(PhyLinkPartner);
    report_.phy_gigabit_status = read(PhyGigabitStatus);
    if (report_.phy_advertisement != 0xFFFF &&
        (report_.phy_advertisement & PhyAdvertiseAll) != PhyAdvertiseAll)
    {
        WritePhyLocked(PhyAdvertisement,
                       static_cast<uint16_t>(report_.phy_advertisement | PhyAdvertiseAll));
    }
    const auto gigabit = static_cast<uint16_t>(
        (report_.phy_gigabit_control & ~PhyGigabitAdvertiseHalf) | PhyGigabitAdvertiseAll);
    if (report_.phy_gigabit_control != 0xFFFF && gigabit != report_.phy_gigabit_control)
    {
        WritePhyLocked(PhyGigabitControl, gigabit);
    }
    if (report_.phy_control != 0xFFFF)
    {
        WritePhyLocked(
            PhyBasicControl,
            static_cast<uint16_t>((report_.phy_control & ~(PhyControlPowerDown | PhyControlIsolate |
                                                           PhyControlLoopback)) |
                                  PhyControlAutonegotiation | PhyControlRestartAutonegotiation));
    }
    ReleaseMdio();
}

// I219 (unverified): firmware can leave the PHY itself forced into SMBus mode; it then answers
// MDIO only while the MAC forces SMBus too. The PHY's own force bit is cleared, and read back,
// before the MAC lets go. ULP and power-management bits stay untouched: undocumented here.
void Controller::ClearPhySmbusForce()
{
    if (!AcquireMdio())
    {
        return;
    }
    const uint16_t addresses[] = {PhyHighPagesAddress, PhyI219Address};
    for (const uint16_t phy : addresses)
    {
        high_page_timed_out_ = false;
        const uint16_t before = ReadPagedLocked(phy, PhyPortControlPage, PhySmbusControl);
        if (before == 0xFFFF)
        {
            if (high_page_timed_out_ && !RecoverMdio())
            {
                break;
            }
            continue;
        }
        report_.phy_smbus_address = phy;
        report_.phy_smbus_control = before;
        // T480: the PHY leaves SMBus mode as this write lands, so its cycle may never report Ready
        // and the next one, still in SMBus mode, fails; it is neither retried nor read back here.
        if ((before & PhySmbusForce) != 0 && SelectHighPageLocked(phy, PhyPortControlPage) &&
            !PhyAccess(MdiOpWrite, phy, PhySmbusControl,
                       static_cast<uint16_t>(before & ~PhySmbusForce), nullptr, false) &&
            (mdi_result_ & MdiReady) == 0)
        {
            RecoverMdio();
        }
        break;
    }
    if (high_page_timed_out_)
    {
        RecoverMdio();
    }
    high_page_timed_out_ = false;
    ReleaseMdio();
}

LinkDetails Controller::ReadLinkDetails()
{
    LinkDetails details;
    details.phy_power_control = hardware_.Read32(PhyPowerControl);
    if (model_ != Model::I219 || !report_.phy_found || !AcquireMdio())
    {
        return details;
    }
    const auto read = [this](uint16_t phy_register)
    {
        uint16_t value = 0xFFFF;
        return ReadPhyLocked(phy_register, &value) ? value : static_cast<uint16_t>(0xFFFF);
    };
    details.advertisement = read(PhyAdvertisement);
    details.gigabit_control = read(PhyGigabitControl);
    details.link_partner = read(PhyLinkPartner);
    details.gigabit_status = read(PhyGigabitStatus);
    details.control = read(PhyBasicControl);
    details.status = read(PhyBasicStatus);
    details.speed_status = read(PhySpeedStatus);
    details.oem_bits = read(PhyOemBits);
    ReleaseMdio();
    return details;
}

uint16_t Controller::RestartAutonegotiation(bool* restarted)
{
    *restarted = false;
    if (model_ != Model::I219 || !report_.phy_found || !AcquireMdio())
    {
        return 0xFFFF;
    }
    uint16_t control = 0xFFFF;
    uint16_t status = 0xFFFF;
    if (!ReadPhyLocked(PhyBasicControl, &control) || !ReadPhyLocked(PhyBasicStatus, &status))
    {
        ReleaseMdio();
        return 0xFFFF;
    }
    const bool running = (control & PhyControlAutonegotiation) != 0 &&
                         (control & (PhyControlPowerDown | PhyControlIsolate)) == 0 &&
                         (status & PhyStatusAutonegotiationDone) == 0;
    if (!running && (status & PhyStatusLink) == 0)
    {
        *restarted = WritePhyLocked(
            PhyBasicControl,
            static_cast<uint16_t>((control & ~(PhyControlPowerDown | PhyControlIsolate)) |
                                  PhyControlAutonegotiation | PhyControlRestartAutonegotiation));
    }
    ReleaseMdio();
    return status;
}

bool Controller::ReadPhy(uint16_t phy_register, uint16_t* value)
{
    if (!AcquireMdio())
    {
        return false;
    }
    const bool read = ReadPhyLocked(phy_register, value);
    ReleaseMdio();
    return read;
}

bool Controller::ProbePhy()
{
    uint16_t high;
    uint16_t low;
    if (!ReadPhy(PhyIdentifier1, &high) || !ReadPhy(PhyIdentifier2, &low) || high == 0 ||
        high == 0xFFFF)
    {
        return false;
    }
    phy_id_ = (static_cast<uint32_t>(high) << 16) | low;
    return true;
}

bool Controller::ProbePhyFor(uint32_t timeout_ms)
{
    const uint64_t deadline = environment_.NowMilliseconds() + timeout_ms;
    for (;;)
    {
        if (ProbePhy())
        {
            return true;
        }
        if (environment_.NowMilliseconds() >= deadline)
        {
            return false;
        }
        environment_.Sleep(10);
    }
}

// Returns whether the PHY was power cycled; the probe result lands in report_.phy_found.
bool Controller::WakePhy()
{
    // I219 (unverified): firmware that manages the PHY may forbid the host to reset it.
    const uint32_t firmware = hardware_.Read32(FirmwareSemaphore);
    if ((firmware & FirmwareValid) != 0 && (firmware & FirmwarePhyResetAllowed) == 0)
    {
        return false;
    }
    // I219 (unverified): a short PHY configuration wait, so the PHY is usable soon after the
    // cycle; the MAC is held in SMBus mode across it and released afterwards.
    hardware_.Write32(FutureExtendedNvm3,
                      (hardware_.Read32(FutureExtendedNvm3) & ~PhyConfigCounterMask) |
                          PhyConfigCounter50Ms);
    phy_unreachable_window_ = true;
    hardware_.Write32(ControlExtended,
                      hardware_.Read32(ControlExtended) | ControlExtendedForceSmbus);
    environment_.Sleep(PhyPowerCycleMs);
    RecordStage(PhyStage::SmbusForced);
    // I219 (unverified): a PHY left in its low-power state answers no MDIO cycles until the MAC
    // toggles its power-good line low and high again.
    const uint32_t control = hardware_.Read32(Control);
    hardware_.Write32(Control, (control | ControlLanPhyPcOverride) & ~ControlLanPhyPcValue);
    environment_.Sleep(1);
    hardware_.Write32(Control, control & ~(ControlLanPhyPcOverride | ControlLanPhyPcValue));
    WaitFor(ControlExtended, ControlExtendedPhyPowerCycleDone, ControlExtendedPhyPowerCycleDone,
            PhyPowerCycleDoneMs);
    environment_.Sleep(PhyPowerCycleSettleMs);
    RecordStage(PhyStage::PowerCycled);
    const auto readable = [this](PhyStage stage)
    {
        for (uint32_t index = 0; index < report_.stage_count; ++index)
        {
            const uint16_t high = report_.stages[index].snapshot.identifier1;
            if (report_.stages[index].stage == stage && high != 0 && high != 0xFFFF)
            {
                return true;
            }
        }
        return false;
    };
    if (readable(PhyStage::SmbusForced) || readable(PhyStage::PowerCycled))
    {
        ClearPhySmbusForce();
        RecordStage(PhyStage::PhySmbusCleared);
    }
    // The toggle takes the PHY out of SMBus mode, so the MAC must leave it too.
    hardware_.Write32(ControlExtended,
                      hardware_.Read32(ControlExtended) & ~ControlExtendedForceSmbus);
    environment_.Sleep(SmbusExitSettleMs);
    RecordStage(PhyStage::SmbusReleased);
    phy_unreachable_window_ = false;
    report_.phy_found = ProbePhyFor(PhyWakeProbeMs);
    if (report_.phy_found && report_.phy_smbus_address == PhyHighPagesAddress && AcquireMdio())
    {
        report_.phy_smbus_after =
            ReadPagedLocked(PhyHighPagesAddress, PhyPortControlPage, PhySmbusControl);
        high_page_timed_out_ = false;
        ReleaseMdio();
    }
    return true;
}

// I219 with firmware not valid (unverified): the host takes the PHY out of ULP itself, in the
// order Linux uses, once the wake left the PHY out of SMBus mode; a PHY reset commits it.
void Controller::ExitUlp()
{
    report_.host_ulp_exit = true;
    if (AcquireMdio())
    {
        high_page_timed_out_ = false;
        report_.phy_k1_control =
            ReadPagedLocked(PhyHighPagesAddress, PhyPowerManagementPage, PhyPowerManagementControl);
        if (report_.phy_k1_control != 0xFFFF)
        {
            WritePagedLocked(PhyHighPagesAddress, PhyPowerManagementPage, PhyPowerManagementControl,
                             static_cast<uint16_t>(report_.phy_k1_control | PhyK1Enable));
        }
        report_.phy_ulp_configuration =
            ReadPagedLocked(PhyHighPagesAddress, PhyUlpPage, PhyUlpConfiguration);
        if (report_.phy_ulp_configuration != 0xFFFF)
        {
            const auto cleared =
                static_cast<uint16_t>(report_.phy_ulp_configuration & ~PhyUlpEnableBits);
            WritePagedLocked(PhyHighPagesAddress, PhyUlpPage, PhyUlpConfiguration, cleared);
            WritePagedLocked(PhyHighPagesAddress, PhyUlpPage, PhyUlpConfiguration,
                             static_cast<uint16_t>(cleared | PhyUlpStart));
        }
        if (high_page_timed_out_)
        {
            RecoverMdio();
        }
        high_page_timed_out_ = false;
        ReleaseMdio();
    }
    hardware_.Write32(FutureExtendedNvm7,
                      hardware_.Read32(FutureExtendedNvm7) & ~FutureExtendedNvm7DisableSmbusPerst);
    RecordStage(PhyStage::UlpCleared);
    if (ResetPhy())
    {
        report_.phy_found = ProbePhyFor(PhyAfterResetProbeMs) || ReapplySmbusRelease();
    }
}

// I219 (unverified): firmware lets the host reset the PHY only with FWSM.RSPCIPHY set.
bool Controller::ResetPhy()
{
    if ((hardware_.Read32(FirmwareSemaphore) & FirmwarePhyResetAllowed) == 0)
    {
        return false;
    }
    const bool owned = AcquireMdio();
    const uint32_t control = hardware_.Read32(Control);
    hardware_.Write32(Control, control | ControlPhyReset);
    environment_.Sleep(1);
    hardware_.Write32(Control, control & ~ControlPhyReset);
    environment_.Sleep(1);
    if (owned)
    {
        ReleaseMdio();
    }
    WaitLanInit();
    environment_.Sleep(SmbusExitSettleMs);
    ++report_.phy_resets;
    RecordStage(PhyStage::PhyReset);
    return true;
}

// I219 (unverified): a PHY reset may bring the PHY back forced into SMBus mode, answering only
// while the MAC forces SMBus too; its force bit is cleared again so it is not left unreachable.
bool Controller::ReapplySmbusRelease()
{
    hardware_.Write32(ControlExtended,
                      hardware_.Read32(ControlExtended) | ControlExtendedForceSmbus);
    environment_.Sleep(SmbusExitSettleMs);
    ClearPhySmbusForce();
    hardware_.Write32(ControlExtended,
                      hardware_.Read32(ControlExtended) & ~ControlExtendedForceSmbus);
    environment_.Sleep(SmbusExitSettleMs);
    RecordStage(PhyStage::SmbusReapplied);
    return ProbePhyFor(PhyWakeProbeMs);
}

void Controller::WaitLanInit()
{
    // A missing NVM load is not fatal: the saved address or the address check covers it.
    report_.lan_init_done = WaitFor(Status, StatusLanInitDone, StatusLanInitDone, LanInitTimeoutMs);
    hardware_.Write32(Status,
                      hardware_.Read32(Status) & ~(StatusLanInitDone | StatusPhyResetAsserted));
}

void Controller::RequestUlpExit()
{
    // I219 (unverified): only asks firmware that reports it parked the PHY in ultra-low power.
    const uint32_t firmware = hardware_.Read32(FirmwareSemaphore);
    if ((firmware & FirmwareValid) == 0 || (firmware & FirmwareUlpConfigured) == 0)
    {
        return;
    }
    report_.ulp_exit_requested = true;
    hardware_.Write32(HostToMe, hardware_.Read32(HostToMe) & ~HostToMeUlp);
    WaitFor(FirmwareSemaphore, FirmwareUlpConfigured, 0, UlpExitTimeoutMs);
}

void Controller::SaveAddress()
{
    const uint32_t low = hardware_.Read32(ReceiveAddressLow);
    const uint32_t high = hardware_.Read32(ReceiveAddressHigh);
    report_.address_valid_before = ValidAddress(low, high);
    if (report_.address_valid_before)
    {
        saved_address_low_ = low;
        saved_address_high_ = high;
    }
}

void Controller::RestoreAddress()
{
    if (ValidAddress(hardware_.Read32(ReceiveAddressLow), hardware_.Read32(ReceiveAddressHigh)) ||
        !ValidAddress(saved_address_low_, saved_address_high_))
    {
        return;
    }
    // The address firmware loaded before the reset; an I219 NVM load can leave the filter empty.
    hardware_.Write32(ReceiveAddressLow, saved_address_low_);
    hardware_.Write32(ReceiveAddressHigh, saved_address_high_);
    report_.address_restored = true;
}

void Controller::Report(ResetStep step)
{
    report_.step = step;
    report_.control = hardware_.Read32(Control);
    report_.control_extended = hardware_.Read32(ControlExtended);
    report_.status = hardware_.Read32(Status);
    report_.extended_configuration = hardware_.Read32(ExtendedConfigurationControl);
    report_.firmware_semaphore = model_ == Model::I219 ? hardware_.Read32(FirmwareSemaphore) : 0;
    report_.mdi_control = mdi_result_;
    report_.address_valid_after =
        ValidAddress(hardware_.Read32(ReceiveAddressLow), hardware_.Read32(ReceiveAddressHigh));
}

const ResetReport& Controller::LastReset() const
{
    return report_;
}

void Controller::Quiesce()
{
    DisableInterrupts();
    hardware_.Write32(ReceiveControl, 0);
    hardware_.Write32(TransmitControl, TransmitPadShort);
}

bool Controller::ResetMac()
{
    // Without the flag the reset may cut a management-engine MDIO cycle short; reset anyway.
    const bool owned = AcquireMdio();
    report_.software_flag = owned;
    uint32_t reset = ControlReset;
    // I219 (unverified): the PHY is reset with the MAC when firmware allows it, as Linux does.
    if (model_ == Model::I219 &&
        (hardware_.Read32(FirmwareSemaphore) & FirmwarePhyResetAllowed) != 0)
    {
        reset |= ControlPhyReset;
        ++report_.phy_resets;
    }
    hardware_.Write32(Control, hardware_.Read32(Control) | reset);
    environment_.Sleep(model_ == Model::I219 ? ResetSettleI219Ms : ResetSettle82574Ms);
    if (!WaitFor(Control, ControlReset, 0, ResetTimeoutMs))
    {
        return false;
    }
    if (model_ == Model::I219)
    {
        WaitLanInit();
    }
    if (owned)
    {
        ReleaseMdio();
    }
    RestoreAddress();
    DisableInterrupts();
    TakeCauses();
    hardware_.Write32(ControlExtended,
                      hardware_.Read32(ControlExtended) | ControlExtendedDriverLoaded);
    if (model_ == Model::I219)
    {
        environment_.Sleep(PhyAfterResetMs);
    }
    return true;
}

// I219 (unverified): page 0 at address 2 is probed first, which is how Linux found the T480's PHY;
// the wake runs when that PHY stays silent or when the host, not firmware, owns the ULP exit.
bool Controller::Reset()
{
    report_ = ResetReport();
    mdi_result_ = 0;
    phy_id_ = 0;
    phy_address_ = model_ == Model::I219 ? PhyI219Address : Phy82574Address;
    report_.phy_address = phy_address_;
    mdio_lost_ = false;
    high_page_timed_out_ = false;
    Quiesce();
    environment_.Sleep(QuiesceMs);
    SaveAddress();
    RecordStage(PhyStage::BeforeReset);
    if (model_ == Model::I219)
    {
        RequestUlpExit();
    }
    if (!ResetMac())
    {
        Report(ResetStep::ResetTimeout);
        return false;
    }
    if (model_ == Model::I219)
    {
        // I219 (unverified): before any PHY reset or wake, so the PHY never loads firmware's
        // non-D0 low-power link up and gigabit disable.
        report_.phy_power_control = hardware_.Read32(PhyPowerControl);
        if ((report_.phy_power_control & PhyPowerSavingBits) != 0)
        {
            hardware_.Write32(PhyPowerControl, report_.phy_power_control & ~PhyPowerSavingBits);
        }
        report_.phy_power_control_after = hardware_.Read32(PhyPowerControl);
    }
    RecordStage(PhyStage::AfterReset);
    report_.phy_found = ProbePhy();
    if (model_ == Model::I219)
    {
        const bool host_ulp = (hardware_.Read32(FirmwareSemaphore) & FirmwareValid) == 0;
        if (host_ulp || !report_.phy_found)
        {
            report_.phy_power_cycled = WakePhy();
        }
        if (host_ulp && report_.phy_found)
        {
            ExitUlp();
        }
        if (!report_.phy_found)
        {
            ScanPhyAddresses();
        }
    }
    if (model_ == Model::I219 && report_.phy_found)
    {
        StartPhy();
    }
    RecordStage(PhyStage::Started);
    Report(report_.phy_found ? ResetStep::Done : ResetStep::PhySilent);
    // I219 (unverified): the PHY autonegotiates by itself after power-up, and the driver only
    // reads its identifier, so a PHY that firmware keeps to itself may still carry traffic.
    return report_.phy_found || model_ == Model::I219;
}

bool Controller::ReadEepromWord(uint32_t word, uint16_t* value)
{
    hardware_.Write32(EepromRead, (word << EepromReadAddressShift) | EepromReadStart);
    if (!WaitFor(EepromRead, EepromReadDone, EepromReadDone, EepromTimeoutMs))
    {
        return false;
    }
    *value = static_cast<uint16_t>(hardware_.Read32(EepromRead) >> 16);
    return true;
}

bool Controller::ReadMacAddress(uint8_t (&address)[6])
{
    const uint32_t low = hardware_.Read32(ReceiveAddressLow);
    const uint32_t high = hardware_.Read32(ReceiveAddressHigh);
    UnpackAddress(low, high, address);
    if (ValidAddress(low, high))
    {
        return true;
    }
    // The I219 keeps its NVM in the platform flash, which has no EEPROM read register.
    if (model_ == Model::I219)
    {
        return false;
    }
    for (size_t word = 0; word < 3; ++word)
    {
        uint16_t value;
        if (!ReadEepromWord(static_cast<uint32_t>(word), &value))
        {
            return false;
        }
        address[word * 2] = static_cast<uint8_t>(value);
        address[(word * 2) + 1] = static_cast<uint8_t>(value >> 8);
    }
    return UsableAddress(address);
}

void Controller::Start(const uint8_t (&address)[6], const RingAddresses& rings)
{
    DisableInterrupts();
    const uint32_t control = hardware_.Read32(Control);
    hardware_.Write32(Control, (control | ControlSetLinkUp | ControlAutoSpeed) &
                                   ~(ControlLinkReset | ControlForceSpeed | ControlForceDuplex));
    hardware_.Write32(ReceiveAddressLow, static_cast<uint32_t>(address[0]) |
                                             (static_cast<uint32_t>(address[1]) << 8) |
                                             (static_cast<uint32_t>(address[2]) << 16) |
                                             (static_cast<uint32_t>(address[3]) << 24));
    hardware_.Write32(ReceiveAddressHigh, static_cast<uint32_t>(address[4]) |
                                              (static_cast<uint32_t>(address[5]) << 8) |
                                              ReceiveAddressValid);
    for (uint32_t index = 0; index < MulticastTableEntries; ++index)
    {
        hardware_.Write32(MulticastTable + (index * 4), 0);
    }
    // The 82574 resets with IP and TCP/UDP checksum offload on; its verdicts are not used.
    hardware_.Write32(ReceiveChecksumControl, 0);
    hardware_.Write32(ReceiveFilterControl,
                      hardware_.Read32(ReceiveFilterControl) & ~ReceiveFilterExtendedStatus);
    hardware_.Write32(ReceiveBaseLow, static_cast<uint32_t>(rings.receive));
    hardware_.Write32(ReceiveBaseHigh, static_cast<uint32_t>(rings.receive >> 32));
    hardware_.Write32(ReceiveLength, rings.receive_count * sizeof(ReceiveDescriptor));
    hardware_.Write32(ReceiveHead, 0);
    hardware_.Write32(ReceiveTail, rings.receive_tail);
    hardware_.Write32(TransmitBaseLow, static_cast<uint32_t>(rings.transmit));
    hardware_.Write32(TransmitBaseHigh, static_cast<uint32_t>(rings.transmit >> 32));
    hardware_.Write32(TransmitLength, rings.transmit_count * sizeof(TransmitDescriptor));
    hardware_.Write32(E1000e::TransmitHead, 0);
    hardware_.Write32(TransmitTail, 0);
    hardware_.Write32(TransmitIpg, TransmitIpgCopper);
    hardware_.Write32(TransmitDescriptorControl,
                      hardware_.Read32(TransmitDescriptorControl) | TransmitDescriptorRequired);
    if (model_ == Model::I219)
    {
        hardware_.Write32(TransmitArbitration0,
                          hardware_.Read32(TransmitArbitration0) | TransmitArbitration0Required);
        hardware_.Write32(TransmitArbitration1,
                          hardware_.Read32(TransmitArbitration1) | TransmitArbitration1Required);
    }
    hardware_.Write32(TransmitControl, TransmitEnable | TransmitPadShort |
                                           TransmitCollisionThreshold | TransmitCollisionDistance |
                                           TransmitControlRetransmitLateCollision);
    // Multicast promiscuous: IPv6 neighbour discovery needs the solicited-node groups, which the
    // empty hash table would drop.
    hardware_.Write32(ReceiveControl, ReceiveEnable | ReceiveMulticastPromiscuous |
                                          ReceiveBroadcastAccept | ReceiveStripCrc |
                                          ReceiveBufferSize2048);
}

void Controller::SetReceiveTail(uint32_t tail)
{
    hardware_.Write32(ReceiveTail, tail);
}

void Controller::SetTransmitTail(uint32_t tail)
{
    hardware_.Write32(TransmitTail, tail);
}

uint32_t Controller::TransmitHead()
{
    return hardware_.Read32(E1000e::TransmitHead);
}

void Controller::EnableInterrupts()
{
    hardware_.Write32(InterruptMaskSet, ReceiveCauses);
}

void Controller::DisableInterrupts()
{
    hardware_.Write32(InterruptMaskClear, ~0U);
}

uint32_t Controller::TakeCauses()
{
    const uint32_t causes = hardware_.Read32(InterruptCause);
    if (causes != 0)
    {
        hardware_.Write32(InterruptCause, causes);
    }
    return causes;
}

bool Controller::LinkUp()
{
    return (hardware_.Read32(Status) & StatusLinkUp) != 0;
}

uint32_t Controller::PhyId() const
{
    return phy_id_;
}

uint32_t Controller::ReadRegister(uint32_t offset)
{
    return hardware_.Read32(offset);
}

#ifdef FEATHEROS_PROBE
void Controller::WriteRegister(uint32_t offset, uint32_t value)
{
    hardware_.Write32(offset, value);
}

uint32_t Controller::ReadConfig(uint16_t offset)
{
    return hardware_.ReadConfig32(offset);
}

bool Controller::DebugPhy(bool write, uint16_t phy, uint16_t page, uint16_t phy_register,
                          uint16_t* value, uint32_t* mdi_control)
{
    const uint16_t address = phy == 0 ? phy_address_ : phy;
    if (!AcquireMdio())
    {
        *mdi_control = hardware_.Read32(MdiControl);
        return false;
    }
    bool done = page == 0 || PhyAccess(MdiOpWrite, address, PhyPageSelect,
                                       static_cast<uint16_t>(page << PhyPageShift), nullptr, true);
    if (done)
    {
        done = PhyAccess(write ? MdiOpWrite : MdiOpRead, address, phy_register, write ? *value : 0,
                         write ? nullptr : value, true);
    }
    *mdi_control = mdi_result_;
    if (page != 0)
    {
        PhyAccess(MdiOpWrite, address, PhyPageSelect, 0, nullptr, false);
    }
    ReleaseMdio();
    return done;
}
#endif

const Counters& Controller::AccumulateCounters()
{
    counters_.good_transmitted += hardware_.Read32(GoodPacketsTransmitted);
    counters_.total_transmitted += hardware_.Read32(TotalPacketsTransmitted);
    counters_.good_received += hardware_.Read32(GoodPacketsReceived);
    counters_.total_received += hardware_.Read32(TotalPacketsReceived);
    counters_.missed += hardware_.Read32(MissedPacketCount);
    counters_.no_buffers += hardware_.Read32(ReceiveNoBuffers);
    counters_.crc_errors += hardware_.Read32(CrcErrorCount);
    counters_.receive_errors += hardware_.Read32(ReceiveErrorCount);
    return counters_;
}

bool Controller::ForceResolvedSpeed()
{
    if (model_ != Model::I219 || report_.phy_found)
    {
        return false;
    }
    const uint32_t status = hardware_.Read32(Status);
    if ((status & StatusLinkUp) == 0)
    {
        return false;
    }
    uint32_t speed = (status & StatusSpeedMask) >> StatusSpeedShift;
    speed = speed > 2 ? 2 : speed;
    const uint32_t control = hardware_.Read32(Control) & ~(ControlSpeedMask | ControlFullDuplex);
    hardware_.Write32(Control, control | (speed << ControlSpeedShift) |
                                   ((status & StatusFullDuplex) != 0 ? ControlFullDuplex : 0U) |
                                   ControlForceSpeed | ControlForceDuplex);
    return true;
}

} // namespace FeatherOS::Network::E1000e

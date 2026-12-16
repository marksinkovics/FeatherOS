#ifndef FEATHEROS_NETWORK_E1000E_CONTROLLER_H
#define FEATHEROS_NETWORK_E1000E_CONTROLLER_H

#include "kernel/storage/controller_hardware.h"
#include "kernel/storage/environment.h"

#include <stdint.h>

namespace FeatherOS::Network::E1000e
{

enum class Model : uint8_t
{
    I82574,
    // The PCH-integrated MAC with its PHY on a separate chip. Its paths follow the datasheet and
    // have not run on the hardware yet.
    I219,
};

bool ModelFor(uint16_t vendor_id, uint16_t device_id, Model* model);
const char* ModelName(Model model);

struct RingAddresses
{
    uint64_t receive;
    uint32_t receive_count;
    uint32_t receive_tail;
    uint64_t transmit;
    uint32_t transmit_count;
};

// The fields of an MDIC value, for logging a failed MDIO cycle.
struct MdiFields
{
    bool read;
    bool write;
    uint16_t phy;
    uint16_t phy_register;
    uint16_t data;
    bool ready;
    bool error;
};

MdiFields DecodeMdi(uint32_t mdi_control);

// One failed PHY access: MDIC as the first attempt left it, and whether the retry worked.
struct MdioFailure
{
    uint32_t mdi_control = 0;
    bool recovered = false;
    // Every occurrence fell inside the SMBus-forced window, where the PHY is unreachable on
    // purpose.
    bool expected = false;
};

constexpr uint32_t MaximumMdioFailures = 12;
// The PHY addresses scanned after the reset (1 and 2) and the registers read at each (0-3).
constexpr uint32_t PhyScanAddresses = 2;
constexpr uint32_t PhyScanRegisters = 4;

// ID, BMCR and BMSR at the page 0 address; 0xFFFF where a read failed. MDIC after the reads.
struct PhySnapshot
{
    uint16_t identifier1 = 0xFFFF;
    uint16_t identifier2 = 0xFFFF;
    uint16_t control = 0xFFFF;
    uint16_t status = 0xFFFF;
    uint32_t mdi_control = 0;
};

enum class PhyStage : uint8_t
{
    BeforeReset,
    AfterReset,
    SmbusForced,
    PowerCycled,
    SmbusReleased,
    PhySmbusCleared,
    UlpCleared,
    PhyReset,
    SmbusReapplied,
    Started,
};

const char* PhyStageName(PhyStage stage);

struct PhyStageRecord
{
    PhyStage stage = PhyStage::BeforeReset;
    PhySnapshot snapshot;
};

constexpr uint32_t MaximumPhyStages = 12;

enum class ResetStep : uint8_t
{
    Done,
    ResetTimeout,
    PhySilent,
};

// What the last Reset saw, for the boot log; registers are read after the step named.
struct ResetReport
{
    ResetStep step = ResetStep::Done;
    bool software_flag = false;
    bool lan_init_done = false;
    bool ulp_exit_requested = false;
    bool phy_power_cycled = false;
    bool phy_found = false;
    bool address_valid_before = false;
    bool address_valid_after = false;
    bool address_restored = false;
    // I219 with firmware not valid: the host's own ULP exit ran; the PHY's K1 control, ULP_CONFIG1
    // and BM_PORT_GEN_CFG before it changed them, and how many PHY resets the bring-up did.
    bool host_ulp_exit = false;
    uint16_t phy_k1_control = 0xFFFF;
    uint16_t phy_ulp_configuration = 0xFFFF;
    uint16_t phy_port_config = 0xFFFF;
    uint32_t phy_resets = 0;
    uint32_t control = 0;
    uint32_t control_extended = 0;
    uint32_t status = 0;
    uint32_t firmware_semaphore = 0;
    uint32_t extended_configuration = 0;
    uint32_t mdi_control = 0;
    uint32_t phy_power_control = 0;
    // PHY registers before StartPhy changed them; 0xFFFF when a read failed.
    uint16_t phy_control = 0xFFFF;
    uint16_t phy_status = 0xFFFF;
    uint16_t phy_advertisement = 0xFFFF;
    uint16_t phy_gigabit_control = 0xFFFF;
    uint16_t phy_link_partner = 0xFFFF;
    uint16_t phy_gigabit_status = 0xFFFF;
    uint16_t phy_smbus_control = 0xFFFF;
    // I219 after a wake: CV_SMB_CTRL (page 769 register 23, phy_smbus_control before) after its
    // force bit was cleared, and the address whose page select worked; 0 when none did.
    uint16_t phy_smbus_after = 0xFFFF;
    // I219: PHY_CTRL after the reset cleared its power saving (phy_power_control before), and the
    // PHY's OEM bits (page 0 register 25) before and after StartPhy; unread when FEXTNVM leaves
    // them to the hardware.
    uint32_t phy_power_control_after = 0;
    uint16_t phy_oem_bits = 0xFFFF;
    uint16_t phy_oem_bits_after = 0xFFFF;
    uint16_t phy_smbus_address = 0;
    // I219, only when address 2 stayed silent after the wake: registers 0-3 at addresses 1 and 2.
    bool phy_scanned = false;
    uint16_t phy_scan[PhyScanAddresses][PhyScanRegisters] = {{0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF},
                                                             {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}};
    // The address used for page 0 registers.
    uint16_t phy_address = 0;
    // Failed accesses since the reset, also of later calls, one per distinct MDIC value.
    uint32_t mdio_failure_count = 0;
    MdioFailure mdio_failures[MaximumMdioFailures];
    // I219: the PHY after each step of the reset and wake.
    uint32_t stage_count = 0;
    PhyStageRecord stages[MaximumPhyStages];
};

// I219, read when the link comes up; 0xFFFF where a PHY read failed.
struct LinkDetails
{
    uint32_t phy_power_control = 0;
    uint16_t advertisement = 0xFFFF;
    uint16_t gigabit_control = 0xFFFF;
    uint16_t link_partner = 0xFFFF;
    uint16_t gigabit_status = 0xFFFF;
    uint16_t oem_bits = 0xFFFF;
    uint16_t control = 0xFFFF;
    uint16_t status = 0xFFFF;
    uint16_t speed_status = 0xFFFF;
};

// Totals of the statistics registers, which clear when read; they survive resets.
struct Counters
{
    uint64_t good_transmitted = 0;
    uint64_t total_transmitted = 0;
    uint64_t good_received = 0;
    uint64_t total_received = 0;
    uint64_t missed = 0;
    uint64_t no_buffers = 0;
    uint64_t crc_errors = 0;
    uint64_t receive_errors = 0;
};

class Controller
{
public:
    Controller(Storage::ControllerHardware& hardware, Storage::Environment& environment,
               Model model);

    // Masks interrupts and stops both queues; never sleeps.
    void Quiesce();
    // Quiesces and resets the MAC; false when the reset did not finish or an 82574 PHY does not
    // answer. An I219 whose PHY stays silent continues with the PHY's own autonegotiation. Sleeps,
    // so no spinlock may be held.
    bool Reset();
    const ResetReport& LastReset() const;
    // From the receive address registers the NVM load fills, else (82574 only) the EEPROM.
    bool ReadMacAddress(uint8_t (&address)[6]);
    // Programs the address filter, the rings, link and the queue controls; interrupts stay masked.
    void Start(const uint8_t (&address)[6], const RingAddresses& rings);
    void SetReceiveTail(uint32_t tail);
    void SetTransmitTail(uint32_t tail);
    uint32_t TransmitHead();
    void EnableInterrupts();
    void DisableInterrupts();
    // Reads and clears the pending causes.
    uint32_t TakeCauses();
    bool LinkUp();
    bool ReadPhy(uint16_t phy_register, uint16_t* value);
    uint32_t PhyId() const;
    uint32_t ReadRegister(uint32_t offset);
#ifdef FEATHEROS_PROBE
    // For /proc/nicdbg, which bounds the offsets.
    void WriteRegister(uint32_t offset, uint32_t value);
    uint32_t ReadConfig(uint16_t offset);
    // One PHY access at address phy (0: the page 0 address), with the page selected first and page
    // 0 selected after when page is not 0, under the MDIO ownership and retry the driver uses.
    // *mdi_control receives MDIC as the last cycle left it.
    bool DebugPhy(bool write, uint16_t phy, uint16_t page, uint16_t phy_register, uint16_t* value,
                  uint32_t* mdi_control);
#endif
    // The caller serializes this with itself.
    const Counters& AccumulateCounters();
    // I219 without PHY access (unverified): pins the MAC to the speed and duplex STATUS reports
    // while the link is up; false when the link is down or the PHY answers.
    bool ForceResolvedSpeed();
    // I219 with PHY access: restarts autonegotiation unless it is running or the link is up;
    // returns BMSR, 0xFFFF when unreadable.
    uint16_t RestartAutonegotiation(bool* restarted);
    PhySnapshot ReadPhySnapshot();
    LinkDetails ReadLinkDetails();

private:
    bool WaitFor(uint32_t offset, uint32_t mask, uint32_t value, uint32_t timeout_ms);
    bool AcquireMdio();
    void ReleaseMdio();
    bool MdioCycle(uint32_t operation, uint16_t phy, uint16_t phy_register, uint16_t data,
                   uint16_t* value);
    bool PhyAccess(uint32_t operation, uint16_t phy, uint16_t phy_register, uint16_t data,
                   uint16_t* value, bool retry);
    bool SelectHighPageLocked(uint16_t phy, uint16_t page);
    void LeaveHighPageLocked(uint16_t phy);
    PhySnapshot ReadSnapshotLocked();
    void RecordStage(PhyStage stage);
    void ClearPhySmbusForce();
    bool ResetMac();
    bool RecoverMdio();
    void ScanPhyAddresses();
    bool ReadPhyLocked(uint16_t phy_register, uint16_t* value);
    bool WritePhyLocked(uint16_t phy_register, uint16_t value);
    uint16_t ReadPagedLocked(uint16_t phy, uint16_t page, uint16_t phy_register);
    bool WritePagedLocked(uint16_t phy, uint16_t page, uint16_t phy_register, uint16_t value);
    void StartPhy();
    bool ProbePhy();
    bool WakePhy();
    bool ProbePhyFor(uint32_t timeout_ms);
    void ExitUlp();
    bool ResetPhy();
    bool ReapplySmbusRelease();
    void WaitLanInit();
    void RequestUlpExit();
    void SaveAddress();
    void RestoreAddress();
    void Report(ResetStep step);
    bool ReadEepromWord(uint32_t word, uint16_t* value);

    Storage::ControllerHardware& hardware_;
    Storage::Environment& environment_;
    Model model_;
    uint32_t phy_id_ = 0;
    uint32_t mdi_result_ = 0;
    uint16_t phy_address_ = 0;
    bool mdio_lost_ = false;
    bool phy_unreachable_window_ = false;
    bool high_page_timed_out_ = false;
    uint32_t saved_address_low_ = 0;
    uint32_t saved_address_high_ = 0;
    ResetReport report_;
    Counters counters_;
};

} // namespace FeatherOS::Network::E1000e

#endif

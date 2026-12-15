#ifndef FEATHEROS_NETWORK_E1000E_REGISTERS_H
#define FEATHEROS_NETWORK_E1000E_REGISTERS_H

#include <stdint.h>

// Register offsets and bits from Intel's public 82574 and I219 datasheets. Only the legacy
// descriptor formats are used, which both families (and QEMU's e1000e model) still accept.
namespace FeatherOS::Network::E1000e
{

constexpr uint16_t IntelVendorId = 0x8086;
// QEMU's e1000e device.
constexpr uint16_t Device82574L = 0x10D3;
// The T480's I219-LM (docs/hardware.md).
constexpr uint16_t DeviceI219Lm = 0x15D7;

constexpr uint32_t RegisterBar = 0;

constexpr uint32_t Control = 0x0000;
constexpr uint32_t Status = 0x0008;
constexpr uint32_t EepromRead = 0x0014;
constexpr uint32_t ControlExtended = 0x0018;
constexpr uint32_t MdiControl = 0x0020;
// I219 only: FEXTNVM; bit 27 says software configures the PHY's OEM bits.
constexpr uint32_t FutureExtendedNvm = 0x0028;
constexpr uint32_t FutureExtendedNvmSoftwareConfig = 1U << 27;
// Kumeran: the MAC's own window onto the MAC-PHY interconnect, no MDIO needed.
constexpr uint32_t KumeranControl = 0x0034;
// I219 only: FEXTNVM3, which holds how long the MAC waits for the PHY after a power-up.
constexpr uint32_t FutureExtendedNvm3 = 0x003C;
constexpr uint32_t InterruptCause = 0x00C0;
// I219 only: FEXTNVM7; bit 5 keeps the PHY in SMBus mode across PERST#.
constexpr uint32_t FutureExtendedNvm7 = 0x00E4;
constexpr uint32_t FutureExtendedNvm7DisableSmbusPerst = 1U << 5;
constexpr uint32_t InterruptMaskSet = 0x00D0;
constexpr uint32_t InterruptMaskClear = 0x00D8;
constexpr uint32_t ReceiveControl = 0x0100;
constexpr uint32_t TransmitControl = 0x0400;
constexpr uint32_t TransmitIpg = 0x0410;
constexpr uint32_t ExtendedConfigurationControl = 0x0F00;
// I219 only: the MAC's PHY power controls (PHY_CTRL).
constexpr uint32_t PhyPowerControl = 0x0F10;
constexpr uint32_t ReceiveBaseLow = 0x2800;
constexpr uint32_t ReceiveBaseHigh = 0x2804;
constexpr uint32_t ReceiveLength = 0x2808;
constexpr uint32_t ReceiveHead = 0x2810;
constexpr uint32_t ReceiveTail = 0x2818;
constexpr uint32_t ReceiveDescriptorControl = 0x2828;
constexpr uint32_t TransmitBaseLow = 0x3800;
constexpr uint32_t TransmitBaseHigh = 0x3804;
constexpr uint32_t TransmitLength = 0x3808;
constexpr uint32_t TransmitHead = 0x3810;
constexpr uint32_t TransmitTail = 0x3818;
constexpr uint32_t TransmitDescriptorControl = 0x3828;
constexpr uint32_t TransmitArbitration0 = 0x3840;
constexpr uint32_t TransmitArbitration1 = 0x3940;
// Statistics; each clears when read.
constexpr uint32_t CrcErrorCount = 0x4000;
constexpr uint32_t ReceiveErrorCount = 0x400C;
constexpr uint32_t MissedPacketCount = 0x4010;
constexpr uint32_t GoodPacketsReceived = 0x4074;
constexpr uint32_t GoodPacketsTransmitted = 0x4080;
constexpr uint32_t ReceiveNoBuffers = 0x40A0;
constexpr uint32_t TotalPacketsReceived = 0x40D0;
constexpr uint32_t TotalPacketsTransmitted = 0x40D4;
constexpr uint32_t ReceiveChecksumControl = 0x5000;
constexpr uint32_t ReceiveFilterControl = 0x5008;
constexpr uint32_t MulticastTable = 0x5200;
constexpr uint32_t MulticastTableEntries = 128;
constexpr uint32_t ReceiveAddressLow = 0x5400;
constexpr uint32_t ReceiveAddressHigh = 0x5404;
// I219 only: the host-to-ME and firmware semaphore registers.
constexpr uint32_t HostToMe = 0x5B50;
constexpr uint32_t FirmwareSemaphore = 0x5B54;

constexpr uint32_t ControlLinkReset = 1U << 3;
constexpr uint32_t ControlAutoSpeed = 1U << 5;
constexpr uint32_t ControlSetLinkUp = 1U << 6;
constexpr uint32_t ControlForceSpeed = 1U << 11;
constexpr uint32_t ControlForceDuplex = 1U << 12;
constexpr uint32_t ControlFullDuplex = 1U << 0;
constexpr uint32_t ControlSpeedShift = 8;
constexpr uint32_t ControlSpeedMask = 3U << ControlSpeedShift;
// I219 only: drives the PHY's power-good line while the override bit is set.
constexpr uint32_t ControlLanPhyPcOverride = 1U << 16;
constexpr uint32_t ControlLanPhyPcValue = 1U << 17;
constexpr uint32_t ControlReset = 1U << 26;
constexpr uint32_t ControlPhyReset = 1U << 31;

constexpr uint32_t StatusLinkUp = 1U << 1;
// I219 only: the NVM was read into the MAC after a reset.
constexpr uint32_t StatusLanInitDone = 1U << 9;
constexpr uint32_t StatusFullDuplex = 1U << 0;
// 0: 10 Mb/s, 1: 100 Mb/s, 2 or 3: 1000 Mb/s.
constexpr uint32_t StatusSpeedShift = 6;
constexpr uint32_t StatusSpeedMask = 3U << StatusSpeedShift;
// I219 only: set by an internal PHY reset; software clears it by writing 0.
constexpr uint32_t StatusPhyResetAsserted = 1U << 10;

constexpr uint32_t EepromReadStart = 1U << 0;
constexpr uint32_t EepromReadDone = 1U << 1;
constexpr uint32_t EepromReadAddressShift = 2;

// Tells management firmware a driver owns the device.
constexpr uint32_t ControlExtendedDriverLoaded = 1U << 28;
// I219 only: holds the PHY in SMBus mode, where it answers no MDIO cycles.
constexpr uint32_t ControlExtendedForceSmbus = 1U << 11;
// I219 only (unverified): the LANPHYPC power cycle finished.
constexpr uint32_t ControlExtendedPhyPowerCycleDone = 1U << 26;

// I219 only (unverified): FEXTNVM3 bits 27:26 = 10b, a 50 ms PHY configuration wait.
constexpr uint32_t PhyConfigCounterMask = 3U << 26;
constexpr uint32_t PhyConfigCounter50Ms = 2U << 26;

// Kumeran register 7 (K1 configuration), bit 1 enables the K1 power state.
constexpr uint32_t KumeranOffsetShift = 16;
constexpr uint32_t KumeranReadEnable = 1U << 21;
constexpr uint32_t KumeranK1Configuration = 0x7;
constexpr uint16_t KumeranK1Enable = 1U << 1;

// I219 only (unverified): firmware is present, may let the host reset the PHY, and has put the
// PHY into its ultra-low-power state, which the host asks it to leave by clearing HostToMeUlp.
constexpr uint32_t FirmwareValid = 1U << 15;
constexpr uint32_t FirmwarePhyResetAllowed = 1U << 6;
constexpr uint32_t FirmwareUlpConfigured = 1U << 10;
constexpr uint32_t HostToMeUlp = 1U << 11;

constexpr uint32_t MdiRegisterShift = 16;
constexpr uint32_t MdiPhyShift = 21;
constexpr uint32_t MdiOpWrite = 1U << 26;
constexpr uint32_t MdiOpRead = 2U << 26;
constexpr uint32_t MdiReady = 1U << 28;
constexpr uint32_t MdiError = 1U << 30;

// I219 only: the software half of the MDIO semaphore shared with the management engine.
constexpr uint32_t ExtendedConfigurationSoftwareFlag = 1U << 5;

constexpr uint32_t CauseLinkStatus = 1U << 2;
constexpr uint32_t CauseReceiveMinimum = 1U << 4;
constexpr uint32_t CauseReceiveOverrun = 1U << 6;
constexpr uint32_t CauseReceiveTimer = 1U << 7;
constexpr uint32_t ReceiveCauses =
    CauseLinkStatus | CauseReceiveMinimum | CauseReceiveOverrun | CauseReceiveTimer;

constexpr uint32_t ReceiveEnable = 1U << 1;
constexpr uint32_t ReceiveMulticastPromiscuous = 1U << 4;
constexpr uint32_t ReceiveBroadcastAccept = 1U << 15;
constexpr uint32_t ReceiveStripCrc = 1U << 26;
// RCTL.BSIZE 00 without BSEX: 2048-byte buffers.
constexpr uint32_t ReceiveBufferSize2048 = 0;
// RFCTL.EXSTEN selects the extended descriptor format, which this driver does not use.
constexpr uint32_t ReceiveFilterExtendedStatus = 1U << 15;

constexpr uint32_t TransmitEnable = 1U << 1;
constexpr uint32_t TransmitPadShort = 1U << 3;
constexpr uint32_t TransmitCollisionThreshold = 0x0FU << 4;
constexpr uint32_t TransmitCollisionDistance = 0x3FU << 12;
// IPGT 8, IPGR1 8, IPGR2 7: the datasheet's values for copper.
// TXDCTL: WTHRESH 1, bit 22 (datasheet: set to 1) and GRAN (descriptor units).
constexpr uint32_t TransmitDescriptorRequired = (1U << 16) | (1U << 22) | (1U << 24);
// TARC0 bits 23, 24, 26, 27 and TARC1 bits 24, 26, 28, 30: the I219/ICH datasheet values
// (unverified on hardware); bit 28 of TARC1 pairs with TCTL.MULR clear.
constexpr uint32_t TransmitArbitration0Required = (1U << 23) | (1U << 24) | (1U << 26) | (1U << 27);
constexpr uint32_t TransmitArbitration1Required = (1U << 24) | (1U << 26) | (1U << 28) | (1U << 30);
constexpr uint32_t TransmitControlRetransmitLateCollision = 1U << 24;
constexpr uint32_t TransmitIpgCopper = 8U | (8U << 10) | (7U << 20);

constexpr uint32_t ReceiveAddressValid = 1U << 31;

// I219 only: low power link up in D0 and other states, and gigabit disables.
constexpr uint32_t PhyPowerSavingBits = (1U << 1) | (1U << 2) | (1U << 3) | (1U << 6);

constexpr uint16_t PhyBasicControl = 0;
constexpr uint16_t PhyBasicStatus = 1;
constexpr uint16_t PhyIdentifier1 = 2;
constexpr uint16_t PhyIdentifier2 = 3;
constexpr uint16_t PhyAdvertisement = 4;
constexpr uint16_t PhyLinkPartner = 5;
constexpr uint16_t PhyGigabitControl = 9;
constexpr uint16_t PhyGigabitStatus = 10;
// I219 (unverified): page 0 register 26 reports the resolved speed and duplex.
constexpr uint16_t PhySpeedStatus = 26;
// I219 (unverified): page 0 register 26, the PHY's own link, speed and autonegotiation status.
// I219 (unverified): register 31 selects the page as page << 5; pages from 768 up answer at
// PHY address 1.
constexpr uint16_t PhyPageSelect = 31;
constexpr uint16_t PhyPageShift = 5;
constexpr uint16_t PhyHighPagesStart = 768;
// I219 (unverified): page 769 register 23 bit 0 holds the PHY in SMBus mode; page 779 register
// 16 is the ultra-low-power configuration.
constexpr uint16_t PhyPortControlPage = 769;
constexpr uint16_t PhySmbusControl = 23;
constexpr uint16_t PhySmbusForce = 1U << 0;
// I219 (unverified): the PHY's copy of the PHY_CTRL power-saving choices.
// I219 (unverified): page 0 register 25 at the page-0 address; PHY_CTRL bits 1 and 6 (D0 low
// power link up, gigabit disable) say whether the OEM bits keep their low-power settings.
constexpr uint16_t PhyOemBits = 25;
constexpr uint32_t PhyPowerD0LowPowerLinkUp = 1U << 1;
constexpr uint32_t PhyPowerGigabitDisable = 1U << 6;
constexpr uint16_t PhyOemLowPowerLinkUp = 1U << 2;
constexpr uint16_t PhyOemGigabitDisable = 1U << 6;
constexpr uint16_t PhyOemRestartAutonegotiation = 1U << 10;
// I219 (unverified), at the high-pages address: the host wakeup bit in BM_PORT_GEN_CFG, K1 enable
// in HV_PM_CTRL, and ULP_CONFIG1, whose listed bits keep the PHY in ULP and START commits it.
constexpr uint16_t PhyPortGeneralConfig = 17;
constexpr uint16_t PhyPortHostWakeup = 1U << 4;
constexpr uint16_t PhyPowerManagementPage = 770;
constexpr uint16_t PhyPowerManagementControl = 17;
constexpr uint16_t PhyK1Enable = 1U << 14;
constexpr uint16_t PhyUlpPage = 779;
constexpr uint16_t PhyUlpConfiguration = 16;
constexpr uint16_t PhyUlpEnableBits = 0x1D74;
constexpr uint16_t PhyUlpStart = 1U << 0;

constexpr uint16_t PhyControlRestartAutonegotiation = 1U << 9;
constexpr uint16_t PhyControlIsolate = 1U << 10;
constexpr uint16_t PhyControlPowerDown = 1U << 11;
constexpr uint16_t PhyControlAutonegotiation = 1U << 12;
constexpr uint16_t PhyControlLoopback = 1U << 14;
constexpr uint16_t PhyStatusLink = 1U << 2;
constexpr uint16_t PhyStatusAutonegotiationDone = 1U << 5;
// Selector 802.3, 10/100 half and full duplex, and both pause bits: 0x0de1, as under Linux.
constexpr uint16_t PhyAdvertiseAll = 0x0001 | (0xFU << 5) | (3U << 10);
// 1000 full duplex only: 1000 half is not supported, and Linux advertised only this here.
constexpr uint16_t PhyGigabitAdvertiseAll = 1U << 9;
constexpr uint16_t PhyGigabitAdvertiseHalf = 1U << 8;

struct ReceiveDescriptor
{
    uint64_t address;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
};
static_assert(sizeof(ReceiveDescriptor) == 16);

struct TransmitDescriptor
{
    uint64_t address;
    uint16_t length;
    uint8_t checksum_offset;
    uint8_t command;
    uint8_t status;
    uint8_t checksum_start;
    uint16_t special;
};
static_assert(sizeof(TransmitDescriptor) == 16);

constexpr uint8_t DescriptorDone = 1U << 0;
constexpr uint8_t ReceiveEndOfPacket = 1U << 1;
// CE, SE, SEQ, CXE and RXE: the frame itself is broken. The checksum bits (TCPE, IPE) are left
// out; the stack checks every checksum itself.
constexpr uint8_t ReceiveFrameErrors = 0x97;
constexpr uint8_t TransmitEndOfPacket = 1U << 0;
constexpr uint8_t TransmitInsertCrc = 1U << 1;
constexpr uint8_t TransmitReportStatus = 1U << 3;

} // namespace FeatherOS::Network::E1000e

#endif

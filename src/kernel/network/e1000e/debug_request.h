#ifndef FEATHEROS_NETWORK_E1000E_DEBUG_REQUEST_H
#define FEATHEROS_NETWORK_E1000E_DEBUG_REQUEST_H

#include <stddef.h>
#include <stdint.h>

// The requests /proc/nicdbg takes, one per write, numbers decimal or 0x hex:
//   stats                              counters
//   mac <offset> [value]               read or write a MAC register
//   phy <page> <reg> [value]           read or write a PHY register at the driver's address
//   phyat <addr> <page> <reg> [value]  the same at PHY address 1 or 2
//   cfg <offset>                       read a PCI configuration dword
//   reinit                             reset the device and rerun the PHY bring-up
namespace FeatherOS::Network::E1000e
{

// The register BAR of the 82574 and the I219 is 128 KiB.
constexpr uint32_t DebugRegisterLimit = 0x20000;
constexpr uint32_t DebugConfigLimit = 0x1000;
// Page numbers are written shifted by 5 into the 16-bit page select register.
constexpr uint32_t DebugPageLimit = 0x800;
constexpr uint32_t DebugRequestLimit = 128;

enum class DebugOperation : uint8_t
{
    Stats,
    ReadMac,
    WriteMac,
    ReadPhy,
    WritePhy,
    ReadConfig,
    Reinit,
};

struct DebugRequest
{
    DebugOperation operation = DebugOperation::Stats;
    uint32_t offset = 0;
    uint32_t value = 0;
    // 0: the driver's page 0 address.
    uint16_t phy_address = 0;
    uint16_t page = 0;
    uint16_t phy_register = 0;
};

// false for an unknown word, a missing or extra argument, an offset out of range or unaligned, or a
// value too wide. A trailing newline is allowed.
bool ParseDebugRequest(const char* text, size_t length, DebugRequest* request);

} // namespace FeatherOS::Network::E1000e

#endif

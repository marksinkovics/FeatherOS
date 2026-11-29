#ifndef FEATHEROS_FIRMWARE_FW_CFG_H
#define FEATHEROS_FIRMWARE_FW_CFG_H

#include "kernel/memory/dma.h"

#include <stdint.h>

// QEMU's firmware configuration device (hw/nvram/fw_cfg.c).
namespace FeatherOS::Firmware
{

// The register offsets of the MMIO form and its size. The selector is one 16-bit and the DMA
// address one 64-bit write, both big-endian; the data register is read one byte at a time.
constexpr uint64_t RegisterData = 0;
constexpr uint64_t RegisterSelector = 8;
constexpr uint64_t RegisterDma = 16;
constexpr uint64_t RegisterBlockSize = 0x18;

constexpr uint16_t KeySignature = 0;
constexpr uint16_t KeyFeatures = 1;
constexpr uint16_t KeyDirectory = 0x19;

constexpr uint32_t MaxFiles = 1024;
constexpr uint16_t FirstFileSelector = 0x20;
constexpr uint32_t FileNameSize = 56;
constexpr uint32_t PollLimit = 1'000'000;
// The descriptor's size and where the payload starts in the staging page.
constexpr uint64_t StagingPayload = 64;

class FwCfgPort
{
public:
    // Selecting a key restarts the data register at its first byte.
    virtual void Select(uint16_t key) = 0;
    virtual uint8_t ReadByte() = 0;
    // One 64-bit write of the descriptor's physical address; it starts the transfer, which QEMU
    // completes before the write returns. The register does not exist without the DMA feature.
    virtual void StartDma(uint64_t descriptor_physical) = 0;

protected:
    FwCfgPort() = default;
    ~FwCfgPort() = default;
    FwCfgPort(const FwCfgPort&) = default;
    FwCfgPort& operator=(const FwCfgPort&) = default;
};

enum class FwCfgStatus : uint8_t
{
    Ok,
    NoDevice,
    NoDma,
    NotFound,
    Refused,
    TimedOut,
};

struct FwCfgFile
{
    uint32_t size;
    uint16_t selector;
};

class FwCfg
{
public:
    explicit FwCfg(FwCfgPort& port);
    // Find and Write refuse until it has returned Ok.
    FwCfgStatus Probe();
    FwCfgStatus Find(const char* name, FwCfgFile* file);
    // One DMA write of length bytes at offset 0. The staging buffer holds the payload at
    // StagingPayload; Write stores the descriptor at its start. After TimedOut the device may
    // still read the buffer: never free it.
    FwCfgStatus Write(const FwCfgFile& file, const Memory::Dma::Buffer& staging, uint32_t length);

private:
    FwCfgPort& port_;
    bool ready_ = false;
};

} // namespace FeatherOS::Firmware

#endif

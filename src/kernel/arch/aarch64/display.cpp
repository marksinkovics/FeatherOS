#include "kernel/arch/display.h"

#include "kernel/arch/aarch64/device_tree.h"
#include "kernel/display/ramfb.h"
#include "kernel/display/virtio_gpu_pci.h"
#include "kernel/firmware/fw_cfg.h"
#include "kernel/memory/device_memory.h"

#include <new>

namespace FeatherOS::Arch::Display
{
namespace
{

constexpr char FwCfgCompatible[] = "qemu,fw-cfg-mmio";
constexpr char RamfbFile[] = "etc/ramfb";

// Each access is one aligned load or store of the register's width: the device is mapped
// Device-nGnRnE and QEMU's MMIO region takes no other size. The selector and the DMA address are
// big-endian registers.
class MmioFwCfgPort final : public Firmware::FwCfgPort
{
public:
    explicit MmioFwCfgPort(uintptr_t base) : base_(base) {}

    void Select(uint16_t key) override
    {
        *reinterpret_cast<volatile uint16_t*>(base_ + Firmware::RegisterSelector) =
            __builtin_bswap16(key);
    }

    uint8_t ReadByte() override
    {
        return *reinterpret_cast<volatile uint8_t*>(base_ + Firmware::RegisterData);
    }

    void StartDma(uint64_t descriptor_physical) override
    {
        *reinterpret_cast<volatile uint64_t*>(base_ + Firmware::RegisterDma) =
            __builtin_bswap64(descriptor_physical);
    }

private:
    uintptr_t base_;
};

struct Found
{
    MmioFwCfgPort port;
    Firmware::FwCfg fw_cfg;
    Firmware::FwCfgFile file;
    alignas(FeatherOS::Display::Ramfb) uint8_t ramfb[sizeof(FeatherOS::Display::Ramfb)];

    explicit Found(uintptr_t base) : port(base), fw_cfg(port), file{} {}
};

// No heap and no static constructors in the kernel: the objects are built in place, once.
alignas(Found) uint8_t found_storage[sizeof(Found)];
bool searched = false;

} // namespace

FeatherOS::Display::Backend* FindBackend(const void* platform_data,
                                         FeatherOS::Display::FrameSource& frames)
{
    if (searched)
    {
        return nullptr;
    }
    searched = true;

    if (FeatherOS::Display::Backend* gpu = FeatherOS::Display::FindVirtioGpu(platform_data, frames))
    {
        return gpu;
    }

    AArch64::DeviceTree::Range range;
    if (!AArch64::DeviceTree::FindRange(platform_data, FwCfgCompatible, &range) ||
        range.size < Firmware::RegisterBlockSize)
    {
        return nullptr;
    }
    const uintptr_t base = Memory::MapDevice(range.base, Firmware::RegisterBlockSize);
    if (base == 0)
    {
        return nullptr;
    }

    auto* found = new (found_storage) Found(base);
    if (found->fw_cfg.Probe() != Firmware::FwCfgStatus::Ok ||
        found->fw_cfg.Find(RamfbFile, &found->file) != Firmware::FwCfgStatus::Ok ||
        found->file.size != FeatherOS::Display::Ramfb::ConfigSize)
    {
        return nullptr;
    }
    return new (found->ramfb) FeatherOS::Display::Ramfb(found->fw_cfg, found->file, frames);
}

} // namespace FeatherOS::Arch::Display

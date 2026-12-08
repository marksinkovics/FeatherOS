#include "kernel/display/ramfb.h"

#include "kernel/memory/page_allocator.h"

namespace FeatherOS::Display
{
namespace
{

// DRM_FORMAT_XRGB8888: the bytes in memory are B, G, R, X.
constexpr uint32_t FourccXrgb8888 = 0x34325258;
constexpr uint32_t BytesPerPixel = 4;

void StoreBigEndian32(volatile uint8_t* destination, uint32_t value)
{
    for (int index = 0; index < 4; ++index)
    {
        destination[index] = static_cast<uint8_t>(value >> (24 - 8 * index));
    }
}

void StoreBigEndian64(volatile uint8_t* destination, uint64_t value)
{
    for (int index = 0; index < 8; ++index)
    {
        destination[index] = static_cast<uint8_t>(value >> (56 - 8 * index));
    }
}

// The bytes of the screen, or 0 for a size QEMU would ignore. A stride and a height whose product
// does not fit 32 bits are refused too, as the product is what the back buffer is sized by.
uint64_t ScreenBytes(Size size)
{
    if (size.width < Ramfb::MinWidth || size.width > Ramfb::MaxWidth ||
        size.height < Ramfb::MinHeight || size.height > Ramfb::MaxHeight)
    {
        return 0;
    }
    const uint64_t stride = static_cast<uint64_t>(size.width) * BytesPerPixel;
    const uint64_t bytes = stride * size.height;
    return bytes <= UINT32_MAX ? bytes : 0;
}

// Eight-byte stores over every page of the run, so nothing a previous owner left is shown.
void Zero(const Memory::Dma::Buffer& buffer)
{
    const uint64_t words = (buffer.size + Memory::PageSize - 1) / Memory::PageSize *
                           (Memory::PageSize / sizeof(uint64_t));
    auto* cursor = reinterpret_cast<volatile uint64_t*>(buffer.address);
    for (uint64_t index = 0; index < words; ++index)
    {
        cursor[index] = 0;
    }
}

} // namespace

Ramfb::Ramfb(Firmware::FwCfg& fw_cfg, const Firmware::FwCfgFile& file, FrameSource& frames)
    : fw_cfg_(fw_cfg), file_(file), frames_(frames)
{
}

const char* Ramfb::Name() const
{
    return "ramfb";
}

uint64_t Ramfb::BackBufferBytes(Size size) const
{
    if (locked_ || file_.size != ConfigSize)
    {
        return 0;
    }
    return ScreenBytes(size);
}

Refusal Ramfb::SetMode(Size size, Screen* screen)
{
    if (screen == nullptr || locked_)
    {
        return Refusal::Device;
    }
    if (file_.size != ConfigSize)
    {
        return Refusal::Device;
    }
    const uint64_t bytes = ScreenBytes(size);
    if (bytes == 0)
    {
        return Refusal::Size;
    }
    const uint32_t stride = size.width * BytesPerPixel;

    Memory::Dma::Buffer pixels;
    if (!frames_.Allocate(bytes, &pixels))
    {
        return Refusal::NoMemory;
    }
    Memory::Dma::Buffer staging;
    if (!frames_.Allocate(Memory::PageSize, &staging))
    {
        frames_.Free(pixels);
        return Refusal::NoMemory;
    }

    Zero(pixels);
    volatile uint8_t* payload = staging.address + Firmware::StagingPayload;
    StoreBigEndian64(payload, pixels.physical);
    StoreBigEndian32(payload + 8, FourccXrgb8888);
    StoreBigEndian32(payload + 12, 0);
    StoreBigEndian32(payload + 16, size.width);
    StoreBigEndian32(payload + 20, size.height);
    StoreBigEndian32(payload + 24, stride);

    const Firmware::FwCfgStatus status = fw_cfg_.Write(file_, staging, ConfigSize);
    if (status == Firmware::FwCfgStatus::TimedOut)
    {
        locked_ = true;
        return Refusal::Device;
    }
    frames_.Free(staging);
    if (status != Firmware::FwCfgStatus::Ok)
    {
        frames_.Free(pixels);
        return Refusal::Device;
    }
    locked_ = true;
    *screen = {const_cast<uint8_t*>(pixels.address), size.width, size.height, stride,
               PixelFormat{BytesPerPixel, 8, 16, 8, 8, 8, 0}};
    return Refusal::None;
}

} // namespace FeatherOS::Display

#include "kernel/display/virtio_gpu.h"

#include "kernel/memory/page_allocator.h"

namespace FeatherOS::Display
{
namespace
{

namespace Protocol = VirtioGpuProtocol;

constexpr uint32_t BytesPerPixel = 4;
constexpr Size StandardModes[] = {{1920, 1080}, {1600, 900}, {1366, 768}, {1280, 720},
                                  {1024, 768},  {800, 600},  {640, 480}};

uint64_t ScreenBytes(Size size)
{
    if (size.width < VirtioGpu::MinDimension || size.width > VirtioGpu::MaxDimension ||
        size.height < VirtioGpu::MinDimension || size.height > VirtioGpu::MaxDimension)
    {
        return 0;
    }
    const uint64_t bytes = static_cast<uint64_t>(size.width) * BytesPerPixel * size.height;
    return bytes <= VirtioGpu::MaxScreenBytes ? bytes : 0;
}

void Zero(const Memory::Dma::Buffer& buffer, uint64_t bytes)
{
    const uint64_t words = (bytes + sizeof(uint64_t) - 1) / sizeof(uint64_t);
    auto* cursor = reinterpret_cast<volatile uint64_t*>(buffer.address);
    for (uint64_t index = 0; index < words; ++index)
    {
        cursor[index] = 0;
    }
}

} // namespace

VirtioGpu::VirtioGpu(CommandChannel& channel, FrameSource& frames)
    : channel_(channel), frames_(frames)
{
}

bool VirtioGpu::Command(uint32_t request_bytes, uint32_t expected_response)
{
    return channel_.Execute(request_, request_bytes, response_, sizeof(response_)) &&
           Protocol::ResponseType(response_) == expected_response;
}

void VirtioGpu::AddMode(Size size)
{
    if (mode_count_ == MaxModes || ScreenBytes(size) == 0)
    {
        return;
    }
    for (uint32_t index = 0; index < mode_count_; ++index)
    {
        if (modes_[index].width == size.width && modes_[index].height == size.height)
        {
            return;
        }
    }
    modes_[mode_count_++] = size;
}

bool VirtioGpu::Probe()
{
    if (channel_.ScanoutCount() == 0 || !channel_.Healthy())
    {
        return false;
    }
    const uint32_t bytes = Protocol::EncodeGetDisplayInfo(request_);
    if (!Command(bytes, Protocol::ResponseOkDisplayInfo))
    {
        return false;
    }
    mode_count_ = 0;
    Size preferred{};
    if (Protocol::ParseDisplayInfo(response_, 0, &preferred))
    {
        preferred_ = preferred;
        AddMode(preferred);
    }
    for (const Size& size : StandardModes)
    {
        AddMode(size);
    }
    return mode_count_ != 0;
}

const char* VirtioGpu::Name() const
{
    return "virtio-gpu";
}

uint64_t VirtioGpu::BackBufferBytes(Size size) const
{
    return channel_.Healthy() ? ScreenBytes(size) : 0;
}

uint64_t VirtioGpu::MaxBackBufferBytes() const
{
    uint64_t largest = 0;
    for (uint32_t index = 0; index < mode_count_; ++index)
    {
        const uint64_t bytes = ScreenBytes(modes_[index]);
        largest = bytes > largest ? bytes : largest;
    }
    return largest;
}

uint32_t VirtioGpu::ModeCount() const
{
    return mode_count_;
}

bool VirtioGpu::ModeAt(uint32_t index, Size* size) const
{
    if (index >= mode_count_ || size == nullptr)
    {
        return false;
    }
    *size = modes_[index];
    return true;
}

bool VirtioGpu::CanChangeMode() const
{
    return true;
}

bool VirtioGpu::PollPreferredMode(Size* size)
{
    if (size == nullptr || !channel_.Healthy())
    {
        return false;
    }
    const uint32_t bytes = Protocol::EncodeGetDisplayInfo(request_);
    Size preferred{};
    if (!Command(bytes, Protocol::ResponseOkDisplayInfo) ||
        !Protocol::ParseDisplayInfo(response_, 0, &preferred) ||
        (preferred.width == preferred_.width && preferred.height == preferred_.height))
    {
        return false;
    }
    preferred_ = preferred;
    const uint64_t needed = ScreenBytes(preferred);
    if (needed == 0 || needed > backing_bytes_)
    {
        return false;
    }
    AddMode(preferred);
    *size = preferred;
    return true;
}

void VirtioGpu::AcceptHostSize()
{
    if (!channel_.Healthy())
    {
        return;
    }
    const uint32_t bytes = Protocol::EncodeGetDisplayInfo(request_);
    Size preferred{};
    if (Command(bytes, Protocol::ResponseOkDisplayInfo) &&
        Protocol::ParseDisplayInfo(response_, 0, &preferred))
    {
        preferred_ = preferred;
    }
}

void VirtioGpu::Release(uint32_t resource)
{
    const uint32_t bytes = Protocol::EncodeUnref(request_, resource);
    Command(bytes, Protocol::ResponseOkNoData);
}

Refusal VirtioGpu::SetMode(Size size, Screen* screen)
{
    if (screen == nullptr || !channel_.Healthy())
    {
        return Refusal::Device;
    }
    const uint64_t bytes = ScreenBytes(size);
    if (bytes == 0 || (backing_bytes_ != 0 && bytes > backing_bytes_))
    {
        return Refusal::Size;
    }
    if (backing_bytes_ == 0)
    {
        const uint64_t largest = MaxBackBufferBytes();
        const uint64_t wanted = bytes > largest ? bytes : largest;
        if (!frames_.Allocate(wanted, &backing_))
        {
            return Refusal::NoMemory;
        }
        backing_bytes_ = wanted;
    }
    Zero(backing_, bytes);
    const uint32_t resource = resource_ == 1 ? 2 : 1;
    const uint32_t stride = size.width * BytesPerPixel;

    uint32_t length = Protocol::EncodeCreate2d(request_, resource, size.width, size.height);
    if (!Command(length, Protocol::ResponseOkNoData))
    {
        return Refusal::Device;
    }
    length = Protocol::EncodeAttachBacking(request_, resource, backing_.physical,
                                           static_cast<uint32_t>(bytes));
    bool shown = Command(length, Protocol::ResponseOkNoData);
    if (shown)
    {
        length = Protocol::EncodeSetScanout(request_, 0, resource, {0, 0, size.width, size.height});
        shown = Command(length, Protocol::ResponseOkNoData);
    }
    if (!shown)
    {
        Release(resource);
        return Refusal::Device;
    }
    const uint32_t old_resource = resource_;
    resource_ = resource;
    size_ = size;
    if (old_resource != 0)
    {
        Release(old_resource);
    }
    *screen = {const_cast<uint8_t*>(backing_.address), size.width, size.height, stride,
               PixelFormat{BytesPerPixel, 8, 16, 8, 8, 8, 0}};
    return Refusal::None;
}

void VirtioGpu::Present(const Rect& rect)
{
    if (resource_ == 0 || rect.x >= size_.width || rect.y >= size_.height || rect.width == 0 ||
        rect.height == 0 || !channel_.Healthy())
    {
        return;
    }
    Rect clipped = rect;
    if (clipped.width > size_.width - clipped.x)
    {
        clipped.width = size_.width - clipped.x;
    }
    if (clipped.height > size_.height - clipped.y)
    {
        clipped.height = size_.height - clipped.y;
    }
    const uint64_t offset = static_cast<uint64_t>(clipped.y) * size_.width * BytesPerPixel +
                            static_cast<uint64_t>(clipped.x) * BytesPerPixel;
    uint32_t length = Protocol::EncodeTransfer(request_, resource_, clipped, offset);
    if (Command(length, Protocol::ResponseOkNoData))
    {
        length = Protocol::EncodeFlush(request_, resource_, clipped);
        Command(length, Protocol::ResponseOkNoData);
    }
}

} // namespace FeatherOS::Display

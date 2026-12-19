#include "kernel/display/virtio_gpu_protocol.h"

namespace FeatherOS::Display::VirtioGpuProtocol
{
namespace
{

void Put32(uint8_t* out, uint32_t offset, uint32_t value)
{
    for (uint32_t byte = 0; byte < 4; ++byte)
    {
        out[offset + byte] = static_cast<uint8_t>(value >> (8 * byte));
    }
}

void Put64(uint8_t* out, uint32_t offset, uint64_t value)
{
    Put32(out, offset, static_cast<uint32_t>(value));
    Put32(out, offset + 4, static_cast<uint32_t>(value >> 32));
}

uint32_t Get32(const uint8_t* in, uint32_t offset)
{
    uint32_t value = 0;
    for (uint32_t byte = 0; byte < 4; ++byte)
    {
        value |= static_cast<uint32_t>(in[offset + byte]) << (8 * byte);
    }
    return value;
}

// Zeroed, so flags, fence, context and padding are all 0.
uint32_t Begin(uint8_t* out, uint32_t command, uint32_t bytes)
{
    for (uint32_t index = 0; index < bytes; ++index)
    {
        out[index] = 0;
    }
    Put32(out, 0, command);
    return bytes;
}

void PutRect(uint8_t* out, uint32_t offset, const Rect& rect)
{
    Put32(out, offset, rect.x);
    Put32(out, offset + 4, rect.y);
    Put32(out, offset + 8, rect.width);
    Put32(out, offset + 12, rect.height);
}

} // namespace

uint32_t EncodeGetDisplayInfo(uint8_t* out)
{
    return Begin(out, CommandGetDisplayInfo, HeaderBytes);
}

uint32_t EncodeCreate2d(uint8_t* out, uint32_t resource, uint32_t width, uint32_t height)
{
    const uint32_t bytes = Begin(out, CommandResourceCreate2d, HeaderBytes + 16);
    Put32(out, HeaderBytes, resource);
    Put32(out, HeaderBytes + 4, FormatB8G8R8X8);
    Put32(out, HeaderBytes + 8, width);
    Put32(out, HeaderBytes + 12, height);
    return bytes;
}

uint32_t EncodeUnref(uint8_t* out, uint32_t resource)
{
    const uint32_t bytes = Begin(out, CommandResourceUnref, HeaderBytes + 8);
    Put32(out, HeaderBytes, resource);
    return bytes;
}

uint32_t EncodeAttachBacking(uint8_t* out, uint32_t resource, uint64_t physical, uint32_t bytes)
{
    const uint32_t length = Begin(out, CommandResourceAttachBacking, HeaderBytes + 8 + 16);
    Put32(out, HeaderBytes, resource);
    Put32(out, HeaderBytes + 4, 1);
    Put64(out, HeaderBytes + 8, physical);
    Put32(out, HeaderBytes + 16, bytes);
    return length;
}

uint32_t EncodeSetScanout(uint8_t* out, uint32_t scanout, uint32_t resource, const Rect& rect)
{
    const uint32_t bytes = Begin(out, CommandSetScanout, HeaderBytes + 24);
    PutRect(out, HeaderBytes, rect);
    Put32(out, HeaderBytes + 16, scanout);
    Put32(out, HeaderBytes + 20, resource);
    return bytes;
}

uint32_t EncodeTransfer(uint8_t* out, uint32_t resource, const Rect& rect, uint64_t offset)
{
    const uint32_t bytes = Begin(out, CommandTransferToHost2d, HeaderBytes + 32);
    PutRect(out, HeaderBytes, rect);
    Put64(out, HeaderBytes + 16, offset);
    Put32(out, HeaderBytes + 24, resource);
    return bytes;
}

uint32_t EncodeFlush(uint8_t* out, uint32_t resource, const Rect& rect)
{
    const uint32_t bytes = Begin(out, CommandResourceFlush, HeaderBytes + 24);
    PutRect(out, HeaderBytes, rect);
    Put32(out, HeaderBytes + 16, resource);
    return bytes;
}

uint32_t ResponseType(const uint8_t* response)
{
    return Get32(response, 0);
}

bool ParseDisplayInfo(const uint8_t* response, uint32_t scanout, Size* size)
{
    if (scanout >= MaximumScanouts || ResponseType(response) != ResponseOkDisplayInfo)
    {
        return false;
    }
    const uint32_t entry = HeaderBytes + scanout * 24;
    const uint32_t width = Get32(response, entry + 8);
    const uint32_t height = Get32(response, entry + 12);
    if (Get32(response, entry + 16) == 0 || width == 0 || height == 0)
    {
        return false;
    }
    *size = {width, height};
    return true;
}

} // namespace FeatherOS::Display::VirtioGpuProtocol

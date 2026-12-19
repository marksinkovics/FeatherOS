#ifndef FEATHEROS_DISPLAY_VIRTIO_GPU_PROTOCOL_H
#define FEATHEROS_DISPLAY_VIRTIO_GPU_PROTOCOL_H

#include "kernel/display/backend.h"

#include <stdint.h>

// The 2D subset of the virtio-gpu control queue, little-endian whatever the CPU. Each Encode
// writes one request into out, which must hold MaximumRequestBytes, and returns its length.
namespace FeatherOS::Display::VirtioGpuProtocol
{

constexpr uint32_t HeaderBytes = 24;
constexpr uint32_t MaximumRequestBytes = 64;
constexpr uint32_t MaximumScanouts = 16;
constexpr uint32_t DisplayInfoBytes = HeaderBytes + MaximumScanouts * 24;

constexpr uint32_t CommandGetDisplayInfo = 0x0100;
constexpr uint32_t CommandResourceCreate2d = 0x0101;
constexpr uint32_t CommandResourceUnref = 0x0102;
constexpr uint32_t CommandSetScanout = 0x0103;
constexpr uint32_t CommandResourceFlush = 0x0104;
constexpr uint32_t CommandTransferToHost2d = 0x0105;
constexpr uint32_t CommandResourceAttachBacking = 0x0106;
constexpr uint32_t ResponseOkNoData = 0x1100;
constexpr uint32_t ResponseOkDisplayInfo = 0x1101;

// Bytes B, G, R, X in memory: a 32-bit 0x00RRGGBB.
constexpr uint32_t FormatB8G8R8X8 = 2;

uint32_t EncodeGetDisplayInfo(uint8_t* out);
uint32_t EncodeCreate2d(uint8_t* out, uint32_t resource, uint32_t width, uint32_t height);
uint32_t EncodeUnref(uint8_t* out, uint32_t resource);
// One backing entry: a physically contiguous run.
uint32_t EncodeAttachBacking(uint8_t* out, uint32_t resource, uint64_t physical, uint32_t bytes);
uint32_t EncodeSetScanout(uint8_t* out, uint32_t scanout, uint32_t resource, const Rect& rect);
uint32_t EncodeTransfer(uint8_t* out, uint32_t resource, const Rect& rect, uint64_t offset);
uint32_t EncodeFlush(uint8_t* out, uint32_t resource, const Rect& rect);

uint32_t ResponseType(const uint8_t* response);
// The enabled scanout's size from an OK_DISPLAY_INFO response; false when it is not one, or the
// scanout is disabled or empty.
bool ParseDisplayInfo(const uint8_t* response, uint32_t scanout, Size* size);

} // namespace FeatherOS::Display::VirtioGpuProtocol

#endif

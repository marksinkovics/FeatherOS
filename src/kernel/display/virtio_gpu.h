#ifndef FEATHEROS_DISPLAY_VIRTIO_GPU_H
#define FEATHEROS_DISPLAY_VIRTIO_GPU_H

#include "kernel/display/backend.h"
#include "kernel/display/virtio_gpu_protocol.h"
#include "kernel/memory/dma.h"

#include <stdint.h>

namespace FeatherOS::Display
{

// One request out and its response back, in the device's byte order. Implementations may not
// allocate or take a lock: Present runs in panic.
class CommandChannel
{
public:
    // False when the device did not answer in time.
    virtual bool Execute(const uint8_t* request, uint32_t request_bytes, uint8_t* response,
                         uint32_t response_bytes) = 0;
    // False after an Execute that timed out: the device may still own the buffers it was given.
    virtual bool Healthy() const = 0;
    virtual uint32_t ScanoutCount() const = 0;

protected:
    CommandChannel() = default;
    ~CommandChannel() = default;
    CommandChannel(const CommandChannel&) = default;
    CommandChannel& operator=(const CommandChannel&) = default;
};

// A 2D virtio-gpu on scanout 0. Each mode is a new resource over one backing allocated at the
// first SetMode for the largest mode, so a later change cannot fail for memory; the old resource
// goes once the new scanout shows.
class VirtioGpu final : public Backend
{
public:
    static constexpr uint32_t MinDimension = 16;
    static constexpr uint32_t MaxDimension = 16000;
    // QEMU refuses resources beyond its 256 MiB of host memory, and two exist during a change.
    static constexpr uint64_t MaxScreenBytes = 96ULL << 20;
    static constexpr uint32_t MaxModes = 12;

    VirtioGpu(CommandChannel& channel, FrameSource& frames);

    // Asks for the display info; false when the device has no scanout or does not answer.
    bool Probe();

    const char* Name() const override;
    uint64_t BackBufferBytes(Size size) const override;
    uint64_t MaxBackBufferBytes() const override;
    Refusal SetMode(Size size, Screen* screen) override;
    uint32_t ModeCount() const override;
    bool ModeAt(uint32_t index, Size* size) const override;
    bool CanChangeMode() const override;
    bool PollPreferredMode(Size* size) override;
    void AcceptHostSize() override;
    void Present(const Rect& rect) override;

private:
    bool Command(uint32_t request_bytes, uint32_t expected_response);
    void AddMode(Size size);
    void Release(uint32_t resource);

    CommandChannel& channel_;
    FrameSource& frames_;
    uint8_t request_[VirtioGpuProtocol::MaximumRequestBytes] = {};
    uint8_t response_[VirtioGpuProtocol::DisplayInfoBytes] = {};
    Size modes_[MaxModes] = {};
    uint32_t mode_count_ = 0;
    uint32_t resource_ = 0;
    Memory::Dma::Buffer backing_ = {};
    uint64_t backing_bytes_ = 0;
    Size size_ = {};
    Size preferred_ = {};
};

} // namespace FeatherOS::Display

#endif

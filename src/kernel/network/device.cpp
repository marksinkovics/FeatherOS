#include "device.h"

#include "kernel/network/e1000e/nic.h"
#include "virtio_nic.h"

namespace FeatherOS::Network::Device
{
namespace
{

enum class Backend : uint8_t
{
    None,
    Virtio,
    E1000e,
};

// Written once by Initialize before the receive task and any sender start.
Backend backend = Backend::None;

} // namespace

bool Initialize(const void* platform_data, uint64_t hhdm_offset)
{
    if (backend != Backend::None)
    {
        return false;
    }
    if (VirtioNic::Initialize(platform_data, hhdm_offset))
    {
        backend = Backend::Virtio;
        return true;
    }
    if (E1000eNic::Initialize(platform_data, hhdm_offset))
    {
        backend = Backend::E1000e;
        return true;
    }
    return false;
}

const char* Name()
{
    switch (backend)
    {
    case Backend::Virtio:
        return "virtio-net";
    case Backend::E1000e:
        return "e1000e";
    case Backend::None:
        break;
    }
    return "none";
}

void Stop()
{
    if (backend == Backend::Virtio)
    {
        VirtioNic::Stop();
    }
    else if (backend == Backend::E1000e)
    {
        E1000eNic::Stop();
    }
}

bool Restart()
{
    if (backend == Backend::Virtio)
    {
        return VirtioNic::Restart();
    }
    return backend == Backend::E1000e && E1000eNic::Restart();
}

MacAddress Address()
{
    if (backend == Backend::Virtio)
    {
        return VirtioNic::Address();
    }
    return backend == Backend::E1000e ? E1000eNic::Address() : MacAddress{};
}

bool Transmit(const uint8_t* frame, size_t length)
{
    if (backend == Backend::Virtio)
    {
        return VirtioNic::Transmit(frame, length);
    }
    return backend == Backend::E1000e && E1000eNic::Transmit(frame, length);
}

size_t Receive(uint8_t (&frame)[MaximumFrameSize])
{
    // The receive task only starts after Initialize succeeded.
    if (backend == Backend::Virtio)
    {
        return VirtioNic::Receive(frame);
    }
    return E1000eNic::Receive(frame);
}

size_t FormatStats(char* buffer, size_t capacity)
{
    if (capacity > 0)
    {
        buffer[0] = '\0';
    }
    return backend == Backend::E1000e ? E1000eNic::FormatStats(buffer, capacity) : 0;
}

#ifdef FEATHEROS_PROBE
size_t Debug(const char* request, size_t request_length, char* reply, size_t capacity)
{
    return E1000eNic::Debug(request, request_length, reply, capacity);
}
#endif

} // namespace FeatherOS::Network::Device

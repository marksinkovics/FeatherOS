#ifndef FEATHEROS_NETWORK_VIRTIO_NIC_H
#define FEATHEROS_NETWORK_VIRTIO_NIC_H

#include "ethernet.h"

#include <stddef.h>
#include <stdint.h>

// One Device backend; device.h has the contract.
namespace FeatherOS::Network::VirtioNic
{

bool Initialize(const void* platform_data, uint64_t hhdm_offset);
void Stop();
bool Restart();
MacAddress Address();
bool Transmit(const uint8_t* frame, size_t length);
size_t Receive(uint8_t (&frame)[MaximumFrameSize]);

} // namespace FeatherOS::Network::VirtioNic

#endif

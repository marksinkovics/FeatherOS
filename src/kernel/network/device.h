#ifndef FEATHEROS_NETWORK_DEVICE_H
#define FEATHEROS_NETWORK_DEVICE_H

#include "ethernet.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Network::Device
{

// Takes virtio-net first, then an Intel e1000e-family NIC.
bool Initialize(const void* platform_data, uint64_t hhdm_offset);
// The driver's name for the boot log.
const char* Name();
// Resets the device, which then takes and sends no frames until Restart.
void Stop();
// Starts a stopped device again with empty queues.
bool Restart();
MacAddress Address();
// Drops the frame, returning false, when every transmit buffer is still with the device.
bool Transmit(const uint8_t* frame, size_t length);
// Blocks until a frame arrives, which is never while stopped. Only one task may receive.
size_t Receive(uint8_t (&frame)[MaximumFrameSize]);
// Driver diagnostics lines for /proc/netstat; 0 and an empty string when the driver has none.
size_t FormatStats(char* buffer, size_t capacity);
#ifdef FEATHEROS_PROBE
// /proc/nicdbg's requests, which only the e1000e takes (E1000eNic::Debug).
size_t Debug(const char* request, size_t request_length, char* reply, size_t capacity);
#endif

} // namespace FeatherOS::Network::Device

#endif

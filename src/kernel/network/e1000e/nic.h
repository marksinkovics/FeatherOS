#ifndef FEATHEROS_NETWORK_E1000E_NIC_H
#define FEATHEROS_NETWORK_E1000E_NIC_H

#include "kernel/network/ethernet.h"

#include <stddef.h>
#include <stdint.h>

// One Device backend; device.h has the contract.
namespace FeatherOS::Network::E1000eNic
{

bool Initialize(const void* platform_data, uint64_t hhdm_offset);
void Stop();
bool Restart();
MacAddress Address();
bool Transmit(const uint8_t* frame, size_t length);
size_t Receive(uint8_t (&frame)[MaximumFrameSize]);
// Registers, statistics and driver counts for /proc/netstat, NUL-terminated; returns the length.
size_t FormatStats(char* buffer, size_t capacity);

} // namespace FeatherOS::Network::E1000eNic

#endif

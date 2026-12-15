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
#ifdef FEATHEROS_PROBE
// /proc/nicdbg: runs one request (debug_request.h) and writes its NUL-terminated reply; returns the
// reply's length. Sleeps for PHY access.
size_t Debug(const char* request, size_t request_length, char* reply, size_t capacity);
#endif

} // namespace FeatherOS::Network::E1000eNic

#endif

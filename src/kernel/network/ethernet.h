#ifndef FEATHEROS_NETWORK_ETHERNET_H
#define FEATHEROS_NETWORK_ETHERNET_H

#include "address.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Network
{

constexpr size_t EthernetHeaderSize = 14;
// Without the frame check sequence, which the device adds and removes.
constexpr size_t MinimumFrameSize = 60;
constexpr size_t MaximumFrameSize = 1514;
constexpr size_t MaximumPayloadSize = MaximumFrameSize - EthernetHeaderSize;
constexpr uint16_t EtherTypeIpv4 = 0x0800;
constexpr uint16_t EtherTypeArp = 0x0806;
constexpr uint16_t EtherTypeIpv6 = 0x86DD;

struct EthernetFrame
{
    MacAddress destination;
    MacAddress source;
    uint16_t type;
    const uint8_t* payload;
    size_t payload_length;
};

bool ParseEthernetFrame(const uint8_t* frame, size_t length, EthernetFrame* parsed);
// Builds a frame around the payload, padded to the minimum size. Returns the frame's length, or
// 0 when the payload does not fit.
size_t BuildEthernetFrame(uint8_t (&frame)[MaximumFrameSize], const MacAddress& destination,
                          const MacAddress& source, uint16_t type, const uint8_t* payload,
                          size_t payload_length);

// Never reset and read without a lock, so the transfer paths and /proc/netstat never wait for each
// other (docs/design/M44.md D32, I22).
struct InterfaceCounters
{
    uint64_t rx_bytes;
    uint64_t rx_packets;
    uint64_t tx_bytes;
    uint64_t tx_packets;
    uint64_t rx_dropped;
};

InterfaceCounters ReadInterfaceCounters();

// Why AcceptFrame refused frames; multicast is a group address other than broadcast and IPv6's.
struct DropReasons
{
    uint64_t link_down;
    uint64_t malformed;
    uint64_t multicast;
    uint64_t other_unicast;
};

DropReasons ReadDropReasons();
// Parses a received frame and keeps it when the link is up and it is for local, the broadcast
// address or an IPv6 multicast group (RFC 2464). The one place receive counts: an accepted frame
// adds to rx_packets and rx_bytes, any other to rx_dropped.
bool AcceptFrame(const uint8_t* frame, size_t length, const MacAddress& local, bool link_up,
                 EthernetFrame* parsed);
// The one place send counts: a frame the device took adds to tx_packets and tx_bytes. The device
// call runs before the count and holds nothing of ours.
bool TransmitCounted(bool (*transmit)(const uint8_t* frame, size_t length), const uint8_t* frame,
                     size_t length);
// "<name> <up> <rx_bytes> <rx_packets> <tx_bytes> <tx_packets> <rx_dropped>\n"; false when it does
// not fit.
bool FormatInterfaceLine(char* buffer, size_t capacity, const char* name, bool up,
                         const InterfaceCounters& counters);

} // namespace FeatherOS::Network

#endif

#include "ethernet.h"

#include "kernel/string/format.h"

#include <atomic>

namespace FeatherOS::Network
{
namespace
{

std::atomic<uint64_t> rx_bytes{0};
std::atomic<uint64_t> rx_packets{0};
std::atomic<uint64_t> tx_bytes{0};
std::atomic<uint64_t> tx_packets{0};
std::atomic<uint64_t> rx_dropped{0};
std::atomic<uint64_t> drop_link_down{0};
std::atomic<uint64_t> drop_malformed{0};
std::atomic<uint64_t> drop_multicast{0};
std::atomic<uint64_t> drop_other_unicast{0};

} // namespace

bool ParseEthernetFrame(const uint8_t* frame, size_t length, EthernetFrame* parsed)
{
    if (frame == nullptr || length < EthernetHeaderSize || length > MaximumFrameSize)
    {
        return false;
    }
    for (size_t index = 0; index < 6; ++index)
    {
        parsed->destination.bytes[index] = frame[index];
        parsed->source.bytes[index] = frame[6 + index];
    }
    parsed->type = ReadBig16(frame + 12);
    parsed->payload = frame + EthernetHeaderSize;
    parsed->payload_length = length - EthernetHeaderSize;
    return true;
}

size_t BuildEthernetFrame(uint8_t (&frame)[MaximumFrameSize], const MacAddress& destination,
                          const MacAddress& source, uint16_t type, const uint8_t* payload,
                          size_t payload_length)
{
    if (payload_length > MaximumPayloadSize || (payload == nullptr && payload_length != 0))
    {
        return 0;
    }
    for (size_t index = 0; index < 6; ++index)
    {
        frame[index] = destination.bytes[index];
        frame[6 + index] = source.bytes[index];
    }
    WriteBig16(frame + 12, type);
    size_t length = EthernetHeaderSize;
    for (size_t index = 0; index < payload_length; ++index)
    {
        frame[length++] = payload[index];
    }
    while (length < MinimumFrameSize)
    {
        frame[length++] = 0;
    }
    return length;
}

InterfaceCounters ReadInterfaceCounters()
{
    return {rx_bytes.load(std::memory_order_relaxed), rx_packets.load(std::memory_order_relaxed),
            tx_bytes.load(std::memory_order_relaxed), tx_packets.load(std::memory_order_relaxed),
            rx_dropped.load(std::memory_order_relaxed)};
}

DropReasons ReadDropReasons()
{
    return {drop_link_down.load(std::memory_order_relaxed),
            drop_malformed.load(std::memory_order_relaxed),
            drop_multicast.load(std::memory_order_relaxed),
            drop_other_unicast.load(std::memory_order_relaxed)};
}

bool AcceptFrame(const uint8_t* frame, size_t length, const MacAddress& local, bool link_up,
                 EthernetFrame* parsed)
{
    const bool accepted =
        link_up && ParseEthernetFrame(frame, length, parsed) &&
        (parsed->destination == local || parsed->destination == BroadcastMac ||
         (parsed->destination.bytes[0] == 0x33 && parsed->destination.bytes[1] == 0x33));
    if (accepted)
    {
        rx_packets.fetch_add(1, std::memory_order_relaxed);
        rx_bytes.fetch_add(length, std::memory_order_relaxed);
    }
    else
    {
        rx_dropped.fetch_add(1, std::memory_order_relaxed);
        std::atomic<uint64_t>& reason =
            !link_up ? drop_link_down
            : frame == nullptr || length < EthernetHeaderSize || length > MaximumFrameSize
                ? drop_malformed
            : (frame[0] & 1) != 0 ? drop_multicast
                                  : drop_other_unicast;
        reason.fetch_add(1, std::memory_order_relaxed);
    }
    return accepted;
}

bool TransmitCounted(bool (*transmit)(const uint8_t* frame, size_t length), const uint8_t* frame,
                     size_t length)
{
    if (!transmit(frame, length))
    {
        return false;
    }
    tx_packets.fetch_add(1, std::memory_order_relaxed);
    tx_bytes.fetch_add(length, std::memory_order_relaxed);
    return true;
}

bool FormatInterfaceLine(char* buffer, size_t capacity, const char* name, bool up,
                         const InterfaceCounters& counters)
{
    return String::FormatTo(buffer, capacity, "{} {} {} {} {} {} {}\n", name, up ? 1 : 0,
                            counters.rx_bytes, counters.rx_packets, counters.tx_bytes,
                            counters.tx_packets, counters.rx_dropped);
}

} // namespace FeatherOS::Network

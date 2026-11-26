#ifndef FEATHEROS_NETWORK_NEIGHBOR_CACHE_H
#define FEATHEROS_NETWORK_NEIGHBOR_CACHE_H

#include "address.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Network
{

// Hardware addresses of hosts on the local network, learned through ARP for IPv4 and neighbor
// discovery for IPv6.
class NeighborCache
{
public:
    static constexpr size_t Capacity = 16;
    static constexpr size_t RequestCapacity = 16;

    constexpr NeighborCache() = default;
    // Adds or refreshes an entry; when full, the entry closest to expiring makes room.
    void Insert(const IpAddress& address, const MacAddress& mac, uint64_t expires_tick);
    bool Contains(const IpAddress& address, uint64_t now_tick) const;
    bool Lookup(const IpAddress& address, uint64_t now_tick, MacAddress* mac) const;
    // True when a resolution request for address may go out at now_tick, which also records it:
    // the next one is refused for quiet_ticks, and so is any other address while every slot holds
    // a request that recent. Bounds the requests a sender of spoofed addresses can cause.
    bool ClaimRequest(const IpAddress& address, uint64_t now_tick, uint64_t quiet_ticks);
    void Clear();

private:
    struct Entry
    {
        IpAddress address;
        MacAddress mac;
        uint64_t expires_tick;
    };

    struct Request
    {
        IpAddress address;
        uint64_t quiet_until_tick;
    };

    Entry entries[Capacity] = {};
    Request requests[RequestCapacity] = {};
};

} // namespace FeatherOS::Network

#endif

#include <catch2/catch_test_macros.hpp>

#include "kernel/network/ethernet.h"

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>

using namespace FeatherOS::Network;

namespace
{

constexpr MacAddress Local = {{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}};

} // namespace

TEST_CASE("a short frame is padded to the Ethernet minimum")
{
    uint8_t frame[MaximumFrameSize];
    const uint8_t payload[] = {1, 2, 3};
    const size_t length =
        BuildEthernetFrame(frame, BroadcastMac, Local, EtherTypeArp, payload, sizeof(payload));
    REQUIRE(length == MinimumFrameSize);
    REQUIRE(frame[12] == 0x08);
    REQUIRE(frame[13] == 0x06);
    REQUIRE(frame[14] == 1);
    REQUIRE(frame[16] == 3);
    REQUIRE(frame[17] == 0);
    REQUIRE(frame[MinimumFrameSize - 1] == 0);

    EthernetFrame parsed;
    REQUIRE(ParseEthernetFrame(frame, length, &parsed));
    REQUIRE(parsed.destination == BroadcastMac);
    REQUIRE(parsed.source == Local);
    REQUIRE(parsed.type == EtherTypeArp);
    REQUIRE(parsed.payload == frame + EthernetHeaderSize);
    REQUIRE(parsed.payload_length == MinimumFrameSize - EthernetHeaderSize);
}

TEST_CASE("a full-size payload fits and a larger one does not")
{
    static uint8_t payload[MaximumPayloadSize + 1];
    uint8_t frame[MaximumFrameSize];
    REQUIRE(BuildEthernetFrame(frame, Local, Local, EtherTypeIpv4, payload, MaximumPayloadSize) ==
            MaximumFrameSize);
    REQUIRE(BuildEthernetFrame(frame, Local, Local, EtherTypeIpv4, payload,
                               MaximumPayloadSize + 1) == 0);
}

TEST_CASE("frames outside the Ethernet sizes are rejected")
{
    static uint8_t frame[MaximumFrameSize + 1];
    EthernetFrame parsed;
    REQUIRE_FALSE(ParseEthernetFrame(frame, EthernetHeaderSize - 1, &parsed));
    REQUIRE_FALSE(ParseEthernetFrame(frame, MaximumFrameSize + 1, &parsed));
    REQUIRE(ParseEthernetFrame(frame, EthernetHeaderSize, &parsed));
    REQUIRE(parsed.payload_length == 0);
}

namespace
{

constexpr MacAddress Other = {{0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC}};

size_t BuildTo(uint8_t (&frame)[MaximumFrameSize], const MacAddress& destination,
               size_t payload_length)
{
    static uint8_t payload[MaximumPayloadSize];
    return BuildEthernetFrame(frame, destination, Other, EtherTypeIpv4, payload, payload_length);
}

bool Accept(const uint8_t* frame, size_t length, bool link_up = true)
{
    EthernetFrame parsed;
    return AcceptFrame(frame, length, Local, link_up, &parsed);
}

bool TakeAll(const uint8_t*, size_t)
{
    return true;
}

bool TakeNone(const uint8_t*, size_t)
{
    return false;
}

std::atomic<bool> hold_transmit = true;
std::atomic<bool> transmit_held = false;

bool HoldThenTake(const uint8_t*, size_t)
{
    transmit_held = true;
    while (hold_transmit)
    {
        std::this_thread::yield();
    }
    return true;
}

} // namespace

TEST_CASE("T23 network: a frame for us, a broadcast and a multicast count as received once each")
{
    uint8_t frame[MaximumFrameSize];
    const InterfaceCounters before = ReadInterfaceCounters();

    size_t length = BuildTo(frame, Local, 100);
    REQUIRE(Accept(frame, length));
    InterfaceCounters now = ReadInterfaceCounters();
    CHECK(now.rx_packets - before.rx_packets == 1);
    CHECK(now.rx_bytes - before.rx_bytes == length);
    CHECK(now.rx_dropped == before.rx_dropped);

    length = BuildTo(frame, BroadcastMac, 10);
    REQUIRE(Accept(frame, length));
    const MacAddress group = {{0x33, 0x33, 0, 0, 0, 1}};
    length = BuildTo(frame, group, 10);
    REQUIRE(Accept(frame, length));
    now = ReadInterfaceCounters();
    CHECK(now.rx_packets - before.rx_packets == 3);
    CHECK(now.rx_bytes - before.rx_bytes == 114 + 60 + 60);
    CHECK(now.tx_packets == before.tx_packets);
}

TEST_CASE("T23 network: a frame for another host, a runt and any frame with the link down are "
          "dropped, not received")
{
    uint8_t frame[MaximumFrameSize];
    const InterfaceCounters before = ReadInterfaceCounters();
    size_t length = BuildTo(frame, Other, 100);
    CHECK_FALSE(Accept(frame, length));
    CHECK_FALSE(Accept(frame, 13));
    CHECK_FALSE(Accept(frame, 0));
    length = BuildTo(frame, Local, 100);
    CHECK_FALSE(Accept(frame, length, false));
    const InterfaceCounters now = ReadInterfaceCounters();
    CHECK(now.rx_dropped - before.rx_dropped == 4);
    CHECK(now.rx_packets == before.rx_packets);
    CHECK(now.rx_bytes == before.rx_bytes);
}

TEST_CASE("T23 network: a sent frame counts once, a refused one not at all")
{
    uint8_t frame[MaximumFrameSize];
    const size_t length = BuildTo(frame, Local, 300);
    const InterfaceCounters before = ReadInterfaceCounters();
    CHECK(TransmitCounted(TakeAll, frame, length));
    InterfaceCounters now = ReadInterfaceCounters();
    CHECK(now.tx_packets - before.tx_packets == 1);
    CHECK(now.tx_bytes - before.tx_bytes == length);
    CHECK_FALSE(TransmitCounted(TakeNone, frame, length));
    now = ReadInterfaceCounters();
    CHECK(now.tx_packets - before.tx_packets == 1);
    CHECK(now.tx_bytes - before.tx_bytes == length);
    CHECK(now.rx_packets == before.rx_packets);
}

TEST_CASE("T23 network: the interface line at zero, at 2^63 and in a small buffer")
{
    char text[256];
    REQUIRE(FormatInterfaceLine(text, sizeof(text), "eth0", true, {}));
    CHECK(std::string(text) == "eth0 1 0 0 0 0 0\n");
    REQUIRE(FormatInterfaceLine(text, sizeof(text), "eth0", false,
                                {1ULL << 63, 2, UINT64_MAX, 4, 5}));
    CHECK(std::string(text) ==
          "eth0 0 9223372036854775808 2 18446744073709551615 4 5\n");
    char small[16];
    CHECK_FALSE(FormatInterfaceLine(small, sizeof(small), "eth0", false,
                                    {1ULL << 63, 2, UINT64_MAX, 4, 5}));
}

TEST_CASE("I22 network: reading the counters waits for no device while a frame is inside it")
{
    uint8_t frame[MaximumFrameSize];
    const size_t length = BuildTo(frame, Local, 100);
    hold_transmit = true;
    transmit_held = false;
    const InterfaceCounters before = ReadInterfaceCounters();
    std::thread sender([&] { CHECK(TransmitCounted(HoldThenTake, frame, length)); });
    while (!transmit_held)
    {
        std::this_thread::yield();
    }
    auto reader = std::async(std::launch::async, [] { return ReadInterfaceCounters(); });
    const bool answered = reader.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    hold_transmit = false;
    sender.join();
    REQUIRE(answered);
    CHECK(reader.get().tx_packets == before.tx_packets);
    CHECK(ReadInterfaceCounters().tx_packets - before.tx_packets == 1);
}

#include "scene/bridge.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Testing
{

namespace
{

// Waits for ever and rounds of the pump after which a wait gives up: a test then fails on what it
// expected and does not hang.
constexpr int MaxPumpRounds = 1000;

} // namespace

int Bridge::Open(Memory memory)
{
    const int descriptor = m_next_descriptor++;
    m_descriptors[descriptor] = std::move(memory);
    return descriptor;
}

Bridge::Memory Bridge::Find(int descriptor) const
{
    const auto found = m_descriptors.find(descriptor);
    return found == m_descriptors.end() ? nullptr : found->second;
}

Bridge::Link& Bridge::LinkOf(Desktop::ClientId client)
{
    return m_links[client];
}

std::map<Desktop::ClientId, Bridge::Link>& Bridge::Links()
{
    return m_links;
}

uint64_t Bridge::Mapped() const
{
    return m_mapped;
}

int64_t Bridge::Send(Desktop::ClientId client, const uint8_t* bytes, size_t length)
{
    Link& link = m_links[client];
    if (link.closed_by_client)
    {
        return -1;
    }
    link.to_client.insert(link.to_client.end(), bytes, bytes + length);
    return static_cast<int64_t>(length);
}

Desktop::Transport::MapError Bridge::Map(int descriptor, uint64_t bytes, bool writable,
                                         uint32_t** pixels)
{
    const Memory memory = Find(descriptor);
    if (memory == nullptr || memory->size() * sizeof(uint32_t) < bytes)
    {
        return MapError::Invalid;
    }
    *pixels = memory->data();
    m_mappings.emplace(memory->data(), memory);
    if (writable)
    {
        m_writable.insert(memory->data());
    }
    m_mapped += bytes;
    return MapError::None;
}

void Bridge::Unmap(uint32_t* pixels, uint64_t)
{
    const auto found = m_mappings.find(pixels);
    if (found != m_mappings.end())
    {
        m_mappings.erase(found);
    }
    const auto written = m_writable.find(pixels);
    if (written != m_writable.end())
    {
        m_writable.erase(written);
    }
}

bool Bridge::Writable(const uint32_t* pixels) const
{
    return m_writable.contains(pixels);
}

void Bridge::CloseDescriptor(int descriptor)
{
    m_descriptors.erase(descriptor);
}

void Bridge::Disconnect(Desktop::ClientId client)
{
    m_links[client].closed_by_server = true;
}

bool Bridge::Kill(Desktop::ClientId)
{
    return true;
}

void Bridge::ForceQuitRefused(Desktop::ClientId) {}

BridgePeer::BridgePeer(Bridge& bridge, Desktop::ClientId client, const int64_t& now,
                       std::function<void()> pump)
    : m_bridge(bridge), m_client(client), m_now(now), m_pump(std::move(pump))
{
}

void Bridge::SetPumpOnWrite(bool on)
{
    m_pump_on_write = on;
}

bool Bridge::PumpOnWrite() const
{
    return m_pump_on_write;
}

Desktop::Peer::Io BridgePeer::Read(uint8_t* buffer, size_t capacity, size_t* count)
{
    Bridge::Link& link = m_bridge.LinkOf(m_client);
    if (link.closed_by_client)
    {
        return Io::Closed;
    }
    if (link.to_client.empty())
    {
        return link.closed_by_server ? Io::Closed : Io::WouldBlock;
    }
    const size_t take = std::min({capacity, link.to_client.size(), size_t{2048}});
    const auto end = link.to_client.begin() + static_cast<std::ptrdiff_t>(take);
    std::copy(link.to_client.begin(), end, buffer);
    link.to_client.erase(link.to_client.begin(), end);
    *count = take;
    return Io::Done;
}

Desktop::Peer::Io BridgePeer::Write(const uint8_t* bytes, size_t length, size_t* count)
{
    return WriteWithDescriptor(bytes, length, -1, count);
}

Desktop::Peer::Io BridgePeer::WriteWithDescriptor(const uint8_t* bytes, size_t length,
                                                  int descriptor, size_t* count)
{
    Bridge::Link& link = m_bridge.LinkOf(m_client);
    if (link.closed_by_server || link.closed_by_client)
    {
        return Io::Closed;
    }
    Bridge::Chunk chunk;
    chunk.bytes.assign(bytes, bytes + length);
    if (descriptor >= 0)
    {
        Bridge::Memory memory = m_bridge.Find(descriptor);
        if (memory == nullptr)
        {
            return Io::Failed;
        }
        // The server gets a descriptor of its own, as SCM_RIGHTS gives it.
        chunk.descriptor = m_bridge.Open(std::move(memory));
    }
    link.to_server.push_back(std::move(chunk));
    *count = length;
    if (m_bridge.PumpOnWrite())
    {
        m_pump();
    }
    return Io::Done;
}

uint32_t BridgePeer::Ready(uint32_t interest)
{
    const Bridge::Link& link = m_bridge.LinkOf(m_client);
    uint32_t ready = interest & Writable;
    if ((interest & Readable) != 0 && (!link.to_client.empty() || link.closed_by_server))
    {
        ready |= Readable;
    }
    return ready;
}

uint32_t BridgePeer::Wait(uint32_t interest, int timeout_ms)
{
    uint32_t ready = Ready(interest);
    const int64_t deadline = m_now + timeout_ms;
    for (int round = 0; ready == 0 && timeout_ms != 0 && round < MaxPumpRounds; ++round)
    {
        if (timeout_ms > 0 && m_now >= deadline)
        {
            break;
        }
        m_pump();
        ready = Ready(interest);
    }
    return ready;
}

int64_t BridgePeer::NowMilliseconds()
{
    return m_now;
}

int BridgePeer::Descriptor() const
{
    return -1;
}

void BridgePeer::Close()
{
    m_bridge.LinkOf(m_client).closed_by_client = true;
}

bool BridgePeer::CreateMemory(uint64_t bytes, int* descriptor, uint32_t** pixels)
{
    auto memory = std::make_shared<std::vector<uint32_t>>((bytes + 4095) / 4096 * 1024, 0);
    *pixels = memory->data();
    m_mappings[memory->data()] = memory;
    *descriptor = m_bridge.Open(std::move(memory));
    return true;
}

void BridgePeer::Unmap(uint32_t* pixels, uint64_t)
{
    m_mappings.erase(pixels);
}

void BridgePeer::CloseDescriptor(int descriptor)
{
    m_bridge.CloseDescriptor(descriptor);
}

} // namespace FeatherOS::Testing

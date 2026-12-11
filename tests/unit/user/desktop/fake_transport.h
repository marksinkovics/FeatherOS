#ifndef FEATHEROS_TESTS_USER_DESKTOP_FAKE_TRANSPORT_H
#define FEATHEROS_TESTS_USER_DESKTOP_FAKE_TRANSPORT_H

#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/transport.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace FeatherOS::Desktop::Testing
{

using Bytes = std::vector<uint8_t>;

constexpr uint32_t Poison = 0x00DEAD99;

// Stands in for the sockets and the memory objects: it counts every descriptor and mapping, and
// poisons a mapping's memory when it is unmapped so a read through a stale pointer shows.
class FakeTransport final : public Transport
{
public:
    struct Object
    {
        uint64_t bytes;
        bool memory;
    };

    struct Mapping
    {
        std::vector<uint32_t> storage;
        uint64_t bytes = 0;
        bool live = true;
        bool writable = false;
    };

    std::map<int, Object> objects;
    int next_descriptor = 100;
    int double_closes = 0;
    int closes = 0;
    int unknown_maps = 0;
    int bad_unmaps = 0;
    int map_calls = 0;
    int unmap_calls = 0;
    std::vector<std::unique_ptr<Mapping>> mappings;
    std::map<int, Mapping*> mapping_of; // live mappings, by the descriptor they came from
    MapError forced = MapError::None;
    uint64_t map_limit = UINT64_MAX;

    // Runs right after an unmap poisoned the memory, to look for a node that still shows it (I2).
    std::function<void()> after_unmap;

    std::map<ClientId, Bytes> sent;
    std::map<ClientId, size_t> capacity;
    std::set<ClientId> failing;
    std::vector<ClientId> disconnects;

    int Open(uint64_t bytes, bool memory = true)
    {
        const int descriptor = next_descriptor++;
        objects[descriptor] = Object{bytes, memory};
        return descriptor;
    }

    uint64_t LiveBytes() const
    {
        uint64_t total = 0;
        for (const auto& mapping : mappings)
        {
            total += mapping->live ? mapping->bytes : 0;
        }
        return total;
    }

    size_t LiveMappings() const
    {
        size_t count = 0;
        for (const auto& mapping : mappings)
        {
            count += mapping->live ? 1 : 0;
        }
        return count;
    }

    // Frees what unmapping poisoned; called only when nothing can be reading it.
    void Trim()
    {
        mappings.erase(std::remove_if(mappings.begin(), mappings.end(),
                                      [](const std::unique_ptr<Mapping>& mapping)
                                      { return !mapping->live; }),
                       mappings.end());
    }

    size_t Disconnects(ClientId client) const
    {
        return static_cast<size_t>(std::count(disconnects.begin(), disconnects.end(), client));
    }

    int64_t Send(ClientId client, const uint8_t* bytes, size_t length) override
    {
        if (failing.count(client) != 0)
        {
            return -1;
        }
        size_t take = length;
        const auto limit = capacity.find(client);
        if (limit != capacity.end())
        {
            take = std::min(take, limit->second);
            limit->second -= take;
        }
        Bytes& out = sent[client];
        out.insert(out.end(), bytes, bytes + take);
        return static_cast<int64_t>(take);
    }

    MapError Map(int descriptor, uint64_t bytes, bool writable, uint32_t** pixels) override
    {
        ++map_calls;
        const auto object = objects.find(descriptor);
        if (object == objects.end())
        {
            ++unknown_maps;
            return MapError::Invalid;
        }
        if (!object->second.memory || object->second.bytes < bytes)
        {
            return MapError::Invalid;
        }
        if (forced != MapError::None)
        {
            return forced;
        }
        if (LiveBytes() + bytes > map_limit)
        {
            return MapError::NoMemory;
        }
        auto mapping = std::make_unique<Mapping>();
        mapping->storage.assign(std::max<size_t>(bytes / 4, 1), 0xFF102030U + descriptor);
        mapping->bytes = bytes;
        mapping->writable = writable;
        *pixels = mapping->storage.data();
        mapping_of[descriptor] = mapping.get();
        mappings.push_back(std::move(mapping));
        return MapError::None;
    }

    void Unmap(uint32_t* pixels, uint64_t bytes) override
    {
        ++unmap_calls;
        for (auto& mapping : mappings)
        {
            if (mapping->live && mapping->storage.data() == pixels)
            {
                if (mapping->bytes != bytes)
                {
                    ++bad_unmaps;
                }
                std::fill(mapping->storage.begin(), mapping->storage.end(), 0xFF000000U | Poison);
                mapping->live = false;
                for (auto at = mapping_of.begin(); at != mapping_of.end(); ++at)
                {
                    if (at->second == mapping.get())
                    {
                        mapping_of.erase(at);
                        break;
                    }
                }
                if (after_unmap)
                {
                    after_unmap();
                }
                return;
            }
        }
        ++bad_unmaps;
    }

    void CloseDescriptor(int descriptor) override
    {
        ++closes;
        if (objects.erase(descriptor) == 0)
        {
            ++double_closes;
        }
    }

    void Disconnect(ClientId client) override
    {
        disconnects.push_back(client);
    }

    // The clients Force Quit asked to be killed, in order, and the processes they stand for: a test
    // gives each client the process its connection came from (`process_of`), and what a kill
    // would have signalled is `killed`. The harness never kills anything.
    std::vector<ClientId> kills;
    std::map<ClientId, int64_t> process_of;
    std::vector<int64_t> killed;

    // The clients whose credentials, read again at the kill, are no longer a program's Force Quit
    // may end (a set-id exec after the connection); Kill signals nothing for them.
    std::set<ClientId> changed;
    std::vector<ClientId> refused;

    void ForceQuitRefused(ClientId client) override
    {
        refused.push_back(client);
    }

    bool Kill(ClientId client) override
    {
        if (changed.count(client) != 0)
        {
            return false;
        }
        kills.push_back(client);
        const auto found = process_of.find(client);
        if (found != process_of.end() && MayKill(found->second, 1))
        {
            killed.push_back(found->second);
        }
        return true;
    }
};

} // namespace FeatherOS::Desktop::Testing

#endif

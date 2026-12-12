#include <catch2/catch_test_macros.hpp>

#include "kernel/accounts.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace
{

namespace Accounts = FeatherOS::Accounts;

using Accounts::Payer;
using Accounts::Resource;

constexpr uint64_t Frames = 10001;
constexpr uint64_t Ram = 64ULL * 1024 * 1024 + 5;
constexpr size_t N = Accounts::ResourceCount;

constexpr std::array<Resource, N> AllResources = {
    Resource::Processes,       Resource::UserPages,       Resource::KernelBytes,
    Resource::LocalConnections, Resource::LocalNames,     Resource::InFlight,
    Resource::PseudoTerminals, Resource::TmpBytes,        Resource::TmpEntries,
    Resource::DiskFiles,
};

constexpr uint64_t PoolSize(Resource resource)
{
    switch (resource)
    {
    case Resource::LocalConnections:
        return 256;
    case Resource::LocalNames:
        return 128;
    case Resource::InFlight:
        return 4096;
    case Resource::PseudoTerminals:
        return 16;
    case Resource::TmpBytes:
        return 4ULL * 1024 * 1024;
    case Resource::TmpEntries:
        return 128;
    case Resource::DiskFiles:
        return 1024;
    default:
        return 0;
    }
}

constexpr bool IsPool(Resource resource)
{
    return PoolSize(resource) != 0;
}

constexpr uint64_t ThreeQuarters(uint64_t value)
{
    return (value * 3) / 4;
}

// The limits the design gives, written out again here, not read back from the code.
constexpr uint64_t UserLimit(Resource resource)
{
    switch (resource)
    {
    case Resource::Processes:
        return 128;
    case Resource::UserPages:
        return Frames / 2;
    case Resource::KernelBytes:
        return Ram / 8;
    default:
        return PoolSize(resource) / 4;
    }
}

constexpr uint64_t TotalLimit(Resource resource)
{
    if (resource == Resource::UserPages)
    {
        return ThreeQuarters(Frames);
    }
    return IsPool(resource) ? ThreeQuarters(PoolSize(resource)) : UINT64_MAX;
}

constexpr uint64_t Cap(Resource resource, bool helped)
{
    return UserLimit(resource) + (helped ? UserLimit(resource) / 16 : 0);
}

void ConfigureAll()
{
    Accounts::Reset();
    uint64_t pools[N] = {};
    for (const Resource resource : AllResources)
    {
        pools[static_cast<size_t>(resource)] = PoolSize(resource);
    }
    Accounts::Configure(Frames, Ram, pools);
}

class Fresh
{
public:
    Fresh()
    {
        ConfigureAll();
    }
    ~Fresh()
    {
        Accounts::Reset();
    }
};

constexpr Payer Plain(uint32_t user)
{
    return {user, false, false};
}

std::string ResourceName(Resource resource)
{
    return "resource " + std::to_string(static_cast<int>(resource));
}

} // namespace

TEST_CASE("accounts T8: Configure scales the limits", "[accounts]")
{
    Fresh fresh;
    const Accounts::Limits user = Accounts::UserLimits();
    const Accounts::Limits total = Accounts::TotalLimits();
    for (const Resource resource : AllResources)
    {
        INFO(ResourceName(resource));
        CHECK(user.each[static_cast<size_t>(resource)] == UserLimit(resource));
        CHECK(total.each[static_cast<size_t>(resource)] == TotalLimit(resource));
    }
    CHECK(UserLimit(Resource::LocalConnections) == 64);
    CHECK(UserLimit(Resource::PseudoTerminals) == 4);
    CHECK(TotalLimit(Resource::LocalConnections) == 192);
    CHECK(TotalLimit(Resource::UserPages) == 7500);
}

TEST_CASE("accounts T8: nothing is limited before Configure", "[accounts]")
{
    Accounts::Reset();
    CHECK(Accounts::Charge(Plain(7), Resource::UserPages, 1ULL << 40));
    CHECK(Accounts::Charged(7, Resource::UserPages) == 1ULL << 40);
    Accounts::Reset();
}

TEST_CASE("accounts T8: each limit is reached exactly, one more is refused", "[accounts]")
{
    Fresh fresh;
    for (const Resource resource : AllResources)
    {
        INFO(ResourceName(resource));
        // One user at a time stays under three quarters of a pool; the quarter is the user's.
        const uint64_t limit = UserLimit(resource);
        CHECK(Accounts::Charge(Plain(1000), resource, limit));
        CHECK_FALSE(Accounts::Charge(Plain(1000), resource, 1));
        CHECK(Accounts::Charged(1000, resource) == limit);
        Accounts::Uncharge(Plain(1000), resource, 1);
        CHECK(Accounts::Charge(Plain(1000), resource, 1));
        CHECK_FALSE(Accounts::Charge(Plain(1000), resource, 2));
        Accounts::Uncharge(Plain(1000), resource, limit);
        CHECK(Accounts::Charged(1000, resource) == 0);
    }
}

TEST_CASE("accounts T8: a huge amount does not wrap", "[accounts]")
{
    Fresh fresh;
    CHECK(Accounts::Charge(Plain(5), Resource::UserPages, 10));
    CHECK_FALSE(Accounts::Charge(Plain(5), Resource::UserPages, UINT64_MAX));
    CHECK_FALSE(Accounts::Charge(Plain(5), Resource::UserPages, UINT64_MAX - 5));
    CHECK(Accounts::Charged(5, Resource::UserPages) == 10);
}

TEST_CASE("accounts T8: a helped payer passes each limit by a sixteenth", "[accounts]")
{
    Fresh fresh;
    const Payer helped{1000, false, true};
    for (const Resource resource : AllResources)
    {
        INFO(ResourceName(resource));
        const uint64_t cap = Cap(resource, true);
        CHECK(Accounts::Charge(helped, resource, cap));
        CHECK_FALSE(Accounts::Charge(helped, resource, 1));
        // Its own children are not helped and stay over the plain limit.
        if (cap > UserLimit(resource))
        {
            CHECK_FALSE(Accounts::Charge(Plain(1000), resource, 1));
        }
        Accounts::Uncharge(helped, resource, cap);
    }
    CHECK(Cap(Resource::Processes, true) == 136);
    CHECK(Cap(Resource::PseudoTerminals, true) == 4);
}

TEST_CASE("accounts T8: confined processes share half of each limit", "[accounts]")
{
    Fresh fresh;
    const Payer confined{1000, true, false};
    for (const Resource resource : AllResources)
    {
        INFO(ResourceName(resource));
        const uint64_t half = UserLimit(resource) / 2;
        CHECK(Accounts::Charge(confined, resource, half));
        CHECK_FALSE(Accounts::Charge(confined, resource, 1));
        // The rest of the limit is still there for a process without a view.
        CHECK(Accounts::Charge(Plain(1000), resource, UserLimit(resource) - half));
        CHECK_FALSE(Accounts::Charge(Plain(1000), resource, 1));
        Accounts::Uncharge(Plain(1000), resource, UserLimit(resource) - half);
        // A confined process counts in the whole as well.
        Accounts::Uncharge(confined, resource, 1);
        CHECK(Accounts::Charge(confined, resource, 1));
        Accounts::Uncharge(confined, resource, half);
        CHECK(Accounts::Charged(1000, resource) == 0);
    }
}

TEST_CASE("accounts T8: a confined process also counts in the whole limit", "[accounts]")
{
    Fresh fresh;
    CHECK(Accounts::Charge(Plain(1000), Resource::Processes, 100));
    CHECK_FALSE(Accounts::Charge({1000, true, false}, Resource::Processes, 29));
    CHECK(Accounts::Charge({1000, true, false}, Resource::Processes, 28));
    CHECK_FALSE(Accounts::Charge({1000, true, false}, Resource::Processes, 1));
    CHECK(Accounts::Charged(1000, Resource::Processes) == 128);
}

TEST_CASE("accounts T8: all users but 0 stay under three quarters of a pool and of the frames", "[accounts]")
{
    Fresh fresh;
    for (const Resource resource : AllResources)
    {
        if (TotalLimit(resource) == UINT64_MAX)
        {
            continue;
        }
        INFO(ResourceName(resource));
        // A user holds up to half the frames but only a quarter of a pool.
        uint64_t total = 0;
        uint32_t user = 100;
        while (true)
        {
            const uint64_t take = UserLimit(resource);
            if (!Accounts::Charge(Plain(user), resource, take))
            {
                break;
            }
            total += take;
            user++;
        }
        CHECK(total <= TotalLimit(resource));
        const uint64_t rest = TotalLimit(resource) - total;
        CHECK(rest < UserLimit(resource));
        CHECK(Accounts::Charge(Plain(user), resource, rest));
        CHECK_FALSE(Accounts::Charge(Plain(user), resource, 1));
        CHECK_FALSE(Accounts::Charge(Plain(user + 1), resource, 1));
        // uid 0 is not counted in the total and is never refused.
        CHECK(Accounts::Charge(Plain(0), resource, TotalLimit(resource)));
        ConfigureAll();
    }
}

TEST_CASE("accounts T8: a helped payer is still held by the total", "[accounts]")
{
    Fresh fresh;
    const uint64_t quarter = UserLimit(Resource::LocalConnections);
    CHECK(Accounts::Charge(Plain(1), Resource::LocalConnections, quarter));
    CHECK(Accounts::Charge(Plain(2), Resource::LocalConnections, quarter));
    CHECK(Accounts::Charge(Plain(3), Resource::LocalConnections, quarter));
    CHECK_FALSE(Accounts::Charge({4, false, true}, Resource::LocalConnections, 1));
    CHECK_FALSE(Accounts::Charge({1, false, true}, Resource::LocalConnections, 1));
}

TEST_CASE("accounts T8: uid 0 is only counted", "[accounts]")
{
    Fresh fresh;
    for (const Resource resource : AllResources)
    {
        CHECK(Accounts::Charge(Plain(0), resource, 1ULL << 50));
    }
    CHECK(Accounts::Charged(0, Resource::Processes) == 1ULL << 50);
    // Not in the total: users are still allowed their share.
    CHECK(Accounts::Charge(Plain(1000), Resource::UserPages, UserLimit(Resource::UserPages)));
    Accounts::Uncharge(Plain(0), Resource::Processes, 1ULL << 50);
    CHECK(Accounts::Charged(0, Resource::Processes) == 0);
}

TEST_CASE("accounts T8: the 33rd account is refused and a freed one is reused", "[accounts]")
{
    Fresh fresh;
    for (uint32_t user = 1; user <= 32; user++)
    {
        CHECK(Accounts::Open(user));
        CHECK(Accounts::Charge(Plain(user), Resource::Processes, 1));
    }
    CHECK_FALSE(Accounts::Open(33));
    CHECK_FALSE(Accounts::Charge(Plain(33), Resource::Processes, 1));
    CHECK_FALSE(Accounts::Charge(Plain(33), Resource::UserPages, 1));
    // A user that has an account is not refused for lack of one.
    CHECK(Accounts::Open(5));
    CHECK(Accounts::Charge(Plain(5), Resource::UserPages, 1));
    CHECK(Accounts::Charge(Plain(0), Resource::Processes, 1));
    CHECK(Accounts::Open(0));

    Accounts::Uncharge(Plain(9), Resource::Processes, 1);
    CHECK(Accounts::Open(33));
    CHECK(Accounts::Charge(Plain(33), Resource::Processes, 1));
    CHECK_FALSE(Accounts::Open(9));
    CHECK_FALSE(Accounts::Charge(Plain(9), Resource::Processes, 1));

    // The account stays while any count is left.
    CHECK(Accounts::Charge(Plain(33), Resource::TmpBytes, 100));
    Accounts::Uncharge(Plain(33), Resource::Processes, 1);
    CHECK_FALSE(Accounts::Open(9));
    Accounts::Uncharge(Plain(33), Resource::TmpBytes, 100);
    CHECK(Accounts::Open(9));
    CHECK(Accounts::Charged(33, Resource::Processes) == 0);
}

TEST_CASE("accounts T8: a refused charge keeps no account", "[accounts]")
{
    Fresh fresh;
    for (uint32_t user = 1; user <= 31; user++)
    {
        REQUIRE(Accounts::Charge(Plain(user), Resource::Processes, 1));
    }
    CHECK_FALSE(Accounts::Charge(Plain(100), Resource::Processes, 1000));
    CHECK(Accounts::Charge(Plain(101), Resource::Processes, 1));
    CHECK_FALSE(Accounts::Open(102));
}

TEST_CASE("accounts T8: Uncharge of more than is held stops at 0", "[accounts]")
{
    Fresh fresh;
    CHECK(Accounts::Charge(Plain(1), Resource::Processes, 3));
    CHECK(Accounts::Charge(Plain(2), Resource::Processes, 4));
    Accounts::Uncharge(Plain(1), Resource::Processes, 10);
    CHECK(Accounts::Charged(1, Resource::Processes) == 0);
    CHECK(Accounts::Charged(2, Resource::Processes) == 4);
    Accounts::Uncharge(Plain(77), Resource::Processes, 1);
    CHECK(Accounts::Charged(2, Resource::Processes) == 4);
}

TEST_CASE("accounts T8: Format lists uid 0 and each account with something charged", "[accounts]")
{
    Fresh fresh;
    char buffer[4096];
    CHECK(Accounts::Format(buffer, sizeof(buffer)) == std::string("0 0 0 0\n").size());

    Accounts::Charge(Plain(0), Resource::Processes, 2);
    Accounts::Charge(Plain(1000), Resource::Processes, 3);
    Accounts::Charge(Plain(1000), Resource::UserPages, 40);
    Accounts::Charge(Plain(1000), Resource::KernelBytes, 5000);
    Accounts::Charge(Plain(1001), Resource::TmpEntries, 1);
    Accounts::Charge(Plain(1002), Resource::Processes, 1);
    Accounts::Uncharge(Plain(1002), Resource::Processes, 1);

    const uint64_t written = Accounts::Format(buffer, sizeof(buffer));
    CHECK(std::string(buffer, written) == "0 2 0 0\n1000 3 40 5000\n1001 0 0 0\n");

    // Whole lines only, whatever the capacity.
    const std::string whole(buffer, written);
    for (uint64_t capacity = 0; capacity <= written; capacity++)
    {
        const uint64_t part = Accounts::Format(buffer, capacity);
        CHECK(part <= capacity);
        CHECK(whole.compare(0, part, std::string(buffer, part)) == 0);
        CHECK((part == 0 || whole[part - 1] == '\n'));
    }
    CHECK(Accounts::Format(buffer, 8) == 8);
    CHECK(Accounts::Format(buffer, 9) == 8);
    CHECK(Accounts::Format(buffer, 0) == 0);
}

namespace
{

struct Key
{
    uint32_t user;
    bool confined;
    bool helped;
    bool operator<(const Key& other) const
    {
        return std::tie(user, confined, helped) < std::tie(other.user, other.confined, other.helped);
    }
};

// The rules again, in terms of what each kind of payer holds.
class Model
{
public:
    uint64_t Count(uint32_t user, size_t r) const
    {
        const auto found = counts.find(user);
        return found == counts.end() ? 0 : found->second[r];
    }

    uint64_t ConfinedCount(uint32_t user, size_t r) const
    {
        const auto found = confined.find(user);
        return found == confined.end() ? 0 : found->second[r];
    }

    uint64_t Total(size_t r) const
    {
        uint64_t sum = 0;
        for (const auto& [user, held] : counts)
        {
            sum += user != 0 ? held[r] : 0;
        }
        return sum;
    }

    bool HasAccount(uint32_t user) const
    {
        for (size_t r = 0; r < N; r++)
        {
            if (Count(user, r) != 0)
            {
                return true;
            }
        }
        return false;
    }

    size_t AccountCount() const
    {
        size_t count = 0;
        for (const auto& [user, held] : counts)
        {
            count += user != 0 && HasAccount(user) ? 1 : 0;
        }
        return count;
    }

    bool Allows(const Key& key, size_t r, uint64_t amount) const
    {
        if (key.user == 0)
        {
            return true;
        }
        if (!HasAccount(key.user) && AccountCount() >= Accounts::MaximumUserAccounts)
        {
            return false;
        }
        const Resource resource = AllResources[r];
        const uint64_t cap = Cap(resource, key.helped);
        if (Count(key.user, r) + amount > cap)
        {
            return false;
        }
        if (key.confined && ConfinedCount(key.user, r) + amount > cap / 2)
        {
            return false;
        }
        const uint64_t total = TotalLimit(resource);
        return total == UINT64_MAX || Total(r) + amount <= total;
    }

    void Add(const Key& key, size_t r, uint64_t amount)
    {
        holdings[key][r] += amount;
        counts[key.user][r] += amount;
        if (key.confined)
        {
            confined[key.user][r] += amount;
        }
    }

    uint64_t Held(const Key& key, size_t r) const
    {
        const auto found = holdings.find(key);
        return found == holdings.end() ? 0 : found->second[r];
    }

    void Remove(const Key& key, size_t r, uint64_t amount)
    {
        holdings[key][r] -= amount;
        counts[key.user][r] -= amount;
        if (key.confined)
        {
            confined[key.user][r] -= amount;
        }
    }

    std::map<Key, std::array<uint64_t, N>> holdings;
    std::map<uint32_t, std::array<uint64_t, N>> counts;
    std::map<uint32_t, std::array<uint64_t, N>> confined;
};

} // namespace

TEST_CASE("accounts T8: 200000 random charges and returns agree with a model", "[accounts]")
{
    Fresh fresh;
    std::mt19937_64 random(0xACC0017);
    Model model;
    constexpr uint32_t Users = 40;
    uint64_t refused = 0;
    uint64_t granted = 0;
    for (int step = 0; step < 200000; step++)
    {
        const Key key{static_cast<uint32_t>(random() % (Users + 1)), (random() & 1) != 0, (random() & 3) == 0};
        const size_t r = random() % N;
        const Resource resource = AllResources[r];
        const Payer payer{key.user, key.confined, key.helped};
        const bool give_back = model.Held(key, r) != 0 && (random() % 100) < 45;
        if (give_back)
        {
            const uint64_t amount = 1 + random() % model.Held(key, r);
            Accounts::Uncharge(payer, resource, amount);
            model.Remove(key, r, amount);
        }
        else
        {
            const uint64_t scale = key.user == 0 ? 100 : UserLimit(resource) / 6 + 1;
            const uint64_t amount = 1 + random() % scale;
            const bool expected = model.Allows(key, r, amount);
            const bool actual = Accounts::Charge(payer, resource, amount);
            REQUIRE(actual == expected);
            if (actual)
            {
                model.Add(key, r, amount);
                granted++;
            }
            else
            {
                refused++;
            }
        }
        if (step % 1000 == 0)
        {
            for (uint32_t user = 0; user <= Users; user++)
            {
                for (size_t k = 0; k < N; k++)
                {
                    REQUIRE(Accounts::Charged(user, AllResources[k]) == model.Count(user, k));
                }
            }
        }
    }
    CHECK(granted > 20000);
    CHECK(refused > 5000);

    // Everything given back leaves nothing.
    for (const auto& [key, held] : model.holdings)
    {
        for (size_t r = 0; r < N; r++)
        {
            if (held[r] != 0)
            {
                Accounts::Uncharge({key.user, key.confined, key.helped}, AllResources[r], held[r]);
            }
        }
    }
    for (uint32_t user = 0; user <= Users; user++)
    {
        for (const Resource resource : AllResources)
        {
            CHECK(Accounts::Charged(user, resource) == 0);
        }
    }
    char buffer[64];
    CHECK(Accounts::Format(buffer, sizeof(buffer)) == 8);
}

TEST_CASE("accounts T8: four threads charging and returning end at 0", "[accounts][concurrency]")
{
    Fresh fresh;
    constexpr int Threads = 4;
    constexpr int Rounds = 50000;
    std::atomic<uint64_t> granted{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < Threads; t++)
    {
        threads.emplace_back(
            [t, &granted]
            {
                std::mt19937_64 random(1000 + t);
                std::vector<std::tuple<Payer, Resource, uint64_t>> held;
                for (int i = 0; i < Rounds; i++)
                {
                    // Two threads share one user, so the total and the account are contended.
                    const uint32_t user = 1 + static_cast<uint32_t>(t % 3);
                    const Payer payer{user, (random() & 1) != 0, (random() & 7) == 0};
                    const Resource resource = AllResources[random() % N];
                    if (!held.empty() && random() % 2 == 0)
                    {
                        const size_t pick = random() % held.size();
                        const auto [who, what, amount] = held[pick];
                        Accounts::Uncharge(who, what, amount);
                        held[pick] = held.back();
                        held.pop_back();
                    }
                    else
                    {
                        const uint64_t amount = 1 + random() % 8;
                        if (Accounts::Charge(payer, resource, amount))
                        {
                            held.emplace_back(payer, resource, amount);
                            granted++;
                        }
                    }
                }
                for (const auto& [who, what, amount] : held)
                {
                    Accounts::Uncharge(who, what, amount);
                }
            });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    CHECK(granted > 1000);
    for (uint32_t user = 0; user <= 4; user++)
    {
        for (const Resource resource : AllResources)
        {
            CHECK(Accounts::Charged(user, resource) == 0);
        }
    }
    char buffer[64];
    CHECK(Accounts::Format(buffer, sizeof(buffer)) == 8);
}

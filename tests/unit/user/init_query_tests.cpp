#include <catch2/catch_test_macros.hpp>

#include "user/init_query.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::User::Init;

void Put16(std::vector<uint8_t>* bytes, size_t at, uint16_t value)
{
    memcpy(bytes->data() + at, &value, sizeof(value));
}

std::vector<uint8_t> ListReply(uint32_t count)
{
    std::vector<uint8_t> reply(HeaderSize + count * EntrySize, 0);
    Put16(&reply, 0, OpList);
    Put16(&reply, 2, static_cast<uint16_t>(reply.size()));
    memcpy(reply.data() + 4, &count, sizeof(count));
    for (uint32_t index = 0; index < count; ++index)
    {
        uint8_t* entry = reply.data() + HeaderSize + index * EntrySize;
        char name[NameSize] = {};
        snprintf(name, sizeof(name), "service%u", index);
        memcpy(entry, name, NameSize);
        entry[32] = static_cast<uint8_t>(State::Running);
        entry[33] = index % 2 == 0 ? FlagEnabledAtBoot : FlagCore;
        const uint64_t process = 100 + index;
        memcpy(entry + 40, &process, sizeof(process));
    }
    return reply;
}

void CheckEntries(const std::vector<Entry>& entries, uint32_t count)
{
    REQUIRE(entries.size() == count);
    for (uint32_t index = 0; index < count; ++index)
    {
        CHECK(std::string(entries[index].name) == "service" + std::to_string(index));
        CHECK(entries[index].state == State::Running);
        CHECK(entries[index].flags == (index % 2 == 0 ? FlagEnabledAtBoot : FlagCore));
        CHECK(entries[index].process == 100 + index);
    }
}

struct Fake final : ListTransport
{
    // One step per call of Receive: bytes, or an empty string for "not yet".
    std::deque<std::vector<uint8_t>> incoming;
    bool closed_after_incoming = false;
    int connect_again = 0;
    bool connect_fails = false;
    int send_again = 0;
    uint64_t send_chunk = 1000;
    bool send_fails = false;
    std::vector<uint8_t> sent;
    int closes = 0;
    int connects = 0;

    Attempt Connect() override
    {
        ++connects;
        if (connect_fails)
        {
            return Attempt::Failed;
        }
        if (connect_again > 0)
        {
            --connect_again;
            return Attempt::Again;
        }
        return Attempt::Done;
    }

    int64_t Send(const uint8_t* bytes, uint64_t count) override
    {
        if (send_fails)
        {
            return -2;
        }
        if (send_again > 0)
        {
            --send_again;
            return -1;
        }
        const uint64_t taken = count < send_chunk ? count : send_chunk;
        sent.insert(sent.end(), bytes, bytes + taken);
        return static_cast<int64_t>(taken);
    }

    int64_t Receive(uint8_t* bytes, uint64_t capacity) override
    {
        if (incoming.empty())
        {
            return closed_after_incoming ? 0 : -1;
        }
        std::vector<uint8_t>& front = incoming.front();
        if (front.empty())
        {
            incoming.pop_front();
            return -1;
        }
        const uint64_t taken = front.size() < capacity ? front.size() : capacity;
        memcpy(bytes, front.data(), taken);
        front.erase(front.begin(), front.begin() + static_cast<long>(taken));
        if (front.empty())
        {
            incoming.pop_front();
        }
        return static_cast<int64_t>(taken);
    }

    void Close() override
    {
        ++closes;
    }
};

} // namespace

TEST_CASE("a reply read one byte at a time is whole at its last byte", "[init-query]")
{
    const std::vector<uint8_t> reply = ListReply(3);
    ReplyReader reader;
    for (size_t index = 0; index + 1 < reply.size(); ++index)
    {
        REQUIRE(reader.Feed(&reply[index], 1) == Reading::More);
    }
    REQUIRE(reader.Feed(&reply.back(), 1) == Reading::Whole);
    std::vector<Entry> entries;
    REQUIRE(reader.Entries(&entries));
    CheckEntries(entries, 3);
}

TEST_CASE("a reply in two halves is whole at the second", "[init-query]")
{
    const std::vector<uint8_t> reply = ListReply(5);
    for (size_t split : {size_t{1}, size_t{7}, size_t{8}, size_t{9}, reply.size() / 2})
    {
        ReplyReader reader;
        REQUIRE(reader.Feed(reply.data(), split) == Reading::More);
        REQUIRE(reader.Feed(reply.data() + split, reply.size() - split) == Reading::Whole);
        std::vector<Entry> entries;
        REQUIRE(reader.Entries(&entries));
        CheckEntries(entries, 5);
    }
}

TEST_CASE("an empty list is whole at its header", "[init-query]")
{
    const std::vector<uint8_t> reply = ListReply(0);
    ReplyReader reader;
    REQUIRE(reader.Feed(reply.data(), reply.size()) == Reading::Whole);
    std::vector<Entry> entries;
    entries.emplace_back();
    REQUIRE(reader.Entries(&entries));
    CHECK(entries.empty());
}

TEST_CASE("a reply with bytes past its size is malformed", "[init-query]")
{
    std::vector<uint8_t> reply = ListReply(2);
    SECTION("in the same call")
    {
        reply.push_back(0);
        ReplyReader reader;
        CHECK(reader.Feed(reply.data(), reply.size()) == Reading::Malformed);
        std::vector<Entry> entries;
        CHECK_FALSE(reader.Entries(&entries));
    }
    SECTION("in a later call")
    {
        ReplyReader reader;
        REQUIRE(reader.Feed(reply.data(), reply.size()) == Reading::Whole);
        const uint8_t extra = 0;
        CHECK(reader.Feed(&extra, 1) == Reading::Malformed);
        std::vector<Entry> entries;
        CHECK_FALSE(reader.Entries(&entries));
    }
    SECTION("longer than any reply")
    {
        ReplyReader reader;
        const std::vector<uint8_t> big(ReplyCapacity + 1, 0);
        CHECK(reader.Feed(big.data(), big.size()) == Reading::Malformed);
    }
}

TEST_CASE("a header whose size does not match is malformed", "[init-query]")
{
    ReplyReader reader;
    std::vector<uint8_t> reply = ListReply(2);
    SECTION("size short of the entries")
    {
        Put16(&reply, 2, static_cast<uint16_t>(reply.size() - 1));
    }
    SECTION("size past the entries")
    {
        Put16(&reply, 2, static_cast<uint16_t>(reply.size() + 1));
    }
    SECTION("more entries than init has")
    {
        const uint32_t count = MaximumEntries + 1;
        memcpy(reply.data() + 4, &count, sizeof(count));
        Put16(&reply, 2, static_cast<uint16_t>(HeaderSize + count * EntrySize));
    }
    SECTION("not a list")
    {
        Put16(&reply, 0, OpStart);
        Put16(&reply, 2, HeaderSize);
        reply.resize(HeaderSize);
    }
    SECTION("a size below a header")
    {
        Put16(&reply, 2, 4);
    }
    CHECK(reader.Feed(reply.data(), HeaderSize) == Reading::Malformed);
    std::vector<Entry> entries;
    CHECK_FALSE(reader.Entries(&entries));
}

TEST_CASE("a reply of the most entries init sends decodes", "[init-query]")
{
    // The design says 64; the wire's limit is MaximumEntries (2 * MaximumServices).
    constexpr uint32_t Count = MaximumEntries;
    const std::vector<uint8_t> reply = ListReply(Count);
    ReplyReader reader;
    REQUIRE(reader.Feed(reply.data(), reply.size()) == Reading::Whole);
    std::vector<Entry> entries;
    REQUIRE(reader.Entries(&entries));
    CheckEntries(entries, Count);

    reader.Reset();
    Reading last = Reading::More;
    for (size_t index = 0; index < reply.size(); index += 37)
    {
        const size_t chunk = reply.size() - index < 37 ? reply.size() - index : 37;
        last = reader.Feed(&reply[index], chunk);
        REQUIRE(last != Reading::Malformed);
    }
    CHECK(last == Reading::Whole);
}

TEST_CASE("a lister gets the reply after the connect and send were not ready", "[init-query]")
{
    Fake fake;
    fake.connect_again = 2;
    fake.send_again = 1;
    fake.send_chunk = 10;
    fake.incoming = {{}, ListReply(4)};
    SocketLister lister(&fake);
    std::vector<Entry> entries;

    lister.Begin(1000);
    CHECK(fake.connects == 0);
    CHECK(lister.Poll(1050, &entries) == ListStatus::Pending);
    CHECK(lister.Poll(1100, &entries) == ListStatus::Pending);
    CHECK(fake.connects == 2);
    CHECK(lister.Poll(1150, &entries) == ListStatus::Pending);
    CHECK(fake.sent.empty());
    CHECK(lister.Poll(1200, &entries) == ListStatus::Pending);
    CHECK(lister.Poll(1250, &entries) == ListStatus::Done);
    CheckEntries(entries, 4);

    uint8_t request[RequestSize];
    REQUIRE(BuildRequest(OpList, "", request) == HeaderSize);
    CHECK(fake.sent == std::vector<uint8_t>(request, request + HeaderSize));
    CHECK(fake.closes >= 1);
    CHECK(lister.Poll(1300, &entries) == ListStatus::Failed);
}

TEST_CASE("a lister reads a reply that arrives in pieces over several polls", "[init-query]")
{
    Fake fake;
    const std::vector<uint8_t> reply = ListReply(3);
    fake.incoming = {{reply.begin(), reply.begin() + 5}, {}, {reply.begin() + 5, reply.begin() + 60},
                     {}, {reply.begin() + 60, reply.end()}};
    SocketLister lister(&fake);
    std::vector<Entry> entries;
    lister.Begin(0);
    CHECK(lister.Poll(50, &entries) == ListStatus::Pending);
    CHECK(lister.Poll(100, &entries) == ListStatus::Pending);
    CHECK(lister.Poll(150, &entries) == ListStatus::Done);
    CheckEntries(entries, 3);
}

TEST_CASE("a lister fails when the peer closes, errs or sends rubbish", "[init-query]")
{
    Fake fake;
    SocketLister lister(&fake);
    std::vector<Entry> entries;

    SECTION("closed before the reply is whole")
    {
        const std::vector<uint8_t> reply = ListReply(3);
        fake.incoming = {{reply.begin(), reply.begin() + 20}};
        fake.closed_after_incoming = true;
    }
    SECTION("closed at once")
    {
        fake.closed_after_incoming = true;
    }
    SECTION("connect refused")
    {
        fake.connect_fails = true;
    }
    SECTION("send fails")
    {
        fake.send_fails = true;
    }
    SECTION("malformed reply")
    {
        std::vector<uint8_t> reply = ListReply(3);
        Put16(&reply, 2, 9);
        fake.incoming = {reply};
    }
    lister.Begin(0);
    CHECK(lister.Poll(50, &entries) == ListStatus::Failed);
    CHECK(fake.closes >= 1);
    CHECK(lister.Poll(100, &entries) == ListStatus::Failed);
}

TEST_CASE("a lister gives up 2000 ms after Begin however slowly bytes arrive", "[init-query]")
{
    Fake fake;
    const std::vector<uint8_t> reply = ListReply(3);
    for (uint8_t byte : reply)
    {
        fake.incoming.push_back({byte});
        fake.incoming.push_back({});
    }
    SocketLister lister(&fake);
    std::vector<Entry> entries;
    lister.Begin(5000);
    uint64_t now = 5000;
    while (now + 100 < 5000 + ListDeadlineMs)
    {
        now += 100;
        REQUIRE(lister.Poll(now, &entries) == ListStatus::Pending);
    }
    CHECK(lister.Poll(5000 + ListDeadlineMs - 1, &entries) == ListStatus::Pending);
    CHECK(lister.Poll(5000 + ListDeadlineMs, &entries) == ListStatus::Failed);
    CHECK(fake.closes >= 1);
}

TEST_CASE("a lister that never connects gives up at the deadline", "[init-query]")
{
    Fake fake;
    fake.connect_again = 1000;
    SocketLister lister(&fake);
    std::vector<Entry> entries;
    lister.Begin(0);
    CHECK(lister.Poll(1999, &entries) == ListStatus::Pending);
    CHECK(lister.Poll(2000, &entries) == ListStatus::Failed);
}

TEST_CASE("Cancel ends a list and Begin starts a new one", "[init-query]")
{
    Fake fake;
    fake.incoming = {{}, ListReply(2)};
    SocketLister lister(&fake);
    std::vector<Entry> entries;
    CHECK(lister.Poll(0, &entries) == ListStatus::Failed);
    lister.Begin(0);
    CHECK(lister.Poll(50, &entries) == ListStatus::Pending);
    lister.Cancel();
    CHECK(lister.Poll(100, &entries) == ListStatus::Failed);

    fake.sent.clear();
    lister.Begin(10000);
    CHECK(lister.Poll(10050, &entries) == ListStatus::Done);
    CheckEntries(entries, 2);
    CHECK(fake.sent.size() == HeaderSize);
}

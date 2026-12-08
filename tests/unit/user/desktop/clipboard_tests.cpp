#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/clipboard.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/clipboard.h"

#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;

namespace
{

using Outcome = ClipboardStore::Outcome;

W::ClipboardSet Chunk(uint32_t serial, uint32_t flags, std::string_view text)
{
    W::ClipboardSet chunk = {};
    chunk.serial = serial;
    chunk.flags = flags;
    chunk.length = static_cast<uint32_t>(text.size());
    std::memcpy(chunk.text, text.data(), text.size());
    return chunk;
}

Outcome SetWhole(ClipboardStore& store, uint32_t sender, uint32_t serial, std::string_view text,
                 int64_t now = 0)
{
    return store.Set(sender, Chunk(serial, W::ClipboardFirst | W::ClipboardLast, text), now);
}

} // namespace

TEST_CASE("clipboard: a chunk's fields are checked", "[clipboard]")
{
    CHECK(W::ValidClipboardChunk(Chunk(1, 0, "")));
    CHECK(W::ValidClipboardChunk(Chunk(1, 3, "abc")));
    CHECK(W::ValidClipboardChunk(Chunk(1, 1, std::string(W::ClipboardChunkLength, 'a'))));
    CHECK(!W::ValidClipboardChunk(Chunk(1, 4, "abc")));
    CHECK(!W::ValidClipboardChunk(Chunk(1, 0x80000000U, "abc")));
    W::ClipboardSet chunk = Chunk(1, 1, "abc");
    chunk.length = W::ClipboardChunkLength + 1;
    CHECK(!W::ValidClipboardChunk(chunk));
    chunk.length = UINT32_MAX;
    CHECK(!W::ValidClipboardChunk(chunk));
    chunk = Chunk(1, 1, "abc");
    chunk.text[W::ClipboardChunkLength - 1] = 'x';
    CHECK(!W::ValidClipboardChunk(chunk));
}

TEST_CASE("clipboard: chunks in order make one text", "[clipboard]")
{
    ClipboardStore store;
    CHECK(store.Text().empty());
    CHECK(store.Set(1, Chunk(5, W::ClipboardFirst, "ab"), 0) == Outcome::Pending);
    CHECK(store.Set(1, Chunk(5, 0, "cd"), 10) == Outcome::Pending);
    CHECK(store.Text().empty());
    CHECK(store.Set(1, Chunk(5, W::ClipboardLast, "ef"), 20) == Outcome::Stored);
    CHECK(store.Text() == "abcdef");
    CHECK(store.Deadline() == -1);
}

TEST_CASE("clipboard: a text that is wrong in any way leaves the old one", "[clipboard]")
{
    ClipboardStore store;
    REQUIRE(SetWhole(store, 1, 1, "kept") == Outcome::Stored);
    const uint64_t generation = store.Generation();

    SECTION("out of order")
    {
        CHECK(store.Set(1, Chunk(2, W::ClipboardLast, "x"), 0) == Outcome::Dropped);
        CHECK(store.Set(1, Chunk(2, 0, "x"), 0) == Outcome::Dropped);
    }
    SECTION("another serial in the middle")
    {
        CHECK(store.Set(1, Chunk(2, W::ClipboardFirst, "x"), 0) == Outcome::Pending);
        CHECK(store.Set(1, Chunk(3, W::ClipboardLast, "x"), 0) == Outcome::Dropped);
    }
    SECTION("another sender in the middle")
    {
        CHECK(store.Set(1, Chunk(2, W::ClipboardFirst, "x"), 0) == Outcome::Pending);
        CHECK(store.Set(2, Chunk(2, W::ClipboardLast, "x"), 0) == Outcome::Dropped);
        CHECK(store.Set(1, Chunk(2, W::ClipboardLast, "x"), 0) == Outcome::Dropped);
    }
    SECTION("expiry by the clock")
    {
        CHECK(store.Set(1, Chunk(2, W::ClipboardFirst, "x"), 0) == Outcome::Pending);
        store.Expire(1999);
        CHECK(store.Deadline() == 2000);
        store.Expire(2000);
        CHECK(store.Deadline() == -1);
        CHECK(store.Set(1, Chunk(2, W::ClipboardLast, "x"), 2001) == Outcome::Dropped);
    }
    SECTION("abandoned")
    {
        CHECK(store.Set(1, Chunk(2, W::ClipboardFirst, "x"), 0) == Outcome::Pending);
        store.Abandon(2);
        CHECK(store.Deadline() == 2000);
        store.Abandon(1);
        CHECK(store.Deadline() == -1);
    }
    SECTION("invalid text")
    {
        for (const std::string_view text : {std::string_view("a\xFF"), std::string_view("\xC0\x80"),
                                            std::string_view("\xED\xA0\x80"),
                                            std::string_view("\xF4\x90\x80\x80"),
                                            std::string_view("a\0b", 3), std::string_view("\xE2\x82")})
        {
            CHECK(SetWhole(store, 1, 2, text) == Outcome::Dropped);
        }
    }
    CHECK(store.Text() == "kept");
    CHECK(store.Generation() == generation);
}

TEST_CASE("clipboard: a set has 2 s to finish", "[clipboard]")
{
    ClipboardStore store;
    CHECK(store.Set(1, Chunk(2, W::ClipboardFirst, "x"), 100) == Outcome::Pending);
    CHECK(store.Deadline() == 2100);
    CHECK(store.Set(1, Chunk(2, W::ClipboardLast, "x"), 2099) == Outcome::Stored);
    CHECK(store.Text() == "xx");
    REQUIRE(store.Set(1, Chunk(3, W::ClipboardFirst, "y"), 5000) == Outcome::Pending);
    CHECK(store.Set(1, Chunk(3, W::ClipboardLast, "y"), 7000) == Outcome::Dropped);
    CHECK(store.Text() == "xx");
}

TEST_CASE("clipboard: 64 KiB is the bound", "[clipboard]")
{
    for (const size_t extra : {size_t{0}, size_t{1}})
    {
        ClipboardStore store;
        const std::string text(W::MaxClipboardBytes + extra, 'x');
        Outcome last = Outcome::Pending;
        for (size_t offset = 0; offset < text.size(); offset += W::ClipboardChunkLength)
        {
            const size_t take = std::min<size_t>(W::ClipboardChunkLength, text.size() - offset);
            const bool done = offset + take == text.size();
            last = store.Set(1,
                             Chunk(1, (offset == 0 ? W::ClipboardFirst : 0U) |
                                          (done ? W::ClipboardLast : 0U),
                                   std::string_view(text).substr(offset, take)),
                             0);
            if (last == Outcome::Dropped)
            {
                break;
            }
        }
        CHECK(last == (extra == 0 ? Outcome::Stored : Outcome::Dropped));
        CHECK(store.Text().size() == (extra == 0 ? W::MaxClipboardBytes : 0));
    }
}

TEST_CASE("clipboard: Clear empties it and moves the generation", "[clipboard]")
{
    ClipboardStore store;
    REQUIRE(SetWhole(store, 1, 1, "x") == Outcome::Stored);
    const uint64_t generation = store.Generation();
    store.Clear();
    CHECK(store.Text().empty());
    CHECK(store.Generation() != generation);
}

TEST_CASE("clipboard T2: 100 000 random chunks never leave a bad text", "[clipboard]")
{
    std::mt19937 random(2024);
    ClipboardStore store;
    static const std::string_view Pieces[] = {"a", "\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80",
                                              "\xFF", "\xC3", std::string_view("\0", 1)};
    int64_t now = 0;
    size_t stored = 0;
    for (int round = 0; round < 100000; ++round)
    {
        now += random() % 700;
        std::string text;
        const size_t count = random() % 200;
        for (size_t index = 0; index < count; ++index)
        {
            text += Pieces[random() % (random() % 4 == 0 ? 7 : 4)];
        }
        const std::string_view cut = std::string_view(text).substr(
            0, std::min<size_t>(text.size(), W::ClipboardChunkLength));
        W::ClipboardSet chunk = Chunk(random() % 3, random() % 4, cut);
        if (random() % 50 == 0)
        {
            store.Expire(now);
        }
        stored += store.Set(random() % 2, chunk, now) == Outcome::Stored ? 1 : 0;
        REQUIRE(store.Text().size() <= W::MaxClipboardBytes);
        REQUIRE(W::ValidUtf8(store.Text().data(), store.Text().size()));
        REQUIRE(store.Text().find('\0') == std::string::npos);
    }
    CHECK(stored > 100);
}

namespace
{

class FakeRemote final : public FeatherOS::UI::ClipboardRemote
{
public:
    bool Send(std::string_view text) override
    {
        sent.emplace_back(text);
        return accept;
    }
    void Ask() override
    {
        ++asks;
    }
    std::vector<std::string> sent;
    int asks = 0;
    bool accept = true;
};

} // namespace

TEST_CASE("clipboard: UI::Clipboard answers at once without a remote", "[clipboard]")
{
    using FeatherOS::UI::Clipboard;
    Clipboard::SetRemote(nullptr);
    Clipboard::Set("local");
    int calls = 0;
    const std::optional<std::string> text =
        Clipboard::Ask(&calls, [&calls](const std::string&) { ++calls; });
    CHECK(text == "local");
    CHECK(calls == 0);
    Clipboard::Clear();
}

TEST_CASE("clipboard: UI::Clipboard sends what is set and asks for what is pasted", "[clipboard]")
{
    using FeatherOS::UI::Clipboard;
    FakeRemote remote;
    Clipboard::SetRemote(&remote);
    Clipboard::Set("copied");
    CHECK(remote.sent == std::vector<std::string>{"copied"});
    Clipboard::Set(std::string(Clipboard::RemoteLimit + 1, 'x'));
    CHECK(remote.sent.size() == 1);
    CHECK(Clipboard::Get().size() == Clipboard::RemoteLimit + 1);
    Clipboard::Set(std::string(Clipboard::RemoteLimit, 'x'));
    CHECK(remote.sent.size() == 2);

    std::string pasted;
    int owner = 0;
    CHECK(!Clipboard::Ask(&owner, [&pasted](const std::string& text) { pasted = text; }));
    CHECK(remote.asks == 1);
    Clipboard::Deliver("from far");
    CHECK(pasted == "from far");
    CHECK(Clipboard::Get() == "from far");

    SECTION("an answer with no open ask changes nothing")
    {
        Clipboard::Deliver("unasked");
        CHECK(Clipboard::Get() == "from far");
    }
    SECTION("a cancelled ask is not answered")
    {
        pasted.clear();
        CHECK(!Clipboard::Ask(&owner, [&pasted](const std::string& text) { pasted = text; }));
        Clipboard::Cancel(&owner);
        Clipboard::Deliver("late");
        CHECK(pasted.empty());
        CHECK(Clipboard::Get() == "from far");
    }
    SECTION("Cancel by another owner leaves the ask")
    {
        pasted.clear();
        int other = 0;
        CHECK(!Clipboard::Ask(&owner, [&pasted](const std::string& text) { pasted = text; }));
        Clipboard::Cancel(&other);
        Clipboard::Deliver("kept ask");
        CHECK(pasted == "kept ask");
    }
    Clipboard::SetRemote(nullptr);
    Clipboard::Clear();
}

TEST_CASE("clipboard: a text that did not reach the remote is pasted from here",
          "[clipboard]")
{
    using FeatherOS::UI::Clipboard;
    FakeRemote remote;
    Clipboard::SetRemote(&remote);
    int owner = 0;
    const auto paste = [&owner]
    { return Clipboard::Ask(&owner, [](const std::string&) {}); };

    const std::string big(100 * 1024, 'b');
    Clipboard::Set(big);
    CHECK(remote.sent.empty());
    CHECK(paste() == big);
    CHECK(remote.asks == 0);

    remote.accept = false;
    Clipboard::Set("gave up");
    CHECK(paste() == "gave up");
    CHECK(remote.asks == 0);

    remote.accept = true;
    Clipboard::Set("sent");
    CHECK(!paste());
    CHECK(remote.asks == 1);
    Clipboard::Deliver("theirs");
    Clipboard::Cancel(&owner);

    Clipboard::Set(big);
    Clipboard::Deliver("late answer");
    CHECK(paste() == big);

    Clipboard::SetRemote(nullptr);
    Clipboard::Clear();
}

#include <catch2/catch_test_macros.hpp>

#include "user/desktop/compositor/clipboard.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/clipboard.h"
#include "user/ui/file_list.h"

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

constexpr uint32_t FilesBits = static_cast<uint32_t>(W::ClipboardKind::Files)
                               << W::ClipboardKindShift;
constexpr uint32_t Whole = W::ClipboardFirst | W::ClipboardLast;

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

TEST_CASE("clipboard T4: the kind is bits 8 to 15 and only Text and Files are known",
          "[clipboard]")
{
    CHECK(W::ValidClipboardChunk(Chunk(1, Whole, "x")));
    CHECK(W::ValidClipboardChunk(Chunk(1, Whole | FilesBits, "x")));
    CHECK(W::KindOf(Chunk(1, Whole, "x")) == W::ClipboardKind::Text);
    CHECK(W::KindOf(Chunk(1, Whole | FilesBits, "x")) == W::ClipboardKind::Files);
    for (const uint32_t kind : {1U, 3U, 4U, 255U})
    {
        CHECK(!W::ValidClipboardChunk(Chunk(1, Whole | (kind << 8), "x")));
    }
    CHECK(!W::ValidClipboardChunk(Chunk(1, Whole | 0x10, "x")));
    CHECK(!W::ValidClipboardChunk(Chunk(1, Whole | (1U << 16), "x")));
    CHECK(!W::ValidClipboardChunk(Chunk(1, Whole | FilesBits | 0x10, "x")));
    CHECK(!W::ValidClipboardChunk(Chunk(1, Whole | FilesBits | (1U << 16), "x")));
    CHECK(W::ClipboardKindMask == 0xFF00);
}

TEST_CASE("clipboard T4: an assembly fixes the kind with the first chunk", "[clipboard]")
{
    using Result = W::ClipboardAssembly::Result;
    W::ClipboardAssembly assembly;

    SECTION("a kind that changes in the middle drops the set")
    {
        CHECK(assembly.Add(Chunk(1, W::ClipboardFirst | FilesBits, "1:2 /x"), 0) == Result::Pending);
        CHECK(assembly.Kind() == W::ClipboardKind::Files);
        CHECK(assembly.Add(Chunk(1, W::ClipboardLast, "\n"), 1) == Result::Dropped);
        CHECK(!assembly.Active());
    }
    SECTION("and the other way")
    {
        CHECK(assembly.Add(Chunk(1, W::ClipboardFirst, "ab"), 0) == Result::Pending);
        CHECK(assembly.Add(Chunk(1, W::ClipboardLast | FilesBits, "cd"), 1) == Result::Dropped);
    }
    SECTION("the same kind to the end completes with it")
    {
        CHECK(assembly.Add(Chunk(1, W::ClipboardFirst | FilesBits, "1:2 /x"), 0) == Result::Pending);
        CHECK(assembly.Add(Chunk(1, W::ClipboardLast | FilesBits, "\n"), 1) == Result::Complete);
        CHECK(assembly.Kind() == W::ClipboardKind::Files);
        CHECK(assembly.Take() == "1:2 /x\n");
    }
    SECTION("a new first chunk may take another kind")
    {
        CHECK(assembly.Add(Chunk(1, W::ClipboardFirst | FilesBits, "1:2 /x"), 0) == Result::Pending);
        CHECK(assembly.Add(Chunk(2, Whole, "text"), 1) == Result::Complete);
        CHECK(assembly.Kind() == W::ClipboardKind::Text);
    }
    SECTION("Text with invalid UTF-8 is dropped, Files with it is not")
    {
        CHECK(assembly.Add(Chunk(1, Whole, "a\xFF"), 0) == Result::Dropped);
        CHECK(assembly.Add(Chunk(2, Whole | FilesBits, "1:2 /a\xFF\n"), 0) == Result::Complete);
        CHECK(assembly.Take() == "1:2 /a\xFF\n");
    }
    SECTION("a NUL drops both")
    {
        CHECK(assembly.Add(Chunk(1, Whole, std::string_view("a\0b", 3)), 0) == Result::Dropped);
        CHECK(assembly.Add(Chunk(2, Whole | FilesBits, std::string_view("1:2 /a\0\n", 9)), 0) ==
              Result::Dropped);
    }
}

TEST_CASE("clipboard: chunks in order make one text", "[clipboard]")
{
    ClipboardStore store;
    CHECK(store.Bytes().empty());
    CHECK(store.Set(1, Chunk(5, W::ClipboardFirst, "ab"), 0) == Outcome::Pending);
    CHECK(store.Set(1, Chunk(5, 0, "cd"), 10) == Outcome::Pending);
    CHECK(store.Bytes().empty());
    CHECK(store.Set(1, Chunk(5, W::ClipboardLast, "ef"), 20) == Outcome::Stored);
    CHECK(store.Bytes() == "abcdef");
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
    CHECK(store.Bytes() == "kept");
    CHECK(store.Generation() == generation);
}

TEST_CASE("clipboard T5: a file list is stored only when it decodes whole", "[clipboard]")
{
    ClipboardStore store;
    CHECK(store.Kind() == W::ClipboardKind::Text);
    REQUIRE(SetWhole(store, 1, 1, "kept") == Outcome::Stored);
    uint64_t generation = store.Generation();

    for (const std::string_view bad : {std::string_view("not a list\n"), std::string_view(""),
                                       std::string_view("1:2 /x"),
                                       std::string_view("1:2 /x\0\n", 8),
                                       std::string_view("1:2 relative\n"),
                                       std::string_view("1:2 /a/../b\n")})
    {
        CHECK(store.Set(1, Chunk(2, Whole | FilesBits, bad), 0) == Outcome::Dropped);
        CHECK(store.Bytes() == "kept");
        CHECK(store.Kind() == W::ClipboardKind::Text);
        CHECK(store.Generation() == generation);
    }

    CHECK(store.Set(1, Chunk(3, Whole | FilesBits, "1:2 /x\n"), 0) == Outcome::Stored);
    CHECK(store.Bytes() == "1:2 /x\n");
    CHECK(store.Kind() == W::ClipboardKind::Files);
    CHECK(store.Generation() != generation);

    generation = store.Generation();
    CHECK(store.Set(1, Chunk(4, Whole | FilesBits, "nope"), 0) == Outcome::Dropped);
    CHECK(store.Bytes() == "1:2 /x\n");
    CHECK(store.Kind() == W::ClipboardKind::Files);
    CHECK(store.Generation() == generation);

    SECTION("the same bytes as text change only the kind, and the generation")
    {
        CHECK(SetWhole(store, 1, 5, "1:2 /x\n") == Outcome::Stored);
        CHECK(store.Kind() == W::ClipboardKind::Text);
        CHECK(store.Generation() != generation);
    }
    SECTION("a kind that changes mid-set keeps the old contents")
    {
        CHECK(store.Set(1, Chunk(6, W::ClipboardFirst | FilesBits, "1:3 /y"), 0) == Outcome::Pending);
        CHECK(store.Set(1, Chunk(6, W::ClipboardLast, "\n"), 0) == Outcome::Dropped);
        CHECK(store.Bytes() == "1:2 /x\n");
        CHECK(store.Kind() == W::ClipboardKind::Files);
    }
    SECTION("a list past 16 KiB is refused")
    {
        std::string long_list;
        while (long_list.size() <= FeatherOS::UI::MaxFileListBytes)
        {
            long_list += "1:2 /x\n";
        }
        Outcome last = Outcome::Pending;
        for (size_t offset = 0; offset < long_list.size(); offset += W::ClipboardChunkLength)
        {
            const size_t take = std::min<size_t>(W::ClipboardChunkLength, long_list.size() - offset);
            const bool end = offset + take == long_list.size();
            last = store.Set(1,
                             Chunk(7, (offset == 0 ? W::ClipboardFirst : 0U) |
                                          (end ? W::ClipboardLast : 0U) | FilesBits,
                                   std::string_view(long_list).substr(offset, take)),
                             0);
        }
        CHECK(last == Outcome::Dropped);
        CHECK(store.Bytes() == "1:2 /x\n");
    }
    SECTION("Clear returns the kind to Text")
    {
        store.Clear();
        CHECK(store.Kind() == W::ClipboardKind::Text);
        CHECK(store.Bytes().empty());
    }
}

TEST_CASE("clipboard: a set has 2 s to finish", "[clipboard]")
{
    ClipboardStore store;
    CHECK(store.Set(1, Chunk(2, W::ClipboardFirst, "x"), 100) == Outcome::Pending);
    CHECK(store.Deadline() == 2100);
    CHECK(store.Set(1, Chunk(2, W::ClipboardLast, "x"), 2099) == Outcome::Stored);
    CHECK(store.Bytes() == "xx");
    REQUIRE(store.Set(1, Chunk(3, W::ClipboardFirst, "y"), 5000) == Outcome::Pending);
    CHECK(store.Set(1, Chunk(3, W::ClipboardLast, "y"), 7000) == Outcome::Dropped);
    CHECK(store.Bytes() == "xx");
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
        CHECK(store.Bytes().size() == (extra == 0 ? W::MaxClipboardBytes : 0));
    }
}

TEST_CASE("clipboard: Clear empties it and moves the generation", "[clipboard]")
{
    ClipboardStore store;
    REQUIRE(SetWhole(store, 1, 1, "x") == Outcome::Stored);
    const uint64_t generation = store.Generation();
    store.Clear();
    CHECK(store.Bytes().empty());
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
        const uint32_t kind_bits = random() % 3 == 0 ? FilesBits : 0U;
        std::string_view body = cut;
        if (kind_bits != 0 && random() % 2 == 0)
        {
            body = random() % 4 == 0 ? "1:2 bad\n" : "1:2 /x\n";
        }
        W::ClipboardSet chunk = Chunk(random() % 3, random() % 4 | kind_bits, body);
        if (random() % 50 == 0)
        {
            store.Expire(now);
        }
        stored += store.Set(random() % 2, chunk, now) == Outcome::Stored ? 1 : 0;
        REQUIRE(store.Bytes().size() <= W::MaxClipboardBytes);
        REQUIRE(store.Bytes().find('\0') == std::string::npos);
        if (store.Kind() == W::ClipboardKind::Files)
        {
            std::vector<FeatherOS::UI::FileListEntry> entries;
            REQUIRE(FeatherOS::UI::DecodeFileList(store.Bytes(), &entries));
        }
        else
        {
            REQUIRE(W::ValidUtf8(store.Bytes().data(), store.Bytes().size()));
        }
    }
    CHECK(stored > 100);
}

namespace
{

class FakeRemote final : public FeatherOS::UI::ClipboardRemote
{
public:
    bool Send(W::ClipboardKind kind, std::string_view bytes) override
    {
        sent.emplace_back(bytes);
        kinds.push_back(kind);
        return accept;
    }
    void Ask() override
    {
        ++asks;
    }
    std::vector<std::string> sent;
    std::vector<W::ClipboardKind> kinds;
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
    Clipboard::Deliver(W::ClipboardKind::Text, "from far");
    CHECK(pasted == "from far");
    CHECK(Clipboard::Get() == "from far");

    SECTION("an answer with no open ask changes nothing")
    {
        Clipboard::Deliver(W::ClipboardKind::Text, "unasked");
        CHECK(Clipboard::Get() == "from far");
    }
    SECTION("a cancelled ask is not answered")
    {
        pasted.clear();
        CHECK(!Clipboard::Ask(&owner, [&pasted](const std::string& text) { pasted = text; }));
        Clipboard::Cancel(&owner);
        Clipboard::Deliver(W::ClipboardKind::Text, "late");
        CHECK(pasted.empty());
        CHECK(Clipboard::Get() == "from far");
    }
    SECTION("Cancel by another owner leaves the ask")
    {
        pasted.clear();
        int other = 0;
        CHECK(!Clipboard::Ask(&owner, [&pasted](const std::string& text) { pasted = text; }));
        Clipboard::Cancel(&other);
        Clipboard::Deliver(W::ClipboardKind::Text, "kept ask");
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
    Clipboard::Deliver(W::ClipboardKind::Text, "theirs");
    Clipboard::Cancel(&owner);

    Clipboard::Set(big);
    Clipboard::Deliver(W::ClipboardKind::Text, "late answer");
    CHECK(paste() == big);

    Clipboard::SetRemote(nullptr);
    Clipboard::Clear();
}

TEST_CASE("clipboard T6: SetFiles sends the Files kind and AskContent gives the entries back",
          "[clipboard]")
{
    using FeatherOS::UI::Clipboard;
    using FeatherOS::UI::ClipboardContent;
    using FeatherOS::UI::DecodeFileList;
    using FeatherOS::UI::FileListEntry;
    FakeRemote remote;
    Clipboard::SetRemote(&remote);
    const std::vector<FileListEntry> entries = {{7, 8, "/media/usb/a b"}, {1, 2, "/home/x"}};
    REQUIRE(Clipboard::SetFiles(entries));
    REQUIRE(remote.sent.size() == 1);
    CHECK(remote.kinds[0] == W::ClipboardKind::Files);

    std::optional<ClipboardContent> got;
    int owner = 0;
    CHECK(!Clipboard::AskContent(&owner, [&got](const ClipboardContent& content) { got = content; }));
    CHECK(remote.asks == 1);
    Clipboard::Deliver(W::ClipboardKind::Files, remote.sent[0]);
    REQUIRE(got.has_value());
    CHECK(got->kind == W::ClipboardKind::Files);
    std::vector<FileListEntry> back;
    REQUIRE(DecodeFileList(got->bytes, &back));
    REQUIRE(back.size() == 2);
    CHECK(back[0].volume == 7);
    CHECK(back[0].node == 8);
    CHECK(back[0].path == "/media/usb/a b");
    CHECK(back[1].path == "/home/x");

    SECTION("a text consumer gets the paths")
    {
        CHECK(Clipboard::Get() == "/media/usb/a b\n/home/x");
        std::string pasted;
        CHECK(!Clipboard::Ask(&owner, [&pasted](const std::string& text) { pasted = text; }));
        Clipboard::Deliver(W::ClipboardKind::Files, remote.sent[0]);
        CHECK(pasted == "/media/usb/a b\n/home/x");
    }
    SECTION("without a remote the content is at once")
    {
        Clipboard::SetRemote(nullptr);
        const std::optional<ClipboardContent> now =
            Clipboard::AskContent(&owner, [](const ClipboardContent&) {});
        REQUIRE(now.has_value());
        CHECK(now->kind == W::ClipboardKind::Files);
        CHECK(now->bytes == remote.sent[0]);
    }
    Clipboard::SetRemote(nullptr);
    Clipboard::Clear();
}

TEST_CASE("clipboard T6: a text consumer never sees a path that is not UTF-8", "[clipboard]")
{
    using FeatherOS::UI::Clipboard;
    FakeRemote remote;
    Clipboard::SetRemote(&remote);
    int owner = 0;
    std::string pasted = "unset";
    const auto paste = [&](const std::string& bytes)
    {
        pasted = "unset";
        REQUIRE(!Clipboard::Ask(&owner, [&pasted](const std::string& text) { pasted = text; }));
        Clipboard::Deliver(W::ClipboardKind::Files, bytes);
        return pasted;
    };
    CHECK(paste("1:2 /a\n3:4 /b\xFF\n5:6 /c\n") == "/a\n/c");
    CHECK(paste("3:4 /b\xFF\n") == "");
    CHECK(paste("1:2 /\xC3\xA9\n") == "/\xC3\xA9");
    Clipboard::SetRemote(nullptr);
    Clipboard::Clear();
}

TEST_CASE("clipboard T6: a Files list that does not decode is delivered as empty text",
          "[clipboard]")
{
    using FeatherOS::UI::Clipboard;
    using FeatherOS::UI::ClipboardContent;
    FakeRemote remote;
    Clipboard::SetRemote(&remote);
    int owner = 0;
    for (const std::string& bad : {std::string("not a list\n"), std::string(), std::string("1:2 /x"),
                                   std::string("1:2 /x\0y\n", 9),
                                   std::string(FeatherOS::UI::MaxFileListBytes + 1, 'x')})
    {
        std::optional<ClipboardContent> got;
        REQUIRE(!Clipboard::AskContent(&owner, [&got](const ClipboardContent& c) { got = c; }));
        Clipboard::Deliver(W::ClipboardKind::Files, bad);
        REQUIRE(got.has_value());
        CHECK(got->kind == W::ClipboardKind::Text);
        CHECK(got->bytes.empty());
        CHECK(Clipboard::Get().empty());
    }
    Clipboard::SetRemote(nullptr);
    Clipboard::Clear();
}

TEST_CASE("clipboard T6: SetFiles of an entry that cannot be encoded changes nothing", "[clipboard]")
{
    using FeatherOS::UI::Clipboard;
    using FeatherOS::UI::FileListEntry;
    FakeRemote remote;
    Clipboard::SetRemote(&remote);
    Clipboard::Set("before");
    REQUIRE(remote.sent.size() == 1);
    CHECK(!Clipboard::SetFiles({FileListEntry{1, 2, "/a\nb"}}));
    CHECK(!Clipboard::SetFiles({}));
    CHECK(!Clipboard::SetFiles({FileListEntry{1, 2, "relative"}}));
    CHECK(Clipboard::Get() == "before");
    CHECK(remote.sent.size() == 1);
    Clipboard::SetRemote(nullptr);
    Clipboard::Clear();
}

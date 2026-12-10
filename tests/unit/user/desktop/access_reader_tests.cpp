// The reader's side of the wire against a scripted compositor: what it takes, and what a hostile
// or broken one cannot make it believe (ui-text-accessibility.md 2.3, "Untrusted both ways").

#include "user/desktop/client/access_reader.h"
#include "user/desktop/wire/encoder.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;

class ScriptedPeer final : public D::Peer
{
public:
    Io Read(uint8_t* buffer, size_t capacity, size_t* count) override
    {
        if (m_in.empty())
        {
            return m_closed ? Io::Closed : Io::WouldBlock;
        }
        const size_t take = std::min(capacity, m_in.size());
        for (size_t at = 0; at < take; ++at)
        {
            buffer[at] = m_in.front();
            m_in.pop_front();
        }
        *count = take;
        return Io::Done;
    }
    Io Write(const uint8_t* bytes, size_t length, size_t* count) override
    {
        m_out.insert(m_out.end(), bytes, bytes + length);
        *count = length;
        return Io::Done;
    }
    Io WriteWithDescriptor(const uint8_t*, size_t, int, size_t*) override
    {
        return Io::Failed;
    }
    uint32_t Wait(uint32_t, int) override
    {
        return Readable;
    }
    int64_t NowMilliseconds() override
    {
        return 0;
    }
    int Descriptor() const override
    {
        return -1;
    }
    void Close() override {}
    bool CreateMemory(uint64_t, int*, uint32_t**) override
    {
        return false;
    }
    void Unmap(uint32_t*, uint64_t) override {}
    void CloseDescriptor(int) override {}

    template <typename Body> void Relay(const Body& body)
    {
        uint8_t bytes[W::MaxMessageSize];
        const size_t size = W::EncodeRelayed(0, body, bytes, sizeof(bytes));
        REQUIRE(size != 0);
        m_in.insert(m_in.end(), bytes, bytes + size);
    }
    template <typename Body> void Event(const Body& body)
    {
        uint8_t bytes[W::MaxMessageSize];
        const size_t size = W::Encode(0, body, bytes, sizeof(bytes));
        REQUIRE(size != 0);
        m_in.insert(m_in.end(), bytes, bytes + size);
    }
    void Raw(const std::vector<uint8_t>& bytes)
    {
        m_in.insert(m_in.end(), bytes.begin(), bytes.end());
    }
    void Close(bool closed)
    {
        m_closed = closed;
    }
    const std::vector<uint8_t>& Written() const
    {
        return m_out;
    }

private:
    std::deque<uint8_t> m_in;
    std::vector<uint8_t> m_out;
    bool m_closed = false;
};

struct Rig
{
    ScriptedPeer peer;
    D::WireLink link{&peer};
    D::AccessReader reader{link};
    size_t waits = 0;

    Rig()
    {
        link.SetWait([this] { ++waits; }, 5);
    }
};

W::AccessNode GoodNode(uint32_t serial, uint32_t widget, uint32_t sub)
{
    W::AccessNode node = {};
    node.serial = serial;
    node.status = W::AccessOk;
    node.widget = widget;
    node.sub = sub;
    node.role = 4;
    node.states = 3;
    node.caret = W::AccessNone;
    node.anchor = W::AccessNone;
    node.width = 10;
    node.height = 5;
    std::strcpy(node.identifier, "id1");
    return node;
}

W::AccessString GoodString(uint32_t serial, uint32_t kind, uint32_t offset, uint32_t total,
                           const char* text)
{
    W::AccessString body = {};
    body.serial = serial;
    body.status = W::AccessOk;
    body.kind = kind;
    body.offset = offset;
    body.total = total;
    std::strcpy(body.text, text);
    return body;
}

} // namespace

TEST_CASE("access reader: a node reply is read into a plain struct", "[access][reader]")
{
    Rig rig;
    rig.peer.Relay(GoodNode(1, 5, 6));
    D::AccessNodeInfo info;
    REQUIRE(rig.reader.Node(3, {5, 6}, &info) == D::AccessResult::Ok);
    CHECK(info.id.widget == 5);
    CHECK(info.id.sub == 6);
    CHECK(info.role == 4);
    CHECK(info.width == 10);
    CHECK(info.identifier == "id1");
    // The query went out whole and valid.
    W::Decoder sent(W::Direction::Requests);
    REQUIRE(sent.Feed(rig.peer.Written().data(), rig.peer.Written().size()) ==
            rig.peer.Written().size());
    W::Message message;
    REQUIRE(sent.Next(&message) == W::DecodeStatus::Ready);
    CHECK(message.opcode == W::Opcode::AccessQuery);
    CHECK(message.body.access_query.window == 3);
    CHECK(message.body.access_query.widget == 5);
    CHECK(message.body.access_query.kind == W::QueryNode);
}

TEST_CASE("access reader: a status that is not Ok comes back as itself", "[access][reader]")
{
    for (uint32_t status : {W::AccessNoSuchNode, W::AccessRefused, W::AccessTimeout, W::AccessGone,
                            W::AccessBusy})
    {
        CAPTURE(status);
        Rig rig;
        W::AccessNode node = {};
        node.serial = 1;
        node.status = status;
        rig.peer.Relay(node);
        D::AccessNodeInfo info;
        CHECK(static_cast<uint32_t>(rig.reader.Node(0, {1, 0}, &info)) == status);
    }
}

TEST_CASE("access reader: no reply is NoReply after the polls, and a late one is not taken for the next",
          "[access][reader]")
{
    Rig rig;
    D::AccessNodeInfo info;
    CHECK(rig.reader.Node(0, {1, 0}, &info) == D::AccessResult::NoReply);
    CHECK(rig.waits == 5);
    rig.peer.Relay(GoodNode(1, 1, 0));
    rig.peer.Relay(GoodNode(2, 7, 0));
    REQUIRE(rig.reader.Node(0, {7, 0}, &info) == D::AccessResult::Ok);
    CHECK(info.id.widget == 7);
}

TEST_CASE("access reader: a reply that is not for what was asked is Invalid", "[access][reader]")
{
    SECTION("another node")
    {
        Rig rig;
        rig.peer.Relay(GoodNode(1, 9, 0));
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {5, 0}, &info) == D::AccessResult::Invalid);
    }
    SECTION("a role the protocol does not have")
    {
        Rig rig;
        W::AccessNode node = GoodNode(1, 5, 0);
        node.role = 200;
        rig.peer.Relay(node);
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {5, 0}, &info) == D::AccessResult::Invalid);
    }
    SECTION("more children than a reader will list")
    {
        Rig rig;
        W::AccessNode node = GoodNode(1, 5, 0);
        node.child_count = D::AccessReader::MaxChildTotal + 1;
        rig.peer.Relay(node);
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {5, 0}, &info) == D::AccessResult::Invalid);
    }
    SECTION("a status that does not exist")
    {
        Rig rig;
        W::AccessNode node = {};
        node.serial = 1;
        node.status = 77;
        rig.peer.Relay(node);
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {5, 0}, &info) == D::AccessResult::Invalid);
    }
    SECTION("a child list for another page, a node 0 or past the limit")
    {
        W::AccessChildren page = {};
        page.serial = 1;
        page.first = 64;
        page.count = 1;
        page.total = 65;
        page.children[0] = {5, 0};
        {
            Rig rig;
            rig.peer.Relay(page);
            D::AccessChildPage out;
            CHECK(rig.reader.Children(0, {1, 0}, 0, &out) == D::AccessResult::Invalid);
        }
        page.first = 0;
        page.total = 1;
        page.children[0] = {0, 3};
        {
            Rig rig;
            rig.peer.Relay(page);
            D::AccessChildPage out;
            CHECK(rig.reader.Children(0, {1, 0}, 0, &out) == D::AccessResult::Invalid);
        }
        page.children[0] = {5, 0};
        page.total = D::AccessReader::MaxChildTotal + 1;
        {
            Rig rig;
            rig.peer.Relay(page);
            D::AccessChildPage out;
            CHECK(rig.reader.Children(0, {1, 0}, 0, &out) == D::AccessResult::Invalid);
        }
    }
    SECTION("a string of another kind or offset")
    {
        Rig rig;
        rig.peer.Relay(GoodString(1, W::StringValue, 0, 3, "abc"));
        std::string piece;
        uint32_t total = 0;
        CHECK(rig.reader.String(0, {5, 0}, W::StringName, 0, &piece, &total) ==
              D::AccessResult::Invalid);
        rig.peer.Relay(GoodString(2, W::StringName, 1, 3, "bc"));
        CHECK(rig.reader.String(0, {5, 0}, W::StringName, 0, &piece, &total) ==
              D::AccessResult::Invalid);
    }
}

TEST_CASE("access reader: a string comes in pieces and a stalled piece ends it", "[access][reader]")
{
    {
        Rig rig;
        rig.peer.Relay(GoodString(1, W::StringName, 0, 5, "abc"));
        rig.peer.Relay(GoodString(2, W::StringName, 3, 5, "de"));
        std::string text;
        uint32_t total = 0;
        REQUIRE(rig.reader.WholeString(0, {5, 0}, W::StringName, 100, &text, &total) ==
                D::AccessResult::Ok);
        CHECK(text == "abcde");
        CHECK(total == 5);
    }
    {
        Rig rig;
        rig.peer.Relay(GoodString(1, W::StringName, 0, 5, "abc"));
        rig.peer.Relay(GoodString(2, W::StringName, 3, 5, ""));
        std::string text;
        CHECK(rig.reader.WholeString(0, {5, 0}, W::StringName, 100, &text) ==
              D::AccessResult::Invalid);
    }
    {
        Rig rig;
        rig.peer.Relay(GoodString(1, W::StringName, 0, 5, "abc"));
        std::string text;
        CHECK(rig.reader.WholeString(0, {5, 0}, W::StringName, 2, &text) == D::AccessResult::Ok);
        CHECK(text == "ab");
    }
}

TEST_CASE("access reader: an Error ends it, Ping is answered, garbage and floods are bounded",
          "[access][reader]")
{
    SECTION("an Error event")
    {
        Rig rig;
        W::Error error = {};
        error.code = static_cast<uint32_t>(W::ErrorCode::NotPermitted);
        rig.peer.Event(error);
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {1, 0}, &info) == D::AccessResult::Closed);
        CHECK(rig.link.ErrorCode() == static_cast<uint32_t>(W::ErrorCode::NotPermitted));
        CHECK_FALSE(rig.link.Alive());
        CHECK(rig.reader.Node(0, {1, 0}, &info) == D::AccessResult::Closed);
    }
    SECTION("a reply that came before the Error is still taken")
    {
        Rig rig;
        rig.peer.Relay(GoodNode(1, 1, 0));
        W::Error error = {};
        error.code = static_cast<uint32_t>(W::ErrorCode::NotPermitted);
        rig.peer.Event(error);
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {1, 0}, &info) == D::AccessResult::Ok);
    }
    SECTION("Ping")
    {
        Rig rig;
        rig.peer.Event(W::Ping{41});
        rig.link.Service();
        W::Decoder sent(W::Direction::Requests);
        REQUIRE(sent.Feed(rig.peer.Written().data(), rig.peer.Written().size()) ==
                rig.peer.Written().size());
        W::Message message;
        REQUIRE(sent.Next(&message) == W::DecodeStatus::Ready);
        CHECK(message.opcode == W::Opcode::Pong);
        CHECK(message.body.pong.serial == 41);
    }
    SECTION("bytes that are no message")
    {
        Rig rig;
        rig.peer.Raw(std::vector<uint8_t>(64, 0xFF));
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {1, 0}, &info) == D::AccessResult::Closed);
    }
    SECTION("a flood of replies nobody asked for")
    {
        Rig rig;
        for (uint32_t serial = 100; serial < 400; ++serial)
        {
            rig.peer.Relay(GoodNode(serial, 1, 0));
        }
        rig.link.Service();
        CHECK(rig.link.Inbox() <= D::WireLink::MaxInbox);
    }
    SECTION("the peer closing")
    {
        Rig rig;
        rig.peer.Close(true);
        D::AccessNodeInfo info;
        CHECK(rig.reader.Node(0, {1, 0}, &info) == D::AccessResult::Closed);
    }
}

TEST_CASE("access reader: an action is answered by AccessDone, and text is checked and never cut",
          "[access][reader]")
{
    {
        Rig rig;
        rig.peer.Relay(W::AccessDone{1, W::AccessOk});
        CHECK(rig.reader.Action(2, {5, 0}, 1, 0, "") == D::AccessResult::Ok);
    }
    {
        Rig rig;
        rig.peer.Relay(W::AccessDone{1, W::AccessRefused});
        CHECK(rig.reader.Action(2, {5, 0}, 1, 0, "") == D::AccessResult::Refused);
    }
    {
        Rig rig;
        rig.peer.Relay(W::AccessDone{1, 99});
        CHECK(rig.reader.Action(2, {5, 0}, 1, 0, "") == D::AccessResult::Invalid);
    }
    {
        Rig rig;
        // A control character is not text: nothing is sent.
        CHECK(rig.reader.Action(2, {5, 0}, 1, 0, std::string("a\x01") + "b") ==
              D::AccessResult::Invalid);
        CHECK(rig.peer.Written().empty());
    }
    {
        Rig rig;
        rig.peer.Relay(W::AccessDone{1, W::AccessOk});
        CHECK(rig.reader.Action(2, {5, 0}, 1, 0, std::string(255, 'x')) == D::AccessResult::Ok);
    }
    {
        // Half a value is not set: a text that does not fit is refused before it is sent.
        Rig rig;
        CHECK(rig.reader.Action(2, {5, 0}, 1, 0, std::string(256, 'x')) ==
              D::AccessResult::Invalid);
        CHECK(rig.peer.Written().empty());
    }
}

TEST_CASE("tester clock: an answer sets the time, and what is wrong with one is a failure",
          "[access][reader]")
{
    const auto answer = [](uint32_t serial, uint32_t status, uint32_t now)
    {
        W::Advanced body = {};
        body.serial = serial;
        body.status = status;
        body.now_low = now;
        return body;
    };
    {
        Rig rig;
        D::TesterClock clock(rig.link);
        rig.peer.Event(answer(1, W::AdvanceDone, 5000));
        W::Advanced out = {};
        CHECK(clock.Advance(20, &out));
        CHECK(clock.Now() == 5000);
        CHECK(clock.Failure() == D::AccessResult::Ok);
        rig.peer.Event(answer(2, W::AdvanceDone, 4000));
        CHECK_FALSE(clock.Advance(20, &out));
        CHECK(clock.Failure() == D::AccessResult::Invalid);
        CHECK(clock.Now() == 5000);
    }
    {
        Rig rig;
        D::TesterClock clock(rig.link);
        rig.peer.Event(answer(1, W::AdvanceBusy, 10));
        W::Advanced out = {};
        CHECK_FALSE(clock.Advance(20, &out));
        CHECK(out.status == W::AdvanceBusy);
        CHECK(clock.Failure() == D::AccessResult::Refused);
    }
    {
        Rig rig;
        D::TesterClock clock(rig.link);
        rig.peer.Event(answer(9, W::AdvanceDone, 10));
        W::Advanced out = {};
        CHECK_FALSE(clock.Advance(20, &out));
        CHECK(clock.Failure() == D::AccessResult::NoReply);
        CHECK_FALSE(clock.Advance(W::MaxAdvanceMs + 1, &out));
        CHECK(clock.Failure() == D::AccessResult::Invalid);
    }
}

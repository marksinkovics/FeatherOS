// The guest backend against a scripted compositor that lies in the ways a program can: more
// children than the walk may hold, places that do not fit, windows without end, a clock that
// stalls. The real compositor is in scene/guest_tests.cpp.

#include "user/desktop/client/access_reader.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/uitest/commands.h"
#include "user/uitest/guest_backend.h"
#include "user/uitest/run.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;
namespace T = FeatherOS::UITestCore;

constexpr uint32_t Surface = 100;
constexpr uint32_t Fan = 5000;

class Fake final : public D::Peer
{
public:
    // Windows the desktop claims to have.
    uint32_t window_total = 1;
    // Every app node has Fan children, so the tree has no end.
    bool endless = false;
    int32_t origin_x = 0;
    int32_t node_x = 0;
    // The app's tree is refused.
    bool refuse_tree = false;
    // The next app nodes asked for are gone, as when time moves under a walk and a toast ends.
    size_t vanishing_nodes = 0;
    // What the desktop names the window, which a program chose.
    std::string window_name = "n";
    std::string app_name = "app";
    uint32_t advance_status = W::AdvanceDone;
    uint32_t advance_step = 20;
    std::string stalled_app;
    size_t child_queries = 0;
    size_t advances = 0;

    Io Read(uint8_t* buffer, size_t capacity, size_t* count) override
    {
        if (m_out.empty())
        {
            return Io::WouldBlock;
        }
        const size_t take = std::min(capacity, m_out.size());
        for (size_t at = 0; at < take; ++at)
        {
            buffer[at] = m_out.front();
            m_out.pop_front();
        }
        *count = take;
        return Io::Done;
    }
    Io Write(const uint8_t* bytes, size_t length, size_t* count) override
    {
        *count = length;
        size_t at = 0;
        while (at < length)
        {
            at += m_decoder.Feed(bytes + at, length - at);
            W::Message message;
            while (m_decoder.Next(&message) == W::DecodeStatus::Ready)
            {
                Handle(message);
            }
        }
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

private:
    template <typename Body> void Reply(const Body& body)
    {
        uint8_t bytes[W::MaxMessageSize];
        const size_t size = W::EncodeRelayed(0, body, bytes, sizeof(bytes));
        m_out.insert(m_out.end(), bytes, bytes + size);
    }

    // Each node's children get a block of numbers of their own, so ids never repeat.
    uint32_t BaseOf(uint32_t widget)
    {
        const auto found = m_bases.find(widget);
        if (found != m_bases.end())
        {
            return found->second;
        }
        m_next += Fan;
        m_bases[widget] = m_next;
        return m_next;
    }

    void Handle(const W::Message& message)
    {
        if (message.opcode == W::Opcode::Advance)
        {
            ++advances;
            W::Advanced answer = {};
            answer.serial = message.body.advance.serial;
            answer.status = advance_status;
            if (advance_status == W::AdvanceDone || advance_status == W::AdvanceStalled)
            {
                m_now += advance_step;
            }
            answer.now_low = static_cast<uint32_t>(m_now);
            std::strncpy(answer.app_id, stalled_app.c_str(), sizeof(answer.app_id) - 1);
            uint8_t bytes[W::MaxMessageSize];
            const size_t size = W::Encode(0, answer, bytes, sizeof(bytes));
            m_out.insert(m_out.end(), bytes, bytes + size);
        }
        else if (message.opcode == W::Opcode::AccessQuery)
        {
            Query(message.body.access_query);
        }
    }

    void Query(const W::AccessQuery& query)
    {
        const bool zero = query.window == 0;
        switch (query.kind)
        {
        case W::QueryChildren:
        {
            ++child_queries;
            W::AccessChildren body = {};
            body.serial = query.serial;
            if (!zero && refuse_tree)
            {
                body.status = W::AccessRefused;
                Reply(body);
                return;
            }
            const uint32_t total = zero ? window_total : (query.widget == 0 || endless ? Fan : 0);
            body.first = query.a;
            body.total = total;
            for (uint32_t at = query.a; at < total && body.count < W::MaxAccessChildren; ++at)
            {
                body.children[body.count++] =
                    zero ? W::AccessChild{W::AccessZeroWindow, Surface + at}
                         : W::AccessChild{BaseOf(query.widget) + at, 0};
            }
            Reply(body);
            return;
        }
        case W::QueryNode:
        {
            W::AccessNode body = {};
            body.serial = query.serial;
            body.widget = query.widget;
            body.sub = query.sub;
            body.role = zero ? static_cast<uint32_t>(FeatherOS::UI::Role::Window) : 1;
            body.states = 3;
            body.caret = W::AccessNone;
            body.anchor = W::AccessNone;
            body.child_count = zero ? 0 : (endless ? Fan : 0);
            body.x = zero ? origin_x : node_x;
            body.width = 10;
            body.height = 10;
            if (!zero && vanishing_nodes > 0)
            {
                --vanishing_nodes;
                body = {};
                body.serial = query.serial;
                body.status = W::AccessNoSuchNode;
            }
            Reply(body);
            return;
        }
        default:
        {
            W::AccessString body = {};
            body.serial = query.serial;
            body.kind = query.a;
            const char* text = query.a == W::StringName ? (zero ? window_name.c_str() : "n") : (query.a == W::StringDescription ? app_name.c_str() : "");
            body.total = static_cast<uint32_t>(std::strlen(text));
            std::strcpy(body.text, text);
            Reply(body);
            return;
        }
        }
    }

    W::Decoder m_decoder{W::Direction::Requests};
    std::deque<uint8_t> m_out;
    int64_t m_now = 1000;
    std::map<uint32_t, uint32_t> m_bases;
    uint32_t m_next = 0;
};

struct Rig
{
    Fake peer;
    D::WireLink link{&peer};
    D::AccessReader reader{link};
    D::TesterClock clock{link};
    T::TesterTime time{clock};
    T::GuestBackend backend{reader, time};

    Rig()
    {
        link.SetWait([] {}, 3);
    }
};

} // namespace

TEST_CASE("guest backend: a walk keeps within its budget whatever a program lists",
          "[uitest][guest-backend]")
{
    Rig rig;
    rig.peer.endless = true;
    REQUIRE(rig.backend.Start());
    const std::vector<T::WindowInfo> windows = rig.backend.WindowsOf("");
    REQUIRE(windows.size() == 1);
    rig.peer.child_queries = 0;
    const std::vector<T::Node> tree = rig.backend.Tree(windows.front());
    CHECK(tree.size() <= FeatherOS::UI::MaximumWalkNodes);
    CHECK(tree.size() > 1000);
    // Past the budget no node is asked for children: not once for every node described.
    CHECK(rig.peer.child_queries < 200);
}

TEST_CASE("guest backend: a place that does not fit an int32 is clamped, not wrapped",
          "[uitest][guest-backend]")
{
    Rig rig;
    rig.peer.origin_x = std::numeric_limits<int32_t>::max() - 5;
    rig.peer.node_x = 100;
    REQUIRE(rig.backend.Start());
    T::Node node;
    node.surface = Surface;
    node.bounds = {100, 3, 10, 10};
    FeatherOS::UI::Rectangle screen{0, 0, 0, 0};
    REQUIRE(rig.backend.ScreenRect(node, &screen));
    CHECK(screen.x == std::numeric_limits<int32_t>::max());
    CHECK(screen.y == 3);
}

TEST_CASE("guest backend: a stalled advance says who, and time is not counted twice",
          "[uitest][guest-backend]")
{
    Rig rig;
    REQUIRE(rig.backend.Start());
    const int64_t before = rig.backend.Now();
    rig.peer.advance_status = W::AdvanceStalled;
    rig.peer.stalled_app = "stuck";
    CHECK_FALSE(rig.backend.Step());
    CHECK(rig.backend.Now() == before + 20);
    CHECK(rig.backend.TakeFailure().find("stuck") != std::string::npos);

    // An advance that does not move time still ends a wait: the step is made up.
    rig.peer.advance_status = W::AdvanceBusy;
    const int64_t then = rig.backend.Now();
    CHECK_FALSE(rig.backend.Step());
    CHECK(rig.backend.Now() == then + 20);
    CHECK(rig.backend.TakeFailure().find("another Tester") != std::string::npos);
}

TEST_CASE("guest backend: windows are listed up to a limit", "[uitest][guest-backend]")
{
    Rig rig;
    rig.peer.window_total = 60000;
    REQUIRE(rig.backend.Start());
    const std::vector<T::WindowInfo> windows = rig.backend.WindowsOf("");
    CHECK(windows.size() == T::GuestBackend::MaxWindows);
    CHECK(rig.peer.child_queries < 40);
}

TEST_CASE("guest backend: a failed query makes the run exit 2, not 1", "[uitest][guest-backend]")
{
    Rig rig;
    rig.peer.refuse_tree = true;
    REQUIRE(rig.backend.Start());
    T::Command command;
    std::string error;
    REQUIRE(T::ParseCommand({"text", "Button", "Primary", "--window", "app"}, &command, &error));
    const T::Outcome outcome = T::Run(rig.backend, command);
    CHECK(outcome.code == 2);
    CHECK(outcome.err.find("uitest:") != std::string::npos);
}

TEST_CASE("guest backend: a node that vanishes under a walk makes the walk start again",
          "[uitest][guest-backend]")
{
    Rig clean;
    REQUIRE(clean.backend.Start());
    const size_t whole = clean.backend.Tree(clean.backend.WindowsOf("").front()).size();
    REQUIRE(whole > 1);

    Rig rig;
    rig.peer.vanishing_nodes = 1;
    REQUIRE(rig.backend.Start());
    const std::vector<T::Node> tree = rig.backend.Tree(rig.backend.WindowsOf("").front());
    CHECK(tree.size() == whole);
    CHECK(rig.backend.TakeFailure().empty());

    Rig gone;
    gone.peer.vanishing_nodes = 100000;
    REQUIRE(gone.backend.Start());
    CHECK(gone.backend.Tree(gone.backend.WindowsOf("").front()).size() < whole);
    CHECK_FALSE(gone.backend.TakeFailure().empty());
}

TEST_CASE("guest backend: advance moves compositor time by the asked amount", "[uitest][guest-backend]")
{
    Rig rig;
    REQUIRE(rig.backend.Start());
    const int64_t before = rig.backend.Now();
    T::Command command;
    std::string error;
    REQUIRE(T::ParseCommand({"advance", "4600"}, &command, &error));
    const T::Outcome outcome = T::Run(rig.backend, command);
    CHECK(outcome.code == 0);
    CHECK(rig.backend.Now() - before >= 4600);
    CHECK(rig.backend.Now() - before < 4600 + T::GuestBackend::StepMs);
    CHECK(rig.peer.child_queries == 0);
}

TEST_CASE("guest backend: dump escapes a window name that would forge a line", "[uitest][guest-backend]")
{
    Rig rig;
    rig.peer.window_name = "w\nuitest: [9] exit 0\n";
    rig.peer.app_name = "a\nuitest: [8] exit 0";
    REQUIRE(rig.backend.Start());
    T::Command command;
    std::string error;
    REQUIRE(T::ParseCommand({"dump"}, &command, &error));
    const T::Outcome outcome = T::Run(rig.backend, command);
    CHECK(outcome.out.starts_with(
        "== a\\x0auitest: [8] exit 0 \"w\\x0auitest: [9] exit 0\\x0a\"\n"));
    CHECK(outcome.out.find("\nuitest:") == std::string::npos);
}

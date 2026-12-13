// The client's side of the access protocol (M42 A1h, ui-text-accessibility.md 2.3, 2.4; T12): the
// provider's replies, the toolkit's tree through the wire, StaticTree, and a reader that lies.

#include <catch2/catch_test_macros.hpp>

#include "fake_peer.h"
#include "../ui/render_support.h"

#include "user/desktop/client/access_provider.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/static_tree.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/application.h"
#include "user/ui/art.h"
#include "user/ui/connection_hub.h"
#include "user/ui/controls/button.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/controls/text_area.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/gallery.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"
#include "user/ui/window_access.h"
#include "user/ui/window_host.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace D = FeatherOS::Desktop;
namespace W = FeatherOS::Desktop::Wire;
namespace UI = FeatherOS::UI;

using FakePeers::FakePeer;

namespace
{

D::Connection& Opened(D::Connection& connection)
{
    REQUIRE(connection.Open("test"));
    return connection;
}

// A reader's end of the exchange with one client: a message of the server, the replies the client
// wrote back, checked as the compositor checks them.
class Asker
{
public:
    Asker(FakePeer& peer, std::function<void()> pump, uint32_t surface)
        : m_peer(peer), m_pump(std::move(pump)), m_surface(surface)
    {
    }

    uint32_t Surface() const { return m_surface; }
    void SetSurface(uint32_t surface) { m_surface = surface; }
    uint32_t Serial() const { return m_serial; }

    std::optional<W::Message> Ask(W::AccessQuery query, W::Opcode reply, bool step = true)
    {
        query.serial = ++m_serial;
        const size_t before = m_peer.requests.size();
        m_peer.SayRelayed(m_surface, query);
        if (step)
        {
            m_peer.now += 1;
        }
        m_pump();
        return Find(before, reply, query.serial);
    }

    std::optional<W::AccessNode> Node(uint32_t widget, uint32_t sub, uint32_t kind = W::QueryNode,
                                      uint32_t a = 0, uint32_t b = 0)
    {
        const auto message = Ask({0, 0, widget, sub, kind, a, b, 0}, W::Opcode::AccessNode);
        if (!message)
        {
            return std::nullopt;
        }
        CHECK(W::ValidAccessNode(message->body.access_node));
        return message->body.access_node;
    }

    std::optional<W::AccessChildren> Children(uint32_t widget, uint32_t sub, uint32_t first)
    {
        const auto message =
            Ask({0, 0, widget, sub, W::QueryChildren, first, 0, 0}, W::Opcode::AccessChildren);
        if (!message)
        {
            return std::nullopt;
        }
        CHECK(W::ValidAccessChildren(message->body.access_children));
        return message->body.access_children;
    }

    std::optional<W::AccessString> String(uint32_t widget, uint32_t sub, uint32_t kind,
                                          uint32_t offset = 0)
    {
        const auto message = Ask({0, 0, widget, sub, W::QueryString, kind, offset, 0},
                                 W::Opcode::AccessString);
        if (!message)
        {
            return std::nullopt;
        }
        CHECK(W::ValidAccessString(message->body.access_string));
        return message->body.access_string;
    }

    std::optional<W::AccessRange> Range(uint32_t widget, uint32_t sub, uint32_t kind, uint32_t a,
                                        uint32_t b)
    {
        const auto message = Ask({0, 0, widget, sub, kind, a, b, 0}, W::Opcode::AccessRange);
        if (!message)
        {
            return std::nullopt;
        }
        CHECK(W::ValidAccessRange(message->body.access_range));
        return message->body.access_range;
    }

    std::optional<W::AccessDone> Act(uint32_t widget, uint32_t sub, uint32_t action,
                                     int32_t value = 0, const char* text = "")
    {
        W::AccessAction body = {};
        body.serial = ++m_serial;
        body.widget = widget;
        body.sub = sub;
        body.action = action;
        body.value = static_cast<uint32_t>(value);
        W::CopyString(body.text, W::AccessTextLength, text);
        const size_t before = m_peer.requests.size();
        m_peer.SayRelayed(m_surface, body);
        m_peer.now += 1;
        m_pump();
        const auto message = Find(before, W::Opcode::AccessDone, body.serial);
        if (!message)
        {
            return std::nullopt;
        }
        CHECK(W::ValidAccessDone(message->body.access_done));
        return message->body.access_done;
    }

    // Every piece of a string, joined.
    std::string Whole(uint32_t widget, uint32_t sub, uint32_t kind)
    {
        std::string text;
        uint32_t offset = 0;
        for (int piece = 0; piece < 2000; ++piece)
        {
            const auto reply = String(widget, sub, kind, offset);
            if (!reply || reply->status != W::AccessOk)
            {
                break;
            }
            text += reply->text;
            offset = reply->offset + static_cast<uint32_t>(std::strlen(reply->text));
            if (offset >= reply->total)
            {
                break;
            }
        }
        return text;
    }

private:
    std::optional<W::Message> Find(size_t from, W::Opcode opcode, uint32_t serial) const
    {
        for (size_t at = from; at < m_peer.requests.size(); ++at)
        {
            const W::Message& message = m_peer.requests[at];
            if (message.opcode != opcode || message.object != m_surface)
            {
                continue;
            }
            const uint32_t* first = reinterpret_cast<const uint32_t*>(&message.body);
            if (*first == serial)
            {
                return message;
            }
        }
        return std::nullopt;
    }

    FakePeer& m_peer;
    std::function<void()> m_pump;
    uint32_t m_surface;
    uint32_t m_serial = 0;
};

// The toolkit's window behind a client library over the fake server.
struct Rig
{
    FakePeer peer;
    D::Connection connection;
    UI::Application application;
    UI::Window* window = nullptr;
    uint32_t surface = 0;

    Rig() : connection(&peer), application(Opened(connection))
    {
        UITest::UseSystemFonts();
        application.SetStill(true);
    }

    void OpenGallery()
    {
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
        window = application.OpenWindow("gallery", UI::GalleryWindowSize);
        REQUIRE(window != nullptr);
        surface = application.HostOf(window)->GetWindow().Number();
        UI::GalleryOptions options;
        UI::BuildGallery(*window, options);
        Pump();
    }

    void Pump()
    {
        for (int pass = 0; pass < 6; ++pass)
        {
            application.Step();
        }
    }

    Asker Reader() { return Asker(peer, [this] { Pump(); }, surface); }
};

struct Walked
{
    std::string text;
    size_t nodes = 0;
};

// What `uitest dump` does: the root's children, depth first, each through the protocol.
void WalkWire(Asker& reader, uint32_t widget, uint32_t sub, size_t depth, Walked* out)
{
    if (depth > UI::MaximumWalkDepth || out->nodes >= UI::MaximumWalkNodes)
    {
        return;
    }
    for (uint32_t first = 0;; )
    {
        const auto page = reader.Children(widget, sub, first);
        REQUIRE(page.has_value());
        REQUIRE(page->status == W::AccessOk);
        for (uint32_t index = 0; index < page->count; ++index)
        {
            const W::AccessChild child = page->children[index];
            const auto node = reader.Node(child.widget, child.sub);
            REQUIRE(node.has_value());
            REQUIRE(node->status == W::AccessOk);
            const std::string name = reader.Whole(child.widget, child.sub, W::StringName);
            std::string value;
            if (const auto piece = reader.String(child.widget, child.sub, W::StringValue))
            {
                value = piece->text;
            }
            UI::WalkedNode walked;
            walked.depth = depth;
            walked.node.role = static_cast<UI::Role>(node->role);
            walked.node.name = name;
            walked.node.has_range = node->minimum != node->maximum;
            walked.node.number = node->value;
            walked.node.value = walked.node.has_range ? std::string_view() : value;
            walked.node.states = node->states;
            walked.node.bounds = {node->x, node->y, node->width, node->height};
            walked.identifier = node->identifier;
            out->text += UI::DumpNodeLine(walked) + '\n';
            ++out->nodes;
            WalkWire(reader, child.widget, child.sub, depth + 1, out);
        }
        first += page->count;
        if (page->count == 0 || first >= page->total)
        {
            break;
        }
    }
}

std::string DumpThroughWire(Asker& reader)
{
    Walked walked;
    WalkWire(reader, 0, 0, 0, &walked);
    return walked.text;
}

// A model that answers with whatever it likes, all of it wrong.
class Hostile final : public D::AccessProvider
{
public:
    std::string name = "n";
    uint32_t status = W::AccessOk;

protected:
    uint32_t OnNode(uint32_t, D::AccessRef, D::AccessNodeData* data) override
    {
        data->role = 999;
        data->states = 0xFFFFFFFFU & ~D::AccessStateProtected;
        data->actions = 0xFFFFFFFFU;
        data->x = INT32_MAX;
        data->y = INT32_MIN;
        data->width = INT32_MAX;
        data->height = -9;
        data->child_count = 0xFFFFFFFFU;
        data->set_size = 3;
        data->set_index = 77;
        data->minimum = 9;
        data->maximum = -9;
        data->text_length = 0xFFFFFFFFU;
        data->caret = 5;
        data->anchor = 0x7FFFFFFFU;
        data->relation = 99;
        data->name = name;
        data->text = name;
        data->description = "d\x01\x7f";
        data->shortcut = "\xC3\x28";
        data->identifier = "\xE2\x82";
        return status;
    }
    uint32_t OnChildren(uint32_t, D::AccessRef, uint32_t, D::AccessRef* out, uint32_t,
                        uint32_t* count, uint32_t* total) override
    {
        for (uint32_t index = 0; index < W::MaxAccessChildren; ++index)
        {
            out[index] = {index + 1, 0};
        }
        *count = 1000;
        *total = 3;
        return status;
    }
    uint32_t OnNodeAt(uint32_t, int32_t, int32_t, D::AccessRef* ref) override
    {
        *ref = {1, 0};
        return status;
    }
    uint32_t OnRange(uint32_t, D::AccessRef, uint32_t, uint32_t, uint32_t,
                     W::AccessRange* range) override
    {
        range->begin = 9;
        range->end = 3;
        range->count = 99;
        for (W::AccessRectangle& rectangle : range->rectangles)
        {
            rectangle = {INT32_MAX, INT32_MIN, -1, INT32_MAX};
        }
        return status;
    }
    uint32_t OnAction(uint32_t, D::AccessRef, uint32_t, int32_t, std::string_view) override
    {
        return 12345;
    }
};

// A provider alone on a connection, answering as a program without the toolkit does.
struct Alone : D::Listener
{
    FakePeer peer;
    D::Connection connection;
    D::AccessProvider* provider = nullptr;

    Alone() : connection(&peer) { REQUIRE(connection.Open("alone")); connection.SetListener(this); }

    bool OnAccessQuery(uint32_t surface, const W::AccessQuery& query) override
    {
        return provider->Answer(connection, surface, query, connection.NowMilliseconds());
    }
    void OnAccessState(uint32_t flags) override { provider->SetFlags(flags); }
    bool OnAccessAction(uint32_t surface, const W::AccessAction& action) override
    {
        return provider->Perform(connection, surface, action, connection.NowMilliseconds());
    }
    void Pump()
    {
        for (int pass = 0; pass < 4; ++pass)
        {
            connection.Dispatch(0);
        }
    }
    Asker Reader(uint32_t surface) { return Asker(peer, [this] { Pump(); }, surface); }
};

} // namespace

TEST_CASE("access client T12: the gallery through the protocol equals DumpTree", "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    // The gallery sets none: give a few nodes the identifiers a program would.
    uint32_t named = 0;
    for (const UI::WalkedNode& entry : UI::WalkTree(*rig.window))
    {
        if (entry.node.id.sub == 0 && entry.node.id.widget % 3 == 0)
        {
            UI::FindWidget(*rig.window, entry.node.id.widget)
                ->SetIdentifier("id" + std::to_string(++named));
        }
    }
    CHECK(named > 0);
    Asker reader = rig.Reader();
    const std::string dumped = DumpThroughWire(reader);
    const std::string direct = UI::DumpTree(*rig.window);
    CHECK_FALSE(direct.empty());
    CHECK(dumped == direct);
    CHECK(direct.find("#\"") != std::string::npos);
}

TEST_CASE("access client T12: the root's children are the content and the layers",
          "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    Asker reader = rig.Reader();
    const auto root = reader.Node(0, 0);
    REQUIRE(root.has_value());
    CHECK(root->status == W::AccessOk);
    const auto children = reader.Children(0, 0, 0);
    REQUIRE(children.has_value());
    CHECK(children->total == root->child_count);
    CHECK(children->count >= 1);
    const auto node = reader.Node(children->children[0].widget, 0);
    REQUIRE(node.has_value());
    CHECK(node->parent_widget == 0);
    CHECK(node->parent_sub == 0);
}

TEST_CASE("access client T12: the node at a point is the deepest one that is shown",
          "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    Asker reader = rig.Reader();
    const std::vector<UI::WalkedNode> walked = UI::WalkTree(*rig.window);
    const UI::WalkedNode* target = nullptr;
    for (const UI::WalkedNode& entry : walked)
    {
        if (entry.node.role == UI::Role::Button && entry.node.bounds.width > 2 &&
            (entry.node.states & UI::Mask(UI::State::Visible)) != 0)
        {
            target = &entry;
            break;
        }
    }
    REQUIRE(target != nullptr);
    const UI::Rectangle box = target->node.bounds;
    const auto hit = reader.Node(0, 0, W::QueryNodeAtPoint,
                                 static_cast<uint32_t>(box.x + box.width / 2),
                                 static_cast<uint32_t>(box.y + box.height / 2));
    REQUIRE(hit.has_value());
    CHECK(hit->status == W::AccessOk);
    CHECK(hit->widget != 0);
    const auto outside = reader.Node(0, 0, W::QueryNodeAtPoint, 16000, 16000);
    REQUIRE(outside.has_value());
    CHECK(outside->status == W::AccessNoSuchNode);
}

TEST_CASE("access client T12: an action goes through the toolkit's PerformAction",
          "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    Asker reader = rig.Reader();
    const std::vector<UI::WalkedNode> walked = UI::WalkTree(*rig.window);
    const UI::WalkedNode* focusable = nullptr;
    for (const UI::WalkedNode& entry : walked)
    {
        if ((entry.node.actions & UI::Mask(UI::Action::Focus)) != 0 &&
            (entry.node.states & UI::Mask(UI::State::Focused)) == 0 && entry.node.id.sub == 0)
        {
            focusable = &entry;
            break;
        }
    }
    REQUIRE(focusable != nullptr);
    const auto done = reader.Act(focusable->node.id.widget, 0, UI::Mask(UI::Action::Focus));
    REQUIRE(done.has_value());
    CHECK(done->status == W::AccessOk);
    REQUIRE(rig.window->Focus() != nullptr);
    CHECK(rig.window->Focus()->Id() == focusable->node.id.widget);
    // Two bits, none, a bit the wire has no number for, a node nobody has, the root.
    CHECK(reader.Act(focusable->node.id.widget, 0, 3)->status == W::AccessRefused);
    CHECK(reader.Act(focusable->node.id.widget, 0, 0)->status == W::AccessRefused);
    CHECK(reader.Act(focusable->node.id.widget, 0, 1U << 20)->status == W::AccessRefused);
    CHECK(reader.Act(0xFFFFFF, 0, UI::Mask(UI::Action::Focus))->status == W::AccessNoSuchNode);
    CHECK(reader.Act(0, 0, UI::Mask(UI::Action::Focus))->status == W::AccessRefused);
}

TEST_CASE("access client T12: ids that name nothing, ranges and offsets out of bounds",
          "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    Asker reader = rig.Reader();
    for (const uint32_t widget : {0xFFFFFFFFU, 0x7FFFFFFFU, 123456U})
    {
        const auto node = reader.Node(widget, 0xFFFFFFFFU);
        REQUIRE(node.has_value());
        CHECK(node->status == W::AccessNoSuchNode);
        const auto kids = reader.Children(widget, 7, 0);
        REQUIRE(kids.has_value());
        CHECK(kids->status == W::AccessNoSuchNode);
        const auto text = reader.String(widget, 0, W::StringName);
        REQUIRE(text.has_value());
        CHECK(text->status == W::AccessNoSuchNode);
    }
    const auto first = reader.Children(0, 0, 0)->children[0];
    const auto far = reader.Children(0, 0, 0xFFFFFF00U);
    REQUIRE(far.has_value());
    CHECK(far->status == W::AccessOk);
    CHECK(far->count == 0);
    const auto offset = reader.String(first.widget, 0, W::StringName, 0x3FFFF);
    REQUIRE(offset.has_value());
    CHECK(offset->status == W::AccessRefused);
    const auto huge = reader.Range(first.widget, 0, W::QueryRectangles, 0, 0x3FFFF);
    REQUIRE(huge.has_value());
    CHECK(huge->status == W::AccessRefused);
    const auto unit = reader.Range(first.widget, 0, W::QueryUnitRange, 2, 5);
    REQUIRE(unit.has_value());
    CHECK(unit->status == W::AccessRefused);
}

TEST_CASE("access client T12: a flood of queries is answered Busy past the budget",
          "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    Asker reader = rig.Reader();
    uint32_t ok = 0;
    uint32_t busy = 0;
    for (int count = 0; count < 2000; ++count)
    {
        // The clock does not move: every query lands in one window.
        const auto message = reader.Ask({0, 0, 0, 0, W::QueryNode, 0, 0, 0}, W::Opcode::AccessNode,
                                        false);
        REQUIRE(message.has_value());
        REQUIRE(W::ValidAccessNode(message->body.access_node));
        (message->body.access_node.status == W::AccessOk ? ok : busy) += 1;
    }
    CHECK(ok == D::AccessProvider::BudgetQueries);
    CHECK(busy == 2000 - D::AccessProvider::BudgetQueries);
    rig.peer.now += D::AccessProvider::BudgetWindowMs;
    CHECK(reader.Node(0, 0)->status == W::AccessOk);
    CHECK(rig.peer.violations.empty());
}

TEST_CASE("access client T12: random queries of every kind always get a valid reply",
          "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    Asker reader = rig.Reader();
    const std::vector<UI::WalkedNode> walked = UI::WalkTree(*rig.window);
    REQUIRE_FALSE(walked.empty());
    uint64_t state = 0x9E3779B97F4A7C15ULL;
    const auto next = [&state]
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<uint32_t>(state >> 16);
    };
    for (int count = 0; count < 3000; ++count)
    {
        const UI::NodeId id = next() % 4 == 0 ? UI::NodeId{next(), next()}
                                              : walked[next() % walked.size()].node.id;
        const uint32_t kind = 1 + next() % 6;
        uint32_t a = 0;
        uint32_t b = 0;
        W::AccessQuery query = {0, 0, id.widget, id.sub, kind, 0, 0, 0};
        switch (kind)
        {
        case W::QueryChildren:
            a = next() % 100;
            break;
        case W::QueryString:
            a = 1 + next() % 4;
            b = next() % 300;
            break;
        case W::QueryRectangles:
            a = next() % 50;
            b = a + next() % 50;
            break;
        case W::QueryNodeAtPoint:
            a = next() % 1200;
            b = next() % 900;
            break;
        case W::QueryUnitRange:
            a = next() % W::AccessUnitCount;
            b = next() % 100;
            break;
        default:
            break;
        }
        query.a = a;
        query.b = b;
        REQUIRE(W::ValidAccessQuery(query));
        const W::Opcode reply = kind == W::QueryChildren   ? W::Opcode::AccessChildren
                                : kind == W::QueryString   ? W::Opcode::AccessString
                                : kind == W::QueryRectangles || kind == W::QueryUnitRange
                                    ? W::Opcode::AccessRange
                                    : W::Opcode::AccessNode;
        const auto message = reader.Ask(query, reply);
        REQUIRE(message.has_value());
        switch (kind)
        {
        case W::QueryChildren:
            CHECK(W::ValidAccessChildren(message->body.access_children));
            break;
        case W::QueryString:
            CHECK(W::ValidAccessString(message->body.access_string));
            break;
        case W::QueryRectangles:
        case W::QueryUnitRange:
            CHECK(W::ValidAccessRange(message->body.access_range));
            break;
        default:
            CHECK(W::ValidAccessNode(message->body.access_node));
            break;
        }
    }
    CHECK(rig.peer.violations.empty());
    CHECK(rig.application.Disconnected() == false);
}

TEST_CASE("access client T12: a protected field has no value for the reader", "[access-client]")
{
    Rig rig;
    rig.window = rig.application.OpenWindow("login", {200, 60});
    REQUIRE(rig.window != nullptr);
    rig.surface = rig.application.HostOf(rig.window)->GetWindow().Number();
    auto field = std::make_unique<UI::TextField>(*rig.window);
    field->SetProtected(true);
    field->SetText("hunter2");
    field->SetIdentifier("password");
    const uint32_t id = field->Id();
    rig.window->GetRoot().SetContent(std::move(field));
    rig.Pump();
    Asker reader = rig.Reader();
    const auto node = reader.Node(id, 0);
    REQUIRE(node.has_value());
    CHECK((node->states & UI::Mask(UI::State::Protected)) != 0);
    CHECK(std::string(node->identifier) == "password");
    const auto value = reader.String(id, 0, W::StringValue);
    REQUIRE(value.has_value());
    CHECK(value->total == 0);
    CHECK(value->text[0] == 0);
    CHECK(reader.Whole(id, 0, W::StringName).find("hunter2") == std::string::npos);
}

TEST_CASE("access client T12: queries for a window that is ending", "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    Asker reader = rig.Reader();
    UI::Window* second = rig.application.OpenWindow("second", {80, 60});
    REQUIRE(second != nullptr);
    const uint32_t other = rig.application.HostOf(second)->GetWindow().Number();
    Asker second_reader(rig.peer, [&rig] { rig.Pump(); }, other);
    CHECK(second_reader.Node(0, 0)->status == W::AccessOk);
    second->Quit();
    // Between the end and the sweep the answer is Gone or the library's Refused; after it,
    // nothing answers for the surface but the library.
    const auto during = second_reader.Ask({0, 0, 0, 0, W::QueryNode, 0, 0, 0}, W::Opcode::AccessNode);
    REQUIRE(during.has_value());
    CHECK((during->body.access_node.status == W::AccessGone ||
           during->body.access_node.status == W::AccessRefused));
    rig.Pump();
    const auto after = second_reader.Ask({0, 0, 0, 0, W::QueryNode, 0, 0, 0}, W::Opcode::AccessNode);
    REQUIRE(after.has_value());
    CHECK(after->body.access_node.status == W::AccessRefused);
    const auto done = second_reader.Act(0, 0, 1);
    REQUIRE(done.has_value());
    CHECK(done->status == W::AccessRefused);
    // The other window is untouched.
    CHECK(reader.Node(0, 0)->status == W::AccessOk);
}

TEST_CASE("access client T12: events go to the reader only while the server asks for them",
          "[access-client]")
{
    Rig rig;
    rig.OpenGallery();
    std::vector<uint32_t> focusable;
    for (const UI::WalkedNode& entry : UI::WalkTree(*rig.window))
    {
        if ((entry.node.states & UI::Mask(UI::State::Focusable)) != 0 && entry.node.id.sub == 0 &&
            focusable.size() < 4)
        {
            focusable.push_back(entry.node.id.widget);
        }
    }
    REQUIRE(focusable.size() >= 2);
    const auto focus = [&](uint32_t id)
    {
        UI::Widget* widget = UI::FindWidget(*rig.window, id);
        REQUIRE(widget != nullptr);
        rig.window->SetFocus(widget);
    };
    focus(focusable[0]);
    rig.Pump();
    CHECK(rig.peer.Count(W::Opcode::AccessEvent) == 0);

    rig.peer.Say(0, W::AccessState{W::AccessQueriesMayCome});
    rig.Pump();
    focus(focusable[1]);
    rig.Pump();
    CHECK(rig.peer.Count(W::Opcode::AccessEvent) == 0);

    rig.peer.Say(0, W::AccessState{W::AccessQueriesMayCome | W::AccessSendFocusEvents});
    rig.Pump();
    focus(focusable[0]);
    rig.Pump();
    REQUIRE(rig.peer.Count(W::Opcode::AccessEvent) >= 1);
    bool saw_focus = false;
    for (const W::Message& message : rig.peer.requests)
    {
        if (message.opcode == W::Opcode::AccessEvent)
        {
            CHECK(message.object == rig.surface);
            CHECK(W::ValidAccessEvent(message.body.access_event));
            saw_focus = saw_focus || (message.body.access_event.kind ==
                                          static_cast<uint32_t>(UI::SemanticEvent::Focus) &&
                                      message.body.access_event.widget == focusable[0]);
        }
    }
    CHECK(saw_focus);

    // A burst inside one window: 32 events, one Reset, nothing more.
    const size_t before = rig.peer.Count(W::Opcode::AccessEvent);
    for (int count = 0; count < 200; ++count)
    {
        focus(focusable[(count + 1) % 2]);
    }
    const size_t burst = rig.peer.Count(W::Opcode::AccessEvent) - before;
    CHECK(burst <= D::AccessProvider::EventsPerWindow + 1);
    size_t resets = 0;
    for (size_t at = before; at < rig.peer.requests.size(); ++at)
    {
        const W::Message& message = rig.peer.requests[at];
        if (message.opcode == W::Opcode::AccessEvent &&
            message.body.access_event.kind == static_cast<uint32_t>(UI::SemanticEvent::Reset))
        {
            ++resets;
        }
    }
    CHECK(resets == 1);

    rig.peer.Say(0, W::AccessState{0});
    rig.Pump();
    const size_t quiet = rig.peer.Count(W::Opcode::AccessEvent);
    rig.peer.now += 1000;
    focus(focusable[1]);
    rig.Pump();
    CHECK(rig.peer.Count(W::Opcode::AccessEvent) == quiet);
}

TEST_CASE("access client T12: StaticTree answers for a program without a window",
          "[access-client]")
{
    Alone alone;
    D::StaticTree tree(5);
    alone.provider = &tree;
    D::StaticTree::Node canvas;
    canvas.id = 1;
    canvas.role = 30;
    canvas.name = "Board";
    canvas.identifier = "board";
    canvas.width = 200;
    canvas.height = 100;
    REQUIRE(tree.Add(canvas));
    D::StaticTree::Node score;
    score.id = 2;
    score.parent = 1;
    score.role = 2;
    score.name = "Score";
    score.text = "120";
    score.actions = UI::Mask(UI::Action::Press);
    score.x = 10;
    score.y = 10;
    score.width = 40;
    score.height = 12;
    REQUIRE(tree.Add(score));
    CHECK_FALSE(tree.Add(score));
    D::StaticTree::Node orphan;
    orphan.id = 3;
    orphan.parent = 99;
    CHECK_FALSE(tree.Add(orphan));
    std::vector<uint32_t> pressed;
    tree.SetActionHandler(
        [&](uint32_t id, uint32_t action, int32_t, std::string_view)
        {
            pressed.push_back(id);
            return action == UI::Mask(UI::Action::Press);
        });

    Asker reader = alone.Reader(5);
    const auto top = reader.Children(0, 0, 0);
    REQUIRE(top.has_value());
    CHECK(top->total == 1);
    CHECK(top->children[0].widget == 1);
    const auto inner = reader.Children(1, 0, 0);
    REQUIRE(inner.has_value());
    CHECK(inner->total == 1);
    CHECK(inner->children[0].widget == 2);
    const auto node = reader.Node(2, 0);
    REQUIRE(node.has_value());
    CHECK(node->parent_widget == 1);
    CHECK(node->width == 40);
    CHECK(reader.Whole(2, 0, W::StringName) == "Score");
    CHECK(reader.Whole(2, 0, W::StringValue) == "120");
    CHECK(std::string(reader.Node(1, 0)->identifier) == "board");
    const auto hit = reader.Node(0, 0, W::QueryNodeAtPoint, 20, 15);
    REQUIRE(hit.has_value());
    CHECK(hit->widget == 2);

    CHECK(reader.Act(2, 0, UI::Mask(UI::Action::Press))->status == W::AccessOk);
    CHECK(pressed == std::vector<uint32_t>{2});
    CHECK(reader.Act(2, 0, UI::Mask(UI::Action::Toggle))->status == W::AccessRefused);
    CHECK(reader.Act(1, 0, UI::Mask(UI::Action::Press))->status == W::AccessRefused);
    CHECK(reader.Act(9, 0, UI::Mask(UI::Action::Press))->status == W::AccessNoSuchNode);
    CHECK(pressed.size() == 1);
    tree.Find(2)->states = D::StaticTree::VisibleState;
    CHECK(reader.Act(2, 0, UI::Mask(UI::Action::Press))->status == W::AccessRefused);
    CHECK(reader.Node(2, 0)->status == W::AccessOk);
    // Another surface is not this tree's.
    Asker stranger = alone.Reader(6);
    CHECK(stranger.Node(2, 0)->status == W::AccessNoSuchNode);

    for (uint32_t id = 4; id < 100; ++id)
    {
        D::StaticTree::Node more;
        more.id = id;
        if (!tree.Add(more))
        {
            break;
        }
    }
    CHECK(tree.Size() == D::StaticTree::MaxNodes);
    const auto paged = reader.Children(0, 0, 0);
    REQUIRE(paged.has_value());
    CHECK(paged->total == D::StaticTree::MaxNodes - 1);
}

TEST_CASE("access client T12: the identifier is cut at 255 bytes on a character boundary",
          "[access-client]")
{
    Alone alone;
    D::StaticTree tree(5);
    alone.provider = &tree;
    const auto add = [&](uint32_t id, const std::string& identifier, const std::string& name)
    {
        D::StaticTree::Node node;
        node.id = id;
        node.identifier = identifier;
        node.name = name;
        REQUIRE(tree.Add(node));
    };
    std::string plain(300, 'a');
    std::string accents;
    for (int count = 0; count < 200; ++count)
    {
        accents += "\xC3\xA9";
    }
    std::string emoji = "ab";
    for (int count = 0; count < 100; ++count)
    {
        emoji += "\xF0\x9F\x98\x80";
    }
    add(1, plain, plain);
    add(2, accents, accents);
    add(3, emoji, emoji);
    add(4, std::string("x\x01y\x7fz\xC2\x85w", 8), std::string("k\0l", 3));
    add(5, "\xFF\xFE ok\xE2\x82", "\xC0\xAF");
    Asker reader = alone.Reader(5);

    const auto cut = [&](uint32_t id)
    {
        const auto node = reader.Node(id, 0);
        REQUIRE(node.has_value());
        CHECK(W::ValidAccessNode(node.value()));
        return std::string(node->identifier);
    };
    CHECK(cut(1) == std::string(255, 'a'));
    const std::string accent_id = cut(2);
    CHECK(accent_id.size() == 254);
    CHECK(W::ValidUtf8(accent_id.data(), accent_id.size()));
    const std::string emoji_id = cut(3);
    CHECK(emoji_id.size() == 254);
    CHECK(W::ValidUtf8(emoji_id.data(), emoji_id.size()));
    CHECK(cut(4) == "x y z  w");
    CHECK(cut(5) == "?? ok??");
    // The name is cut the same way and its total says so.
    const auto name = reader.String(3, 0, W::StringName);
    REQUIRE(name.has_value());
    CHECK(name->total == 254);
    CHECK(std::strlen(name->text) == 254);
    CHECK(reader.Whole(4, 0, W::StringName) == "k l");
    CHECK(reader.Whole(5, 0, W::StringName) == "??");
    // An offset inside a character moves to the next one.
    const auto inside = reader.String(2, 0, W::StringName, 1);
    REQUIRE(inside.has_value());
    CHECK(inside->offset == 2);
    CHECK(W::ValidUtf8(inside->text, std::strlen(inside->text)));
}

TEST_CASE("access client T12: a long value is read in pieces", "[access-client]")
{
    Alone alone;
    D::StaticTree tree(5);
    alone.provider = &tree;
    std::string text;
    for (int count = 0; count < 1000; ++count)
    {
        text += "w\xC3\xB6rd ";
    }
    D::StaticTree::Node node;
    node.id = 1;
    node.text = text;
    REQUIRE(tree.Add(node));
    Asker reader = alone.Reader(5);
    const auto first = reader.String(1, 0, W::StringValue);
    REQUIRE(first.has_value());
    CHECK(first->total == text.size());
    CHECK(std::strlen(first->text) <= 255);
    CHECK(reader.Whole(1, 0, W::StringValue) == text);
}

TEST_CASE("access client T12: a hostile model cannot make an invalid reply", "[access-client]")
{
    Alone alone;
    Hostile hostile;
    alone.provider = &hostile;
    Asker reader = alone.Reader(5);
    const auto node = reader.Node(1, 0);
    REQUIRE(node.has_value());
    CHECK(node->status == W::AccessOk);
    CHECK(node->x >= -D::AccessProvider::MaxCoordinate);
    CHECK(node->x <= D::AccessProvider::MaxCoordinate);
    CHECK(node->y >= -D::AccessProvider::MaxCoordinate);
    CHECK(node->width >= 0);
    CHECK(node->width <= D::AccessProvider::MaxCoordinate);
    CHECK(node->height == 0);
    CHECK(node->role == 0);
    CHECK(node->set_index < node->set_size);
    CHECK(node->minimum <= node->maximum);
    CHECK(node->text_length == W::MaxAccessTextBytes);
    CHECK(node->caret == 5);
    CHECK(node->anchor == W::AccessNone);
    CHECK(node->relation == 0);
    const auto kids = reader.Children(1, 0, 0);
    REQUIRE(kids.has_value());
    CHECK(kids->count <= kids->total);
    const auto range = reader.Range(1, 0, W::QueryRectangles, 0, 3);
    REQUIRE(range.has_value());
    CHECK(range->status == W::AccessOk);
    CHECK(range->count == W::MaxAccessRectangles);
    for (uint32_t index = 0; index < range->count; ++index)
    {
        CHECK(range->rectangles[index].width >= 0);
        CHECK(range->rectangles[index].height <= D::AccessProvider::MaxCoordinate);
    }
    CHECK(reader.Act(1, 0, 1)->status == W::AccessRefused);
    CHECK(reader.Whole(1, 0, W::StringDescription) == "d  ");
    CHECK(reader.Whole(1, 0, W::StringShortcut) == "?(");
    hostile.status = 77;
    CHECK(reader.Node(1, 0)->status == W::AccessRefused);
    CHECK(reader.Children(1, 0, 0)->status == W::AccessRefused);
    CHECK(reader.Node(0, 0, W::QueryNodeAtPoint, 1, 1)->status == W::AccessRefused);
}

TEST_CASE("access client T12: announcements are four a second and need a reader", "[access-client]")
{
    Alone alone;
    D::StaticTree tree(5);
    alone.provider = &tree;
    CHECK_FALSE(tree.Announce(alone.connection, 5, "Level 3", false, 1000));
    alone.peer.Say(0, W::AccessState{W::AccessQueriesMayCome | W::AccessSendFocusEvents});
    alone.Pump();
    CHECK(tree.SendsEvents());
    int sent = 0;
    for (int count = 0; count < 10; ++count)
    {
        sent += tree.Announce(alone.connection, 5, "Level 3", count == 0, 1000 + count) ? 1 : 0;
    }
    CHECK(sent == 4);
    CHECK(alone.peer.Count(W::Opcode::AccessAnnounce) == 4);
    CHECK(tree.Announce(alone.connection, 5, std::string(400, 'z'), false, 2500));
    const W::Message& last = alone.peer.requests.back();
    REQUIRE(last.opcode == W::Opcode::AccessAnnounce);
    CHECK(W::ValidAccessAnnounce(last.body.access_announce));
    CHECK(std::strlen(last.body.access_announce.text) == 255);
    W::AccessEvent event = {};
    event.kind = 99;
    CHECK_FALSE(tree.Event(alone.connection, 5, event, 3000));
    event.kind = static_cast<uint32_t>(UI::SemanticEvent::Value);
    event.width = -4;
    event.x = INT32_MAX;
    CHECK(tree.Event(alone.connection, 5, event, 3000));
    const W::Message& sent_event = alone.peer.requests.back();
    REQUIRE(sent_event.opcode == W::Opcode::AccessEvent);
    CHECK(W::ValidAccessEvent(sent_event.body.access_event));
}

TEST_CASE("access client T12: a program with no provider still refuses", "[access-client]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("bare"));
    Asker reader(peer, [&connection] { connection.Dispatch(0); connection.Dispatch(0); }, 5);
    const auto node = reader.Node(1, 0);
    REQUIRE(node.has_value());
    CHECK(node->status == W::AccessRefused);
    CHECK(reader.Act(1, 0, 1)->status == W::AccessRefused);
}

TEST_CASE("access client T12: a model that hands out a protected value is not believed",
          "[access-client]")
{
    Alone alone;
    D::StaticTree tree(5);
    alone.provider = &tree;
    D::StaticTree::Node node;
    node.id = 1;
    node.states |= UI::Mask(UI::State::Protected);
    node.text = "hunter2";
    node.name = "Password";
    REQUIRE(tree.Add(node));
    Asker reader = alone.Reader(5);
    const auto value = reader.String(1, 0, W::StringValue);
    REQUIRE(value.has_value());
    CHECK(value->status == W::AccessOk);
    CHECK(value->total == 0);
    CHECK(value->text[0] == 0);
    CHECK(reader.Whole(1, 0, W::StringValue).empty());
    CHECK(reader.Whole(1, 0, W::StringName) == "Password");
}

TEST_CASE("access client T12: a provider's action runs at the next Wait, not inside Dispatch",
          "[access-client]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("hub"));
    UI::ConnectionHub hub(connection);
    D::StaticTree tree(5);
    D::StaticTree::Node button;
    button.id = 1;
    button.actions = UI::Mask(UI::Action::Press);
    REQUIRE(tree.Add(button));
    int pressed = 0;
    tree.SetActionHandler(
        [&](uint32_t, uint32_t, int32_t, std::string_view)
        {
            ++pressed;
            return true;
        });
    hub.SetAccessProvider(&tree);
    Asker reader(peer, [&connection] { connection.Dispatch(0); }, 5);
    W::AccessAction action = {};
    action.serial = 1;
    action.widget = 1;
    action.action = UI::Mask(UI::Action::Press);
    peer.SayRelayed(5, action);
    connection.Dispatch(0);
    connection.Dispatch(0);
    CHECK(pressed == 0);
    CHECK(peer.Count(W::Opcode::AccessDone) == 0);
    UI::WindowHost* host = nullptr;
    UI::HostEvent event;
    hub.Wait(hub.NowMs(), &host, &event);
    CHECK(pressed == 1);
    REQUIRE(peer.Count(W::Opcode::AccessDone) == 1);
}

TEST_CASE("access client T12: Wait returns after an action so the caller sees new timers",
          "[access-client]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("hub"));
    UI::ConnectionHub hub(connection);
    D::StaticTree tree(5);
    D::StaticTree::Node button;
    button.id = 1;
    button.actions = UI::Mask(UI::Action::Press);
    REQUIRE(tree.Add(button));
    tree.SetActionHandler([](uint32_t, uint32_t, int32_t, std::string_view) { return true; });
    hub.SetAccessProvider(&tree);
    W::AccessAction action = {};
    action.serial = 1;
    action.widget = 1;
    action.action = UI::Mask(UI::Action::Press);
    peer.SayRelayed(5, action);
    connection.Dispatch(0);
    connection.Dispatch(0);
    UI::WindowHost* host = nullptr;
    UI::HostEvent event;
    const uint64_t before = hub.NowMs();
    CHECK_FALSE(hub.Wait(before + 1000, &host, &event));
    CHECK(hub.NowMs() < before + 1000);
}

TEST_CASE("access client T12: an action never runs inside another", "[access-client]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("hub"));
    UI::ConnectionHub hub(connection);
    D::StaticTree tree(5);
    D::StaticTree::Node button;
    button.id = 1;
    button.actions = UI::Mask(UI::Action::Press);
    REQUIRE(tree.Add(button));
    int running = 0;
    int overlapped = 0;
    int done = 0;
    tree.SetActionHandler(
        [&](uint32_t, uint32_t, int32_t, std::string_view)
        {
            overlapped += running;
            ++running;
            UI::WindowHost* host = nullptr;
            UI::HostEvent event;
            hub.Wait(hub.NowMs(), &host, &event);
            --running;
            ++done;
            return true;
        });
    hub.SetAccessProvider(&tree);
    for (uint32_t serial = 1; serial <= 3; ++serial)
    {
        W::AccessAction action = {};
        action.serial = serial;
        action.widget = 1;
        action.action = UI::Mask(UI::Action::Press);
        peer.SayRelayed(5, action);
    }
    connection.Dispatch(0);
    connection.Dispatch(0);
    UI::WindowHost* host = nullptr;
    UI::HostEvent event;
    hub.Wait(hub.NowMs(), &host, &event);
    CHECK(done == 3);
    CHECK(overlapped == 0);
    CHECK(peer.Count(W::Opcode::AccessDone) == 3);
}

TEST_CASE("access client T12: no string but a value carries a control character",
          "[access-client]")
{
    Alone alone;
    D::StaticTree tree(5);
    alone.provider = &tree;
    D::StaticTree::Node node;
    node.id = 1;
    node.identifier = "a\tb\nc";
    node.name = "n\tn\nn";
    node.description = "d\td\nd";
    node.shortcut = "s\ts\ns";
    node.text = "line\tone\ntwo";
    node.actions = UI::Mask(UI::Action::SetText);
    REQUIRE(tree.Add(node));
    std::string given;
    tree.SetActionHandler(
        [&](uint32_t, uint32_t, int32_t, std::string_view text)
        {
            given = std::string(text);
            return true;
        });
    Asker reader = alone.Reader(5);
    CHECK(std::string(reader.Node(1, 0)->identifier) == "a b c");
    CHECK(reader.Whole(1, 0, W::StringName) == "n n n");
    CHECK(reader.Whole(1, 0, W::StringDescription) == "d d d");
    CHECK(reader.Whole(1, 0, W::StringShortcut) == "s s s");
    CHECK(reader.Whole(1, 0, W::StringValue) == "line\tone\ntwo");
    CHECK(reader.Act(1, 0, UI::Mask(UI::Action::SetText), 0, "x\ty\nz")->status == W::AccessOk);
    CHECK(given == "x\ty\nz");
    alone.peer.Say(0, W::AccessState{W::AccessQueriesMayCome | W::AccessSendFocusEvents});
    alone.Pump();
    REQUIRE(tree.Announce(alone.connection, 5, "one\ttwo\nthree", false, 1000));
    const W::Message& last = alone.peer.requests.back();
    REQUIRE(last.opcode == W::Opcode::AccessAnnounce);
    CHECK(std::string(last.body.access_announce.text) == "one two three");
}

TEST_CASE("access client T12: a protected node sends no byte length and no caret", "[access-client]")
{
    Alone alone;
    D::StaticTree tree(5);
    alone.provider = &tree;
    D::StaticTree::Node node;
    node.id = 1;
    node.states |= UI::Mask(UI::State::Protected);
    node.text = "hunter2";
    REQUIRE(tree.Add(node));
    Asker reader = alone.Reader(5);
    const auto reply = reader.Node(1, 0);
    REQUIRE(reply.has_value());
    CHECK(reply->text_length == 0);
    CHECK(reply->caret == W::AccessNone);
    CHECK(reply->anchor == W::AccessNone);

    // The toolkit's field counts clusters: 8 for 10 bytes.
    Rig rig;
    rig.window = rig.application.OpenWindow("login", {200, 60});
    REQUIRE(rig.window != nullptr);
    rig.surface = rig.application.HostOf(rig.window)->GetWindow().Number();
    auto field = std::make_unique<UI::TextField>(*rig.window);
    field->SetProtected(true);
    field->SetText("p\xC3\xA4ssw\xC3\xB6rd");
    const uint32_t id = field->Id();
    rig.window->GetRoot().SetContent(std::move(field));
    rig.Pump();
    Asker toolkit = rig.Reader();
    CHECK(toolkit.Node(id, 0)->text_length == 8);
}

TEST_CASE("access client T12: surface 0 is nobody's", "[access-client]")
{
    FakePeer peer;
    D::Connection connection(&peer);
    REQUIRE(connection.Open("zero"));
    UI::ConnectionHub hub(connection);
    // A host that has no surface yet has number 0, and a message for object 0 is not its own.
    UI::WindowHost host(hub);
    CHECK_FALSE(host.OwnsSurface(0));
    UITest::UseSystemFonts();
    UI::OffscreenHost offscreen({100, 60});
    UI::Window window(offscreen);
    auto button = std::make_unique<UI::PushButton>("x");
    int pressed = 0;
    button->SetOnActivated([&pressed] { ++pressed; });
    const uint32_t id = button->Id();
    window.GetRoot().SetContent(std::move(button));
    UI::WindowAccess access(window, connection, [] { return 0U; }, [] { return int64_t{0}; });
    W::AccessAction action = {};
    action.serial = 1;
    action.widget = id;
    action.action = UI::Mask(UI::Action::Press);
    access.Perform(connection, 0, action, 1);
    CHECK(pressed == 0);
}

TEST_CASE("access client T12: SetText with newlines sets a multi-line text area", "[access-client]")
{
    Rig rig;
    rig.window = rig.application.OpenWindow("notes", {200, 100});
    REQUIRE(rig.window != nullptr);
    rig.surface = rig.application.HostOf(rig.window)->GetWindow().Number();
    auto area = std::make_unique<UI::TextArea>(*rig.window);
    UI::TextArea* raw = area.get();
    const uint32_t id = area->Id();
    rig.window->GetRoot().SetContent(std::move(area));
    rig.Pump();
    Asker reader = rig.Reader();
    const auto done = reader.Act(id, 0, UI::Mask(UI::Action::SetText), 0, "one\ntwo");
    REQUIRE(done.has_value());
    CHECK(done->status == W::AccessOk);
    rig.Pump();
    CHECK(raw->Text() == "one\ntwo");
}

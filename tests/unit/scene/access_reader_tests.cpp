// A reader over the raw wire against a real client and the compositor's core (M42 A1h, T12): the
// tree it lists through the relay equals DumpTree of the window.

#include "scene/scene.h"

#include "user/desktop/wire/messages.h"
#include "user/ui/gallery.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace
{

namespace UI = FeatherOS::UI;
namespace W = FeatherOS::Desktop::Wire;
using FeatherOS::Testing::Scene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

class Lister
{
public:
    Lister(Scene& scene, Scene::Reader& reader, uint32_t window)
        : m_scene(scene), m_reader(reader), m_window(window)
    {
    }

    std::optional<W::Message> Ask(uint32_t widget, uint32_t sub, uint32_t kind, uint32_t a,
                                  uint32_t b, W::Opcode reply)
    {
        const uint32_t serial = ++m_serial;
        m_reader.Send(0, W::AccessQuery{serial, m_window, widget, sub, kind, a, b, 0});
        W::Message message;
        const bool got = m_scene.WaitFor([&] { return m_reader.TakeReply(reply, serial, &message); },
                                         1000);
        if (!got)
        {
            return std::nullopt;
        }
        return message;
    }

    void Walk(uint32_t widget, uint32_t sub, size_t depth, std::string* out)
    {
        if (depth > UI::MaximumWalkDepth)
        {
            return;
        }
        for (uint32_t first = 0;;)
        {
            const auto page = Ask(widget, sub, W::QueryChildren, first, 0, W::Opcode::RelayAccessChildren);
            REQUIRE(page.has_value());
            const W::AccessChildren& children = page->body.access_children;
            REQUIRE(children.status == W::AccessOk);
            for (uint32_t index = 0; index < children.count; ++index)
            {
                const W::AccessChild child = children.children[index];
                const auto node = Ask(child.widget, child.sub, W::QueryNode, 0, 0, W::Opcode::RelayAccessNode);
                REQUIRE(node.has_value());
                const W::AccessNode& body = node->body.access_node;
                REQUIRE(body.status == W::AccessOk);
                const auto name = Ask(child.widget, child.sub, W::QueryString, W::StringName, 0,
                                      W::Opcode::RelayAccessString);
                const auto value = Ask(child.widget, child.sub, W::QueryString, W::StringValue, 0,
                                       W::Opcode::RelayAccessString);
                REQUIRE(name.has_value());
                REQUIRE(value.has_value());
                UI::WalkedNode walked;
                walked.depth = depth;
                walked.node.role = static_cast<UI::Role>(body.role);
                walked.node.name = name->body.access_string.text;
                walked.node.has_range = body.minimum != body.maximum;
                walked.node.number = body.value;
                walked.node.value =
                    walked.node.has_range ? std::string_view() : value->body.access_string.text;
                walked.node.states = body.states;
                walked.node.bounds = {body.x, body.y, body.width, body.height};
                walked.identifier = body.identifier;
                *out += UI::DumpNodeLine(walked, false) + '\n';
                Walk(child.widget, child.sub, depth + 1, out);
            }
            first += children.count;
            if (children.count == 0 || first >= children.total)
            {
                break;
            }
        }
    }

private:
    Scene& m_scene;
    Scene::Reader& m_reader;
    uint32_t m_window;
    uint32_t m_serial = 0;
};

} // namespace

TEST_CASE("access reader T12: a reader through the compositor lists the tree DumpTree prints",
          "[harness][access]")
{
    Scene scene(Width, Height);
    UI::Application& application = scene.Launch("elements");
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("UI Elements", UI::GalleryWindowSize);
    REQUIRE(window != nullptr);
    UI::GalleryOptions options;
    UI::BuildGallery(*window, options);
    uint32_t named = 0;
    for (const UI::WalkedNode& entry : UI::WalkTree(*window))
    {
        if (entry.node.id.sub == 0 && entry.node.id.widget % 4 == 0)
        {
            UI::FindWidget(*window, entry.node.id.widget)
                ->SetIdentifier("w" + std::to_string(++named));
        }
    }
    REQUIRE(scene.WaitIdle());

    Scene::Reader& reader = scene.LaunchReader("uitest");
    const uint32_t surface = scene.Find("elements").surface;
    Lister lister(scene, reader, surface);

    reader.Send(0, W::AccessAttach{W::AccessAttachTree});
    REQUIRE(scene.WaitIdle());
    std::string listed;
    lister.Walk(0, 0, 0, &listed);
    CHECK_FALSE(listed.empty());
    // The compositor clamps rectangles to the surface (rule 5), so the bounds are left out.
    CHECK(listed == UI::DumpTree(*window, false));
    CHECK(named > 0);

    // A node nobody has, and the window of another surface that does not exist.
    const auto missing = lister.Ask(0xFFFFFF, 0, W::QueryNode, 0, 0, W::Opcode::RelayAccessNode);
    REQUIRE(missing.has_value());
    CHECK(missing->body.access_node.status == W::AccessNoSuchNode);
}

TEST_CASE("access reader rule 8: a closed screen leaves a reader no window and no tree",
          "[harness][access]")
{
    Scene scene(Width, Height);
    UI::Application& application = scene.Launch("elements");
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("UI Elements", UI::GalleryWindowSize);
    REQUIRE(window != nullptr);
    UI::GalleryOptions options;
    UI::BuildGallery(*window, options);
    REQUIRE(scene.WaitIdle());

    Scene::Reader& reader = scene.LaunchReader("uitest");
    const uint32_t surface = scene.Find("elements").surface;
    Lister desk(scene, reader, 0);
    Lister app(scene, reader, surface);
    reader.Send(0, W::AccessAttach{W::AccessAttachTree});
    REQUIRE(scene.WaitIdle());

    const auto open = desk.Ask(1, 0, W::QueryNode, 0, 0, W::Opcode::RelayAccessNode);
    REQUIRE(open.has_value());
    CHECK(open->body.access_node.child_count == 1);
    const auto tree = app.Ask(0, 0, W::QueryChildren, 0, 0, W::Opcode::RelayAccessChildren);
    REQUIRE(tree.has_value());
    CHECK(tree->body.access_children.status == W::AccessOk);
    CHECK(tree->body.access_children.total > 0);

    scene.SetScreenClosed(true);
    REQUIRE(scene.WaitIdle());
    const auto closed = desk.Ask(1, 0, W::QueryNode, 0, 0, W::Opcode::RelayAccessNode);
    REQUIRE(closed.has_value());
    CHECK(closed->body.access_node.child_count == 0);
    const auto none = app.Ask(0, 0, W::QueryChildren, 0, 0, W::Opcode::RelayAccessChildren);
    REQUIRE(none.has_value());
    CHECK(none->body.access_children.status == W::AccessNoSuchNode);
    CHECK(none->body.access_children.total == 0);

    scene.SetScreenClosed(false);
    REQUIRE(scene.WaitIdle());
    std::string listed;
    app.Walk(0, 0, 0, &listed);
    CHECK(listed == UI::DumpTree(*window, false));
    const auto back = desk.Ask(1, 0, W::QueryNode, 0, 0, W::Opcode::RelayAccessNode);
    REQUIRE(back.has_value());
    CHECK(back->body.access_node.child_count == 1);
}

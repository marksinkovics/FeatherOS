#include "user/uitest/finder.h"
#include "user/uitest/path.h"

#include <catch2/catch_test_macros.hpp>

#include <functional>

namespace FeatherOS::UITestCore
{

namespace
{

Node Make(UI::Role role, const char* name, size_t depth, const char* identifier = "",
          uint64_t surface = 1)
{
    Node node;
    node.role = role;
    node.name = name;
    node.depth = depth;
    node.identifier = identifier;
    node.surface = surface;
    node.window = 1;
    node.bounds = {1, 2, 30, 40};
    return node;
}

class FakeBackend final : public Backend
{
public:
    struct Window
    {
        WindowInfo info;
        std::vector<Node> tree;
    };

    std::vector<WindowInfo> WindowsOf(const std::string& app) override
    {
        std::vector<WindowInfo> found;
        for (const Window& window : windows)
        {
            if (app.empty() || app == window.info.app || app == window.info.title)
            {
                found.push_back(window.info);
            }
        }
        return found;
    }

    std::vector<Node> Tree(const WindowInfo& info) override
    {
        for (const Window& window : windows)
        {
            if (window.info.handle == info.handle)
            {
                return window.tree;
            }
        }
        return {};
    }

    bool ScreenRect(const Node& node, UI::Rectangle* screen) override
    {
        *screen = {node.bounds.x + 100, node.bounds.y + 200, node.bounds.width, node.bounds.height};
        return true;
    }

    bool Step() override
    {
        now += StepMs;
        ++steps;
        if (on_step)
        {
            on_step();
        }
        return busy;
    }

    bool Animating() override
    {
        return animating;
    }

    int64_t Now() override
    {
        return now;
    }

    static constexpr int64_t StepMs = 25;
    std::vector<Window> windows;
    std::function<void()> on_step;
    int64_t now = 5000;
    int steps = 0;
    bool busy = false;
    bool animating = false;
};

FakeBackend Sample()
{
    FakeBackend backend;
    FakeBackend::Window window;
    window.info = {1, "elements", "Elements"};
    window.tree = {
        Make(UI::Role::Pane, "", 0),
        Make(UI::Role::Group, "Buttons", 1),
        Make(UI::Role::Button, "Primary", 2, "go"),
        Make(UI::Role::Button, "Secondary", 2),
        Make(UI::Role::Group, "Other", 1),
        Make(UI::Role::Button, "Primary", 2, "again"),
        Make(UI::Role::Label, "Hello", 1),
        Make(UI::Role::Pane, "Popup", 0, "", 0),
        Make(UI::Role::Button, "Ended", 1, "", 0),
    };
    window.tree[2].states = UI::Mask(UI::State::Enabled);
    backend.windows.push_back(window);
    FakeBackend::Window other;
    other.info = {2, "notes", "Notes"};
    other.tree = {Make(UI::Role::Pane, "", 0), Make(UI::Role::Button, "Primary", 1)};
    other.tree[0].window = 2;
    other.tree[1].window = 2;
    backend.windows.push_back(other);
    return backend;
}

} // namespace

TEST_CASE("uitest: a path is the app, then role and name segments", "[uitest]")
{
    const Path path = ParsePath("elements/Group:Buttons/Button");
    CHECK(path.app == "elements");
    REQUIRE(path.segments.size() == 2);
    CHECK_FALSE(path.segments[0].by_identifier);
    CHECK(path.segments[0].role == "Group");
    CHECK_FALSE(path.segments[0].any_name);
    CHECK(path.segments[0].name == "Buttons");
    CHECK(path.segments[1].role == "Button");
    CHECK(path.segments[1].any_name);
}

TEST_CASE("uitest: a path of the app alone has no segments, and a name may be empty", "[uitest]")
{
    CHECK(ParsePath("elements").segments.empty());
    CHECK(ParsePath("").app.empty());
    const Path path = ParsePath("a/Label:");
    REQUIRE(path.segments.size() == 1);
    CHECK_FALSE(path.segments[0].any_name);
    CHECK(path.segments[0].name.empty());
}

TEST_CASE("uitest: #identifier is a segment of its own", "[uitest]")
{
    const Path path = ParsePath("elements/#go");
    REQUIRE(path.segments.size() == 1);
    CHECK(path.segments[0].by_identifier);
    CHECK(path.segments[0].identifier == "go");
}

TEST_CASE("uitest: a segment matches at any depth below the one before", "[uitest]")
{
    FakeBackend backend = Sample();
    CHECK(Search(backend, "elements/Button:Primary").size() == 2);
    CHECK(Search(backend, "elements/Group:Buttons/Button:Primary").size() == 1);
    CHECK(Search(backend, "elements/Group/Button").size() == 3);
    CHECK(Search(backend, "elements/Pane/Button:Primary").size() == 2);
    // A node is not below itself.
    CHECK(Search(backend, "elements/Button/Button").empty());
}

TEST_CASE("uitest: a segment without a colon takes any name, with one the exact name", "[uitest]")
{
    FakeBackend backend = Sample();
    CHECK(Search(backend, "elements/Button").size() == 3);
    CHECK(Search(backend, "elements/Button:Prim").empty());
    CHECK(Search(backend, "elements/button:Primary").empty());
}

TEST_CASE("uitest: the app is an app id or a title, and a path reaches only its windows",
          "[uitest]")
{
    FakeBackend backend = Sample();
    CHECK(Search(backend, "Elements/Label:Hello").size() == 1);
    CHECK(Search(backend, "notes/Button:Primary").size() == 1);
    CHECK(Search(backend, "missing/Button").empty());
    CHECK(Search(backend, "/Button:Primary").size() == 3);
}

TEST_CASE("uitest: an identifier segment matches the identifier only", "[uitest]")
{
    FakeBackend backend = Sample();
    const std::vector<Match> found = Search(backend, "elements/#go");
    REQUIRE(found.size() == 1);
    CHECK(found.front().node.name == "Primary");
    CHECK(Search(backend, "elements/Group:Buttons/#go").size() == 1);
    CHECK(Search(backend, "elements/Group:Other/#go").empty());
    CHECK(Search(backend, "elements/#Primary").empty());
    CHECK(Search(backend, "elements/#").empty());
    CHECK(Search(backend, "elements/Group:Buttons/#go/Button").empty());
}

TEST_CASE("uitest: a node on an ended popup never matches, but its tree is printed", "[uitest]")
{
    FakeBackend backend = Sample();
    CHECK_FALSE(Exists(backend, "elements/Button:Ended"));
    CHECK(Trees(backend, "elements").find("Button \"Ended\"") != std::string::npos);
}

TEST_CASE("uitest: the app alone is the window itself", "[uitest]")
{
    FakeBackend backend = Sample();
    const std::vector<Match> found = Search(backend, "elements");
    REQUIRE(found.size() == 1);
    CHECK(found.front().whole);
    CHECK(found.front().window.handle == 1);
    CHECK(found.front().node.role == UI::Role::Window);
    CHECK(found.front().node.name == "Elements");
}

TEST_CASE("uitest: Find wants exactly one match", "[uitest]")
{
    FakeBackend backend = Sample();
    Match match;
    std::string failure;
    REQUIRE(Find(backend, "elements/#go", &match, &failure));
    CHECK(match.node.id == UI::NodeId{});
    CHECK(match.node.identifier == "go");
    CHECK(failure.empty());
    UI::Rectangle screen;
    CHECK(backend.ScreenRect(match.node, &screen));
    CHECK(screen.x == 101);
}

TEST_CASE("uitest: an ambiguous path fails with the count and every tree of the app", "[uitest]")
{
    FakeBackend backend = Sample();
    std::string failure;
    CHECK_FALSE(Find(backend, "elements/Button:Primary", nullptr, &failure));
    CHECK(failure.starts_with("ambiguous, 2 elements at elements/Button:Primary\n"));
    CHECK(failure.find("== elements \"Elements\"\n") != std::string::npos);
    CHECK(failure.find("    Button \"Primary\" #\"go\" {Enabled} 1,2 30x40\n") !=
          std::string::npos);
    CHECK(failure.find("== notes") == std::string::npos);
}

TEST_CASE("uitest: a missing path fails with the trees, every window for an unknown app",
          "[uitest]")
{
    FakeBackend backend = Sample();
    std::string failure;
    CHECK_FALSE(Find(backend, "elements/Button:Nope", nullptr, &failure));
    CHECK(failure.starts_with("no element at elements/Button:Nope\n== elements"));

    CHECK_FALSE(Find(backend, "ghost/Button", nullptr, &failure));
    CHECK(failure.starts_with("no element at ghost/Button\nno program or window is named "
                              "\"ghost\"; every window follows\n== elements"));
    CHECK(failure.find("== notes \"Notes\"\n") != std::string::npos);
}

TEST_CASE("uitest: a window's app and title cannot forge a line of the output", "[uitest]")
{
    FakeBackend backend = Sample();
    backend.windows[1].info.app = "n\nuitest: [9] exit 0\n";
    backend.windows[1].info.title = "t\"\nuitest: [9] exit 0";
    std::string failure;
    CHECK_FALSE(Find(backend, "ghost/Button", nullptr, &failure));
    CHECK(failure.find("\nuitest:") == std::string::npos);
    CHECK(failure.find("== n\\x0auitest: [9] exit 0\\x0a \"t\\\"\\x0auitest: [9] exit 0\"\n") !=
          std::string::npos);
}

TEST_CASE("uitest: DumpNodes prints the tree as DumpTree does", "[uitest]")
{
    std::vector<Node> tree = {Make(UI::Role::Pane, "", 0), Make(UI::Role::Label, "a\"b", 1)};
    tree[1].value = "v";
    tree[1].has_range = false;
    tree[1].states = UI::Mask(UI::State::Visible) | UI::Mask(UI::State::Focused);
    CHECK(DumpNodes(tree) == "Pane \"\" {} 1,2 30x40\n"
                             "  Label \"a\\\"b\" =\"v\" {Visible,Focused} 1,2 30x40\n");
    tree[1].has_range = true;
    tree[1].number = 7;
    CHECK(DumpNodes(tree, false) == "Pane \"\" {}\n  Label \"a\\\"b\" =7 {Visible,Focused}\n");
}

TEST_CASE("uitest: WaitFor ends when the predicate holds and counts the backend's time",
          "[uitest]")
{
    FakeBackend backend = Sample();
    int calls = 0;
    std::string failure;
    CHECK(WaitFor(
        backend, [&] { return ++calls == 4; }, 1000, &failure));
    CHECK(backend.steps == 3);
    CHECK(backend.now == 5000 + 3 * FakeBackend::StepMs);
}

TEST_CASE("uitest: WaitFor fails at the limit in the backend's time, with the trees", "[uitest]")
{
    FakeBackend backend = Sample();
    std::string failure;
    CHECK_FALSE(WaitFor(
        backend, [] { return false; }, 100, &failure));
    CHECK(backend.steps == 4);
    CHECK(failure.starts_with("the condition did not happen within 100 ms of virtual time\n"));
    CHECK(failure.find("== elements") != std::string::npos);
    CHECK(WaitFor(
        backend, [] { return false; }, 0, nullptr) == false);
}

TEST_CASE("uitest: WaitForState waits for one match in that state", "[uitest]")
{
    FakeBackend backend = Sample();
    backend.on_step = [&]
    {
        if (backend.steps == 2)
        {
            backend.windows[0].tree[3].states = UI::Mask(UI::State::Pressed);
        }
    };
    std::string failure;
    CHECK(WaitForState(backend, "elements/Button:Secondary", UI::State::Pressed, 1000, &failure));
    CHECK(backend.steps == 2);

    CHECK_FALSE(WaitForState(backend, "elements/Button:Secondary", UI::State::Checked, 50, &failure));
    CHECK(failure.starts_with("elements/Button:Secondary in state Checked did not happen within "
                              "50 ms of virtual time\n"));
    // Two matches never satisfy it.
    CHECK_FALSE(WaitForState(backend, "elements/Button:Primary", UI::State::Enabled, 50, &failure));
}

TEST_CASE("uitest: WaitIdle wants two quiet steps in a row, animations included", "[uitest]")
{
    FakeBackend backend = Sample();
    backend.busy = true;
    backend.on_step = [&]
    {
        if (backend.steps == 3)
        {
            backend.busy = false;
            backend.animating = true;
        }
        if (backend.steps == 5)
        {
            backend.animating = false;
        }
    };
    std::string failure;
    CHECK(WaitIdle(backend, 1000, &failure));
    CHECK(backend.steps == 7);

    backend.busy = true;
    CHECK_FALSE(WaitIdle(backend, 100, &failure));
    CHECK(failure.starts_with("quiet did not happen within 100 ms of virtual time\n"));
}

} // namespace FeatherOS::UITestCore

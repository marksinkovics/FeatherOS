#include <catch2/catch_test_macros.hpp>

#include "user/desktop/wm/manager.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <ostream>
#include <random>
#include <string>
#include <vector>

namespace Wm = FeatherOS::Desktop::Wm;
using Wm::Part;
using Wm::Rectangle;
using Wm::Size;
using Wm::WindowId;
using Wm::WindowInfo;
using Wm::Zone;

// Found by argument-dependent lookup, which an unnamed namespace here would not be.
namespace FeatherOS::Graphics
{

static bool operator==(const Rectangle& a, const Rectangle& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static std::ostream& operator<<(std::ostream& stream, const Rectangle& r)
{
    return stream << "(" << r.x << "," << r.y << " " << r.width << "x" << r.height << ")";
}

} // namespace FeatherOS::Graphics

namespace
{

struct Screen
{
    Size output;
    Wm::Reserved reserved;
};

const Screen Screens[] = {
    {{1024, 768}, {28, 0, 62, 0}},
    {{1920, 1080}, {28, 0, 62, 0}},
    {{1366, 768}, {0, 0, 0, 0}},
    {{320, 320}, {28, 0, 62, 0}},
};

Wm::Manager MakeManager(const Screen& screen = Screens[0])
{
    Wm::Manager manager;
    manager.SetOutput(screen.output, screen.reserved);
    return manager;
}

WindowInfo InfoOf(const Wm::Manager& manager, WindowId id)
{
    WindowInfo info;
    REQUIRE(manager.Info(id, &info));
    return info;
}

std::vector<WindowId> Ids(std::initializer_list<WindowId> ids)
{
    return std::vector<WindowId>(ids);
}

// I4 and I6 for the whole manager.
void CheckInvariants(const Wm::Manager& manager)
{
    const Rectangle& a = manager.GetArea();
    const std::vector<WindowId> stack = manager.Stack();
    REQUIRE(stack.size() == manager.Count());
    REQUIRE(stack.size() <= Wm::Manager::MaximumWindows);
    std::vector<WindowId> sorted = stack;
    std::sort(sorted.begin(), sorted.end());
    REQUIRE(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
    REQUIRE((sorted.empty() || sorted.front() != 0));
    bool candidate = false;
    size_t focused_count = 0;
    for (const WindowId id : stack)
    {
        const WindowInfo info = InfoOf(manager, id);
        candidate = candidate || info.visible;
        focused_count += info.focused ? 1 : 0;
        const int64_t left = info.frame.x;
        const int64_t right = left + info.frame.width;
        // I4: 90 px of the width inside the area and the top between its top and bottom - 40.
        const bool ok =
            (!info.focused || (info.id == manager.Focused() && info.visible &&
                               info.workspace == manager.Workspace() && !info.minimized)) &&
            info.workspace >= 1 && info.workspace <= manager.WorkspaceCount() &&
            left <= static_cast<int64_t>(a.x) + a.width - Wm::ReachableWidth &&
            right >= static_cast<int64_t>(a.x) + Wm::ReachableWidth && info.frame.y >= a.y &&
            info.frame.y <= static_cast<int64_t>(a.y) + a.height - Wm::ReachableHeight &&
            info.frame.width <= a.width && info.frame.height <= a.height;
        if (!ok)
        {
            INFO("window " << id << " frame " << info.frame << " in area " << a);
            REQUIRE(ok);
        }
    }
    REQUIRE(focused_count == (manager.Focused() != 0 ? 1U : 0U));
    // I6: with a window that may have it, one does.
    if (candidate)
    {
        REQUIRE(manager.Focused() != 0);
    }
    else
    {
        REQUIRE(manager.Focused() == 0);
    }
}

} // namespace

TEST_CASE("a new window is placed as openApp() does, on top and focused", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(7, {762, 542}));
    const WindowInfo first = InfoOf(manager, 7);
    CHECK(first.frame == Rectangle{24, 40, 762, 542});
    CHECK(first.floating == first.frame);
    CHECK(first.zone == Zone::None);
    CHECK(first.workspace == 1);
    CHECK(first.focused);
    CHECK(first.visible);
    CHECK_FALSE(first.minimized);
    CHECK(manager.Focused() == 7);

    CHECK(manager.Open(9, {560, 340}));
    CHECK(InfoOf(manager, 9).frame == Rectangle{50, 62, 560, 340});
    CHECK(manager.Focused() == 9);
    CHECK(manager.Stack() == Ids({9, 7}));
    CHECK_FALSE(InfoOf(manager, 7).focused);
}

TEST_CASE("windows 1 to 40 are placed as the prototype's formula says, at four sizes", "[wm]")
{
    for (const Screen& screen : Screens)
    {
        Wm::Manager manager = MakeManager(screen);
        const Rectangle ar = manager.GetArea();
        for (WindowId id = 1; id <= 40; ++id)
        {
            const int32_t n = static_cast<int32_t>(id) - 1;
            REQUIRE(manager.Open(id, {762, 542}));
            // openApp(): size min(w, ar.w - 16) and min(h, ar.h - 12), then clampWin().
            Rectangle w{ar.x + 24 + n * 26, ar.y + 12 + n * 22, std::min(762, ar.width - 16),
                        std::min(542, ar.height - 12)};
            w.width = std::min(w.width, ar.width);
            w.height = std::min(w.height, ar.height);
            w.x = std::max(ar.x, std::min(w.x, ar.x + ar.width - w.width));
            w.y = std::max(ar.y, std::min(w.y, ar.y + ar.height - w.height));
            INFO("window " << id << " at " << screen.output.width << "x" << screen.output.height);
            CHECK(InfoOf(manager, id).frame == w);
        }
        CheckInvariants(manager);
    }
}

TEST_CASE("the cascade counts the windows of every workspace and the minimized ones", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {500, 300}));
    CHECK(manager.MoveToWorkspace(1, 2));
    CHECK(manager.Open(2, {500, 300}));
    CHECK(manager.Minimize(2));
    CHECK(manager.Open(3, {500, 300}));
    // Window 3 is the third: openApp() uses S.wins.length.
    CHECK(InfoOf(manager, 3).frame == Rectangle{24 + 2 * 26, 28 + 12 + 2 * 22, 500, 300});
}

TEST_CASE("a window opened at a place is clamped there, as seed() does", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.OpenAt(1, {560, 340}, 18, 46));
    CHECK(InfoOf(manager, 1).frame == Rectangle{18, 46, 560, 340});
    CHECK(manager.OpenAt(2, {600, 430}, 5000, 5000));
    CHECK(InfoOf(manager, 2).frame == Rectangle{424, 276, 600, 430});
    CHECK(manager.OpenAt(3, {600, 430}, INT32_MIN, INT32_MIN));
    CHECK(InfoOf(manager, 3).frame == Rectangle{0, 28, 600, 430});
}

TEST_CASE("a window number that is 0, in use or one too many is refused", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK_FALSE(manager.Open(0, {300, 200}));
    CHECK(manager.Open(5, {300, 200}));
    CHECK_FALSE(manager.Open(5, {400, 400}));
    CHECK_FALSE(manager.OpenAt(5, {400, 400}, 0, 0));
    CHECK(manager.Count() == 1);
    CHECK(InfoOf(manager, 5).floating.width == 300);
    CHECK_FALSE(manager.Remove(6));
    CHECK_FALSE(manager.Remove(0));
    CHECK_FALSE(manager.Focus(6));
    CHECK_FALSE(manager.Activate(6));
    CHECK_FALSE(manager.Minimize(6));
    CHECK_FALSE(manager.Restore(6));
    CHECK_FALSE(manager.SetSnap(6, Zone::Left));
    CHECK_FALSE(manager.MoveToWorkspace(6, 2));
    CHECK_FALSE(manager.SetLimits(6, {}));
    CHECK_FALSE(manager.SetFrame(6, {0, 0, 300, 300}));
    CHECK_FALSE(manager.Contains(6));
    WindowInfo info;
    CHECK_FALSE(manager.Info(6, &info));
    CHECK_FALSE(manager.Info(0, &info));
    CHECK(manager.Info(5, nullptr));
    CHECK(manager.Focused() == 5);

    for (WindowId id = 6; manager.Count() < Wm::Manager::MaximumWindows; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    CHECK(manager.Count() == Wm::Manager::MaximumWindows);
    CHECK_FALSE(manager.Open(9999, {300, 200}));
    CHECK_FALSE(manager.OpenAt(UINT32_MAX, {300, 200}, 1, 1));
    CHECK(manager.Count() == Wm::Manager::MaximumWindows);
    CHECK(manager.Remove(100));
    CHECK(manager.Open(9999, {300, 200}));
    CheckInvariants(manager);
}

TEST_CASE("a frame is never below the four buttons and a title bar", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {1, 1}));
    CHECK(InfoOf(manager, 1).frame.width == 140);
    CHECK(InfoOf(manager, 1).frame.height == 35);
    CHECK(manager.Open(2, {INT32_MIN, INT32_MIN}));
    CHECK(InfoOf(manager, 2).frame.width == 140);
    CHECK(manager.SetFrame(1, {10, 50, 3, 3}));
    CHECK(InfoOf(manager, 1).frame == Rectangle{10, 50, 140, 35});
    CHECK(manager.SetFrame(1, {10, 50, INT32_MAX, INT32_MAX}));
    CHECK(InfoOf(manager, 1).frame == Rectangle{10, 50, 1024, 678});
}

TEST_CASE("focus leaves a closed window for the topmost visible one, or for none", "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 4; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    CHECK(manager.Stack() == Ids({4, 3, 2, 1}));
    CHECK(manager.Remove(2));
    CHECK(manager.Focused() == 4);
    CHECK(manager.Remove(4));
    CHECK(manager.Focused() == 3);
    CHECK(manager.Stack() == Ids({3, 1}));
    CHECK(manager.Remove(3));
    CHECK(manager.Focused() == 1);
    CHECK(manager.Remove(1));
    CHECK(manager.Focused() == 0);
    CHECK(manager.Count() == 0);
    CheckInvariants(manager);
    CHECK(manager.Open(8, {300, 200}));
    CHECK(manager.Focused() == 8);
}

TEST_CASE("minimizing the focused window focuses the topmost one that is not minimized", "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 4; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    CHECK(manager.Minimize(3));
    CHECK(manager.Focused() == 4);
    CHECK(manager.Minimize(4));
    // 3 is minimized: focusTop skips it and takes 2.
    CHECK(manager.Focused() == 2);
    CHECK(manager.Stack() == Ids({2, 4, 3, 1}));
    CHECK(manager.Minimize(1));
    CHECK(manager.Focused() == 2);
    CHECK(manager.Minimize(2));
    CHECK(manager.Focused() == 0);
    CheckInvariants(manager);
    // A restored window is raised and focused.
    CHECK(manager.Restore(3));
    CHECK(manager.Focused() == 3);
    CHECK(manager.Stack().front() == 3);
    CHECK_FALSE(InfoOf(manager, 3).minimized);
    CHECK(InfoOf(manager, 4).minimized);
}

TEST_CASE("minimizing a window that is not focused leaves the focus and the stack", "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 3; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    CHECK(manager.Minimize(1));
    CHECK(manager.Focused() == 3);
    CHECK(manager.Stack() == Ids({3, 2, 1}));
}

TEST_CASE("the focus follows the workspace, and the windows of others are not candidates", "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 4; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    CHECK(manager.MoveToWorkspace(4, 2));
    CHECK(manager.Focused() == 3);
    CHECK(manager.MoveToWorkspace(3, 2));
    CHECK(manager.Focused() == 2);
    CHECK(manager.MoveToWorkspace(2, 3));
    CHECK(manager.MoveToWorkspace(1, 3));
    // Nothing is left on workspace 1.
    CHECK(manager.Focused() == 0);
    CheckInvariants(manager);
    CHECK_FALSE(manager.Focus(1));
    CHECK(manager.SetWorkspace(2));
    CHECK(manager.Workspace() == 2);
    CHECK(manager.Focused() == 3);
    CHECK(manager.SetWorkspace(3));
    CHECK(manager.Focused() == 1);
    // A restored window on another workspace takes no focus.
    CHECK(manager.Minimize(1));
    CHECK(manager.Focused() == 2);
    CHECK(manager.SetWorkspace(2));
    CHECK(manager.Minimize(3));
    CHECK(manager.Focused() == 4);
    CHECK(manager.Restore(1));
    CHECK(manager.Focused() == 4);
    CHECK_FALSE(InfoOf(manager, 1).visible);
    // openApp() of a window on another workspace goes there and focuses it.
    CHECK(manager.Activate(1));
    CHECK(manager.Workspace() == 3);
    CHECK(manager.Focused() == 1);
    CHECK(manager.Stack().front() == 1);
    CheckInvariants(manager);
}

TEST_CASE("each workspace keeps its own focus, the topmost window it may give it (T16)", "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 6; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    // Two windows on each of the first three workspaces.
    for (WindowId id = 1; id <= 6; ++id)
    {
        REQUIRE(manager.MoveToWorkspace(id, (id - 1) % 3 + 1));
    }
    CHECK(manager.Workspace() == 1);
    CHECK(InfoOf(manager, manager.Focused()).workspace == 1);
    for (const uint32_t workspace : {2U, 3U, 1U, 3U, 2U})
    {
        REQUIRE(manager.SetWorkspace(workspace));
        CHECK(InfoOf(manager, manager.Focused()).workspace == workspace);
        CheckInvariants(manager);
    }
    // A window focused by the user is the one the workspace comes back to.
    CHECK(manager.SetWorkspace(1));
    const WindowId first = manager.Focused();
    const WindowId other = first == 1 ? 4 : 1;
    CHECK(manager.Focus(other));
    CHECK(manager.SetWorkspace(2));
    CHECK(manager.SetWorkspace(1));
    CHECK(manager.Focused() == other);
    CHECK(manager.Minimize(other));
    CHECK(manager.Focused() == first);
    CHECK(manager.SetWorkspace(3));
    CHECK(manager.SetWorkspace(1));
    CHECK(manager.Focused() == first);
    // The last window gone from a workspace leaves it with no focus, and the others unchanged.
    CHECK(manager.Minimize(first));
    CHECK(manager.Focused() == 0);
    CHECK(manager.SetWorkspace(2));
    CHECK(manager.Focused() != 0);
    CHECK(manager.SetWorkspace(1));
    CHECK(manager.Focused() == 0);
    CheckInvariants(manager);
}

TEST_CASE("counts 1 to 9 bound the numbers, and every count keeps the invariants (T16)", "[wm]")
{
    for (uint32_t count = 1; count <= 9; ++count)
    {
        Wm::Manager manager = MakeManager();
        manager.SetWorkspaceCount(count);
        REQUIRE(manager.WorkspaceCount() == count);
        for (WindowId id = 1; id <= 3; ++id)
        {
            REQUIRE(manager.Open(id, {300, 200}));
        }
        for (uint32_t workspace = 0; workspace <= 10; ++workspace)
        {
            const bool valid = workspace >= 1 && workspace <= count;
            CHECK(manager.MoveToWorkspace(3, workspace) == valid);
            if (valid)
            {
                CHECK(InfoOf(manager, 3).workspace == workspace);
            }
            const bool changes = valid && workspace != manager.Workspace();
            CHECK(manager.SetWorkspace(workspace) == changes);
            CHECK(manager.Workspace() >= 1);
            CHECK(manager.Workspace() <= count);
            CheckInvariants(manager);
        }
    }
}

TEST_CASE("setWs() ignores the same, a smaller and a larger number", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK_FALSE(manager.SetWorkspace(1));
    CHECK_FALSE(manager.SetWorkspace(0));
    CHECK_FALSE(manager.SetWorkspace(5));
    CHECK_FALSE(manager.SetWorkspace(UINT32_MAX));
    CHECK(manager.SetWorkspace(4));
    CHECK(manager.Workspace() == 4);
    CHECK_FALSE(manager.MoveToWorkspace(1, 0));
    CHECK(manager.Open(1, {300, 200}));
    CHECK_FALSE(manager.MoveToWorkspace(1, 5));
    CHECK_FALSE(manager.MoveToWorkspace(1, UINT32_MAX));
    CHECK(InfoOf(manager, 1).workspace == 4);
}

TEST_CASE("a smaller workspace count moves the windows and the view to the last one", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.WorkspaceCount() == 4);
    for (WindowId id = 1; id <= 4; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
        REQUIRE(manager.MoveToWorkspace(id, id));
    }
    CHECK(manager.SetWorkspace(4));
    manager.SetWorkspaceCount(2);
    CHECK(manager.WorkspaceCount() == 2);
    CHECK(manager.Workspace() == 2);
    CHECK(InfoOf(manager, 3).workspace == 2);
    CHECK(InfoOf(manager, 4).workspace == 2);
    CHECK(InfoOf(manager, 1).workspace == 1);
    CHECK(manager.Focused() != 0);
    CheckInvariants(manager);

    manager.SetWorkspaceCount(0);
    CHECK(manager.WorkspaceCount() == 1);
    CHECK(manager.Workspace() == 1);
    manager.SetWorkspaceCount(UINT32_MAX);
    CHECK(manager.WorkspaceCount() == Wm::Manager::MaximumWorkspaces);
    manager.SetWorkspaceCount(9);
    CHECK(manager.SetWorkspace(9));
    CheckInvariants(manager);
}

TEST_CASE("removing a workspace moves its windows to the one before and numbers the rest down",
          "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 4; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
        REQUIRE(manager.MoveToWorkspace(id, id));
    }
    CHECK(manager.SetWorkspace(4));
    CHECK(manager.RemoveWorkspace(2));
    CHECK(manager.WorkspaceCount() == 3);
    CHECK(manager.Workspace() == 3);
    CHECK(InfoOf(manager, 1).workspace == 1);
    CHECK(InfoOf(manager, 2).workspace == 1);
    CHECK(InfoOf(manager, 3).workspace == 2);
    CHECK(InfoOf(manager, 4).workspace == 3);
    CHECK(manager.Focused() == 4);
    CheckInvariants(manager);

    // The view on the removed one goes to the one before.
    CHECK(manager.SetWorkspace(2));
    CHECK(manager.RemoveWorkspace(2));
    CHECK(manager.WorkspaceCount() == 2);
    CHECK(manager.Workspace() == 1);
    CHECK(InfoOf(manager, 3).workspace == 1);
    CHECK(InfoOf(manager, 4).workspace == 2);
    CHECK(manager.Focused() != 0);
    CheckInvariants(manager);
}

TEST_CASE("removing the first workspace gives its windows to the next; the last one stays", "[wm]")
{
    Wm::Manager manager = MakeManager();
    manager.SetWorkspaceCount(3);
    for (WindowId id = 1; id <= 3; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
        REQUIRE(manager.MoveToWorkspace(id, id));
    }
    CHECK(manager.RemoveWorkspace(1));
    CHECK(manager.Workspace() == 1);
    CHECK(InfoOf(manager, 1).workspace == 1);
    CHECK(InfoOf(manager, 2).workspace == 1);
    CHECK(InfoOf(manager, 3).workspace == 2);
    CHECK_FALSE(manager.RemoveWorkspace(0));
    CHECK_FALSE(manager.RemoveWorkspace(3));
    CHECK(manager.WorkspaceCount() == 2);
    CHECK(manager.RemoveWorkspace(2));
    CHECK(manager.WorkspaceCount() == 1);
    CHECK(manager.Workspace() == 1);
    CHECK_FALSE(manager.RemoveWorkspace(1));
    CHECK(manager.WorkspaceCount() == 1);
    for (WindowId id = 1; id <= 3; ++id)
    {
        CHECK(InfoOf(manager, id).workspace == 1);
    }
    CheckInvariants(manager);
}

TEST_CASE("a window moved to another workspace gives up the focus; one moved here may take it",
          "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {300, 200}));
    CHECK(manager.Open(2, {300, 200}));
    CHECK(manager.MoveToWorkspace(2, 3));
    CHECK(manager.Focused() == 1);
    CHECK(manager.MoveToWorkspace(1, 2));
    CHECK(manager.Focused() == 0);
    // The overview's drag can move a window onto the current workspace.
    CHECK(manager.MoveToWorkspace(2, 1));
    CHECK(manager.Focused() == 2);
    CheckInvariants(manager);
}

TEST_CASE("stacking: focus raises, the rest of the calls keep the order", "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 4; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    CHECK(manager.Focus(2));
    CHECK(manager.Stack() == Ids({2, 4, 3, 1}));
    CHECK(manager.Focus(2));
    CHECK(manager.Stack() == Ids({2, 4, 3, 1}));
    CHECK(manager.SetSnap(4, Zone::Left));
    CHECK(manager.SetLimits(3, {100, 100, 0, 0}));
    CHECK(manager.SetFrame(1, {10, 10, 400, 300}));
    manager.SetOutput({1366, 768}, {});
    manager.SetStyle({2, Wm::ButtonLayout::Right});
    CHECK(manager.Stack() == Ids({2, 4, 3, 1}));
    CHECK(manager.Focus(1));
    CHECK(manager.Stack() == Ids({1, 2, 4, 3}));
    CHECK(manager.StackAt(0) == 1);
    CHECK(manager.StackAt(3) == 3);
    CHECK(manager.StackAt(4) == 0);
    CHECK(manager.StackAt(SIZE_MAX) == 0);
}

TEST_CASE("a window cannot be focused while minimized or on another workspace", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {300, 200}));
    CHECK(manager.Open(2, {300, 200}));
    CHECK(manager.Minimize(1));
    CHECK_FALSE(manager.Focus(1));
    CHECK(manager.Focused() == 2);
    CHECK(manager.MoveToWorkspace(2, 2));
    CHECK_FALSE(manager.Focus(2));
    CHECK(manager.Focused() == 0);
    CHECK(manager.Activate(1));
    CHECK(manager.Focused() == 1);
    CHECK_FALSE(InfoOf(manager, 1).minimized);
}

TEST_CASE("a new window during a grab goes just below the focused one and is not focused",
          "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {300, 200}));
    CHECK(manager.Open(2, {300, 200}));
    CHECK(manager.Open(3, {300, 200}));
    CHECK(manager.Focus(2));
    manager.SetHold(true);
    CHECK(manager.Held());
    CHECK(manager.Open(4, {300, 200}));
    CHECK(manager.Focused() == 2);
    CHECK(manager.Stack() == Ids({2, 4, 3, 1}));
    CHECK(manager.Open(5, {300, 200}));
    CHECK(manager.Stack() == Ids({2, 5, 4, 3, 1}));
    CHECK(manager.Focused() == 2);
    CHECK(InfoOf(manager, 5).visible);
    manager.SetHold(false);
    CHECK(manager.Open(6, {300, 200}));
    CHECK(manager.Focused() == 6);
    CHECK(manager.Stack().front() == 6);
    CheckInvariants(manager);
}

TEST_CASE("a window that maps while the overview is open and nothing has the focus takes it",
          "[wm]")
{
    Wm::Manager manager = MakeManager();
    manager.SetHold(true);
    CHECK(manager.Open(1, {300, 200}));
    CHECK(manager.Focused() == 1);
    CHECK(manager.Minimize(1));
    CHECK(manager.Focused() == 0);
    CHECK(manager.Open(2, {300, 200}));
    CHECK(manager.Focused() == 2);
    CheckInvariants(manager);
}

TEST_CASE("a floating rectangle survives a zone, a minimize and a workspace change", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {500, 300}));
    CHECK(manager.SetFrame(1, {120, 90, 500, 300}));
    const Rectangle kept{120, 90, 500, 300};
    CHECK(InfoOf(manager, 1).floating == kept);

    CHECK(manager.SetSnap(1, Zone::Left));
    WindowInfo snapped = InfoOf(manager, 1);
    CHECK(snapped.zone == Zone::Left);
    CHECK(snapped.frame == Rectangle{0, 28, 512, 678});
    CHECK(snapped.floating == kept);
    CHECK_FALSE(manager.SetFrame(1, {0, 0, 300, 300}));
    CHECK(manager.SetSnap(1, Zone::TopRight));
    CHECK(InfoOf(manager, 1).frame == Rectangle{512, 28, 512, 339});
    CHECK(InfoOf(manager, 1).floating == kept);
    CHECK(manager.Minimize(1));
    CHECK(manager.MoveToWorkspace(1, 3));
    CHECK(manager.SetWorkspace(3));
    CHECK(manager.Restore(1));
    CHECK(InfoOf(manager, 1).floating == kept);
    // The same zone again restores.
    CHECK(manager.SetSnap(1, Zone::TopRight));
    snapped = InfoOf(manager, 1);
    CHECK(snapped.zone == Zone::None);
    CHECK(snapped.frame == kept);
    CHECK(snapped.floating == kept);
    // Zone::None restores too, and does nothing for a floating window.
    CHECK(manager.SetSnap(1, Zone::Max));
    CHECK(manager.SetSnap(1, Zone::None));
    CHECK(InfoOf(manager, 1).frame == kept);
    CHECK(manager.SetSnap(1, Zone::None));
    CHECK(InfoOf(manager, 1).frame == kept);

    CHECK(manager.Minimize(1));
    CHECK(manager.Restore(1));
    CHECK(manager.SetWorkspace(1));
    CHECK(manager.SetWorkspace(3));
    CHECK(InfoOf(manager, 1).frame == kept);
}

TEST_CASE("a restored window is made reachable and fits an area that shrank", "[wm]")
{
    Wm::Manager manager = MakeManager(Screens[1]);
    CHECK(manager.Open(1, {1200, 800}));
    CHECK(manager.SetFrame(1, {700, 100, 1200, 800}));
    CHECK(manager.SetSnap(1, Zone::Max));
    manager.SetOutput({1024, 768}, {28, 0, 62, 0});
    // A zone follows the output; the kept rectangle does not, until the restore.
    CHECK(InfoOf(manager, 1).frame == Rectangle{0, 28, 1024, 678});
    CHECK(InfoOf(manager, 1).floating == Rectangle{700, 100, 1200, 800});
    CHECK(manager.SetSnap(1, Zone::Max));
    const WindowInfo info = InfoOf(manager, 1);
    CHECK(info.frame.width == 1024);
    CHECK(info.frame.height == 678);
    CHECK(info.frame.x == 700);
    CHECK(info.frame.x <= 1024 - 90);
    CheckInvariants(manager);
}

TEST_CASE("an output change clamps the windows in no zone and follows the zones", "[wm]")
{
    Wm::Manager manager = MakeManager(Screens[1]);
    CHECK(manager.Open(1, {762, 542}));
    CHECK(manager.SetFrame(1, {1000, 400, 762, 542}));
    CHECK(manager.Open(2, {500, 300}));
    CHECK(manager.SetSnap(2, Zone::Right));
    CHECK(InfoOf(manager, 2).frame == Rectangle{960, 28, 960, 990});
    manager.SetOutput({1024, 768}, {28, 0, 62, 0});
    CHECK(InfoOf(manager, 1).frame == Rectangle{262, 164, 762, 542});
    CHECK(InfoOf(manager, 2).frame == Rectangle{512, 28, 512, 678});
    manager.SetOutput({320, 320}, {28, 0, 62, 0});
    CHECK(InfoOf(manager, 1).frame == Rectangle{0, 28, 320, 230});
    CHECK(manager.GetArea() == Rectangle{0, 28, 320, 230});
    CHECK(manager.GetOutput().width == 320);
    CheckInvariants(manager);
}

TEST_CASE("a new border keeps the content size of floating windows and the frame of zones",
          "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {762, 542}));
    CHECK(manager.Open(2, {500, 300}));
    CHECK(manager.SetSnap(2, Zone::Left));
    Wm::FrameStyle thick;
    thick.border = 2;
    manager.SetStyle(thick);
    CHECK(InfoOf(manager, 1).frame.width == 764);
    CHECK(InfoOf(manager, 1).frame.height == 544);
    CHECK(InfoOf(manager, 2).frame == Rectangle{0, 28, 512, 678});
    CHECK(InfoOf(manager, 2).floating.width == 502);
    CHECK(manager.GetStyle() == thick);
    manager.SetStyle({});
    CHECK(InfoOf(manager, 1).frame.width == 762);
    CHECK(InfoOf(manager, 2).floating.width == 500);
    CHECK(manager.SetSnap(2, Zone::Left));
    CHECK(InfoOf(manager, 2).frame.width == 500);
}

TEST_CASE("SetFrame sizes inside the area and keeps a window reachable", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {400, 300}));
    CHECK(manager.SetFrame(1, {-5000, -5000, 400, 300}));
    CHECK(InfoOf(manager, 1).frame == Rectangle{-310, 28, 400, 300});
    CHECK(manager.SetFrame(1, {5000, 5000, 400, 300}));
    CHECK(InfoOf(manager, 1).frame == Rectangle{934, 666, 400, 300});
    CHECK(manager.SetFrame(1, {INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX}));
    CheckInvariants(manager);
}

TEST_CASE("limits are the client's content limits with the insets, for interactive resizing",
          "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.Open(1, {500, 400}));
    CHECK(manager.SetLimits(1, {300, 200, 900, 600}));
    Wm::FrameLimits limits = manager.Limits(1);
    CHECK(limits.minimum == Size{302, 234});
    CHECK(limits.maximum == Size{902, 634});
    // They do not resize a window by themselves, and SetFrame is the client's own size.
    CHECK(InfoOf(manager, 1).frame.width == 500);
    CHECK(manager.SetLimits(1, {5000, 5000, 1, 1}));
    CHECK(InfoOf(manager, 1).frame.width == 500);
    limits = manager.Limits(1);
    CHECK(limits.minimum == Size{1024, 678});
    CHECK(manager.SetLimits(1, {UINT32_MAX, 0, 0, UINT32_MAX}));
    manager.SetOutput({320, 320}, {28, 0, 62, 0});
    CHECK(manager.Limits(1).minimum.width == 320);
    CHECK(manager.Limits(99).minimum == Size{140, 35});
    CheckInvariants(manager);
}

TEST_CASE("ShowDesktop minimizes the windows of this workspace only", "[wm]")
{
    Wm::Manager manager = MakeManager();
    for (WindowId id = 1; id <= 4; ++id)
    {
        REQUIRE(manager.Open(id, {300, 200}));
    }
    CHECK(manager.MoveToWorkspace(2, 2));
    manager.ShowDesktop();
    CHECK(manager.Focused() == 0);
    CHECK(InfoOf(manager, 1).minimized);
    CHECK(InfoOf(manager, 3).minimized);
    CHECK(InfoOf(manager, 4).minimized);
    CHECK_FALSE(InfoOf(manager, 2).minimized);
    CheckInvariants(manager);
    manager.ShowDesktop();
    CHECK(manager.Focused() == 0);
    CHECK(manager.SetWorkspace(2));
    CHECK(manager.Focused() == 2);
}

TEST_CASE("At finds the topmost visible window with a part at the point", "[wm]")
{
    Wm::Manager manager = MakeManager();
    CHECK(manager.OpenAt(1, {400, 300}, 100, 100));
    CHECK(manager.OpenAt(2, {400, 300}, 300, 150));
    // 1 (below) at (100,100); 2 (above) at (300,150).
    Wm::Hit hit = manager.At(250, 120);
    CHECK(hit.window == 1);
    CHECK(hit.part == Part::Title);
    hit = manager.At(450, 160);
    CHECK(hit.window == 2);
    CHECK(hit.part == Part::Title);
    // The overlap belongs to the one above.
    hit = manager.At(350, 300);
    CHECK(hit.window == 2);
    CHECK(hit.part == Part::Content);
    // A button.
    hit = manager.At(300 + 7 + 10, 150 + 5 + 10);
    CHECK(hit.window == 2);
    CHECK(hit.part == Part::Close);
    // A handle reaches 2 px past the frame.
    hit = manager.At(299 - 1, 300);
    CHECK(hit.window == 2);
    CHECK(hit.part == Part::West);
    hit = manager.At(5, 5);
    CHECK(hit.window == 0);
    CHECK(hit.part == Part::None);
    // A raised window takes the overlap.
    CHECK(manager.Focus(1));
    CHECK(manager.At(350, 300).window == 1);
    // Minimized windows and those of other workspaces are not there.
    CHECK(manager.Minimize(1));
    CHECK(manager.At(250, 120).window == 0);
    CHECK(manager.MoveToWorkspace(2, 2));
    CHECK(manager.At(350, 300).window == 0);
    // A window in a zone is hit as the zone.
    CHECK(manager.SetWorkspace(2));
    CHECK(manager.SetSnap(2, Zone::Left));
    CHECK(manager.At(2, 400).window == 2);
    CHECK(manager.At(2, 400).part == Part::West);
    CHECK(manager.At(INT32_MIN, INT32_MAX).window == 0);
    CHECK(manager.At(INT32_MAX, INT32_MIN).window == 0);
}

namespace
{

// The prototype's bookkeeping: z values, the windows in creation order, the focus. The stack is
// the windows by z, which is a different way to the order the manager keeps.
struct Model
{
    struct Win
    {
        uint32_t id;
        uint32_t workspace;
        bool minimized;
        Zone zone;
        Rectangle floating;
        double z;
    };

    std::vector<Win> wins;
    uint32_t focus = 0;
    uint32_t workspace = 1;
    uint32_t count = 4;
    double top = 10;
    bool hold = false;
    Size output{0, 0};
    Rectangle area{0, 0, 0, 0};
    Wm::FrameStyle style;

    Win* Get(uint32_t id)
    {
        for (Win& w : wins)
        {
            if (w.id == id && id != 0)
            {
                return &w;
            }
        }
        return nullptr;
    }

    bool Visible(const Win& w) const
    {
        return w.workspace == workspace && !w.minimized;
    }

    void FocusWindow(Win& w)
    {
        focus = w.id;
        w.z = ++top;
    }

    void FocusTop()
    {
        Win* best = nullptr;
        for (Win& w : wins)
        {
            if (Visible(w) && (best == nullptr || w.z > best->z))
            {
                best = &w;
            }
        }
        if (best != nullptr)
        {
            FocusWindow(*best);
        }
        else
        {
            focus = 0;
        }
    }

    void Ensure()
    {
        Win* w = Get(focus);
        if (w == nullptr || !Visible(*w))
        {
            FocusTop();
        }
    }

    std::vector<uint32_t> Stack() const
    {
        std::vector<const Win*> sorted;
        for (const Win& w : wins)
        {
            sorted.push_back(&w);
        }
        std::sort(sorted.begin(), sorted.end(),
                  [](const Win* a, const Win* b) { return a->z > b->z; });
        std::vector<uint32_t> ids;
        for (const Win* w : sorted)
        {
            ids.push_back(w->id);
        }
        return ids;
    }

    Rectangle Frame(const Win& w) const
    {
        return w.zone == Zone::None ? w.floating : Wm::ZoneRect(w.zone, area);
    }

    bool Add(uint32_t id, const Rectangle& place)
    {
        if (id == 0 || Get(id) != nullptr || wins.size() >= Wm::Manager::MaximumWindows)
        {
            return false;
        }
        Win added{id, workspace, false, Zone::None, place, 0};
        Win* focused = hold ? Get(focus) : nullptr;
        if (focused != nullptr)
        {
            // Just below the focused window: halfway to the next lower one.
            double below = 0;
            for (const Win& w : wins)
            {
                if (w.z < focused->z)
                {
                    below = std::max(below, w.z);
                }
            }
            added.z = (focused->z + below) / 2;
            wins.push_back(added);
        }
        else
        {
            added.z = ++top;
            wins.push_back(added);
            focus = id;
        }
        Ensure();
        return true;
    }

    bool Open(uint32_t id, Size wanted, const int32_t* at)
    {
        const Size minimum = Wm::MinimumFrame(style);
        wanted.width = std::max(wanted.width, minimum.width);
        wanted.height = std::max(wanted.height, minimum.height);
        return Add(id, Wm::Reachable(at == nullptr ? Wm::Place(wanted, static_cast<uint32_t>(wins.size()), area)
                                                   : Wm::PlaceAt(wanted, at[0], at[1], area), area));
    }

    bool Remove(uint32_t id)
    {
        Win* w = Get(id);
        if (w == nullptr)
        {
            return false;
        }
        wins.erase(wins.begin() + (w - wins.data()));
        if (focus == id)
        {
            focus = 0;
        }
        Ensure();
        return true;
    }

    bool Focus(uint32_t id)
    {
        Win* w = Get(id);
        if (w == nullptr || !Visible(*w))
        {
            return false;
        }
        FocusWindow(*w);
        return true;
    }

    bool Activate(uint32_t id)
    {
        Win* w = Get(id);
        if (w == nullptr)
        {
            return false;
        }
        if (w->workspace != workspace)
        {
            workspace = w->workspace;
            focus = 0;
            FocusTop();
        }
        w->minimized = false;
        FocusWindow(*w);
        return true;
    }

    bool Minimize(uint32_t id)
    {
        Win* w = Get(id);
        if (w == nullptr)
        {
            return false;
        }
        w->minimized = true;
        Ensure();
        return true;
    }

    bool Restore(uint32_t id)
    {
        Win* w = Get(id);
        if (w == nullptr)
        {
            return false;
        }
        w->minimized = false;
        if (Visible(*w))
        {
            FocusWindow(*w);
        }
        Ensure();
        return true;
    }

    void ShowDesktop()
    {
        for (Win& w : wins)
        {
            if (w.workspace == workspace)
            {
                w.minimized = true;
            }
        }
        Ensure();
    }

    bool SetSnap(uint32_t id, Zone zone)
    {
        Win* w = Get(id);
        if (w == nullptr)
        {
            return false;
        }
        if (zone == Zone::None || zone == w->zone)
        {
            if (w->zone != Zone::None)
            {
                w->zone = Zone::None;
                w->floating = Wm::Reachable({w->floating.x, w->floating.y,
                                             std::min(w->floating.width, area.width),
                                             std::min(w->floating.height, area.height)},
                                            area);
            }
        }
        else
        {
            w->zone = zone;
        }
        return true;
    }

    bool SetWorkspace(uint32_t n)
    {
        if (n == workspace || n < 1 || n > count)
        {
            return false;
        }
        workspace = n;
        focus = 0;
        FocusTop();
        return true;
    }

    bool MoveToWorkspace(uint32_t id, uint32_t n)
    {
        Win* w = Get(id);
        if (w == nullptr || n < 1 || n > count)
        {
            return false;
        }
        w->workspace = n;
        Ensure();
        return true;
    }

    void SetWorkspaceCount(uint32_t n)
    {
        count = std::min<uint32_t>(std::max<uint32_t>(n, 1), 9);
        for (Win& w : wins)
        {
            w.workspace = std::min(w.workspace, count);
        }
        if (workspace > count)
        {
            workspace = count;
            focus = 0;
        }
        Ensure();
    }

    void SetOutput(Size size, const Wm::Reserved& reserved)
    {
        output = size;
        area = Wm::Area(size, reserved);
        for (Win& w : wins)
        {
            if (w.zone == Zone::None)
            {
                w.floating = Wm::Reachable(Wm::ClampToArea(w.floating, area), area);
            }
        }
    }

    void SetStyle(const Wm::FrameStyle& next)
    {
        const int32_t change = 2 * (Wm::BorderOf(next) - Wm::BorderOf(style));
        style = next;
        for (Win& w : wins)
        {
            w.floating.width = std::max(0, w.floating.width + change);
            w.floating.height = std::max(0, w.floating.height + change);
            if (w.zone == Zone::None)
            {
                w.floating = Wm::Reachable(Wm::ClampToArea(w.floating, area), area);
            }
        }
    }

    bool SetFrame(uint32_t id, const Rectangle& wanted)
    {
        Win* w = Get(id);
        if (w == nullptr || w->zone != Zone::None)
        {
            return false;
        }
        const Size minimum = Wm::MinimumFrame(style);
        Size size{std::max(wanted.width, minimum.width), std::max(wanted.height, minimum.height)};
        size.width = std::min(size.width, area.width);
        size.height = std::min(size.height, area.height);
        w->floating = Wm::Reachable({wanted.x, wanted.y, size.width, size.height}, area);
        return true;
    }
};

void CompareToModel(const Wm::Manager& manager, Model& model)
{
    REQUIRE(manager.Stack() == model.Stack());
    REQUIRE(manager.Focused() == model.focus);
    REQUIRE(manager.Workspace() == model.workspace);
    REQUIRE(manager.WorkspaceCount() == model.count);
    REQUIRE(manager.Count() == model.wins.size());
    for (const Model::Win& w : model.wins)
    {
        const WindowInfo info = InfoOf(manager, w.id);
        // One assertion a window: Catch's cost per assertion would dominate the run.
        const bool same = info.workspace == w.workspace && info.minimized == w.minimized &&
                          info.zone == w.zone && info.floating == w.floating &&
                          info.frame == model.Frame(w) && info.focused == (w.id == model.focus) &&
                          info.visible == model.Visible(w);
        if (!same)
        {
            INFO("window " << w.id);
            REQUIRE(info.workspace == w.workspace);
            REQUIRE(info.minimized == w.minimized);
            REQUIRE(info.zone == w.zone);
            REQUIRE(info.floating == w.floating);
            REQUIRE(info.frame == model.Frame(w));
            REQUIRE(info.focused == (w.id == model.focus));
            REQUIRE(info.visible == model.Visible(w));
        }
    }
}

} // namespace

TEST_CASE("20000 random calls against the prototype's bookkeeping keep I4 to I6", "[wm]")
{
    const Zone zones[] = {Zone::None,    Zone::Max,        Zone::Left,        Zone::Right,
                          Zone::TopLeft, Zone::TopRight,   Zone::BottomLeft,  Zone::BottomRight};
    for (const uint32_t seed : {11U, 12U, 13U})
    {
        std::mt19937 random(seed);
        Wm::Manager manager;
        Model model;
        // A seed with 300 numbers reaches the cap of 256 windows.
        const uint32_t id_range = seed == 13 ? 300 : 24;
        const Screen first = Screens[random() % 4];
        manager.SetOutput(first.output, first.reserved);
        model.SetOutput(first.output, first.reserved);
        auto pick = [&]() -> uint32_t
        {
            const uint32_t r = random() % 40;
            return r == 0 ? 0 : (r == 1 ? random() : random() % id_range + 1);
        };
        auto extreme = [&]() -> int32_t
        {
            switch (random() % 6)
            {
            case 0:
                return INT32_MIN;
            case 1:
                return INT32_MAX;
            case 2:
                return static_cast<int32_t>(random());
            default:
                return static_cast<int32_t>(random() % 3000) - 500;
            }
        };
        for (int step = 0; step < 20000; ++step)
        {
            const uint32_t id = pick();
            INFO("seed " << seed << " step " << step << " id " << id);
            switch (random() % 22)
            {
            case 0:
            case 1:
            case 2:
            {
                const Size wanted{static_cast<int32_t>(random() % 1800) - 50,
                                  static_cast<int32_t>(random() % 1200) - 50};
                REQUIRE(manager.Open(id, wanted) == model.Open(id, wanted, nullptr));
                break;
            }
            case 3:
            {
                const Size wanted{static_cast<int32_t>(random() % 1800),
                                  static_cast<int32_t>(random() % 1200)};
                const int32_t at[2] = {extreme(), extreme()};
                REQUIRE(manager.OpenAt(id, wanted, at[0], at[1]) == model.Open(id, wanted, at));
                break;
            }
            case 4:
            case 5:
                REQUIRE(manager.Remove(id) == model.Remove(id));
                break;
            case 6:
            case 7:
                REQUIRE(manager.Focus(id) == model.Focus(id));
                break;
            case 8:
                REQUIRE(manager.Activate(id) == model.Activate(id));
                break;
            case 9:
                REQUIRE(manager.Minimize(id) == model.Minimize(id));
                break;
            case 10:
                REQUIRE(manager.Restore(id) == model.Restore(id));
                break;
            case 11:
                if (random() % 4 == 0)
                {
                    manager.ShowDesktop();
                    model.ShowDesktop();
                }
                break;
            case 12:
            {
                const Zone zone = zones[random() % 8];
                REQUIRE(manager.SetSnap(id, zone) == model.SetSnap(id, zone));
                break;
            }
            case 13:
            {
                const uint32_t n = random() % 12;
                REQUIRE(manager.SetWorkspace(n) == model.SetWorkspace(n));
                break;
            }
            case 14:
            {
                const uint32_t n = random() % 12;
                REQUIRE(manager.MoveToWorkspace(id, n) == model.MoveToWorkspace(id, n));
                break;
            }
            case 15:
                if (random() % 3 == 0)
                {
                    const uint32_t n = random() % 14 == 0 ? UINT32_MAX : random() % 12;
                    manager.SetWorkspaceCount(n);
                    model.SetWorkspaceCount(n);
                }
                break;
            case 16:
            {
                const Screen& screen = Screens[random() % 4];
                Wm::Reserved reserved = screen.reserved;
                if (random() % 4 == 0)
                {
                    reserved = {0, 62, 0, 0};
                }
                manager.SetOutput(screen.output, reserved);
                model.SetOutput(screen.output, reserved);
                break;
            }
            case 17:
            {
                Wm::FrameStyle style;
                style.border = random() % 2 == 0 ? 1 : 2;
                style.layout = random() % 2 == 0 ? Wm::ButtonLayout::Left : Wm::ButtonLayout::Right;
                manager.SetStyle(style);
                model.SetStyle(style);
                break;
            }
            case 18:
            case 19:
            {
                const Rectangle wanted{extreme(), extreme(), extreme(), extreme()};
                REQUIRE(manager.SetFrame(id, wanted) == model.SetFrame(id, wanted));
                break;
            }
            case 20:
            {
                const Wm::ContentLimits limits{random(), random() % 600, random() % 3 == 0 ? 0 : random(),
                                               random() % 5000};
                REQUIRE(manager.SetLimits(id, limits) == (model.Get(id) != nullptr));
                const Wm::FrameLimits frame = manager.Limits(id);
                if (model.Get(id) != nullptr)
                {
                    REQUIRE(frame.minimum.width <= frame.maximum.width);
                    REQUIRE(frame.minimum.height <= frame.maximum.height);
                }
                break;
            }
            default:
            {
                const bool held = random() % 3 == 0;
                manager.SetHold(held);
                model.hold = held;
                break;
            }
            }
            // With hundreds of windows every call checks the order and the focus, and every
            // 16th the rest, which is quadratic.
            if (model.wins.size() <= 40 || step % 16 == 0)
            {
                CompareToModel(manager, model);
                CheckInvariants(manager);
            }
            else
            {
                REQUIRE(manager.Stack() == model.Stack());
                REQUIRE(manager.Focused() == model.focus);
            }
        }
    }
}

TEST_CASE("the cap and the count are never trusted: nothing grows with a client's number", "[wm]")
{
    Wm::Manager manager = MakeManager();
    manager.SetWorkspaceCount(UINT32_MAX);
    CHECK(manager.WorkspaceCount() == 9);
    for (uint32_t i = 0; i < 1000; ++i)
    {
        manager.Open(UINT32_MAX - i, {300, 200});
    }
    CHECK(manager.Count() == Wm::Manager::MaximumWindows);
    CheckInvariants(manager);
}

TEST_CASE("Infos lists every window from the top of the stack, as Info says of each", "[wm]")
{
    Wm::Manager manager = MakeManager();
    std::vector<WindowInfo> infos;
    manager.Infos(&infos);
    CHECK(infos.empty());
    CHECK(manager.Open(1, {300, 200}));
    CHECK(manager.Open(2, {300, 200}));
    CHECK(manager.Open(3, {300, 200}));
    CHECK(manager.MoveToWorkspace(1, 2));
    CHECK(manager.Minimize(2));
    manager.Infos(&infos);
    REQUIRE(infos.size() == 3);
    const std::vector<WindowId> stack = manager.Stack();
    for (size_t index = 0; index < infos.size(); ++index)
    {
        const WindowInfo single = InfoOf(manager, stack[index]);
        CHECK(infos[index].id == stack[index]);
        CHECK(infos[index].frame == single.frame);
        CHECK(infos[index].floating == single.floating);
        CHECK(infos[index].zone == single.zone);
        CHECK(infos[index].workspace == single.workspace);
        CHECK(infos[index].minimized == single.minimized);
        CHECK(infos[index].focused == single.focused);
        CHECK(infos[index].visible == single.visible);
    }
    // The vector is the caller's: a second call replaces, never appends.
    manager.Infos(&infos);
    CHECK(infos.size() == 3);
    CHECK(manager.Remove(3));
    manager.Infos(&infos);
    CHECK(infos.size() == 2);
}

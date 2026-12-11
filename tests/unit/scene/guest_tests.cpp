// The guest `uitest`'s backend over the wire against the real compositor core and a toolkit
// program: what it lists, finds, does and waits for, with time moved by the harness' Tester.

#include "scene/diff.h"
#include "scene/scene.h"

#include "user/desktop/client/access_reader.h"
#include "user/desktop/session/control.h"
#include "user/ui/gallery.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"
#include "user/uitest/commands.h"
#include "user/uitest/finder.h"
#include "user/uitest/guest_backend.h"
#include "user/uitest/run.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace T = FeatherOS::UITestCore;
namespace UI = FeatherOS::UI;
namespace W = FeatherOS::Desktop::Wire;
using FeatherOS::Testing::Scene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

class SceneTime final : public T::GuestTime
{
public:
    explicit SceneTime(Scene& scene) : m_scene(scene) {}

    bool Advance(uint32_t milliseconds, bool* worked, bool* animating, std::string*) override
    {
        *worked = m_scene.Advance(milliseconds);
        *animating = false;
        return true;
    }

    int64_t Now() override
    {
        return m_scene.Now();
    }

private:
    Scene& m_scene;
};

struct TemporaryFile
{
    std::string path = (std::filesystem::temp_directory_path() /
                        ("featheros-shot-" + std::to_string(getpid()) + ".png"))
                           .string();

    ~TemporaryFile()
    {
        std::filesystem::remove(path);
    }

    // The PNG's signature and the size of its IHDR; empty without a file.
    std::string Header() const
    {
        std::ifstream stream(path, std::ios::binary);
        std::string head(24, '\0');
        stream.read(head.data(), static_cast<std::streamsize>(head.size()));
        return stream ? head : std::string();
    }
};

std::string PngHeader(uint32_t width, uint32_t height)
{
    std::string head("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16);
    for (const uint32_t side : {width, height})
    {
        for (int shift = 24; shift >= 0; shift -= 8)
        {
            head += static_cast<char>((side >> shift) & 0xFFU);
        }
    }
    return head;
}

struct Guest
{
    Scene scene{Width, Height};
    std::vector<std::string> log;
    UI::Window* window = nullptr;
    D::Peer& peer;
    D::WireLink link;
    D::AccessReader reader;
    SceneTime time;
    D::TesterCamera camera;
    D::TesterInput input;
    T::GuestBackend backend;

    // The Tester's role is for its captures; time stays the scene's own.
    explicit Guest(bool still = true,
                   uint32_t roles = D::Session::RoleAssistive | D::Session::RoleTester)
        : peer(scene.LaunchGuest("uitest", roles)), link(&peer), reader(link), time(scene),
          camera(link), input(link), backend(reader, time, &camera, &input)
    {
        UI::Application& application = scene.Launch("elements");
        application.SetStill(still);
        window = application.OpenWindow("UI Elements", UI::GalleryWindowSize);
        REQUIRE(window != nullptr);
        UI::GalleryOptions options;
        options.log = [this](const std::string& line) { log.push_back(line); };
        UI::BuildGallery(*window, options);
        REQUIRE(scene.WaitIdle());
        link.SetWait([this] { scene.Service(); });
        REQUIRE(link.Open("uitest"));
        REQUIRE(reader.Attach());
        REQUIRE(backend.Start());
    }

    bool Logged(const std::string& line) const
    {
        for (const std::string& entry : log)
        {
            if (entry == line)
            {
                return true;
            }
        }
        return false;
    }

    T::Outcome Run(const std::vector<std::string>& words)
    {
        T::Command command;
        std::string error;
        REQUIRE(T::ParseCommand(words, &command, &error));
        return T::Run(backend, command);
    }

    // The window's frame and states in the compositor's own tree.
    T::Node Frame()
    {
        for (const T::Node& node : backend.DesktopTree())
        {
            if (node.role == UI::Role::Window)
            {
                return node;
            }
        }
        FAIL("no window in the compositor's tree");
        return {};
    }
};

} // namespace

TEST_CASE("guest: a dump through the wire is the dump of the window", "[harness][guest]")
{
    Guest guest;
    UI::Widget* primary =
        UI::FindWidget(*guest.window, guest.scene.Find("elements/Button:Primary").id.widget);
    REQUIRE(primary != nullptr);
    primary->SetIdentifier("primary");
    REQUIRE(guest.scene.WaitIdle());

    const T::Outcome dump = guest.Run({"dump", "--window", "elements"});
    INFO(dump.err);
    CHECK(dump.code == 0);
    CHECK(dump.err.empty());
    // The compositor clamps rectangles to the surface (rule 5), so the bounds are left out.
    const std::string expected = "== elements \"UI Elements\"\n" + UI::DumpTree(*guest.window, false);
    INFO(FeatherOS::Testing::LineDiff(expected, dump.out));
    CHECK(dump.out == expected);
    CHECK(dump.out.find(" #\"primary\"") != std::string::npos);

    CHECK(guest.Run({"dump", "--window", "UI Elements"}).out == dump.out);
    const T::Outcome none = guest.Run({"dump", "--window", "nothing"});
    CHECK(none.code == 1);
    CHECK(none.out.empty());
}

TEST_CASE("guest: paths find by role and name, by identifier, and ScreenRect has the window's place",
          "[harness][guest]")
{
    Guest guest;
    const Scene::Element host_found = guest.scene.Find("elements/Button:Primary");
    UI::FindWidget(*guest.window, host_found.id.widget)->SetIdentifier("primary");
    REQUIRE(guest.scene.WaitIdle());

    T::Match by_name;
    T::Match by_identifier;
    std::string failure;
    REQUIRE(T::Find(guest.backend, "elements/Button:Primary", &by_name, &failure));
    REQUIRE(T::Find(guest.backend, "elements/#primary", &by_identifier, &failure));
    CHECK(by_name.node.id == host_found.id);
    CHECK(by_identifier.node.id == host_found.id);
    CHECK(by_name.node.identifier == "primary");
    CHECK(by_name.window.title == "UI Elements");
    CHECK(by_name.window.app == "elements");
    CHECK(T::Exists(guest.backend, "UI Elements/Button:Primary"));
    CHECK_FALSE(T::Exists(guest.backend, "elements/Button:No such button"));
    CHECK_FALSE(T::Exists(guest.backend, "other/Button:Primary"));

    guest.scene.MoveWindow(guest.scene.Find("elements"), 300, 200);
    REQUIRE(guest.scene.WaitIdle());
    REQUIRE(T::Find(guest.backend, "elements/Button:Primary", &by_name, &failure));
    UI::Rectangle screen{0, 0, 0, 0};
    REQUIRE(guest.backend.ScreenRect(by_name.node, &screen));
    const UI::Rectangle expected = guest.scene.ScreenOf(guest.scene.Find("elements/Button:Primary"));
    CHECK(screen.x == expected.x);
    CHECK(screen.y == expected.y);
    CHECK(screen.width == expected.width);
    CHECK(screen.height == expected.height);
    CHECK(screen.x >= 300);
}

TEST_CASE("guest: do Press activates the button by access, with no pointer", "[harness][guest]")
{
    Guest guest;
    REQUIRE_FALSE(guest.Logged("activated Primary"));
    const T::Outcome done = guest.Run({"do", "Button", "Primary", "Press", "--window", "elements"});
    INFO(done.err);
    CHECK(done.code == 0);
    CHECK(done.err.empty());
    REQUIRE(guest.scene.WaitIdle());
    CHECK(guest.Logged("activated Primary"));

    const T::Outcome missing = guest.Run({"do", "Button", "No such", "Press", "--window", "elements"});
    CHECK(missing.code == 1);
    CHECK(missing.err.find("no element at") != std::string::npos);

    // The button does not take a number: the program refuses.
    const T::Outcome refused = guest.Run({"do", "Button", "Primary", "Increment", "--window", "elements"});
    CHECK(refused.code == 2);
    CHECK(refused.err.find("refused") != std::string::npos);
}

TEST_CASE("guest: wait sees a Focused state after a Tab, and its limit is virtual time",
          "[harness][guest]")
{
    Guest guest;
    std::string failure;
    CHECK_FALSE(T::WaitForState(guest.backend, "elements/Button:Primary", UI::State::Focused, 100,
                                &failure));
    CHECK(failure.find("Button:Primary in state Focused did not happen within 100 ms") !=
          std::string::npos);
    CHECK(failure.find("== elements") != std::string::npos);

    guest.scene.Key("Tab");
    const int64_t before = guest.backend.Now();
    CHECK(T::WaitForState(guest.backend, "elements/Button:Primary", UI::State::Focused, 2000,
                          &failure));
    CHECK(guest.backend.Now() - before < 2000);

    const T::Outcome waited = guest.Run({"wait", "Button", "Primary", "Focused", "--window", "elements"});
    CHECK(waited.code == 0);
    CHECK(waited.out.find("Button \"Primary\"") != std::string::npos);
    const T::Outcome focus = guest.Run({"focus"});
    CHECK(focus.code == 0);
    CHECK(focus.out.find("Primary") != std::string::npos);
    const T::Outcome late =
        guest.Run({"wait", "Button", "Primary", "Pressed", "--window", "elements", "--timeout", "60"});
    CHECK(late.code == 1);
}

TEST_CASE("guest: a toast ends in an Advance of 4600 ms of compositor time", "[harness][guest]")
{
    Guest guest(false);
    guest.scene.Scroll(guest.scene.Find("elements/ScrollView:Gallery"), 10);
    REQUIRE(guest.scene.WaitIdle());
    REQUIRE(guest.Run({"do", "Button", "Show notification", "Press", "--window", "elements"}).code == 0);
    std::string failure;
    REQUIRE(T::Wait(guest.backend, [&] { return T::Exists(guest.backend, "elements/Toast"); }, 1000,
                    "the toast", &failure));
    REQUIRE(guest.Logged("toast shown"));

    // Reading the tree costs a little time, so the bounds are wide: a toast lives 4600 ms.
    const int64_t shown = guest.backend.Now();
    bool worked = false;
    bool animating = false;
    std::string why;
    REQUIRE(guest.time.Advance(3000, &worked, &animating, &why));
    CHECK(T::Exists(guest.backend, "elements/Toast"));
    REQUIRE(guest.time.Advance(2500, &worked, &animating, &why));
    CHECK_FALSE(T::Exists(guest.backend, "elements/Toast"));
    CHECK(guest.backend.Now() - shown >= 5500);
}

TEST_CASE("guest: text reads a value, or the name when there is none", "[harness][guest]")
{
    Guest guest;
    CHECK(guest.Run({"text", "TextField", "Folder name", "--window", "elements"}).out == "feather\n");
    CHECK(guest.Run({"text", "Button", "Primary", "--window", "elements"}).out == "Primary\n");
    CHECK(guest.Run({"text", "Button", "Nothing", "--window", "elements"}).code == 1);
}

TEST_CASE("guest: a program without the Tester role is refused for the clock", "[harness][guest]")
{
    Scene scene(Width, Height);
    D::Peer& peer = scene.LaunchGuest("uitest", D::Session::RoleAssistive | D::Session::RoleTester);
    D::WireLink link(&peer);
    link.SetWait([&scene] { scene.Service(); });
    REQUIRE(link.Open("uitest"));
    D::TesterClock clock(link);
    D::Wire::Advanced answer = {};
    CHECK_FALSE(clock.Advance(20, &answer));
    CHECK(answer.status == D::Wire::AdvanceBusy);
    CHECK(clock.Failure() == D::AccessResult::Refused);
}

TEST_CASE("guest: a screenshot of a window is the harness' picture of it", "[harness][guest]")
{
    // tools/smoke/cases/access.py pins the same line for the guest's own gallery.
    const std::string pinned = "uitest: screenshot 762x542 checksum 0xe2e618ba\n";
    Guest guest;
    const auto& windows = guest.scene.Windows();
    REQUIRE(windows.size() == 1);
    W::Capture what = {};
    what.kind = W::CaptureWindow;
    what.window = windows.front().surface;
    what.flags = W::CaptureNoShadow;
    const Scene::Shot shot = guest.scene.Capture(what);
    REQUIRE(shot.answer.status == W::CaptureDone);
    char line[80];
    snprintf(line, sizeof(line), "uitest: screenshot %ux%u checksum 0x%08x\n", shot.answer.width,
             shot.answer.height, shot.picture.Checksum());
    CHECK(line == pinned);

    const TemporaryFile file;
    const T::Outcome taken = guest.Run({"screenshot", "--window", "elements", file.path});
    INFO(taken.err);
    CHECK(taken.code == 0);
    CHECK(taken.out == pinned);
    CHECK(file.Header() == PngHeader(shot.answer.width, shot.answer.height));

    const T::Outcome shadowed =
        guest.Run({"screenshot", "--window", "elements", "--shadow", file.path});
    CHECK(shadowed.code == 0);
    CHECK(file.Header() != PngHeader(shot.answer.width, shot.answer.height));
    // The second use of the camera is of the screen.
    CHECK(guest.Run({"screenshot", file.path}).code == 0);
    CHECK(file.Header() == PngHeader(Width, Height));
}

TEST_CASE("guest: a screenshot with no picture says why in its exit", "[harness][guest]")
{
    const TemporaryFile file;
    {
        Guest guest;
        const T::Outcome none = guest.Run({"screenshot", "--window", "nothing", file.path});
        CHECK(none.code == 1);
        CHECK(none.err == "uitest: 0 windows of nothing, one is needed\n");
        const T::Outcome unwritable = guest.Run({"screenshot", "/nonexistent/e.png"});
        CHECK(unwritable.code == 1);
        CHECK(unwritable.err.starts_with("uitest: cannot write /nonexistent/e.png: "));

        guest.scene.SetScreenClosed(true);
        const T::Outcome closed = guest.Run({"screenshot", file.path});
        CHECK(closed.code == 2);
        CHECK(closed.out.empty());
    }
    Guest reader_only(true, D::Session::RoleAssistive);
    const T::Outcome refused = reader_only.Run({"screenshot", file.path});
    CHECK(refused.code == 2);
    CHECK(refused.out.empty());
    CHECK(file.Header().empty());
}

TEST_CASE("guest: injected chords copy and paste, and a click presses", "[harness][guest]")
{
    Guest guest;
    CHECK(guest.Run({"click", "Button", "Primary"}).code == 0);
    CHECK(guest.Logged("activated Primary"));

    CHECK(guest.Run({"do", "TextField", "Search files", "SetText", "feather"}).code == 0);
    CHECK(guest.Run({"click", "TextField", "Search files"}).code == 0);
    CHECK(guest.Run({"key", "Ctrl+A", "Ctrl+C", "End", "Ctrl+V"}).code == 0);
    CHECK(guest.Run({"text", "elements/TextField:Search files"}).out == "featherfeather\n");

    const T::Outcome missing = guest.Run({"click", "Button", "No such button"});
    CHECK(missing.code == 1);
}

TEST_CASE("guest: a title bar is dragged and double clicked, and Super+M minimizes",
          "[harness][guest]")
{
    Guest guest;
    const UI::Rectangle before = guest.Frame().bounds;
    CAPTURE(before.x, before.y, before.width, before.height);
    const int32_t x = before.x + before.width / 2;
    const int32_t y = before.y + 10;
    const auto drag = [&](int32_t dx, int32_t dy)
    {
        return guest.Run({"drag", std::to_string(x), std::to_string(y), std::to_string(x + dx),
                          std::to_string(y + dy)});
    };
    CHECK(drag(40, 30).code == 0);
    const UI::Rectangle moved = guest.Frame().bounds;
    CHECK(moved.x == before.x + 40);
    CHECK(moved.y == before.y + 30);

    CHECK(guest.Run({"click", "--double", std::to_string(x + 40), std::to_string(y + 30)}).code ==
          0);
    REQUIRE(guest.scene.WaitIdle());
    CHECK(guest.Frame().bounds.width == Width);

    CHECK((guest.Frame().states & UI::Mask(UI::State::Visible)) != 0);
    CHECK(guest.Run({"key", "Super+M"}).code == 0);
    REQUIRE(guest.scene.WaitIdle());
    CHECK((guest.Frame().states & UI::Mask(UI::State::Visible)) == 0);
    const T::Outcome dump = guest.Run({"dump", "--desktop", "--bounds"});
    CHECK(dump.code == 0);
    CHECK(dump.out.find("Window \"UI Elements\"") != std::string::npos);
}

TEST_CASE("guest: injection says why in its exit", "[harness][guest]")
{
    Guest reader_only(true, D::Session::RoleAssistive);
    const T::Outcome refused = reader_only.Run({"key", "Tab"});
    CHECK(refused.code == 2);
}

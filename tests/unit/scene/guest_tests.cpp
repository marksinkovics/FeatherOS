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
#include <string>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace T = FeatherOS::UITestCore;
namespace UI = FeatherOS::UI;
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

struct Guest
{
    Scene scene{Width, Height};
    std::vector<std::string> log;
    UI::Window* window = nullptr;
    D::Peer& peer;
    D::WireLink link;
    D::AccessReader reader;
    SceneTime time;
    T::GuestBackend backend;

    explicit Guest(bool still = true)
        : peer(scene.LaunchGuest("uitest", D::Session::RoleAssistive)), link(&peer), reader(link),
          time(scene), backend(reader, time)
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

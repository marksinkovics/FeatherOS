#include <catch2/catch_test_macros.hpp>

#include "../ui/render_support.h"

#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_wire.h"
#include "user/desktop/session/control.h"
#include "user/desktop/shell/dialogs.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/art.h"
#include "user/ui/dialog.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;
namespace UI = FeatherOS::UI;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyDown = 108;

class MemorySource final : public Session::FileSource
{
public:
    std::map<std::string, std::string> files;

    bool List(std::vector<std::string>* names, size_t limit) override
    {
        names->clear();
        for (const auto& file : files)
        {
            if (names->size() < limit)
            {
                names->push_back(file.first);
            }
        }
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t limit) override
    {
        const auto found = files.find(name);
        if (found == files.end())
        {
            return false;
        }
        *bytes = found->second.substr(0, limit + 1);
        return true;
    }
};

Wire::ShellApp AppOf(const char* id, uint32_t flags)
{
    Wire::ShellApp app = {};
    app.flags = flags;
    strncpy(app.app_id, id, sizeof(app.app_id) - 1);
    return app;
}

struct Rig
{
    ShellMirror mirror;
    Session::Registry registry;
    UI::OffscreenHost host{{700, 500}};
    UI::Window window{host};
    Driver driver{host, window};
    std::vector<std::string> events;
    std::vector<std::string> log;
    bool can_open = true;
    std::unique_ptr<ShellDialogs> dialogs;

    Rig()
    {
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == FeatherOS::Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
        window.SetReduceMotion(true);
        driver.Settle();
        driver.KeyFocus(true);
        ShellDialogs::Hooks hooks;
        hooks.open = [this]() -> UI::Window*
        {
            events.push_back("open");
            return can_open ? &window : nullptr;
        };
        hooks.close = [this](UI::Window* closed)
        {
            REQUIRE(closed == &window);
            events.push_back("close");
        };
        hooks.end_session = [this](uint32_t kind) { events.push_back("end " + std::to_string(kind)); };
        hooks.force_quit = [this](uint32_t app) { events.push_back("force " + std::to_string(app)); };
        hooks.empty_trash = [this] { events.push_back("empty trash"); };
        hooks.say = [this](const std::string& line) { log.push_back(line); };
        dialogs = std::make_unique<ShellDialogs>(mirror, registry, std::move(hooks));
    }

    UI::DialogBox& Box()
    {
        UI::DialogBox* box = window.OpenDialog();
        REQUIRE(box != nullptr);
        return *box;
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
};

} // namespace

TEST_CASE("shell dialogs: a confirmation names what it ends and starts on Cancel", "[dialogs]")
{
    for (const uint32_t kind : {Session::EndRestart, Session::EndShutDown, Session::EndLogOut})
    {
        Rig rig;
        REQUIRE(rig.dialogs->Confirm(kind));
        rig.driver.Settle();
        REQUIRE(rig.dialogs->Open());
        UI::DialogBox& box = rig.Box();
        REQUIRE(box.ButtonCount() == 2);
        CHECK(box.ButtonAt(0).Text() == "Cancel");
        CHECK(box.ButtonAt(1).Kind() == UI::ButtonKind::Destructive);
        CHECK(&box.DefaultButton() == &box.ButtonAt(0));
        CHECK(rig.window.Focus() == &box.ButtonAt(0));
        const std::string title = box.Title();
        CHECK(title == (kind == Session::EndRestart    ? "Restart FeatherOS?"
                        : kind == Session::EndShutDown ? "Shut down FeatherOS?"
                                                       : "Log out?"));
    }
}

TEST_CASE("shell dialogs: Cancel and Escape end nothing and close the layer", "[dialogs]")
{
    {
        Rig rig;
        REQUIRE(rig.dialogs->Confirm(Session::EndShutDown));
        rig.driver.Settle();
        rig.driver.Tap(KeyEnter);
        CHECK_FALSE(rig.dialogs->Open());
        CHECK_FALSE(rig.window.DialogOpen());
        CHECK(rig.events == std::vector<std::string>{"open", "close"});
        CHECK(rig.Logged("dialog cancel shutdown"));
    }
    {
        Rig rig;
        REQUIRE(rig.dialogs->Confirm(Session::EndRestart));
        rig.driver.Settle();
        rig.driver.Tap(KeyEscape);
        CHECK_FALSE(rig.dialogs->Open());
        CHECK(rig.events == std::vector<std::string>{"open", "close"});
    }
}

TEST_CASE("shell dialogs: after a refusal the question also offers to end anyway", "[dialogs]")
{
    Rig rig;
    rig.mirror.apps[7] = {};
    rig.dialogs->SetRefuser(7);
    REQUIRE(rig.dialogs->Confirm(Session::EndShutDown));
    rig.driver.Settle();
    CHECK(rig.window.DialogOpen());
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.dialogs->Open());
}

TEST_CASE("shell dialogs: confirming closes the layer, then ends the session", "[dialogs]")
{
    for (const uint32_t kind : {Session::EndRestart, Session::EndShutDown, Session::EndLogOut})
    {
        Rig rig;
        REQUIRE(rig.dialogs->Confirm(kind));
        rig.driver.Settle();
        rig.driver.Tap(KeyTab);
        REQUIRE(rig.window.Focus() == &rig.Box().ButtonAt(1));
        rig.driver.Tap(KeyEnter);
        CHECK_FALSE(rig.dialogs->Open());
        CHECK(rig.events ==
              std::vector<std::string>{"open", "close", "end " + std::to_string(kind)});
    }
}

TEST_CASE("shell dialogs: one at a time, and none without a layer", "[dialogs]")
{
    Rig rig;
    rig.can_open = false;
    CHECK_FALSE(rig.dialogs->Confirm(Session::EndShutDown));
    CHECK_FALSE(rig.dialogs->Open());
    rig.can_open = true;
    CHECK_FALSE(rig.dialogs->Confirm(0));
    CHECK_FALSE(rig.dialogs->Confirm(99));
    REQUIRE(rig.dialogs->About());
    CHECK_FALSE(rig.dialogs->Confirm(Session::EndShutDown));
    CHECK_FALSE(rig.dialogs->ForceQuitList());
    CHECK_FALSE(rig.dialogs->About());
    CHECK(std::count(rig.events.begin(), rig.events.end(), "open") == 2);
}

TEST_CASE("shell dialogs: About is an alert that only OK closes", "[dialogs]")
{
    Rig rig;
    REQUIRE(rig.dialogs->About());
    rig.driver.Settle();
    UI::DialogBox& box = rig.Box();
    CHECK(box.IsAlert());
    CHECK(box.Title() == "About FeatherOS");
    REQUIRE(box.ButtonCount() == 1);
    CHECK(box.ButtonAt(0).Text() == "OK");
    rig.driver.Tap(KeyEscape);
    CHECK(rig.dialogs->Open());
    rig.driver.Tap(KeyEnter);
    CHECK_FALSE(rig.dialogs->Open());
    CHECK(rig.events == std::vector<std::string>{"open", "close"});
}

TEST_CASE("shell dialogs: the Force Quit list names the apps and marks the silent ones", "[dialogs]")
{
    MemorySource source;
    source.files["term.app"] = "name=Terminal\ncommand=/system/term\n";
    Session::Registry registry;
    registry.Load(source);
    ShellMirror mirror;
    mirror.OnShellApp(9, AppOf("zeta", Wire::ShellAppUnresponsive));
    mirror.OnShellApp(4, AppOf("term", Wire::ShellAppLaunched));
    mirror.OnShellApp(6, AppOf("a\nb", 0));
    const std::vector<ForceQuitEntry> entries = ForceQuitEntries(mirror, registry);
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].name == "Terminal");
    CHECK(entries[0].app == 4);
    CHECK(entries[1].name.find('\n') == std::string::npos);
    CHECK(entries[2].name == "zeta");
    CHECK(entries[2].unresponsive);
    CHECK(ForceQuitRowText(entries[2]) == "zeta (Not Responding)");
    CHECK(ForceQuitRowText(entries[0]) == "Terminal");
}

TEST_CASE("shell dialogs: Force Quit lists the session's services only with a window", "[dialogs]")
{
    Session::Registry registry;
    ShellMirror mirror;
    mirror.OnShellApp(2, AppOf(Session::PortalAppId, Wire::ShellAppLaunched));
    mirror.OnShellApp(3, AppOf(Session::ReaderAppId, Wire::ShellAppLaunched));
    CHECK(ForceQuitEntries(mirror, registry).empty());

    Wire::ShellWindow dialog = {};
    dialog.app = 2;
    mirror.OnShellWindow(7, dialog);
    const std::vector<ForceQuitEntry> entries = ForceQuitEntries(mirror, registry);
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].app == 2);
}

TEST_CASE("shell dialogs: Force Quit works only on an app that does not answer", "[dialogs]")
{
    Rig rig;
    rig.mirror.OnShellApp(3, AppOf("alpha", 0));
    rig.mirror.OnShellApp(5, AppOf("beta", Wire::ShellAppUnresponsive));
    REQUIRE(rig.dialogs->ForceQuitList());
    rig.driver.Settle();
    REQUIRE(rig.dialogs->ForceQuitOpen());
    UI::DialogBox& box = rig.Box();
    UI::PushButton& force = box.ButtonAt(1);
    CHECK(force.Text() == "Force Quit");
    CHECK_FALSE(force.Enabled());

    rig.driver.Tap(KeyDown);
    CHECK_FALSE(force.Enabled());
    rig.driver.Tap(KeyDown);
    CHECK(force.Enabled());
    rig.driver.Tap(KeyDown);
    CHECK(force.Enabled());

    CHECK(force.Perform(0, UI::Action::Press, 0, {}));
    rig.driver.Settle();
    CHECK_FALSE(rig.dialogs->Open());
    CHECK(rig.events == std::vector<std::string>{"open", "close", "force 5"});
}

TEST_CASE("shell dialogs: the Force Quit list follows the apps live", "[dialogs]")
{
    Rig rig;
    rig.mirror.OnShellApp(3, AppOf("alpha", 0));
    rig.mirror.OnShellApp(5, AppOf("beta", 0));
    REQUIRE(rig.dialogs->ForceQuitList());
    rig.driver.Settle();
    UI::PushButton& force = rig.Box().ButtonAt(1);
    rig.driver.Tap(KeyDown);
    rig.driver.Tap(KeyDown);
    CHECK_FALSE(force.Enabled());

    // beta stops answering: the selection stays on it and the button turns on.
    rig.mirror.OnShellApp(5, AppOf("beta", Wire::ShellAppUnresponsive));
    rig.dialogs->Refresh();
    CHECK(force.Enabled());

    // A new app sorts before it and the selection follows beta.
    rig.mirror.OnShellApp(1, AppOf("aaa", 0));
    rig.dialogs->Refresh();
    CHECK(force.Enabled());

    // beta leaves: nothing selected, nothing to force.
    rig.mirror.OnShellAppGone(5);
    rig.dialogs->Refresh();
    CHECK_FALSE(force.Enabled());

    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.dialogs->Open());
    CHECK_FALSE(rig.dialogs->ForceQuitOpen());
    CHECK(rig.events == std::vector<std::string>{"open", "close"});
    rig.dialogs->Refresh();
}

TEST_CASE("shell dialogs: Empty Trash starts on Cancel and empties only when confirmed",
          "[dialogs][trash]")
{
    {
        Rig rig;
        REQUIRE(rig.dialogs->ConfirmEmptyTrash());
        rig.driver.Settle();
        UI::DialogBox& box = rig.Box();
        CHECK(box.Title() == "Empty the Trash?");
        REQUIRE(box.ButtonCount() == 2);
        CHECK(box.ButtonAt(0).Text() == "Cancel");
        CHECK(box.ButtonAt(1).Text() == "Empty Trash");
        CHECK(rig.window.Focus() == &box.ButtonAt(0));
        rig.driver.Tap(KeyEnter);
        CHECK_FALSE(rig.dialogs->Open());
        CHECK(rig.events == std::vector<std::string>{"open", "close"});
    }
    {
        Rig rig;
        REQUIRE(rig.dialogs->ConfirmEmptyTrash());
        rig.driver.Settle();
        rig.driver.Tap(KeyTab);
        rig.driver.Tap(KeyEnter);
        CHECK(rig.events == std::vector<std::string>{"open", "close", "empty trash"});
    }
}

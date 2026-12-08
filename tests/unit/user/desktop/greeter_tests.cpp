#include <catch2/catch_test_macros.hpp>

#include "../ui/render_support.h"
#include "user/desktop/greeter/model.h"
#include "user/desktop/greeter/shake.h"
#include "user/desktop/greeter/view.h"
#include "user/desktop/session/session_wire.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/text_buffer.h"
#include "user/ui/window.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace FeatherOS::Desktop::Greeter;
namespace Session = FeatherOS::Desktop::Session;
namespace UI = FeatherOS::UI;
namespace Wire = FeatherOS::Desktop::Wire;

namespace
{

Session::GreeterPerson MakePerson(uint32_t uid, const char* name, const char* full, uint32_t flags)
{
    Session::GreeterPerson person = {};
    person.uid = uid;
    person.flags = flags;
    strncpy(person.name, name, sizeof(person.name) - 1);
    strncpy(person.full_name, full, sizeof(person.full_name) - 1);
    return person;
}

Session::GreeterShow Show(uint32_t mode, uint32_t flags = 0, uint32_t wait_ms = 0)
{
    Session::GreeterShow show = {};
    show.mode = mode;
    show.flags = flags;
    show.wait_ms = wait_ms;
    return show;
}

Session::GreeterVerdict Verdict(uint32_t serial, uint32_t result, uint32_t wait_ms = 0)
{
    return {serial, result, wait_ms};
}

constexpr uint32_t Admin = Session::PersonAdministrator | Session::PersonHasPassword;

Model Login(uint32_t person_flags = Admin, uint32_t show_flags = 0)
{
    Model model;
    model.AddPerson(MakePerson(1000, "feather", "Feather", person_flags));
    model.Show(Show(Session::GreeterModeLogin, show_flags), 0);
    return model;
}

} // namespace

TEST_CASE("ShakeOffset follows the keyframes", "[greeter]")
{
    CHECK(ShakeOffset(0) == 0);
    CHECK(ShakeOffset(30) == -6);
    CHECK(ShakeOffset(60) == 0);
    CHECK(ShakeOffset(90) == 6);
    CHECK(ShakeOffset(120) == 0);
    CHECK(ShakeOffset(150) == -6);
    CHECK(ShakeOffset(210) == 6);
    CHECK(ShakeOffset(239) <= 1);
    CHECK(ShakeOffset(240) == 0);
    CHECK(ShakeOffset(100000) == 0);
    for (uint32_t ms = 0; ms < 240; ++ms)
    {
        const int32_t step = ShakeOffset(ms + 1) - ShakeOffset(ms);
        CHECK(step >= -2);
        CHECK(step <= 2);
        CHECK(ShakeOffset(ms) >= -6);
        CHECK(ShakeOffset(ms) <= 6);
    }
}

TEST_CASE("the model shows the person and the messages of design 1.6", "[greeter]")
{
    Model model = Login();
    CHECK(model.CurrentScreen() == Screen::Login);
    CHECK(model.DisplayName() == "Feather");
    CHECK(std::string(model.RoleText()) == "Administrator");
    CHECK(std::string(model.ButtonLabel()) == "Sign in");
    CHECK(model.Message() == "Type your password to sign in");
    CHECK_FALSE(model.MessageBad());
    CHECK(model.FieldEnabled());

    Model standard = Login(Session::PersonHasPassword);
    CHECK(std::string(standard.RoleText()) == "Standard");

    Model lock;
    lock.AddPerson(MakePerson(1000, "feather", "", Admin | Session::PersonOfSession));
    lock.Show(Show(Session::GreeterModeLock), 0);
    CHECK(lock.DisplayName() == "feather");
    CHECK(std::string(lock.ButtonLabel()) == "Unlock");
    CHECK(lock.Message() == "Locked");
}

TEST_CASE("a person with no password opens on Enter and has no field", "[greeter]")
{
    Model model = Login(Session::PersonAdministrator);
    CHECK_FALSE(model.FieldEnabled());
    CHECK(model.Message() == "Press Enter to sign in");
    CHECK(model.Press(0, 10) == Submit::Send);
    CHECK(model.Checking());

    Model lock;
    lock.AddPerson(MakePerson(1000, "feather", "", Session::PersonOfSession));
    lock.Show(Show(Session::GreeterModeLock), 0);
    CHECK(lock.Message() == "Press Enter to unlock");
}

TEST_CASE("an empty submit shakes and sends nothing", "[greeter]")
{
    Model model = Login();
    CHECK(model.Press(0, 100) == Submit::Rejected);
    CHECK(model.Message() == "Type your password");
    CHECK(model.MessageBad());
    CHECK(model.Shaking(100));
    CHECK(model.ShakeAt(130) == -6);
    CHECK_FALSE(model.Shaking(340));
    CHECK_FALSE(model.Checking());
    CHECK(model.Press(Session::MaxGreeterPasswordLength + 1, 400) == Submit::Rejected);
    CHECK(model.Press(5, 500) == Submit::Send);
}

TEST_CASE("a check blocks another and Wrong clears the field", "[greeter]")
{
    Model model = Login();
    CHECK(model.Press(5, 0) == Submit::Send);
    const uint32_t serial = model.Serial();
    CHECK(model.FieldReadOnly());
    CHECK_FALSE(model.ButtonEnabled());
    CHECK(model.Press(5, 1) == Submit::None);

    model.Verdict(Verdict(serial + 1, Session::VerdictWrong), 5);
    CHECK(model.Checking());
    model.Verdict(Verdict(serial, Session::VerdictWrong), 10);
    CHECK_FALSE(model.Checking());
    CHECK(model.Message() == "Wrong password");
    CHECK(model.TakeClearField());
    CHECK_FALSE(model.TakeClearField());
    CHECK(model.ShakeAt(40) == -6);
    CHECK(model.ButtonEnabled());
}

TEST_CASE("Wait counts down and holds the button", "[greeter]")
{
    Model model = Login();
    REQUIRE(model.Press(5, 0) == Submit::Send);
    model.Verdict(Verdict(model.Serial(), Session::VerdictWait, 3000), 0);
    CHECK(model.Message() == "Try again in 3 s");
    CHECK_FALSE(model.ButtonEnabled());
    CHECK(model.Press(5, 100) == Submit::None);
    CHECK(model.NextTickMs(0) == 1000);
    CHECK(model.NextTickMs(500) == 500);
    CHECK_FALSE(model.Tick(500));
    CHECK(model.Tick(1000));
    CHECK(model.Message() == "Try again in 2 s");
    CHECK(model.Tick(3000));
    CHECK(model.Message() != "Wrong password");
    CHECK(model.ButtonEnabled());
    CHECK(model.NextTickMs(3000) == -1);
    CHECK(model.Press(5, 3001) == Submit::Send);
}

TEST_CASE("a Show with a wait or unreadable accounts starts in that state", "[greeter]")
{
    Model waiting = Login(Admin, 0);
    waiting.Show(Show(Session::GreeterModeLogin, 0, 2500), 100);
    CHECK(waiting.Message() == "Try again in 3 s");
    CHECK(waiting.Press(5, 200) == Submit::None);

    Model broken = Login(Admin, Session::ShowAccountsUnreadable);
    CHECK(broken.Message() == "The accounts cannot be read. Restart with recovery.");
    CHECK_FALSE(broken.FieldEnabled());
    CHECK_FALSE(broken.ButtonEnabled());
    CHECK(broken.Press(5, 0) == Submit::None);
}

TEST_CASE("animations off turn the shake off", "[greeter]")
{
    Model model = Login(Admin, Session::ShowNoAnimations);
    CHECK(model.Press(0, 0) == Submit::Rejected);
    CHECK_FALSE(model.Shaking(10));
    CHECK(model.ShakeAt(30) == 0);
}

TEST_CASE("the ending screen takes no input and names its line", "[greeter]")
{
    Model model;
    model.AddPerson(MakePerson(1000, "feather", "", Admin));
    Session::GreeterShow show = Show(Session::GreeterModeEnding);
    show.kind = 3;
    model.Show(show, 0);
    CHECK(model.CurrentScreen() == Screen::Ending);
    CHECK(std::string(model.EndingText()) == "Shutting down");
    CHECK(model.Press(5, 0) == Submit::None);
    show.kind = 2;
    model.Show(show, 0);
    CHECK(std::string(model.EndingText()) == "Restarting");
    show.kind = 1;
    model.Show(show, 0);
    CHECK(std::string(model.EndingText()) == "Logging out");
}

TEST_CASE("the power dialogs say what 1.6 says", "[greeter]")
{
    PowerDialog restart = PowerDialogFor(2, false);
    CHECK(restart.title == "Restart FeatherOS?");
    CHECK(restart.body == "Disks are synced, then the computer restarts.");
    CHECK(restart.action == "Restart");
    PowerDialog off = PowerDialogFor(3, false);
    CHECK(off.title == "Shut down?");
    CHECK(off.body == "Disks are synced, then the computer turns off.");
    CHECK(off.action == "Shut Down");
    CHECK(PowerDialogFor(3, true).body ==
          "feather is logged in. Programs that are open will be closed.");
}

TEST_CASE("a TextBuffer wipe overwrites the bytes in place", "[greeter]")
{
    UI::TextBuffer buffer(256);
    buffer.ReserveLimit();
    REQUIRE(buffer.SetText("hunter2-secret"));
    const char* where = buffer.Text().data();
    buffer.Wipe();
    CHECK(buffer.Text().empty());
    CHECK(buffer.Caret() == 0);
    CHECK(buffer.Text().data() == where);
    for (size_t index = 0; index < 14; ++index)
    {
        CHECK(where[index] == 0);
    }
}

TEST_CASE("a protected TextField keeps its text in one place and Wipe clears it", "[greeter]")
{
    UITest::UseSystemFonts();
    UI::OffscreenHost host({200, 60});
    UI::Window window(host);
    window.SetTextSource(&UI::KeyToCodePoint);
    UI::TextField field(window);
    field.SetProtected(true);
    REQUIRE(field.SetText("abcdefgh"));
    const char* where = field.Text().data();
    for (const char* c = "ijklmnopqrstuvwxyz0123456789"; *c != 0; ++c)
    {
        field.OnText(static_cast<char32_t>(*c));
    }
    CHECK(field.Text().data() == where);
    const size_t size = field.Text().size();
    field.Wipe();
    CHECK(field.Text().empty());
    for (size_t index = 0; index < size; ++index)
    {
        CHECK(where[index] == 0);
    }
}

namespace
{

Model LoginModel(uint32_t show_flags = 0)
{
    Model model;
    model.AddPerson(MakePerson(1000, "feather", "Feather", Session::PersonAdministrator |
                                                              Session::PersonHasPassword));
    Session::GreeterShow show = {};
    show.mode = Session::GreeterModeLogin;
    show.flags = show_flags;
    model.Show(show, 1000);
    return model;
}

} // namespace

TEST_CASE("a submit takes the password out of the field into the attempt", "[greeter]")
{
    UITest::UseSystemFonts();
    UI::OffscreenHost host({200, 60});
    UI::Window window(host);
    UI::TextField field(window);
    field.SetProtected(true);
    REQUIRE(field.SetText("hunter2-secret"));
    const char* where = field.Text().data();
    Model model = LoginModel();
    Session::GreeterAttempt attempt = {};
    REQUIRE(SubmitField(model, field, 1000, &attempt) == Submit::Send);
    CHECK(attempt.uid == 1000);
    REQUIRE(attempt.length == 14);
    CHECK(memcmp(attempt.password, "hunter2-secret", 14) == 0);
    CHECK(field.Text().empty());
    for (size_t index = 0; index < 14; ++index)
    {
        CHECK(where[index] == 0);
    }
}

TEST_CASE("the card follows the model and the box sits inside the buffer", "[greeter]")
{
    UITest::UseSystemFonts();
    UI::OffscreenHost host({1, 1});
    UI::Window window(host);
    Model model = LoginModel();
    CardView card(window, model, CardBoxWidth(1024), {});
    CHECK(card.Field().Enabled());
    CHECK(card.FieldLength() == 0);
    CHECK(card.Button().Enabled());
    const UI::Size buffer = card.BufferSize();
    const UI::Rectangle box = card.Box();
    CHECK(box.width == CardBoxWidth(1024));
    CHECK(box.x + box.width <= buffer.width);
    CHECK(box.y + box.height <= buffer.height);
    CHECK(box.x > 0);

    REQUIRE(model.Press(3, 2000) == Submit::Send);
    Session::GreeterVerdict verdict = {};
    verdict.serial = model.Serial();
    verdict.result = Session::VerdictWait;
    verdict.wait_ms = 5000;
    model.Verdict(verdict, 2100);
    card.Sync(2100);
    CHECK_FALSE(card.Button().Enabled());
}

TEST_CASE("the lock layers are placed as one centred group, and the shake moves only the card",
          "[greeter]")
{
    const UI::Size buffer{340, 330};
    const LayerPlan card = CardPlan(1024, 768, 90, buffer, 0);
    const LayerPlan shaken = CardPlan(1024, 768, 90, buffer, -6);
    const LayerPlan clock = ClockPlan(1024, 768, 90, buffer);
    CHECK(shaken.placement.margin[0] == card.placement.margin[0] - 6);
    CHECK(shaken.placement.margin[1] == card.placement.margin[1]);
    CHECK(shaken.size.width == card.size.width);
    CHECK(card.placement.layer == Wire::LayerLock);
    CHECK(card.placement.keyboard == Wire::KeyboardWhileMapped);
    CHECK((clock.placement.flags & Wire::LayerNoInput) != 0);
    CHECK(clock.placement.keyboard == Wire::KeyboardNever);
    CHECK(card.placement.margin[1] - (clock.placement.margin[1] + clock.size.height) == ClockGap);
    const UI::Insets insets = CardView::ShadowInsets();
    const int32_t group_top = clock.placement.margin[1];
    const int32_t group_bottom = card.placement.margin[1] + buffer.height - insets.top - insets.bottom;
    CHECK(group_top + (768 - group_bottom) >= 0);
    CHECK(std::abs(group_top - (768 - group_bottom)) <= 1);
}

TEST_CASE("at 200% the card and the lock layers are twice their size", "[greeter][session]")
{
    UITest::UseSystemFonts();
    UI::OffscreenHost host({1, 1});
    host.SetScale(2000);
    UI::Window window(host);
    Model model = LoginModel();
    CardView card(window, model, CardBoxWidth(1920, 2000), {});
    card.SetDetachedScale(2000);
    CHECK(CardBoxWidth(1920, 2000) == 2 * CardWidth);
    CHECK(card.Box().width == 2 * CardWidth);
    CHECK(card.Box().x == CardView::ShadowInsets(2000).left);
    const LayerPlan foot = FootPlan(1920, 2000);
    CHECK(foot.placement.margin[3] == 2 * FootMarginBottom);
    CHECK(foot.size.height == 2 * FootButtonHeight);
    const LayerPlan plan = CardPlan(1920, 1080, 180, card.BufferSize(), -6, 2000);
    const LayerPlan still = CardPlan(1920, 1080, 180, card.BufferSize(), 0, 2000);
    CHECK(plan.placement.margin[0] == still.placement.margin[0] - 12);
    CHECK(EndingPlan(1920, 32, 2000).size.width == 2 * EndingWidth);
}

TEST_CASE("the foot and the ending layers take the place the design names", "[greeter]")
{
    const LayerPlan foot = FootPlan(1024);
    CHECK(foot.placement.edges == (Wire::EdgeLeft | Wire::EdgeRight | Wire::EdgeBottom));
    CHECK(foot.placement.margin[3] == FootMarginBottom);
    CHECK(foot.size.width == 1024 - 2 * FootMarginX);
    const LayerPlan ending = EndingPlan(1024, 24);
    CHECK((ending.placement.flags & Wire::LayerNoInput) != 0);
    CHECK(ending.placement.keyboard == Wire::KeyboardNever);
    const LayerPlan dialog = DialogPlan(1024, 768, {400, 300}, 90);
    CHECK(dialog.size.width == 1024);
    CHECK(dialog.placement.edges == 15);
    CHECK(dialog.placement.keyboard == Wire::KeyboardWhileMapped);
}

TEST_CASE("two buffers of every lock layer fit the Lock role's bytes with a dialog open",
          "[greeter][scale]")
{
    UITest::UseSystemFonts();
    struct Case
    {
        int32_t width;
        int32_t height;
        int32_t scale;
        bool scrimmed;
    };
    for (const Case& output : {Case{1024, 768, 1000, true}, Case{1920, 1080, 1000, false},
                               Case{1920, 1080, 2000, false}, Case{1920, 1200, 2000, false},
                               Case{2560, 1600, 2000, false}})
    {
        INFO(output.width << "x" << output.height << " at " << output.scale);
        UI::OffscreenHost host({1, 1});
        host.SetScale(output.scale);
        UI::Window window(host);
        Model model = LoginModel();
        CardView card(window, model, CardBoxWidth(output.width, output.scale), {});
        card.SetDetachedScale(output.scale);
        ClockView clock;
        clock.SetDetachedScale(output.scale);
        const UI::Size buffer = card.BufferSize();
        const int32_t clock_height = clock.BoxHeight();
        const LayerPlan dialog =
            DialogPlan(output.width, output.height, buffer, clock_height, output.scale);
        CHECK((dialog.placement.edges == 15) == output.scrimmed);
        int64_t bytes = 0;
        for (const UI::Size size :
             {dialog.size, buffer,
              ClockPlan(output.width, output.height, clock_height, buffer, output.scale).size,
              FootPlan(output.width, output.scale).size})
        {
            bytes += int64_t{4} * size.width * size.height;
        }
        CHECK(2 * bytes <= int64_t{Wire::MaxLockMappedBytes});
    }
}

TEST_CASE("the power dialog and its shadow fit the small dialog layer, with no scrim",
          "[greeter][scale]")
{
    UITest::UseSystemFonts();
    for (const int32_t scale : {1000, 2000})
    {
        for (const uint32_t kind : {Session::EndRestart, Session::EndShutDown})
        {
            const UI::Size size{UI::ScalePx(DialogLayerWidth, scale),
                                UI::ScalePx(DialogLayerHeight, scale)};
            UI::OffscreenHost host(size, FeatherOS::Graphics::PixelFormat::PremultipliedArgb);
            host.SetScale(scale);
            UI::Window window(host);
            window.SetReduceMotion(true);
            window.GetRoot().SetTransparent(true);
            window.SetDialogScrim(false);
            const PowerDialog words = PowerDialogFor(kind, true);
            window.ShowDialog(words.title, words.body,
                              {{"Cancel", UI::ButtonKind::Default, {}},
                               {words.action, UI::ButtonKind::Destructive, {}}},
                              {});
            for (int round = 0; round < 4; ++round)
            {
                window.Frame(0);
            }
            const auto& pixels = host.WindowPixels();
            CHECK((pixels.PixelAt(size.width / 2, size.height / 2) >> 24) == 0xff);
            uint32_t edge = 0;
            for (int32_t x = 0; x < size.width; ++x)
            {
                edge |= (pixels.PixelAt(x, 0) | pixels.PixelAt(x, size.height - 1)) >> 24;
            }
            for (int32_t y = 0; y < size.height; ++y)
            {
                edge |= (pixels.PixelAt(0, y) | pixels.PixelAt(size.width - 1, y)) >> 24;
            }
            INFO("scale " << scale << " kind " << kind);
            CHECK(edge == 0);
        }
    }
}

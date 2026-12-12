#include <catch2/catch_test_macros.hpp>

#include "user/apps/settings/admin.h"
#include "user/apps/settings/admin_dialog.h"
#include "user/ui/art.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/dialog.h"
#include "user/ui/keymap.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"
#include "user/ui/tokens.h"

#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using FeatherOS::Desktop::Session::PasswordFeed;
using namespace FeatherOS::SettingsApp;
using UITest::Driver;

namespace
{

constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeyEscape = 1;
constexpr uint16_t KeyTab = 15;

ssize_t Take(void* context, const void* bytes, size_t length)
{
    static_cast<std::string*>(context)->append(static_cast<const char*>(bytes), length);
    return static_cast<ssize_t>(length);
}

bool Zero(const PasswordFeed& feed)
{
    const unsigned char* raw = reinterpret_cast<const unsigned char*>(&feed);
    return std::all_of(raw, raw + sizeof(feed), [](unsigned char byte) { return byte == 0; });
}

uint32_t Next(uint32_t* state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

std::string Hostile(uint32_t* state)
{
    static const char Alphabet[] = "ab09-_. ;|&$`'\"\\/\n\r\t:#*?<>=,@%^()[]{}~!";
    std::string text;
    const uint32_t length = Next(state) % 40;
    for (uint32_t index = 0; index < length; ++index)
    {
        const uint32_t pick = Next(state);
        text.push_back(pick % 7 == 0 ? static_cast<char>(Next(state) % 256)
                                     : Alphabet[pick % (sizeof(Alphabet) - 1)]);
    }
    return text;
}

bool ServiceShape(const std::string& value)
{
    if (value.empty() || value.size() > 31 || !isalnum(static_cast<unsigned char>(value[0])))
    {
        return false;
    }
    return std::all_of(value.begin(), value.end(),
                       [](char c)
                       { return isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-'; });
}

bool NameShape(const std::string& value)
{
    if (value.empty() || value.size() > 31 || value == "off" ||
        !(value[0] == '_' || (value[0] >= 'a' && value[0] <= 'z')))
    {
        return false;
    }
    return std::all_of(value.begin(), value.end(),
                       [](char c)
                       {
                           return c == '_' || c == '-' || (c >= 'a' && c <= 'z') ||
                                  (c >= '0' && c <= '9');
                       });
}

bool AddressShape(const std::string& value)
{
    return !value.empty() && std::all_of(value.begin(), value.end(),
                                         [](char c)
                                         {
                                             return (c >= '0' && c <= '9') || c == '.' || c == ':' ||
                                                    (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                                         });
}

class FakeRunner final : public AdminRunner
{
public:
    bool Start(const std::vector<std::string>& command, PasswordFeed& feed) override
    {
        ++started;
        argv = command;
        seen = &feed;
        if (refuse)
        {
            return false;
        }
        if (send)
        {
            feed.Send(Take, &sent);
        }
        return true;
    }

    bool Finished(int* out_status, std::string* out_output) override
    {
        if (!finish)
        {
            return false;
        }
        *out_status = status;
        *out_output = output;
        return true;
    }

    void Cancel() override
    {
        ++cancelled;
    }

    std::vector<std::string> argv;
    std::string sent;
    PasswordFeed* seen = nullptr;
    int started = 0;
    int cancelled = 0;
    bool refuse = false;
    bool send = true;
    bool finish = false;
    int status = 0;
    std::string output;
};

template <typename T>
T* Find(UI::Widget* widget)
{
    if (auto* found = dynamic_cast<T*>(widget))
    {
        return found;
    }
    for (size_t index = 0; index < widget->ChildCount(); ++index)
    {
        if (T* found = Find<T>(widget->ChildAt(index)))
        {
            return found;
        }
    }
    return nullptr;
}

bool HasLabel(UI::Widget* widget, std::string_view text)
{
    if (auto* label = dynamic_cast<UI::Label*>(widget); label != nullptr && label->Text() == text)
    {
        return true;
    }
    for (size_t index = 0; index < widget->ChildCount(); ++index)
    {
        if (HasLabel(widget->ChildAt(index), text))
        {
            return true;
        }
    }
    return false;
}

class Rig
{
public:
    Rig() : host(UI::Size{640, 500}), window(host), driver(host, window), dialog(window, runner)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
        driver.Settle();
        driver.KeyFocus(true);
    }

    bool Ask(AdminAction action, std::string_view value = {})
    {
        const bool asked = dialog.Ask(action, value,
                                      [this](const AdminResult& result)
                                      {
                                          ++answers;
                                          last = result;
                                      });
        driver.Settle();
        return asked;
    }

    UI::TextField* Field()
    {
        UI::DialogBox* box = window.OpenDialog();
        return box == nullptr ? nullptr : Find<UI::TextField>(box);
    }

    void TypeAndEnter(const std::string& text)
    {
        driver.Type(text);
        driver.Tap(KeyEnter);
        driver.Run(100, 50);
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    FakeRunner runner;
    AdminDialog dialog;
    int answers = 0;
    AdminResult last;
};

} // namespace

TEST_CASE("admin T21: each row builds one fixed command and a value only where the row takes one",
          "[admin]")
{
    std::vector<std::string> argv;
    REQUIRE(BuildAdminCommand(AdminAction::StopService, "dhcp", &argv));
    CHECK(argv == std::vector<std::string>{"/system/sudo", "-S", "/system/service", "stop", "dhcp"});
    REQUIRE(BuildAdminCommand(AdminAction::RestartService, "httpd", &argv));
    CHECK(argv.back() == "httpd");
    REQUIRE(BuildAdminCommand(AdminAction::AutologinSet, "anna", &argv));
    CHECK(argv == std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "autologin",
                                           "anna"});
    REQUIRE(BuildAdminCommand(AdminAction::AutologinOff, "", &argv));
    CHECK(argv.back() == "off");
    REQUIRE(BuildAdminCommand(AdminAction::DnsSet, "9.9.9.9", &argv));
    CHECK(argv.back() == "9.9.9.9");
    REQUIRE(BuildAdminCommand(AdminAction::DhcpOff, "", &argv));
    CHECK(argv == std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "dhcp", "off"});
    CHECK_FALSE(BuildAdminCommand(AdminAction::DhcpOn, "x", &argv));
    CHECK_FALSE(BuildAdminCommand(AdminAction::AutologinOff, "anna", &argv));
    CHECK_FALSE(BuildAdminCommand(AdminAction::StopService, "", &argv));
    CHECK_FALSE(BuildAdminCommand(static_cast<AdminAction>(99), "", &argv));
}

TEST_CASE("admin T21: no hostile value reaches a command line unparsed", "[admin]")
{
    struct Case
    {
        AdminAction action;
        bool (*shape)(const std::string&);
    };
    const Case cases[] = {{AdminAction::StartService, ServiceShape},
                          {AdminAction::AutologinSet, NameShape},
                          {AdminAction::DnsSet, AddressShape}};
    uint32_t state = 7;
    size_t accepted = 0;
    for (const Case& entry : cases)
    {
        for (int round = 0; round < 10000; ++round)
        {
            const std::string value = Hostile(&state);
            std::vector<std::string> argv;
            const bool built = BuildAdminCommand(entry.action, value, &argv);
            if (built)
            {
                ++accepted;
                CHECK(entry.shape(value));
                REQUIRE(argv.size() == 5);
                CHECK(argv.back() == value);
            }
        }
    }
    CHECK(accepted < 30000);
    std::vector<std::string> argv;
    for (const char* value : {"dhcp; rm", "-h", "a b", ".x", "dhcp\n", "x\ny", "../x"})
    {
        CHECK_FALSE(BuildAdminCommand(AdminAction::StopService, value, &argv));
    }
    for (const char* value : {"off", "Anna", "anna\nroot", "-u", "", "anna "})
    {
        CHECK_FALSE(BuildAdminCommand(AdminAction::AutologinSet, value, &argv));
    }
    for (const char* value : {"1.1.1.1 ", "1.1.1.1\n", "1.1.1.1#53", "1.1", "::g", "-1.1.1.1", ""})
    {
        CHECK_FALSE(BuildAdminCommand(AdminAction::DnsSet, value, &argv));
    }
    for (const char* value : {"1.1.1.1", "::1", "2001:db8::53", "fe80::1"})
    {
        CHECK(BuildAdminCommand(AdminAction::DnsSet, value, &argv));
    }
    CHECK_FALSE(BuildAdminCommand(AdminAction::StopService, std::string_view("a\0b", 3), &argv));
}

TEST_CASE("admin T21: the meaning, a root note and what a failure says", "[admin]")
{
    CHECK(AdminMeaning(AdminAction::StopService, "httpd") == "Stop the service httpd");
    CHECK(AdminMeaning(AdminAction::StopService, "a b") == "Stop a service");
    CHECK(AdminMeaning(AdminAction::DhcpOff, "").find("DHCP") != std::string::npos);

    const std::string mounts =
        "root / ext2 rw 0 0\ndevfs /dev devfs rw 0 0\nusb /mnt/usb fat16 ro 0 0\n";
    CHECK(RootKindOf(mounts) == RootKind::Writable);
    CHECK(RootKindOf("root / tmpfs rw 0 0\n") == RootKind::Ram);
    CHECK(RootKindOf("disk0 / ext2 ro,noatime 0 0\n") == RootKind::ReadOnly);
    CHECK(RootKindOf("") == RootKind::Writable);
    CHECK(AdminAvailabilityOf(AdminAction::DnsSet, RootKind::ReadOnly).allowed == false);
    CHECK_FALSE(AdminAvailabilityOf(AdminAction::DnsSet, RootKind::ReadOnly).note.empty());
    CHECK(AdminAvailabilityOf(AdminAction::DnsSet, RootKind::Ram).allowed);
    CHECK_FALSE(AdminAvailabilityOf(AdminAction::DnsSet, RootKind::Ram).note.empty());
    CHECK(AdminAvailabilityOf(AdminAction::StopService, RootKind::ReadOnly).allowed);
    CHECK(AdminAvailabilityOf(AdminAction::StopService, RootKind::Ram).note.empty());

    CHECK(AdminConclude(0, "anything").ok);
    CHECK(AdminConclude(1, "\n  sudo: wrong password \nmore\n").line == "sudo: wrong password");
    CHECK(AdminConclude(1, "a\x1b[31mb\tc\n").line == "a[31mbc");
    CHECK(AdminConclude(1, std::string(500, 'x')).line.size() == AdminLineLimit);
    CHECK(AdminConclude(1, "").line == "The command failed.");
    CHECK(AdminConclude(-1, "").line == "The command did not finish.");
    CHECK_FALSE(AdminConclude(-1, "").ok);
}

TEST_CASE("admin T21: the dialog takes the password into the feed, wipes the field and runs the row",
          "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(AdminAction::StopService, "httpd"));
    UI::DialogBox* box = rig.window.OpenDialog();
    REQUIRE(box != nullptr);
    CHECK(box->Title() == "Administrator");
    CHECK(box->ButtonCount() == 2);
    UI::TextField* field = rig.Field();
    REQUIRE(field != nullptr);
    CHECK(field->Protected());
    CHECK(rig.window.Focus() == field);
    CHECK(Find<UI::Label>(box) != nullptr);
    CHECK(rig.dialog.Busy());
    CHECK_FALSE(rig.Ask(AdminAction::StopService, "dhcp"));

    rig.driver.Type("hunter2");
    CHECK(field->Text() == "hunter2");
    // The guard moves the text into the feed and wipes the field before the dialog goes.
    REQUIRE(box->Allowed(1));
    CHECK(field->Text().empty());
    CHECK(field->Buffer().Text().empty());
    CHECK(rig.runner.started == 0);
    rig.driver.Tap(KeyEscape);
    CHECK(rig.runner.started == 0);
    CHECK_FALSE(rig.dialog.Busy());
}

TEST_CASE("admin T21: Enter runs the command, the password only on the pipe and then forgotten",
          "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(AdminAction::StopService, "httpd"));
    rig.TypeAndEnter("hunter2");
    CHECK_FALSE(rig.window.DialogOpen());
    REQUIRE(rig.runner.started == 1);
    CHECK(rig.runner.sent == "hunter2\n");
    for (const std::string& argument : rig.runner.argv)
    {
        CHECK(argument.find("hunter2") == std::string::npos);
    }
    REQUIRE(rig.runner.seen != nullptr);
    CHECK(Zero(*rig.runner.seen));
    CHECK(rig.dialog.Busy());
    CHECK(rig.answers == 0);

    rig.runner.finish = true;
    rig.driver.Run(200, 50);
    CHECK(rig.answers == 1);
    CHECK(rig.last.ok);
    CHECK_FALSE(rig.dialog.Busy());
    CHECK_FALSE(rig.window.DialogOpen());
}

TEST_CASE("admin T21: a runner that does not send still leaves the feed wiped", "[admin][ui]")
{
    Rig rig;
    rig.runner.send = false;
    rig.runner.finish = true;
    REQUIRE(rig.Ask(AdminAction::DhcpOn));
    rig.TypeAndEnter("secret");
    REQUIRE(rig.runner.seen != nullptr);
    CHECK(rig.runner.sent.empty());
    CHECK(Zero(*rig.runner.seen));

    Rig refused;
    refused.runner.refuse = true;
    REQUIRE(refused.Ask(AdminAction::DhcpOn));
    refused.TypeAndEnter("secret");
    REQUIRE(refused.runner.seen != nullptr);
    CHECK(Zero(*refused.runner.seen));
    REQUIRE(refused.window.DialogOpen());
    CHECK(refused.window.OpenDialog()->Title() == "Not changed");
}

TEST_CASE("admin T21: a wrong password says Not changed and Try Again asks once more",
          "[admin][ui]")
{
    Rig rig;
    rig.runner.finish = true;
    rig.runner.status = 1;
    rig.runner.output = "sudo: wrong password\n";
    REQUIRE(rig.Ask(AdminAction::AutologinSet, "anna"));
    rig.TypeAndEnter("nope");
    REQUIRE(rig.window.DialogOpen());
    UI::DialogBox* alert = rig.window.OpenDialog();
    CHECK(alert->Title() == "Not changed");
    CHECK(HasLabel(alert, "sudo: wrong password"));
    CHECK(rig.answers == 0);
    CHECK(alert->ButtonAt(0).Text() == "Try Again");

    rig.driver.Tap(KeyEnter);
    rig.driver.Run(100, 50);
    REQUIRE(rig.window.DialogOpen());
    CHECK(rig.window.OpenDialog()->Title() == "Administrator");
    CHECK(rig.Field()->Text().empty());
    rig.runner.status = 0;
    rig.TypeAndEnter("right");
    CHECK(rig.runner.started == 2);
    CHECK(rig.runner.sent == "nope\nright\n");
    CHECK(rig.answers == 1);
    CHECK(rig.last.ok);
}

TEST_CASE("admin T21: OK after a failure answers with it", "[admin][ui]")
{
    Rig rig;
    rig.runner.finish = true;
    rig.runner.status = 1;
    rig.runner.output = "service: nosuch: no such service\n";
    REQUIRE(rig.Ask(AdminAction::StartService, "nosuch"));
    rig.TypeAndEnter("pw");
    REQUIRE(rig.window.DialogOpen());
    rig.driver.Tap(KeyTab);
    rig.driver.Tap(KeyEnter);
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.answers == 1);
    CHECK_FALSE(rig.last.ok);
    CHECK(rig.last.line == "service: nosuch: no such service");
    CHECK_FALSE(rig.dialog.Busy());
}

TEST_CASE("admin T21: Cancel and Escape start nothing and answer nothing", "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(AdminAction::DhcpOff));
    rig.driver.Type("abc");
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.runner.started == 0);
    CHECK(rig.answers == 0);
    CHECK_FALSE(rig.dialog.Busy());

    REQUIRE(rig.Ask(AdminAction::DhcpOff));
    rig.window.OpenDialog()->ButtonAt(0).Perform(0, UI::Action::Press, 0, {});
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.runner.started == 0);
    CHECK_FALSE(rig.dialog.Busy());
}

TEST_CASE("admin T21: a password past the bound keeps the dialog and sends nothing", "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(AdminAction::DhcpOn));
    UI::TextField* field = rig.Field();
    REQUIRE(field != nullptr);
    REQUIRE(field->SetText(std::string(PasswordFeed::MaxLineLength + 1, 'x')));
    CHECK_FALSE(rig.window.OpenDialog()->Allowed(1));
    CHECK_FALSE(field->Error().empty());
    rig.driver.Settle();
    CHECK(rig.window.DialogOpen());
    CHECK(rig.runner.started == 0);
    field->Wipe();
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.dialog.Busy());
}

TEST_CASE("admin T21: a refused value opens no dialog, and a running request blocks another",
          "[admin][ui]")
{
    Rig rig;
    CHECK_FALSE(rig.Ask(AdminAction::StopService, "bad name"));
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK_FALSE(rig.dialog.Busy());
    REQUIRE(rig.Ask(AdminAction::DhcpOn));
    rig.TypeAndEnter("pw");
    CHECK(rig.dialog.Busy());
    CHECK_FALSE(rig.Ask(AdminAction::DhcpOff));
}

TEST_CASE("admin T21: destroying the dialog ends a running command and drops the password",
          "[admin][ui]")
{
    Rig rig;
    auto extra = std::make_unique<AdminDialog>(rig.window, rig.runner);
    int answers = 0;
    REQUIRE(extra->Ask(AdminAction::DhcpOn, {}, [&answers](const AdminResult&) { ++answers; }));
    rig.driver.Settle();
    rig.TypeAndEnter("pw");
    REQUIRE(rig.runner.started == 1);
    extra.reset();
    CHECK(rig.runner.cancelled == 1);
    rig.runner.finish = true;
    rig.driver.Run(200, 50);
    CHECK(answers == 0);
}

TEST_CASE("admin T21: the real runner sends the password on a pipe and reads the output back",
          "[admin][runner]")
{
    SystemAdminRunner runner;
    PasswordFeed feed;
    REQUIRE(feed.Add("pw-on-a-pipe"));
    REQUIRE(runner.Start({"/bin/cat"}, feed));
    CHECK(Zero(feed));
    int status = -2;
    std::string output;
    for (int round = 0; round < 500 && !runner.Finished(&status, &output); ++round)
    {
        usleep(10000);
    }
    CHECK(status == 0);
    CHECK(output == "pw-on-a-pipe\n");
}

TEST_CASE("admin T21: the real runner bounds the output, reports a status and a missing program",
          "[admin][runner]")
{
    int status = -2;
    std::string output;
    const auto wait = [&](SystemAdminRunner& runner)
    {
        for (int round = 0; round < 500 && !runner.Finished(&status, &output); ++round)
        {
            usleep(10000);
        }
    };
    {
        SystemAdminRunner runner;
        PasswordFeed feed;
        REQUIRE(feed.Add(""));
        REQUIRE(runner.Start({"/bin/sh", "-c", "yes x | head -c 5000"}, feed));
        wait(runner);
        CHECK(status == 0);
        CHECK(output.size() == AdminOutputLimit);
    }
    {
        SystemAdminRunner runner;
        PasswordFeed feed;
        REQUIRE(feed.Add("x"));
        REQUIRE(runner.Start({"/bin/sh", "-c", "echo oops >&2; exit 3"}, feed));
        wait(runner);
        CHECK(status == 3);
        CHECK(output == "oops\n");
    }
    {
        SystemAdminRunner runner;
        PasswordFeed feed;
        REQUIRE(feed.Add("secret"));
        CHECK_FALSE(runner.Start({"/nonexistent/program"}, feed));
        CHECK(Zero(feed));
    }
}

TEST_CASE("admin T21: the real runner ends a command that does not answer in time", "[admin][runner]")
{
    SystemAdminRunner runner(100);
    PasswordFeed feed;
    REQUIRE(feed.Add("x"));
    REQUIRE(runner.Start({"/bin/sleep", "30"}, feed));
    int status = -2;
    std::string output;
    bool done = false;
    for (int round = 0; round < 300 && !done; ++round)
    {
        done = runner.Finished(&status, &output);
        usleep(10000);
    }
    CHECK(done);
    CHECK(status == -1);
    CHECK(output.empty());
}

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "user/admin_actions.h"
#include "user/ui/admin_dialog.h"
#include "user/ui/admin_runner.h"
#include "user/ui/art.h"
#include "user/ui/controls/button.h"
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
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;
using FeatherOS::Desktop::Session::PasswordFeed;
namespace Admin = FeatherOS::User::Admin;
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
    return std::all_of(
        value.begin(), value.end(), [](char c)
        { return isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-'; });
}

bool NameShape(const std::string& value)
{
    if (value.empty() || value.size() > 31 || value == "off" ||
        !(value[0] == '_' || (value[0] >= 'a' && value[0] <= 'z')))
    {
        return false;
    }
    return std::all_of(
        value.begin(), value.end(), [](char c)
        { return c == '_' || c == '-' || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); });
}

bool AddressShape(const std::string& value)
{
    return !value.empty() && std::all_of(value.begin(), value.end(),
                                         [](char c)
                                         {
                                             return (c >= '0' && c <= '9') || c == '.' ||
                                                    c == ':' || (c >= 'a' && c <= 'f') ||
                                                    (c >= 'A' && c <= 'F');
                                         });
}

class FakeRunner final : public UI::AdminRunner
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

template <typename T> T* Find(UI::Widget* widget)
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

// The window reads the scale when it is made.
class ScaledHost final : public UI::OffscreenHost
{
public:
    explicit ScaledHost(int32_t scale) : UI::OffscreenHost({640 * scale / 1000, 500 * scale / 1000})
    {
        SetScale(scale);
    }
};

class Rig
{
public:
    explicit Rig(int32_t scale = 1000)
        : host(scale), window(host), driver(host, window), dialog(window, runner)
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetReduceMotion(true);
        window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
        driver.Settle();
        driver.KeyFocus(true);
    }

    bool Ask(Admin::Action action, std::string_view value = {})
    {
        const bool asked = dialog.Ask(action, value,
                                      [this](const UI::AdminResult& result)
                                      {
                                          ++answers;
                                          last = result;
                                      });
        driver.Settle();
        return asked;
    }

    // Current, new and new again of the Change Password form, in that order.
    std::vector<UI::TextField*> Fields()
    {
        std::vector<UI::TextField*> fields;
        if (UI::DialogBox* box = window.OpenDialog(); box != nullptr)
        {
            Collect(box, &fields);
        }
        return fields;
    }

    static void Collect(UI::Widget* widget, std::vector<UI::TextField*>* fields)
    {
        if (auto* field = dynamic_cast<UI::TextField*>(widget))
        {
            fields->push_back(field);
        }
        for (size_t index = 0; index < widget->ChildCount(); ++index)
        {
            Collect(widget->ChildAt(index), fields);
        }
    }

    void Press(size_t button)
    {
        REQUIRE(window.OpenDialog() != nullptr);
        window.OpenDialog()->ButtonAt(button).Perform(0, UI::Action::Press, 0, {});
        driver.Run(100, 50);
    }

    void Fill(const std::string& current, const std::string& fresh, const std::string& again)
    {
        const std::vector<UI::TextField*> fields = Fields();
        REQUIRE(fields.size() == 3);
        fields[0]->SetText(current);
        fields[1]->SetText(fresh);
        fields[2]->SetText(again);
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

    ScaledHost host;
    UI::Window window;
    Driver driver;
    FakeRunner runner;
    UI::AdminDialog dialog;
    int answers = 0;
    UI::AdminResult last;
};

} // namespace

TEST_CASE("admin T21: each row builds one fixed command and a value only where the row takes one",
          "[admin]")
{
    std::vector<std::string> argv;
    REQUIRE(Admin::BuildCommand(Admin::Action::StopService, "dhcp", &argv));
    CHECK(argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/service", "stop", "dhcp"});
    REQUIRE(Admin::BuildCommand(Admin::Action::RestartService, "httpd", &argv));
    CHECK(argv.back() == "httpd");
    REQUIRE(Admin::BuildCommand(Admin::Action::AutologinSet, "anna", &argv));
    CHECK(argv ==
          std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "autologin", "anna"});
    REQUIRE(Admin::BuildCommand(Admin::Action::AutologinOff, "", &argv));
    CHECK(argv.back() == "off");
    REQUIRE(Admin::BuildCommand(Admin::Action::DnsSet, "9.9.9.9", &argv));
    CHECK(argv.back() == "9.9.9.9");
    REQUIRE(Admin::BuildCommand(Admin::Action::DnsAutomatic, "", &argv));
    CHECK(argv == std::vector<std::string>{"/system/sudo", "-S", "/system/sysconf", "dns", "auto"});
    CHECK_FALSE(Admin::BuildCommand(Admin::Action::AutologinOff, "anna", &argv));
    CHECK_FALSE(Admin::BuildCommand(Admin::Action::StopService, "", &argv));
    CHECK_FALSE(Admin::BuildCommand(static_cast<Admin::Action>(99), "", &argv));
}

TEST_CASE("admin T2: every row's argv is exact, and only elevated rows run under sudo -S",
          "[admin]")
{
    using Argv = std::vector<std::string>;
    struct Case
    {
        Admin::Action action;
        const char* value;
        Argv expected;
        bool persistent;
    };
    const Argv sudo = {"/system/sudo", "-S"};
    const auto elevated = [&sudo](std::initializer_list<const char*> rest)
    {
        Argv argv = sudo;
        argv.insert(argv.end(), rest.begin(), rest.end());
        return argv;
    };
    const Case cases[] = {
        {Admin::Action::StartService, "dhcp", elevated({"/system/service", "start", "dhcp"}),
         false},
        {Admin::Action::StopService, "dhcp", elevated({"/system/service", "stop", "dhcp"}), false},
        {Admin::Action::RestartService, "dhcp", elevated({"/system/service", "restart", "dhcp"}),
         false},
        {Admin::Action::ServiceOn, "httpd", elevated({"/system/service", "on", "httpd"}), true},
        {Admin::Action::ServiceOff, "ntp", elevated({"/system/service", "off", "ntp"}), true},
        {Admin::Action::AutologinSet, "anna", elevated({"/system/sysconf", "autologin", "anna"}),
         true},
        {Admin::Action::AutologinOff, "", elevated({"/system/sysconf", "autologin", "off"}), true},
        {Admin::Action::DnsSet, "192.0.2.53", elevated({"/system/sysconf", "dns", "192.0.2.53"}),
         true},
        {Admin::Action::DnsAutomatic, "", elevated({"/system/sysconf", "dns", "auto"}), true},
        {Admin::Action::ChangePassword, "", {"/system/passwd", "-S"}, true},
        {Admin::Action::EjectDisk, "sda", elevated({"/system/eject", "sda"}), false},
        {Admin::Action::ZoneSet, "Europe/Berlin",
         elevated({"/system/timezone", "Europe/Berlin"}), true},
        {Admin::Action::ScaleSet, "125", elevated({"/system/sysconf", "scale", "125"}), true},
    };
    static_assert(sizeof(cases) / sizeof(cases[0]) == Admin::ActionCount);
    for (const Case& entry : cases)
    {
        Argv argv = {"stale"};
        REQUIRE(Admin::BuildCommand(entry.action, entry.value, &argv));
        CHECK(argv == entry.expected);
        CHECK(Admin::RowOf(entry.action).action == entry.action);
        CHECK(Admin::RowOf(entry.action).persistent == entry.persistent);
        CHECK(Admin::RowOf(entry.action).elevated ==
              (entry.action != Admin::Action::ChangePassword));
        CHECK_FALSE(Admin::Meaning(entry.action, entry.value).empty());
        if (Admin::RowOf(entry.action).value == Admin::ValueKind::None)
        {
            CHECK_FALSE(Admin::BuildCommand(entry.action, "x", &argv));
        }
        else
        {
            CHECK_FALSE(Admin::BuildCommand(entry.action, "", &argv));
        }
    }
    Argv argv;
    for (const char* value : {"dhcp; rm", "-h", "a b", ".x", "x\ny", "../x", ""})
    {
        CHECK_FALSE(Admin::BuildCommand(Admin::Action::ServiceOn, value, &argv));
        CHECK_FALSE(Admin::BuildCommand(Admin::Action::ServiceOff, value, &argv));
    }
    CHECK_FALSE(Admin::BuildCommand(Admin::Action::ChangePassword, "-S", &argv));
    for (const char* disk : {"", "-f", "/dev/sda", "sda;reboot", "../sda", "SDA"})
    {
        CHECK_FALSE(Admin::BuildCommand(Admin::Action::EjectDisk, disk, &argv));
    }
    for (const char* zone : {"", "list", "--help", "/etc/passwd", "../UTC", "UTC;reboot", "a b"})
    {
        CHECK_FALSE(Admin::BuildCommand(Admin::Action::ZoneSet, zone, &argv));
    }
}

TEST_CASE("admin T21: no hostile value reaches a command line unparsed", "[admin]")
{
    struct Case
    {
        Admin::Action action;
        bool (*shape)(const std::string&);
    };
    const Case cases[] = {{Admin::Action::StartService, ServiceShape},
                          {Admin::Action::ServiceOn, ServiceShape},
                          {Admin::Action::ServiceOff, ServiceShape},
                          {Admin::Action::AutologinSet, NameShape},
                          {Admin::Action::DnsSet, AddressShape}};
    uint32_t state = 7;
    size_t accepted = 0;
    for (const Case& entry : cases)
    {
        for (int round = 0; round < 10000; ++round)
        {
            const std::string value = Hostile(&state);
            std::vector<std::string> argv;
            const bool built = Admin::BuildCommand(entry.action, value, &argv);
            if (built)
            {
                ++accepted;
                CHECK(entry.shape(value));
                REQUIRE(argv.size() == 5);
                CHECK(argv.back() == value);
            }
        }
    }
    CHECK(accepted < 50000);
    std::vector<std::string> argv;
    for (const char* value : {"dhcp; rm", "-h", "a b", ".x", "dhcp\n", "x\ny", "../x"})
    {
        CHECK_FALSE(Admin::BuildCommand(Admin::Action::StopService, value, &argv));
    }
    for (const char* value : {"off", "Anna", "anna\nroot", "-u", "", "anna "})
    {
        CHECK_FALSE(Admin::BuildCommand(Admin::Action::AutologinSet, value, &argv));
    }
    for (const char* value : {"1.1.1.1 ", "1.1.1.1\n", "1.1.1.1#53", "1.1", "::g", "-1.1.1.1", ""})
    {
        CHECK_FALSE(Admin::BuildCommand(Admin::Action::DnsSet, value, &argv));
    }
    for (const char* value : {"1.1.1.1", "::1", "2001:db8::53", "fe80::1"})
    {
        CHECK(Admin::BuildCommand(Admin::Action::DnsSet, value, &argv));
    }
    CHECK_FALSE(
        Admin::BuildCommand(Admin::Action::StopService, std::string_view("a\0b", 3), &argv));
}

TEST_CASE("admin T21: the meaning, a root note and what a failure says", "[admin]")
{
    CHECK(Admin::Meaning(Admin::Action::StopService, "httpd") == "Stop the service httpd");
    CHECK(Admin::Meaning(Admin::Action::StopService, "a b") == "Stop a service");
    CHECK(Admin::Meaning(Admin::Action::DnsAutomatic, "").find("DHCP") != std::string::npos);
    CHECK(Admin::Meaning(Admin::Action::ServiceOn, "httpd") ==
          "Turn on the service httpd now and at start");
    CHECK(Admin::Meaning(Admin::Action::ServiceOff, "a b") ==
          "Turn off a service now and at start");
    CHECK(Admin::Meaning(Admin::Action::ChangePassword, "") == "Change your password");

    const std::string mounts =
        "root / ext2 rw 0 0\ndevfs /dev devfs rw 0 0\nusb /mnt/usb fat16 ro 0 0\n";
    CHECK(Admin::RootKindOf(mounts) == Admin::RootKind::Writable);
    CHECK(Admin::RootKindOf("root / tmpfs rw 0 0\n") == Admin::RootKind::Ram);
    CHECK(Admin::RootKindOf("disk0 / ext2 ro,noatime 0 0\n") == Admin::RootKind::ReadOnly);
    CHECK(Admin::RootKindOf("") == Admin::RootKind::Writable);
    CHECK(Admin::AvailabilityOf(Admin::Action::DnsSet, Admin::RootKind::ReadOnly).allowed == false);
    CHECK_FALSE(
        Admin::AvailabilityOf(Admin::Action::DnsSet, Admin::RootKind::ReadOnly).note.empty());
    CHECK(Admin::AvailabilityOf(Admin::Action::DnsSet, Admin::RootKind::Ram).allowed);
    CHECK_FALSE(Admin::AvailabilityOf(Admin::Action::DnsSet, Admin::RootKind::Ram).note.empty());
    CHECK(Admin::AvailabilityOf(Admin::Action::StopService, Admin::RootKind::ReadOnly).allowed);
    CHECK(Admin::AvailabilityOf(Admin::Action::StopService, Admin::RootKind::Ram).note.empty());

    CHECK(UI::AdminConclude(0, "anything").ok);
    CHECK(UI::AdminConclude(1, "\n  sudo: wrong password \nmore\n").line == "sudo: wrong password");
    CHECK(UI::AdminConclude(1, "a\x1b[31mb\tc\n").line == "a[31mbc");
    CHECK(UI::AdminConclude(1, std::string(500, 'x')).line.size() == UI::AdminLineLimit);
    CHECK(UI::AdminConclude(1, "").line == "The command failed.");
    CHECK(UI::AdminConclude(-1, "").line == "The command did not finish.");
    CHECK_FALSE(UI::AdminConclude(-1, "").ok);
}

TEST_CASE(
    "admin T21: the dialog takes the password into the feed, wipes the field and runs the row",
    "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(Admin::Action::StopService, "httpd"));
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
    CHECK_FALSE(rig.Ask(Admin::Action::StopService, "dhcp"));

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
    REQUIRE(rig.Ask(Admin::Action::StopService, "httpd"));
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
    REQUIRE(rig.Ask(Admin::Action::AutologinOff));
    rig.TypeAndEnter("secret");
    REQUIRE(rig.runner.seen != nullptr);
    CHECK(rig.runner.sent.empty());
    CHECK(Zero(*rig.runner.seen));

    Rig refused;
    refused.runner.refuse = true;
    REQUIRE(refused.Ask(Admin::Action::AutologinOff));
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
    REQUIRE(rig.Ask(Admin::Action::AutologinSet, "anna"));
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
    REQUIRE(rig.Ask(Admin::Action::StartService, "nosuch"));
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
    REQUIRE(rig.Ask(Admin::Action::DnsAutomatic));
    rig.driver.Type("abc");
    rig.driver.Tap(KeyEscape);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.runner.started == 0);
    CHECK(rig.answers == 0);
    CHECK_FALSE(rig.dialog.Busy());

    REQUIRE(rig.Ask(Admin::Action::DnsAutomatic));
    rig.window.OpenDialog()->ButtonAt(0).Perform(0, UI::Action::Press, 0, {});
    rig.driver.Run(100, 50);
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK(rig.runner.started == 0);
    CHECK_FALSE(rig.dialog.Busy());
}

TEST_CASE("admin T21: a password past the bound keeps the dialog and sends nothing", "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(Admin::Action::AutologinOff));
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
    CHECK_FALSE(rig.Ask(Admin::Action::StopService, "bad name"));
    CHECK_FALSE(rig.window.DialogOpen());
    CHECK_FALSE(rig.dialog.Busy());
    REQUIRE(rig.Ask(Admin::Action::AutologinOff));
    rig.TypeAndEnter("pw");
    CHECK(rig.dialog.Busy());
    CHECK_FALSE(rig.Ask(Admin::Action::DnsAutomatic));
}

TEST_CASE("admin T21: destroying the dialog ends a running command and drops the password",
          "[admin][ui]")
{
    Rig rig;
    auto extra = std::make_unique<UI::AdminDialog>(rig.window, rig.runner);
    int answers = 0;
    REQUIRE(extra->Ask(Admin::Action::AutologinOff, {},
                       [&answers](const UI::AdminResult&) { ++answers; }));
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
    UI::SystemAdminRunner runner;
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
    const auto wait = [&](UI::SystemAdminRunner& runner)
    {
        for (int round = 0; round < 500 && !runner.Finished(&status, &output); ++round)
        {
            usleep(10000);
        }
    };
    {
        UI::SystemAdminRunner runner;
        PasswordFeed feed;
        REQUIRE(feed.Add(""));
        REQUIRE(runner.Start({"/bin/sh", "-c", "yes x | head -c 5000"}, feed));
        wait(runner);
        CHECK(status == 0);
        CHECK(output.size() == UI::AdminOutputLimit);
    }
    {
        UI::SystemAdminRunner runner;
        PasswordFeed feed;
        REQUIRE(feed.Add("x"));
        REQUIRE(runner.Start({"/bin/sh", "-c", "echo oops >&2; exit 3"}, feed));
        wait(runner);
        CHECK(status == 3);
        CHECK(output == "oops\n");
    }
    {
        UI::SystemAdminRunner runner;
        PasswordFeed feed;
        REQUIRE(feed.Add("secret"));
        CHECK_FALSE(runner.Start({"/nonexistent/program"}, feed));
        CHECK(Zero(feed));
    }
}

TEST_CASE("admin T21: the real runner ends a command that does not answer in time",
          "[admin][runner]")
{
    UI::SystemAdminRunner runner(100);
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

TEST_CASE("admin: the dialog is tall enough for all of its content at either scale", "[admin][ui]")
{
    const int32_t scale = GENERATE(1000, 2000);
    CAPTURE(scale);
    Rig rig(scale);
    const bool form = GENERATE(false, true);
    CAPTURE(form);
    REQUIRE(rig.Ask(form ? Admin::Action::ChangePassword : Admin::Action::ScaleSet,
                    form ? "" : "150"));
    const auto whole = [&rig, scale]
    {
        const std::vector<UI::TextField*> fields = rig.Fields();
        REQUIRE(!fields.empty());
        const UI::Widget* content = fields.front()->Parent();
        for (size_t index = 0; index < content->ChildCount(); ++index)
        {
            UI::Widget* child = content->ChildAt(index);
            const UI::Rectangle bounds = child->Bounds();
            CHECK(bounds.height >= child->Measure(bounds.width).height);
            CHECK(bounds.y + bounds.height <= content->Bounds().height);
        }
        CHECK(fields.front()->Bounds().height >= UI::ControlHeight * scale / 1000);
    };
    whole();
    // An error under the field makes it taller; the box grows with it.
    rig.Fields().front()->SetError("The password is too long.");
    rig.driver.Settle();
    whole();
}

TEST_CASE("admin T3: (a) Change Password is a form of three protected fields", "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    UI::DialogBox* box = rig.window.OpenDialog();
    REQUIRE(box != nullptr);
    CHECK(box->Title() == "Change Password");
    CHECK(box->ButtonCount() == 2);
    for (const char* caption : {"Current password", "New password", "New password again"})
    {
        CHECK(HasLabel(box, caption));
    }
    const std::vector<UI::TextField*> fields = rig.Fields();
    REQUIRE(fields.size() == 3);
    for (const UI::TextField* field : fields)
    {
        CHECK(field->Protected());
    }
    CHECK(rig.window.Focus() == fields[0]);
    rig.TypeAndEnter("cur");
    CHECK(rig.window.Focus() == fields[1]);
    rig.TypeAndEnter("new");
    CHECK(rig.window.Focus() == fields[2]);
    CHECK(rig.dialog.Busy());
    CHECK(rig.runner.started == 0);
}

TEST_CASE("admin T3: (b) a form that cannot be sent says why and starts nothing", "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    const std::vector<UI::TextField*> fields = rig.Fields();
    REQUIRE(fields.size() == 3);

    const auto refused = [&rig, &fields](const std::string& current, const std::string& fresh,
                                         const std::string& again, size_t at, const char* error)
    {
        rig.Fill(current, fresh, again);
        rig.Press(1);
        REQUIRE(rig.window.OpenDialog() != nullptr);
        CHECK(rig.runner.started == 0);
        for (size_t index = 0; index < fields.size(); ++index)
        {
            CHECK(fields[index]->Error() == (index == at ? error : ""));
        }
        CHECK(fields[0]->Text() == current);
        CHECK(fields[1]->Text() == fresh);
        CHECK(fields[2]->Text() == again);
    };
    const std::string longest(256, 'a');
    refused("cur", "new", "other", 2, "The new passwords differ.");
    refused("cur", "", "", 1, "The new password is empty.");
    refused(longest, "new", "new", 0, "The password is too long.");
    refused("cur", "new", "other", 2, "The new passwords differ.");
    refused("cur", longest, "new", 1, "The password is too long.");
    refused("cur", "new", longest, 2, "The password is too long.");

    // Nothing of the refused tries is left in the feed.
    rig.Fill("cur", "new", "new");
    rig.Press(1);
    REQUIRE(rig.runner.started == 1);
    CHECK(rig.runner.sent == "cur\nnew\n");
}

TEST_CASE("admin T3: (c) OK sends two lines to passwd -S and wipes the feed and all three fields",
          "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    rig.TypeAndEnter("cur");
    rig.TypeAndEnter("new");
    rig.TypeAndEnter("new");
    CHECK_FALSE(rig.window.DialogOpen());
    REQUIRE(rig.runner.started == 1);
    CHECK(rig.runner.sent == "cur\nnew\n");
    CHECK(rig.runner.argv == std::vector<std::string>{"/system/passwd", "-S"});
    REQUIRE(rig.runner.seen != nullptr);
    CHECK(Zero(*rig.runner.seen));
    rig.runner.finish = true;
    rig.driver.Run(200, 50);
    CHECK(rig.answers == 1);
    CHECK(rig.last.ok);

    // The fields go with the box, so what OK does to them is seen from its guard.
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    rig.Fill("cur", "new", "new");
    const std::vector<UI::TextField*> fields = rig.Fields();
    REQUIRE(rig.window.OpenDialog()->Allowed(1));
    for (const UI::TextField* field : fields)
    {
        CHECK(field->Buffer().Text().empty());
    }
}

TEST_CASE("admin T3: (d) an empty current password is sent as an empty line", "[admin][ui]")
{
    Rig rig;
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    rig.Fill("", "new", "new");
    rig.Press(1);
    REQUIRE(rig.runner.started == 1);
    CHECK(rig.runner.sent == "\nnew\n");
}

TEST_CASE("admin T3: (e) Cancel, Escape and a destroyed dialog start nothing and keep nothing",
          "[admin][ui]")
{
    Rig rig;
    for (const bool escape : {false, true})
    {
        REQUIRE(rig.Ask(Admin::Action::ChangePassword));
        rig.Fill("cur", "new", "new");
        if (escape)
        {
            rig.driver.Tap(KeyEscape);
            rig.driver.Run(100, 50);
        }
        else
        {
            rig.Press(0);
        }
        CHECK_FALSE(rig.window.DialogOpen());
        CHECK_FALSE(rig.dialog.Busy());
    }
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    for (const UI::TextField* field : rig.Fields())
    {
        CHECK(field->Text().empty());
    }
    rig.Press(0);

    std::optional<UI::AdminDialog> other(std::in_place, rig.window, rig.runner);
    REQUIRE(other->Ask(Admin::Action::ChangePassword, {}, {}));
    rig.driver.Settle();
    rig.Fill("cur", "new", "new");
    const std::vector<UI::TextField*> fields = rig.Fields();
    other.reset();
    for (const UI::TextField* field : fields)
    {
        CHECK(field->Buffer().Text().empty());
    }
    CHECK(rig.runner.started == 0);
}

TEST_CASE("admin T3: (f) Try Again after a wrong password opens three empty fields", "[admin][ui]")
{
    Rig rig;
    rig.runner.finish = true;
    rig.runner.status = 1;
    rig.runner.output = "passwd: wrong password\n";
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    rig.Fill("wrong", "new", "new");
    rig.Press(1);
    rig.driver.Run(200, 50);
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Not changed");
    rig.Press(0);
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Change Password");
    const std::vector<UI::TextField*> fields = rig.Fields();
    REQUIRE(fields.size() == 3);
    for (const UI::TextField* field : fields)
    {
        CHECK(field->Text().empty());
        CHECK(field->Error().empty());
    }
    CHECK(rig.answers == 0);
}

TEST_CASE("admin T3: (g) a changed password with approvals left over is reported as changed",
          "[admin][ui]")
{
    Rig rig;
    rig.runner.finish = true;
    rig.runner.status = 1;
    rig.runner.output =
        "passwd: password updated\npasswd: warning: sudo tickets could not be removed\n";
    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    rig.Fill("cur", "new", "new");
    rig.Press(1);
    rig.driver.Run(200, 50);
    REQUIRE(rig.window.OpenDialog() != nullptr);
    CHECK(rig.window.OpenDialog()->Title() == "Changed");
    CHECK(rig.answers == 1);
    CHECK(rig.last.ok);
    CHECK_FALSE(rig.dialog.Busy());
}

TEST_CASE("admin T3: a command that did not finish says what to do about wrong passwords",
          "[admin][ui]")
{
    Rig rig;
    rig.runner.finish = true;
    rig.runner.status = -1;
    REQUIRE(rig.Ask(Admin::Action::StopService, "httpd"));
    rig.TypeAndEnter("hunter2");
    rig.driver.Run(200, 50);
    rig.Press(1);
    CHECK(rig.last.line ==
          "The command did not finish. Too many wrong passwords? Use sudo in Terminal once.");

    REQUIRE(rig.Ask(Admin::Action::ChangePassword));
    rig.Fill("cur", "new", "new");
    rig.Press(1);
    rig.driver.Run(200, 50);
    rig.Press(1);
    CHECK(rig.last.line ==
          "The command did not finish. Too many wrong passwords? Use passwd in Terminal once.");

    rig.runner.status = 1;
    rig.runner.output = "sudo: wrong password\n";
    REQUIRE(rig.Ask(Admin::Action::StopService, "httpd"));
    rig.TypeAndEnter("hunter2");
    rig.driver.Run(200, 50);
    rig.Press(1);
    CHECK(rig.last.line == "sudo: wrong password");
}

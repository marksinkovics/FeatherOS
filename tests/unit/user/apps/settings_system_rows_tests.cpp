#include <catch2/catch_test_macros.hpp>

#include "user/apps/settings/system_rows.h"

#include <string.h>

#include <string>
#include <vector>

using namespace FeatherOS::SettingsApp;
namespace Admin = FeatherOS::User::Admin;
namespace Init = FeatherOS::User::Init;

namespace
{

Init::Entry Service(const char* name, uint8_t flags, Init::State state = Init::State::Running)
{
    Init::Entry entry;
    strncpy(entry.name, name, sizeof(entry.name) - 1);
    entry.flags = flags;
    entry.state = state;
    return entry;
}

Facts BaseFacts()
{
    Facts facts;
    facts.mounts = "/dev/sda2 / ext4 rw 0 0\n";
    facts.passwd =
        "root:x:0:0:Root::/root:/bin/sh\n"
        "feather:x:1000:100:Feather Person:/home/feather:/bin/sh\n"
        "anna:x:1001:1001:Anna:/home/anna:/bin/sh\n";
    facts.group = "admin:x:100:feather\nanna:x:1001:\n";
    facts.resolv_conf = "# made by sysconf\nnameserver 192.0.2.53\nnameserver 9.9.9.9\n";
    facts.session = "user=feather\nautologin=feather\n";
    facts.uid = 1000;
    return facts;
}

SystemFacts WithList(const Facts& facts)
{
    return MakeSystemFacts(facts, true,
                           {Service("dhcp", Init::FlagEnabledAtBoot),
                            Service("httpd", 0, Init::State::Disabled),
                            Service("ntp", 0, Init::State::Disabled),
                            Service("login", Init::FlagEnabledAtBoot | Init::FlagCore),
                            Service("sshd", Init::FlagEnabledAtBoot)});
}

} // namespace

TEST_CASE("settings system rows: the facts come from the file texts", "[settings][system]")
{
    const SystemFacts facts = WithList(BaseFacts());
    CHECK(facts.root == Admin::RootKind::Writable);
    CHECK(facts.name_server == "192.0.2.53");
    CHECK(facts.person_known);
    CHECK(facts.person == "feather");
    CHECK(facts.full_name == "Feather Person");
    CHECK(facts.administrator);
    CHECK(facts.autologin == "feather");
    REQUIRE(FindService(facts, "dhcp") != nullptr);
    CHECK(FindService(facts, "nothing") == nullptr);
}

TEST_CASE("settings system rows: a standard person, missing files and hostile text", "[settings][system]")
{
    Facts input = BaseFacts();
    input.uid = 1001;
    SystemFacts facts = WithList(input);
    CHECK(facts.person == "anna");
    CHECK_FALSE(facts.administrator);

    input.group = "admin:x:100:feather,anna\n";
    CHECK(WithList(input).administrator);

    input.uid = 4242;
    facts = WithList(input);
    CHECK_FALSE(facts.person_known);
    CHECK(facts.person.empty());

    input = BaseFacts();
    input.resolv_conf = "search lan\nnameserver\nnameserver 10.0.0.1 extra\n";
    CHECK(WithList(input).name_server == "10.0.0.1");
    input.resolv_conf = "nameserver " + std::string(200, '1') + "\n";
    CHECK(WithList(input).name_server.empty());
    input.resolv_conf.clear();
    CHECK(WithList(input).name_server.empty());

    input.session = "autologin=off\n";
    CHECK(WithList(input).autologin.empty());
    input.session = "autologin=;rm -rf /\n";
    CHECK(WithList(input).autologin.empty());
    input.session.clear();
    CHECK(WithList(input).autologin.empty());

    input.mounts = "/dev/sda2 / ext4 ro 0 0\n";
    CHECK(WithList(input).root == Admin::RootKind::ReadOnly);
}

TEST_CASE("settings system rows: a switch shows what init says is at boot", "[settings][system]")
{
    SystemFacts facts = WithList(BaseFacts());
    RowShow show = RowValue("dhcp", facts);
    CHECK(show.known);
    CHECK(show.value == "on");
    CHECK(show.reason.empty());
    CHECK(RowValue("httpd", facts).value == "off");
    CHECK(RowValue("service:sshd", facts).value == "on");
    CHECK(RowValue("service:sshd", facts).reason.empty());
    CHECK(RowValue("service:login", facts).reason == "Needed by the system.");
}

TEST_CASE("settings system rows: a missing service or a failed list disables the row", "[settings][system]")
{
    SystemFacts facts = WithList(BaseFacts());
    CHECK(RowValue("service:ghost", facts).reason == "The service ghost is not installed.");
    facts.services.erase(facts.services.begin() + 1);
    CHECK(RowValue("httpd", facts).reason == "The service httpd is not installed.");

    facts.services_known = false;
    facts.services.clear();
    CHECK(RowValue("dhcp", facts).reason == "init did not answer.");
    CHECK(RowValue("service:sshd", facts).reason == "init did not answer.");
    CHECK(RowValue("dns", facts).reason.empty());

    CHECK_FALSE(RowValue("service:../x", facts).known);
    CHECK_FALSE(RowValue("service:", facts).known);
    CHECK_FALSE(RowValue("bogus", facts).known);
    CHECK_FALSE(RowValue("", facts).known);
}

TEST_CASE("settings system rows: the root decides about rows that are kept in a file", "[settings][system]")
{
    Facts input = BaseFacts();
    input.mounts = "/dev/sda2 / ext4 ro 0 0\n";
    SystemFacts facts = WithList(input);
    const std::string refused = "The system disk is read only, so the change is refused.";
    CHECK(RowValue("dhcp", facts).reason == refused);
    CHECK(RowValue("dns", facts).reason == refused);
    CHECK(RowValue("autologin", facts).reason == refused);
    CHECK(RowValue("password", facts).reason == refused);

    input.mounts = "tmpfs / tmpfs rw 0 0\n";
    facts = WithList(input);
    RowShow show = RowValue("dns", facts);
    CHECK(show.reason.empty());
    CHECK(show.note == "The change is lost when the computer restarts.");
    CHECK(RowValue("password", facts).reason.empty());
    CHECK(RowValue("password", facts).note == show.note);
}

TEST_CASE("settings system rows: DNS shows the first nameserver, automatic login the person", "[settings][system]")
{
    SystemFacts facts = WithList(BaseFacts());
    CHECK(RowValue("dns", facts).value == "192.0.2.53");
    facts.name_server.clear();
    CHECK(RowValue("dns", facts).value.empty());

    CHECK(RowValue("autologin", facts).value == "on");
    facts.autologin = "anna";
    CHECK(RowValue("autologin", facts).value == "off");
    facts.autologin.clear();
    CHECK(RowValue("autologin", facts).value == "off");
    facts.person_known = false;
    CHECK(RowValue("autologin", facts).reason == "Your account was not found.");
    CHECK(RowValue("password", facts).known);
}

TEST_CASE("settings system rows: each row asks for one fixed action", "[settings][system]")
{
    RowAsk ask = RowRequest("dhcp", true, {});
    CHECK(ask.ok);
    CHECK(ask.action == Admin::Action::ServiceOn);
    CHECK(ask.value == "dhcp");
    ask = RowRequest("httpd", false, "ignored");
    CHECK(ask.action == Admin::Action::ServiceOff);
    CHECK(ask.value == "httpd");
    ask = RowRequest("ntp", true, {});
    CHECK(ask.value == "ntp");
    ask = RowRequest("service:sshd", false, {});
    CHECK(ask.action == Admin::Action::ServiceOff);
    CHECK(ask.value == "sshd");

    ask = RowRequest("dns", true, "  192.0.2.53 ");
    CHECK(ask.ok);
    CHECK(ask.action == Admin::Action::DnsSet);
    CHECK(ask.value == "192.0.2.53");
    ask = RowRequest("dns", true, "2001:db8::1");
    CHECK(ask.action == Admin::Action::DnsSet);
    ask = RowRequest("dns", true, "");
    CHECK(ask.ok);
    CHECK(ask.action == Admin::Action::DnsAutomatic);
    CHECK(ask.value.empty());

    ask = RowRequest("scale", true, "150");
    CHECK(ask.action == Admin::Action::ScaleSet);
    CHECK(ask.value == "150");
    CHECK_FALSE(RowRequest("scale", true, "175").ok);

    ask = RowRequest("password", true, {});
    CHECK(ask.ok);
    CHECK(ask.action == Admin::Action::ChangePassword);

    ask = RowRequest("autologin", true, "feather");
    CHECK(ask.action == Admin::Action::AutologinSet);
    CHECK(ask.value == "feather");
    ask = RowRequest("autologin", false, "feather");
    CHECK(ask.action == Admin::Action::AutologinOff);
    CHECK(ask.value.empty());
}

TEST_CASE("settings system rows: a hostile value never becomes a request (I1)", "[settings][system]")
{
    for (const char* text : {"1.2.3", "1.2.3.4; rm", "$(id)", "a b", "999.1.1.1", "dns", "::g"})
    {
        const RowAsk ask = RowRequest("dns", true, text);
        CHECK_FALSE(ask.ok);
        CHECK(ask.error == "Not an IPv4 or IPv6 address.");
    }
    for (const char* text : {"", "off", "Anna", "a;b", "-x", "a b"})
    {
        CHECK_FALSE(RowRequest("autologin", true, text).ok);
    }
    for (const char* id : {"service:", "service:a b", "service:;ls", "service:-x", "bogus", ""})
    {
        CHECK_FALSE(RowRequest(id, true, "x").ok);
    }
}

TEST_CASE("settings system rows: a system account changes neither password nor automatic login",
          "[settings][system]")
{
    Facts input = BaseFacts();
    input.passwd += "daemon:x:999:999:Daemon::/:/bin/sh\n";
    for (const uint32_t uid : {0u, 999u})
    {
        input.uid = uid;
        const SystemFacts facts = WithList(input);
        for (const char* id : {"password", "autologin"})
        {
            CHECK(RowValue(id, facts).reason ==
                  "Change this account's password with passwd in Terminal.");
        }
        CHECK(RowValue("autologin", facts).value == "off");
    }
}

TEST_CASE("settings system rows: the automatic login switch reads /etc/session as the login does",
          "[settings][system]")
{
    Facts input = BaseFacts();
    input.session = "autologin=feather\n";
    CHECK(RowValue("autologin", WithList(input)).value == "on");
    for (const char* text : {"autologin=feather\r\n", "autologin=feather \n",
                             "autologin=feather\nautologin=feather\n"})
    {
        input.session = text;
        CHECK(RowValue("autologin", WithList(input)).value == "off");
    }
}

TEST_CASE("settings system rows: only the first person can log in automatically", "[settings][system]")
{
    Facts input = BaseFacts();
    input.uid = 1001;
    input.session = "autologin=anna\n";
    const SystemFacts facts = WithList(input);
    const RowShow show = RowValue("autologin", facts);
    CHECK(show.reason == "Only the first person of this computer can log in automatically.");
    CHECK(show.value == "off");
    CHECK(RowValue("password", facts).reason.empty());

    // The lowest number, wherever its line is.
    input.passwd = "anna:x:1001:1001:Anna:/home/anna:/bin/sh\n"
                   "feather:x:1000:100:Feather Person:/home/feather:/bin/sh\n";
    CHECK_FALSE(RowValue("autologin", WithList(input)).reason.empty());
    input.uid = 1000;
    CHECK(RowValue("autologin", WithList(input)).reason.empty());
}

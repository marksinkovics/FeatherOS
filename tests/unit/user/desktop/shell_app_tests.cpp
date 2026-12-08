#include <catch2/catch_test_macros.hpp>

#include "fake_peer.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/shell/shell_app.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/application.h"

#include <cstdlib>
#include <string>

using namespace FeatherOS;
using namespace FeatherOS::Desktop;
using FakePeers::FakePeer;
namespace W = FeatherOS::Desktop::Wire;

namespace
{

class NoHome
{
public:
    NoHome()
    {
        const char* home = getenv("HOME");
        m_had = home != nullptr;
        if (m_had)
        {
            m_home = home;
        }
        unsetenv("HOME");
    }
    ~NoHome()
    {
        if (m_had)
        {
            setenv("HOME", m_home.c_str(), 1);
        }
    }
    NoHome(const NoHome&) = delete;
    NoHome& operator=(const NoHome&) = delete;

private:
    bool m_had = false;
    std::string m_home;
};

W::SettingSet Ask(uint32_t serial, const char* text)
{
    W::SettingSet body = {};
    body.serial = serial;
    W::CopyString(body.text, W::SettingTextLength, text);
    return body;
}

const W::SettingValue* LastValue(const FakePeer& peer)
{
    for (size_t at = peer.requests.size(); at > 0; --at)
    {
        if (peer.requests[at - 1].opcode == W::Opcode::SettingValue)
        {
            return &peer.requests[at - 1].body.setting_value;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("shell app T16: with no settings file a Settings client's set still applies and answers",
          "[settings][relay][shell-app]")
{
    NoHome no_home;
    FakePeer peer;
    Connection connection(&peer);
    REQUIRE(connection.Open("shell"));
    UI::Application application(connection);
    application.SetStill(true);
    Shell::ShellOptions options;
    options.apps = "/nonexistent-apps";
    Shell::ShellApp shell(application, connection, options);
    REQUIRE(shell.Start());
    const size_t looks = peer.Count(W::Opcode::SetLook);

    shell.OnAppSetting(7, Ask(3, "motion=off"));
    const W::SettingValue* value = LastValue(peer);
    REQUIRE(value != nullptr);
    CHECK(value->serial == 3);
    CHECK(std::string(value->text) == "motion=off");
    CHECK(peer.Count(W::Opcode::SetLook) == looks + 1);

    shell.OnAppSetting(7, Ask(4, "motion"));
    CHECK(LastValue(peer)->serial == 4);
    CHECK(std::string(LastValue(peer)->text) == "motion=off");
    CHECK(peer.Count(W::Opcode::SetLook) == looks + 1);

    shell.OnAppSetting(7, Ask(5, "nothing=1"));
    CHECK(std::string(LastValue(peer)->text) == "nothing=");
    CHECK(peer.violations.empty());
}

TEST_CASE("shell app C2: the shell asks for Super+, to open Settings", "[settings][shell-app]")
{
    NoHome no_home;
    FakePeer peer;
    Connection connection(&peer);
    REQUIRE(connection.Open("shell"));
    UI::Application application(connection);
    application.SetStill(true);
    Shell::ShellOptions options;
    options.apps = "/nonexistent-apps";
    Shell::ShellApp shell(application, connection, options);
    REQUIRE(shell.Start());
    bool found = false;
    for (const W::Message& message : peer.requests)
    {
        if (message.opcode == W::Opcode::RegisterShortcut &&
            message.body.register_shortcut.id == Shell::ShortcutSettings)
        {
            found = true;
            CHECK(message.body.register_shortcut.code == 51);
            CHECK(message.body.register_shortcut.modifiers == 0);
        }
    }
    CHECK(found);
}

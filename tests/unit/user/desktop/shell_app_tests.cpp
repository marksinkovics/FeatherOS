#include <catch2/catch_test_macros.hpp>

#include "fake_peer.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/shell/shell_app.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/application.h"

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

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

namespace
{

uint32_t LastTheme(const FakePeer& peer)
{
    for (size_t at = peer.requests.size(); at > 0; --at)
    {
        if (peer.requests[at - 1].opcode == W::Opcode::SetLook)
        {
            return peer.requests[at - 1].body.set_look.theme;
        }
    }
    return 99;
}

} // namespace

TEST_CASE("shell app D31: theme.mode=auto sends the light look from 07:00 by the bar's clock",
          "[settings][shell-app]")
{
    const struct
    {
        const char* clock;
        uint32_t theme;
    } cases[] = {{"2026-12-12 06:59", 0}, {"2026-12-12 07:00", 1},
                 {"2026-12-12 18:59", 1}, {"2026-12-12 19:00", 0}};
    for (const auto& expected : cases)
    {
        NoHome no_home;
        FakePeer peer;
        Connection connection(&peer);
        REQUIRE(connection.Open("shell"));
        UI::Application application(connection);
        application.SetStill(true);
        Shell::ShellOptions options;
        options.apps = "/nonexistent-apps";
        options.clock = expected.clock;
        Shell::ShellApp shell(application, connection, options);
        REQUIRE(shell.Start());
        CHECK(LastTheme(peer) == 0);

        shell.OnAppSetting(7, Ask(1, "theme.mode=auto"));
        CHECK(std::string(LastValue(peer)->text) == "theme.mode=auto");
        CHECK(LastTheme(peer) == expected.theme);

        shell.OnAppSetting(7, Ask(2, "theme.mode=dark"));
        CHECK(LastTheme(peer) == 0);
        shell.OnAppSetting(7, Ask(3, "theme.mode=light"));
        CHECK(LastTheme(peer) == 1);
        shell.OnAppSetting(7, Ask(4, "theme.mode=auto"));
        CHECK(LastTheme(peer) == expected.theme);
        CHECK(peer.violations.empty());
    }
}

TEST_CASE("shell app: the sound setting is applied at start and on a Settings client's set",
          "[settings][audio][shell-app]")
{
    NoHome no_home;
    FakePeer peer;
    Connection connection(&peer);
    REQUIRE(connection.Open("shell"));
    UI::Application application(connection);
    application.SetStill(true);
    std::vector<std::pair<uint32_t, bool>> writes;
    Shell::ShellOptions options;
    options.apps = "/nonexistent-apps";
    options.write_sound = [&writes](uint32_t volume, bool muted)
    {
        writes.emplace_back(volume, muted);
        return true;
    };
    Shell::ShellApp shell(application, connection, options);
    REQUIRE(shell.Start());
    CHECK(writes == std::vector<std::pair<uint32_t, bool>>{{100, false}});

    shell.OnAppSetting(7, Ask(1, "sound.volume=40"));
    shell.OnAppSetting(7, Ask(2, "sound.muted=on"));
    shell.OnAppSetting(7, Ask(3, "motion=off"));
    CHECK(writes ==
          std::vector<std::pair<uint32_t, bool>>{{100, false}, {40, false}, {40, true}});
}

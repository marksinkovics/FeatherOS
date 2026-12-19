#include "user/desktop/session/session_client.h"
#include "user/ui/scale.h"
#include "user/apps/settings/view.h"
#include "user/command_line.h"
#include "user/desktop/sound_device.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/session/directory_source.h"
#include "user/desktop/session/gate.h"
#include "user/desktop/session/session_client.h"
#include "user/syscall_abi.h"
#include "user/ui/application.h"
#include "user/ui/window_host.h"
#include "user/zone_list.h"

#include <arpa/inet.h>
#include <errno.h>
#include <featheros/disk.h>
#include <featheros/security.h>
#include <fcntl.h>
#include <featheros.h>
#include <netinet/in.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace SettingsApp = FeatherOS::SettingsApp;

constexpr char Usage[] = "usage: settings [--apps DIR]\n";
constexpr char Help[] =
    "usage: settings [--apps DIR]\n"
    "System Settings in a window of the compositor: a grid of panes, and in each pane rows that\n"
    "change the desktop's settings at once through the shell. A launch with a note opens the pane\n"
    "named by it. The window is 640 x 500, lower on a short screen, and keeps its size. --apps "
    "names\n"
    "the folder of .app files the Privacy pane lists (default /system/apps).\n";

constexpr int ConnectTimeoutMs = 2000;

constexpr size_t AccountFileLimit = 32768;
constexpr size_t SmallFileLimit = 4096;
constexpr size_t GrantFileLimit = 32768;
constexpr UI::Size ConfirmWindow = {460, 240};

std::string ReadText(const char* path, size_t limit = SIZE_MAX)
{
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return {};
    }
    std::string text;
    char chunk[1024];
    ssize_t count = 0;
    while (text.size() < limit && (count = read(descriptor, chunk, sizeof(chunk))) > 0)
    {
        text.append(chunk, std::min(static_cast<size_t>(count), limit - text.size()));
    }
    close(descriptor);
    return text;
}

bool IsZero(const in6_addr& address)
{
    for (const unsigned char byte : address.s6_addr)
    {
        if (byte != 0)
        {
            return false;
        }
    }
    return true;
}

std::string TextOf(int family, const void* address)
{
    char text[INET6_ADDRSTRLEN];
    return inet_ntop(family, address, text, sizeof(text)) != nullptr ? text : "";
}

SettingsApp::NetworkState ReadNetwork()
{
    SettingsApp::NetworkState state;
    featheros_network settings = {};
    if (featheros_network_settings(nullptr, &settings, 0) < 0)
    {
        return state;
    }
    state.known = true;
    state.link_up = settings.link_up != 0;
    char mac[18];
    snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", settings.mac[0], settings.mac[1],
             settings.mac[2], settings.mac[3], settings.mac[4], settings.mac[5]);
    state.mac = mac;
    if (settings.ipv4_address.s_addr != 0)
    {
        state.addresses.push_back(TextOf(AF_INET, &settings.ipv4_address) + "/" +
                                  std::to_string(settings.ipv4_prefix_length));
        state.gateway = TextOf(AF_INET, &settings.ipv4_gateway);
    }
    for (const in6_addr* address : {&settings.ipv6_global, &settings.ipv6_link_local})
    {
        if (!IsZero(*address))
        {
            state.addresses.push_back(TextOf(AF_INET6, address));
        }
    }
    for (unsigned index = 0; index < settings.name_server_count; ++index)
    {
        const sockaddr_storage& server = settings.name_servers[index];
        state.name_servers.push_back(
            server.ss_family == AF_INET6
                ? TextOf(AF_INET6, &reinterpret_cast<const sockaddr_in6&>(server).sin6_addr)
                : TextOf(AF_INET, &reinterpret_cast<const sockaddr_in&>(server).sin_addr));
    }
    return state;
}

void ReadZone(SettingsApp::Facts& facts)
{
    tzset();
    const time_t now = time(nullptr);
    struct tm local;
    if (now == static_cast<time_t>(-1) || localtime_r(&now, &local) == nullptr)
    {
        return;
    }
    char abbreviation[16];
    if (strftime(abbreviation, sizeof(abbreviation), "%Z", &local) == 0)
    {
        return;
    }
    // timegm reads the local fields as UTC, so the difference is the offset.
    struct tm copy = local;
    facts.zone_offset = static_cast<int32_t>(timegm(&copy) - now);
    facts.zone_abbreviation = abbreviation;
    const char* environment = getenv("TZ");
    facts.zone = environment != nullptr ? environment : ReadText("/etc/timezone");
    while (!facts.zone.empty() && (facts.zone.back() == '\n' || facts.zone.back() == ' '))
    {
        facts.zone.pop_back();
    }
    facts.zone_known = true;
}

class Sender final : public SettingsApp::Link
{
public:
    Sender(D::Connection& connection, UI::Application& application, std::string apps)
        : m_connection(connection), m_application(application), m_apps(std::move(apps))
    {
    }

    bool Send(const SettingsApp::Outgoing& ask) override
    {
        return m_connection.SettingSet(ask.serial, ask.text.c_str());
    }

    int64_t NowMs() override
    {
        return static_cast<int64_t>(m_application.NowMs());
    }

    SettingsApp::Facts ReadFacts() override
    {
        SettingsApp::Facts facts;
        facts.partitions = ReadText("/proc/partitions");
        facts.mounts = ReadText("/proc/mounts");
        facts.meminfo = ReadText("/proc/meminfo");
        facts.stat = ReadText("/proc/stat");
        facts.network = ReadNetwork();
        facts.resolv_conf = ReadText("/etc/resolv.conf", SmallFileLimit);
        facts.passwd = ReadText("/etc/passwd", AccountFileLimit);
        facts.group = ReadText("/etc/group", AccountFileLimit);
        facts.session = ReadText("/etc/session", SmallFileLimit);
        facts.uid = getuid();
        facts.width = m_connection.OutputWidth();
        facts.height = m_connection.OutputHeight();
        facts.scale = m_connection.OutputScale();
        ReadZone(facts);
        facts.sound = D::ReadSoundDevice();
#if defined(__x86_64__)
        facts.architecture = "x86-64";
#elif defined(__aarch64__)
        facts.architecture = "AArch64";
#endif
        return facts;
    }

    void TestSound() override
    {
        int status = 0;
        if (m_beep > 0 && waitpid(m_beep, &status, WNOHANG) == 0)
        {
            return;
        }
        char program[] = "beep";
        char frequency_flag[] = "-f";
        char frequency[] = "660";
        char duration_flag[] = "-d";
        char duration[] = "400";
        char* arguments[] = {program, frequency_flag, frequency, duration_flag, duration, nullptr};
        char* environment[] = {nullptr};
        if (posix_spawn(&m_beep, "/system/beep", nullptr, nullptr, arguments, environment) != 0)
        {
            m_beep = 0;
        }
    }

    bool MayEject() override
    {
        struct feather_credentials credentials;
        return feather_credentials(&credentials) == 0 &&
               (credentials.rights & FeatherOS::User::RightMount) != 0;
    }

    int Eject(const std::string& disk) override
    {
        return eject(disk.c_str()) == 0 ? 0 : errno;
    }

    int Removable(uint32_t action, const std::string& name) override
    {
        return FeatherOS::Desktop::Session::RemovableError(action, name);
    }

    std::vector<std::string> ZoneNames() override
    {
        return FeatherOS::User::Zones::ShippedZones();
    }

    FeatherOS::User::Init::Lister* Services() override
    {
        return &m_lister;
    }

    UI::AdminRunner* Runner() override
    {
        return &m_runner;
    }

    SettingsApp::PrivacyState ReadPrivacy() override
    {
        D::Session::DirectorySource source(m_apps);
        D::Session::Registry registry;
        registry.Load(source);
        const char* home = getenv("HOME");
        SettingsApp::PrivacyState state;
        state.home = home != nullptr ? home : "";
        const std::string grants =
            ReadText(("/etc/grants/" + std::to_string(getuid())).c_str(), GrantFileLimit);
        state.apps = SettingsApp::PrivacyApps(registry, grants, state.home);
        return state;
    }

    bool ChangeGrant(const D::Session::GrantChange& change) override
    {
        D::Session::Answer answer;
        return D::Session::AskGrantChange(change, &answer) == D::Session::AskError::None &&
               answer.status == D::Session::LaunchStatus::Started;
    }

    void ConfirmGrant(const std::string& title, const std::string& text,
                      const std::function<void(bool)>& done) override
    {
        UI::Window* window =
            m_confirming ? nullptr : m_application.OpenGuardedWindow("Privacy", ConfirmWindow);
        if (window == nullptr)
        {
            done(false);
            return;
        }
        m_confirming = true;
        auto finished = std::make_shared<bool>(false);
        auto finish = [this, window, done, finished](bool allowed)
        {
            if (*finished)
            {
                return;
            }
            *finished = true;
            m_confirming = false;
            m_application.Close(window);
            done(allowed);
        };
        window->SetCloseHandler([finish] { finish(false); });
        // Deny is the default button, so a stray Enter refuses.
        window->ShowDialog(title, text,
                           {{"Allow", UI::ButtonKind::Default, [finish] { finish(true); }},
                            {"Deny", UI::ButtonKind::Primary, [finish] { finish(false); }}},
                           [finish] { finish(false); });
    }

    bool RequestModes() override
    {
        return m_connection.ModesGet();
    }

    bool SetMode(uint32_t width, uint32_t height) override
    {
        return m_connection.ModeSet(width, height);
    }

    bool AnswerMode(bool keep) override
    {
        return m_connection.ModeAnswer(keep);
    }

    void ConfirmMode(const std::string& text, const std::function<void(bool)>& done) override
    {
        EndConfirmMode();
        UI::Window* window = m_application.OpenGuardedWindow("Display", ConfirmWindow);
        if (window == nullptr)
        {
            done(false);
            return;
        }
        m_mode_window = window;
        window->SetCloseHandler([this, done] { Answered(done, false); });
        window->ShowDialog(
            "Keep this resolution?", text,
            {{"Keep", UI::ButtonKind::Default, [this, done] { Answered(done, true); }},
             {"Revert", UI::ButtonKind::Primary, [this, done] { Answered(done, false); }}},
            [this, done] { Answered(done, false); });
    }

    void EndConfirmMode() override
    {
        if (m_mode_window != nullptr)
        {
            UI::Window* window = m_mode_window;
            m_mode_window = nullptr;
            window->SetCloseHandler({});
            m_application.Close(window);
        }
    }

private:
    void Answered(const std::function<void(bool)>& done, bool keep)
    {
        if (m_mode_window == nullptr)
        {
            return;
        }
        EndConfirmMode();
        done(keep);
    }

    UI::Window* m_mode_window = nullptr;
    pid_t m_beep = 0;
    D::Connection& m_connection;
    UI::Application& m_application;
    bool m_confirming = false;
    FeatherOS::User::Init::SocketLister m_lister;
    UI::SystemAdminRunner m_runner;
    std::string m_apps;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    std::string apps = "/system/apps";
    if (argc == 3 && strcmp(argv[1], "--apps") == 0)
    {
        apps = argv[2];
    }
    else if (argc > 1)
    {
        fputs(Usage, stderr);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "settings: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("settings"))
    {
        fprintf(stderr, "settings: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    const UI::Size size = SettingsApp::WindowSizeFor(
        static_cast<int32_t>(connection.OutputHeight()),
        UI::SupportedScale(static_cast<int32_t>(connection.OutputScale())));
    UI::Window* window = application.OpenWindow("Settings", size);
    if (window == nullptr)
    {
        fprintf(stderr, "settings: cannot open a window\n");
        return 1;
    }
    UI::WindowHost* host = application.HostOf(window);
    if (host != nullptr)
    {
        const auto width = static_cast<uint32_t>(UI::ScalePx(size.width, host->Scale()));
        const auto height = static_cast<uint32_t>(UI::ScalePx(size.height, host->Scale()));
        host->GetWindow().SetSizeLimits(width, height, width, height);
    }
    Sender sender(connection, application, apps);
    SettingsApp::Model model;
    SettingsApp::View view(*window, model, sender,
                           [&application, window] { application.Close(window); });
    application.SetSettingChangedHandler([&view](uint32_t serial, std::string_view text)
                                         { view.Heard(serial, text); });
    application.SetModeHandlers([&view](const D::Wire::Modes& modes) { view.HeardModes(modes); },
                                [&view](const D::Wire::ModeResult& result)
                                { view.HeardModeResult(result); });
    view.SetOnMenusChanged([&application, &view] { application.SetMenus(view.Menus()); });
    application.SetMenus(view.Menus());
    const std::string& note = D::Session::LaunchedWith().note;
    if (!note.empty())
    {
        view.ShowPane(note);
    }
    return application.Run();
}

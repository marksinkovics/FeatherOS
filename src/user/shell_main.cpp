#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/shell/shell_app.h"
#include "user/desktop/shell/status.h"
#include "user/desktop/sound_device.h"
#include "user/process_table.h"
#include "user/ui/application.h"

#include <arpa/inet.h>
#include <errno.h>
#include <featheros.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

constexpr char Usage[] =
    "usage: deskshell [--log] [--dock] [--icons] [--apps DIR] [--pin ID,...] [--dock-size "
    "PIXELS] [--dock-position bottom|left|right] [--autohide] [--settings FILE] "
    "[--die-on-press] [--test-keys] "
    "[--clock TIME] [--cpu PERCENT] "
    "[--net ADDRESS] [--battery PERCENT[:charging|discharging|full]]\n";
constexpr char Help[] =
    "usage: deskshell [--log] [--dock] [--icons] [--apps DIR] [--pin ID,...] [--dock-size PIXELS]\n"
    "                 [--dock-position bottom|left|right] [--autohide] [--settings FILE]\n"
    "                 [--die-on-press] "
    "[--test-keys] [--clock TIME]\n"
    "                 [--cpu PERCENT] [--net ADDRESS] [--battery PERCENT[:STATE]]\n"
    "The desktop's shell: a client with the Shell role that `desktop --shell` starts. It attaches\n"
    "to the compositor and keeps a bar at the top of the screen; --dock adds the dock at the\n"
    "bottom, with the apps of --apps (default /system/apps), --pin ids kept in it and --dock-size\n"
    "32 to 64 (44) and --dock-position, defaults of the settings file's dock.items, dock.size and\n"
    "dock.position (the dock is at the bottom, or at the left or right edge); --autohide is the\n"
    "default of dock.autohide (the dock slides away until the pointer is at its edge). The file "
    "is\n"
    "--settings FILE (default $HOME/.config/desktop.conf): it sets the look, the dock and Do Not\n"
    "Disturb, and the dock's Keep and Remove are written to it. --log prints one line per state\n"
    "change as 'shell: <what>' ('attached', 'bar mapped 1024x28 exclusive 28 top', 'window 3 app 2 "
    "...', 'bar item clock \"Mon 30 Nov  09:41\" at 875,2 143x24', 'dock item win at 460,706 "
    "44x44 ...').\n"
    "--icons adds the desk's icons (Home, System, Trash) at the right and the menu of a right\n"
    "press on the desk, as desktop.icons and desktop.menu allow.\n"
    "--die-on-press ends the shell with SIGKILL at a press on the bar (a test of the restart).\n"
    "--test-keys registers Super+F9 (stop the shell), Super+F10 (kill the compositor) and\n"
    "Super+F11 (kill the shell), for the robustness tests, and implies --die-on-press.\n"
    "--clock 'YYYY-MM-DD HH:MM' (or with a T between, UTC) fixes the bar's clock, so that a\n"
    "picture can be reproduced: --cpu, --net and --battery fix what the CPU, network and battery "
    "items show.\n";

constexpr int ConnectTimeoutMs = 5000;

bool ParseOptions(int argc, char** argv, D::Shell::ShellOptions* options)
{
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--log") == 0)
        {
            options->log = true;
        }
        else if (strcmp(argv[i], "--dock") == 0)
        {
            options->dock = true;
        }
        else if (strcmp(argv[i], "--icons") == 0)
        {
            options->icons = true;
        }
        else if (strcmp(argv[i], "--apps") == 0 && i + 1 < argc)
        {
            options->apps = argv[++i];
        }
        else if (strcmp(argv[i], "--pin") == 0 && i + 1 < argc)
        {
            const std::string list = argv[++i];
            size_t start = 0;
            while (start <= list.size())
            {
                const size_t comma = std::min(list.find(',', start), list.size());
                if (comma > start)
                {
                    options->pinned.push_back(list.substr(start, comma - start));
                }
                start = comma + 1;
            }
        }
        else if (strcmp(argv[i], "--dock-size") == 0 && i + 1 < argc)
        {
            char* end = nullptr;
            const long size = strtol(argv[i + 1], &end, 10);
            if (end == argv[i + 1] || *end != '\0' || size < D::Shell::DockSizeMin ||
                size > D::Shell::DockSizeMax)
            {
                return false;
            }
            options->dock_size = static_cast<int32_t>(size);
            ++i;
        }
        else if (strcmp(argv[i], "--autohide") == 0)
        {
            options->dock_autohide = true;
        }
        else if (strcmp(argv[i], "--dock-position") == 0 && i + 1 < argc)
        {
            const std::string name = argv[++i];
            if (name == "bottom")
            {
                options->dock_position = D::Shell::DockPosition::Bottom;
            }
            else if (name == "left")
            {
                options->dock_position = D::Shell::DockPosition::Left;
            }
            else if (name == "right")
            {
                options->dock_position = D::Shell::DockPosition::Right;
            }
            else
            {
                return false;
            }
        }
        else if (strcmp(argv[i], "--settings") == 0 && i + 1 < argc)
        {
            options->settings_path = argv[++i];
        }
        else if (strcmp(argv[i], "--die-on-press") == 0)
        {
            options->die_on_press = true;
        }
        else if (strcmp(argv[i], "--test-keys") == 0)
        {
            options->test_keys = true;
            options->die_on_press = true;
        }
        else if (strcmp(argv[i], "--clock") == 0 && i + 1 < argc)
        {
            options->clock = argv[++i];
            int64_t seconds = 0;
            if (!D::Shell::ParseClock(options->clock, &seconds))
            {
                return false;
            }
        }
        else if (strcmp(argv[i], "--net") == 0 && i + 1 < argc)
        {
            options->net = argv[++i];
        }
        else if (strcmp(argv[i], "--battery") == 0 && i + 1 < argc)
        {
            D::Shell::BatteryState state;
            if (!D::Shell::ParseBatteryFixed(argv[++i], &state))
            {
                return false;
            }
            options->battery = state;
        }
        else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc)
        {
            char* end = nullptr;
            const long percent = strtol(argv[i + 1], &end, 10);
            if (end == argv[i + 1] || *end != '\0' || percent < 0 || percent > 100)
            {
                return false;
            }
            options->cpu = static_cast<int>(percent);
            ++i;
        }
        else
        {
            return false;
        }
    }
    return true;
}

bool ReadCpu(FeatherOS::Desktop::Shell::CpuSample* sample)
{
    FeatherOS::User::SystemInfo info;
    if (!FeatherOS::User::ReadSystemInfo(&info))
    {
        return false;
    }
    *sample = {info.uptime_milliseconds, 0, info.cpus};
    for (unsigned long long cpu = 0; cpu < info.cpus; ++cpu)
    {
        sample->busy_ms += info.busy_milliseconds[cpu];
    }
    return true;
}

FeatherOS::Desktop::Shell::BatteryState ReadBattery()
{
    char text[1024];
    FILE* file = fopen("/proc/battery", "r");
    if (file == nullptr)
    {
        return {};
    }
    const size_t length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    return FeatherOS::Desktop::Shell::ParseBattery(std::string_view(text, length));
}

std::string AddressText(int family, const void* address)
{
    char text[INET6_ADDRSTRLEN];
    return inet_ntop(family, address, text, sizeof(text)) != nullptr ? text : "";
}

FeatherOS::Desktop::Shell::NetworkState ReadNetworkState()
{
    FeatherOS::Desktop::Shell::NetworkState state;
    featheros_network settings;
    if (featheros_network_settings(nullptr, &settings, 0) < 0)
    {
        return state;
    }
    state.present = true;
    state.up = settings.link_up != 0;
    if (settings.ipv4_address.s_addr != 0)
    {
        state.address = AddressText(AF_INET, &settings.ipv4_address);
        state.gateway = AddressText(AF_INET, &settings.ipv4_gateway);
    }
    const in6_addr none = {};
    if (memcmp(&settings.ipv6_global, &none, sizeof(none)) != 0)
    {
        state.ipv6 = AddressText(AF_INET6, &settings.ipv6_global);
    }
    if (settings.name_server_count != 0)
    {
        const sockaddr_storage& server = settings.name_servers[0];
        state.dns =
            server.ss_family == AF_INET6
                ? AddressText(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(&server)->sin6_addr)
                : AddressText(AF_INET, &reinterpret_cast<const sockaddr_in*>(&server)->sin_addr);
    }
    return state;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    D::Shell::ShellOptions options;
    if (!ParseOptions(argc, argv, &options))
    {
        fputs(Usage, stderr);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "deskshell: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("shell"))
    {
        fprintf(stderr, "deskshell: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    options.read_cpu = ReadCpu;
    options.read_network = ReadNetworkState;
    options.read_battery = ReadBattery;
    options.read_sound = FeatherOS::Desktop::ReadSoundDevice;
    options.write_sound = FeatherOS::Desktop::WriteSoundDevice;
    D::Shell::ShellApp shell(application, connection, options);
    if (!shell.Start())
    {
        return 1;
    }
    return application.Run();
}

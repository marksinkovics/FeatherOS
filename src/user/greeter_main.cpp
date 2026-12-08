#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/greeter/app.h"
#include "user/desktop/shell/status.h"
#include "user/ui/application.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

constexpr int ConnectTimeoutMs = 5000;
constexpr char Usage[] = "usage: greeter [--clock TIME]\n";
constexpr char Help[] =
    "usage: greeter [--clock TIME]\n"
    "The lock screen and login screen (M43): a client of the Lock role that `desktop` starts as\n"
    "_greeter, with the channel to desktop on the descriptor FEATHER_GREETER names. It shows the\n"
    "card of the person desktop names, sends the password as one Attempt, and shows the verdict.\n"
    "--clock TIME (YYYY-MM-DD HH:MM) replaces the clock, for a reproducible picture.\n";

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    D::Greeter::AppOptions options;
    for (int i = 1; i < argc; ++i)
    {
        int64_t seconds = 0;
        if (strcmp(argv[i], "--clock") == 0 && i + 1 < argc &&
            D::Shell::ParseClock(argv[i + 1], &seconds))
        {
            options.clock = argv[++i];
        }
        else
        {
            fputs(Usage, stderr);
            return 1;
        }
    }
    const char* channel = getenv("FEATHER_GREETER");
    if (channel == nullptr || *channel == '\0')
    {
        fprintf(stderr, "greeter: FEATHER_GREETER is not set\n");
        return 1;
    }
    char* end = nullptr;
    const long descriptor = strtol(channel, &end, 10);
    if (*end != '\0' || descriptor < 3 || descriptor > 1000)
    {
        fprintf(stderr, "greeter: FEATHER_GREETER is not a descriptor\n");
        return 1;
    }
    options.channel = static_cast<int>(descriptor);
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "greeter: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("greeter"))
    {
        fprintf(stderr, "greeter: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    D::Greeter::GreeterApp app(application, connection, options);
    if (!app.Start())
    {
        return 1;
    }
    return application.Run();
}

#include "user/command_line.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/session/gate.h"
#include "user/screenshot/run.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

namespace
{

constexpr int ConnectTimeoutMs = 5000;

constexpr char Help[] =
    "usage: screenshot\n"
    "Saves a picture of the screen as a PNG. The desktop starts it (Super+Shift+3 and 4); run\n"
    "from a terminal it is not permitted to capture. What to take comes in the launch note:\n"
    "screen, rect X Y W H, or window ID [noshadow], then to=screenshots, pictures, documents\n"
    "or home.";

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    if (argc != 1)
    {
        fputs("usage: screenshot\n", stderr);
        return FeatherOS::Screenshot::ExitNotSaved;
    }
    // The note comes with the gate.
    FeatherOS::Desktop::Session::PassGate();
    FeatherOS::Desktop::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "screenshot: cannot connect to the compositor: %s\n", strerror(errno));
        return FeatherOS::Screenshot::ExitNotSaved;
    }
    const char* home = getenv("HOME");
    const time_t now = time(nullptr);
    FeatherOS::Screenshot::RunRequest request;
    request.note = FeatherOS::Desktop::Session::LaunchedWith().note;
    request.home = home != nullptr ? home : "";
    request.pid = getpid();
    localtime_r(&now, &request.time);
    FeatherOS::Screenshot::PosixFiles files;
    return FeatherOS::Screenshot::Run(peer, files, request);
}

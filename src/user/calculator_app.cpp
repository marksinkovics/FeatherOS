#include "user/apps/calc/view.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/window_host.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <string>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace Calc = FeatherOS::CalcApp;

constexpr char Usage[] = "usage: calculator [--log FILE]\n";
constexpr char Help[] =
    "usage: calculator [--log FILE]\n"
    "A calculator in a window of the compositor: the keypad by pointer or keyboard (digits,\n"
    "+ - * / %, Enter or =, Backspace, Escape for C). It computes exact fractions, so 0.1 + 0.2\n"
    "shows 0.3, and shows at most ten significant digits; dividing by zero shows Error until C.\n"
    "Super+C copies the display. The window is 250 x 340 and keeps that size.\n"
    "--log FILE writes the display to FILE after every key, one line each.\n";

constexpr int ConnectTimeoutMs = 2000;

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    const bool log = argc == 3 && strcmp(argv[1], "--log") == 0;
    if (argc > 1 && !log)
    {
        fputs(Usage, stderr);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "calculator: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("calculator"))
    {
        fprintf(stderr, "calculator: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Calculator", Calc::WindowSize);
    if (window == nullptr)
    {
        fprintf(stderr, "calculator: cannot open a window\n");
        return 1;
    }
    UI::WindowHost* host = application.HostOf(window);
    if (host != nullptr)
    {
        const auto width =
            static_cast<uint32_t>(UI::ScalePx(Calc::WindowSize.width, host->Scale()));
        const auto height =
            static_cast<uint32_t>(UI::ScalePx(Calc::WindowSize.height, host->Scale()));
        host->GetWindow().SetSizeLimits(width, height, width, height);
    }
    Calc::View view(*window, [&application, window] { application.Close(window); });
    FILE* log_file = log ? fopen(argv[2], "w") : nullptr;
    if (log_file != nullptr)
    {
        view.SetOnChange(
            [log_file](const std::string& display)
            {
                fprintf(log_file, "%s\n", display.c_str());
                fflush(log_file);
            });
    }
    application.SetMenus(view.Menus());
    const int status = application.Run();
    if (log_file != nullptr)
    {
        fclose(log_file);
    }
    return status;
}

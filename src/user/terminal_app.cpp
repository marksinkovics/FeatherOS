#include "user/apps/terminal/app.h"
#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/grid_view.h"
#include "user/apps/terminal/session.h"
#include "user/apps/terminal/system_pty.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/peer.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/session/gate.h"
#include "user/desktop/session/session_client.h"
#include "user/ui/application.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <string>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace T = FeatherOS::Apps::Terminal;
namespace Session = FeatherOS::Desktop::Session;

constexpr char Usage[] = "usage: terminal [--log FILE] [--cwd DIR] [--run PROGRAM [ARGUMENT...]]\n";
constexpr char Help[] =
    "usage: terminal [--log FILE] [--cwd DIR] [--run PROGRAM [ARGUMENT...]]\n"
    "A terminal in a window of the compositor: it runs $SHELL (else /system/shell) on a\n"
    "pseudo-terminal in the home folder, with TERM=feather. Ctrl+C goes to the shell; Super+C or\n"
    "Ctrl+Shift+C copies the selection, Super+V or Ctrl+Shift+V pastes, Super+N opens another\n"
    "window, Super+K clears the scrollback, Shift+Page Up and Page Down scroll. One process is\n"
    "one window; a note of the launch is typed into the shell. --log FILE appends the screen's\n"
    "text as 'snapshot PID ROWSxCOLUMNS' once the output has been quiet for a moment.\n"
    "--run runs PROGRAM and its arguments (the rest of the line) instead of the shell, in DIR\n"
    "when --cwd names one; the window closes when it exits.\n";

std::vector<std::string> g_run;
const char* g_cwd = nullptr;

constexpr int ConnectTimeoutMs = 2000;
constexpr uint32_t InitialRows = 24;
constexpr uint32_t InitialColumns = 80;

class SystemServices final : public T::Services
{
public:
    SystemServices(UI::Application& application, const char* log_path)
        : m_application(application), m_log(log_path)
    {
    }

    bool NewWindow() override
    {
        Session::Answer answer;
        return Session::AskLaunch("terminal", true, &answer) == Session::AskError::None &&
               answer.status == Session::LaunchStatus::Started;
    }

    void SetTitle(const std::string& title) override
    {
        if (UI::WindowHost* host = m_application.GetHost())
        {
            host->SetTitle(title.c_str());
        }
    }

    void LogScreen(const std::string& text) override
    {
        if (m_log == nullptr)
        {
            return;
        }
        const int descriptor = open(m_log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
        if (descriptor < 0)
        {
            return;
        }
        const std::string record = "snapshot " + std::to_string(getpid()) + "\n" + text + "\nend\n";
        size_t sent = 0;
        while (sent < record.size())
        {
            const ssize_t put = write(descriptor, record.data() + sent, record.size() - sent);
            if (put <= 0)
            {
                break;
            }
            sent += static_cast<size_t>(put);
        }
        close(descriptor);
    }

private:
    UI::Application& m_application;
    const char* m_log;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    const char* log_path = nullptr;
    for (int index = 1; index < argc; ++index)
    {
        if (strcmp(argv[index], "--log") == 0 && index + 1 < argc && log_path == nullptr)
        {
            log_path = argv[++index];
        }
        else if (strcmp(argv[index], "--cwd") == 0 && index + 1 < argc && g_cwd == nullptr)
        {
            g_cwd = argv[++index];
        }
        else if (strcmp(argv[index], "--run") == 0 && index + 1 < argc && g_run.empty())
        {
            g_run.assign(argv + index + 1, argv + argc);
            break;
        }
        else
        {
            fputs(Usage, stderr);
            return 1;
        }
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "terminal: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("terminal"))
    {
        fprintf(stderr, "terminal: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window =
        application.OpenWindow("Terminal", T::GridView::SizeFor(InitialRows, InitialColumns));
    if (window == nullptr)
    {
        fprintf(stderr, "terminal: cannot open a window\n");
        return 1;
    }
    const int32_t scale = application.GetHost()->Scale();
    const UI::Size smallest = T::GridView::SizeFor(4, 20, scale);
    const UI::Size largest =
        T::GridView::SizeFor(T::Emulator::MaximumRows, T::Emulator::MaximumColumns, scale);
    application.GetHost()->GetWindow().SetSizeLimits(
        static_cast<uint32_t>(smallest.width), static_cast<uint32_t>(smallest.height),
        static_cast<uint32_t>(largest.width), static_cast<uint32_t>(largest.height));
    T::SystemPty pty;
    if (!pty.Start(InitialRows, InitialColumns, g_cwd, g_run))
    {
        fprintf(stderr, "terminal: cannot start the shell: %s\n", strerror(errno));
        return 1;
    }
    T::Emulator emulator(InitialRows, InitialColumns);
    T::Session session(pty, emulator);
    SystemServices services(application, log_path);
    T::App app(*window, session, emulator, services,
               [&application, window] { application.Close(window); });
    window->SetCloseHandler([&app] { app.RequestClose(); });
    application.SetMenus(app.Menus());
    application.Watch(pty.Master(), app.Interest(), [&app](uint32_t) { app.Serve(); });
    app.SetOnInterest(
        [&application](uint32_t interest)
        {
            if (interest == 0)
            {
                application.Unwatch();
            }
            else
            {
                application.SetWatchInterest(interest);
            }
        });
    app.Start(Session::LaunchedWith().note);
    return application.Run();
}

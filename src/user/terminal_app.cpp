#include "user/apps/terminal/app.h"
#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/grid_view.h"
#include "user/apps/terminal/session.h"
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

constexpr char DefaultShell[] = "/system/shell";
constexpr char TermName[] = "feather";
constexpr int ConnectTimeoutMs = 2000;
constexpr uint32_t InitialRows = 24;
constexpr uint32_t InitialColumns = 80;
constexpr int SignalStatus = 128;

class SystemPty final : public T::Pty
{
public:
    ~SystemPty() override
    {
        if (m_master >= 0)
        {
            close(m_master);
        }
        if (m_child > 0 && !m_reaped)
        {
            const int64_t group = m_foreground;
            if (group > 0 && group != m_child)
            {
                kill(static_cast<pid_t>(group), SIGHUP);
            }
            kill(m_child, SIGHUP);
            int status = 0;
            waitpid(m_child, &status, WNOHANG);
        }
    }

    bool Start(uint32_t rows, uint32_t columns)
    {
        m_master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
        const char* name = m_master >= 0 && grantpt(m_master) == 0 && unlockpt(m_master) == 0
                               ? ptsname(m_master)
                               : nullptr;
        const int slave = name == nullptr ? -1 : open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (slave < 0)
        {
            return false;
        }
        SetSize(rows, columns);
        fcntl(m_master, F_SETFL, O_NONBLOCK);
        const bool started = Spawn(slave);
        close(slave);
        return started;
    }

    int Master() const
    {
        return m_master;
    }

    Io Read(char* buffer, size_t capacity, size_t* count) override
    {
        for (;;)
        {
            const ssize_t got = read(m_master, buffer, capacity);
            if (got > 0)
            {
                *count = static_cast<size_t>(got);
                return Io::Done;
            }
            if (got < 0 && errno == EINTR)
            {
                continue;
            }
            return got < 0 && errno == EAGAIN ? Io::WouldBlock : Io::Closed;
        }
    }

    Io Write(const char* bytes, size_t length, size_t* count) override
    {
        for (;;)
        {
            const ssize_t put = write(m_master, bytes, length);
            if (put > 0)
            {
                *count = static_cast<size_t>(put);
                return Io::Done;
            }
            if (put < 0 && errno == EINTR)
            {
                continue;
            }
            return put < 0 && errno == EAGAIN ? Io::WouldBlock : Io::Closed;
        }
    }

    void SetSize(uint32_t rows, uint32_t columns) override
    {
        winsize size{};
        size.ws_row = static_cast<unsigned short>(rows);
        size.ws_col = static_cast<unsigned short>(columns);
        tcsetwinsize(m_master, &size);
    }

    int64_t ForegroundGroup() override
    {
        const pid_t group = tcgetpgrp(m_master);
        m_foreground = group > 0 ? group : 0;
        return m_foreground;
    }

    int64_t ShellGroup() override
    {
        return m_child;
    }

    std::string ForegroundName() override
    {
        const int64_t group = ForegroundGroup();
        if (group <= 0)
        {
            return {};
        }
        const std::string path = "/proc/" + std::to_string(group) + "/status";
        const int descriptor = open(path.c_str(), O_RDONLY);
        if (descriptor < 0)
        {
            return {};
        }
        char text[256];
        const ssize_t got = read(descriptor, text, sizeof(text) - 1);
        close(descriptor);
        if (got <= 0)
        {
            return {};
        }
        text[got] = '\0';
        const char* line = strstr(text, "Name:");
        if (line == nullptr)
        {
            return {};
        }
        line += 5;
        while (*line == ' ' || *line == '\t')
        {
            ++line;
        }
        const char* end = line;
        while (*end != '\0' && *end != '\n')
        {
            ++end;
        }
        return std::string(line, static_cast<size_t>(end - line));
    }

    bool Poll(int* status) override
    {
        if (m_reaped)
        {
            return false;
        }
        int raw = 0;
        const pid_t done = waitpid(m_child, &raw, WNOHANG);
        if (done == 0)
        {
            return false;
        }
        m_reaped = true;
        if (done < 0)
        {
            *status = 1;
        }
        else
        {
            *status = WIFEXITED(raw) ? WEXITSTATUS(raw) : SignalStatus + WTERMSIG(raw);
        }
        return true;
    }

private:
    int m_master = -1;
    pid_t m_child = 0;
    int64_t m_foreground = 0;
    bool m_reaped = false;

    bool Spawn(int slave)
    {
        const char* shell_variable = getenv("SHELL");
        const std::string shell =
            shell_variable != nullptr && shell_variable[0] == '/' ? shell_variable : DefaultShell;
        const char* home = getenv("HOME");
        if (g_cwd != nullptr)
        {
            chdir(g_cwd);
        }
        else if (home != nullptr && home[0] == '/')
        {
            chdir(home);
        }
        std::vector<std::string> entries;
        for (char** entry = environ; *entry != nullptr; ++entry)
        {
            if (strncmp(*entry, "TERM=", 5) != 0 && strncmp(*entry, "FEATHER_GATE=", 13) != 0)
            {
                entries.push_back(*entry);
            }
        }
        entries.push_back(std::string("TERM=") + TermName);
        std::vector<char*> environment;
        environment.reserve(entries.size());
        for (std::string& entry : entries)
        {
            environment.push_back(entry.data());
        }
        environment.push_back(nullptr);
        std::vector<std::string> words = g_run.empty() ? std::vector<std::string>{shell} : g_run;
        std::vector<char*> arguments;
        arguments.reserve(words.size());
        for (std::string& word : words)
        {
            arguments.push_back(word.data());
        }
        arguments.push_back(nullptr);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, slave, STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, slave, STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, slave, STDERR_FILENO);
        posix_spawnattr_t attributes;
        posix_spawnattr_init(&attributes);
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
        const int error = posix_spawnp(&m_child, words[0].c_str(), &actions, &attributes,
                                       arguments.data(), environment.data());
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attributes);
        if (error != 0)
        {
            fprintf(stderr, "terminal: %s: %s\n", shell.c_str(), strerror(error));
        }
        return error == 0;
    }
};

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
    SystemPty pty;
    if (!pty.Start(InitialRows, InitialColumns))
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

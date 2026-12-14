#include "user/auth/account_files.h"
#include "user/auth/elevate.h"
#include "user/auth/login.h"
#include "user/auth/sha256.h"
#include "user/auth/verifier.h"
#include "user/command_line.h"
#include "user/desktop/portal/grants.h"
#include "user/desktop/session/accounts.h"
#include "user/desktop/session/autologin.h"
#include "user/desktop/session/console_keeper.h"
#include "user/desktop/session/directory_source.h"
#include "user/desktop/session/gate.h"
#include "user/desktop/session/launch_plan.h"
#include "user/desktop/session/session_config.h"
#include "user/keymap/keymap.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/removable.h"
#include "user/desktop/session/roles.h"
#include "user/desktop/session/session_server.h"
#include "user/desktop/session/session_sockets.h"
#include "user/desktop/session/supervisor.h"
#include "user/process_table.h"
#include "user/syscall.h"
#include "user/ui/portal_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <featheros/disk.h>
#include <featheros/framebuffer.h>
#include <featheros/security.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <dirent.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

using namespace FeatherOS::Desktop::Session;

constexpr char Usage[] =
    "usage: desktop [--apps DIR] [--compositor \"ARGS\"] [--shell \"PROGRAM ARGS\"] [--start "
    "ID[,ID...]]\n"
    "               [--start-assistive \"PROGRAM ARGS\"] [--no-watchdog] [--log]\n"
    "               [--grant-delay MS] [--shell-at-end] [--user NAME] [--greeter-user NAME]\n"
    "               [--greeter \"PROGRAM ARGS\"]\n";
constexpr char Help[] =
    "usage: desktop [--apps DIR] [--compositor \"ARGS\"] [--shell \"PROGRAM ARGS\"] [--start "
    "ID[,ID...]]\n"
    "               [--start-assistive \"PROGRAM ARGS\"] [--no-watchdog] [--log]\n"
    "Starts and watches the desktop (design M42 1.2): the compositor, which it tells who holds\n"
    "which role by process, then the shell, and the apps that are asked for. Meant for a console\n"
    "service, as a session leader. The compositor gets ARGS after --session-fd 3; a program of\n"
    "the session is granted by process, waits at a gate until the grant has been sent, and gets\n"
    "no descriptor but its own. A shell that ends is started again (at most every 30 s from the\n"
    "fifth end in a minute); a compositor that ends is started again, its shell, reader and\n"
    "portal too, and the apps live on and connect to it; after three ends in a minute a text\n"
    "shell runs on this console. SIGTERM logs\n"
    "out: the clients are asked to quit, then terminated after 5 s and killed 2 s later. It binds\n"
    "the abstract name feather-session (FEATHER_SESSION names another), retrying for 10 s, and\n"
    "never ends sooner than 3 s after it started. --apps names the folder of .app files\n"
    "(default /system/apps), --start starts that app once the compositor is ready (repeatable),\n"
    "--start-assistive runs a reader that holds the Assistive role, --no-watchdog does not kill a\n"
    "program with a role that the compositor calls stuck, --log prints each program that starts\n"
    "and ends. --grant-delay holds each grant back that long (a test hook: a program that does "
    "not\n"
    "wait at its gate then shows). --shell-at-end runs a text shell on this console after a log\n"
    "out and ends when it does, instead of ending at once. --user NAME starts that account's\n"
    "session at once, without the greeter (tests and boards without accounts); without it the\n"
    "screen is closed until the greeter has checked a password, and the other consoles are held.\n"
    "--greeter-user NAME runs the greeter as that account (default _greeter), --greeter names its\n"
    "program (default /system/greeter).";

constexpr char DefaultApps[] = "/system/apps";
constexpr char CompositorProgram[] = "/system/compositor";
constexpr char SessionConfigPath[] = "/etc/session";
constexpr char TextShellProgram[] = "/system/shell";
constexpr char PortalProgram[] = "/system/portal";
constexpr char DefaultSessionName[] = "feather-session";
constexpr int MaxPollMilliseconds = 100;
constexpr int PollMilliseconds = 50;
constexpr int64_t EndKillMilliseconds = 2000;
constexpr int GateDescriptor = 3;
constexpr int ControlDescriptor = 3;
constexpr int GreeterDescriptor = 4;
constexpr char GreeterVariable[] = "FEATHER_GREETER";
constexpr unsigned AccountBusyMilliseconds = 50;
// The ceiling of `RLIMIT_NOFILE`.
constexpr int MaxInheritedDescriptor = 1024;

volatile sig_atomic_t Terminated = 0;

void OnTerminate(int)
{
    Terminated = 1;
}

int64_t NowMilliseconds()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

// Double or single quotes group a word; a single-quoted word can hold double quotes, which the
// shell cannot pass through an option such as --compositor "... 'uitest --script f'".
bool Split(const std::string& text, std::vector<std::string>* words)
{
    size_t index = 0;
    while (index < text.size())
    {
        if (text[index] == ' ')
        {
            ++index;
            continue;
        }
        std::string word;
        char quote = '\0';
        while (index < text.size() && (quote != '\0' || text[index] != ' '))
        {
            const char c = text[index++];
            if (quote == '\0' && (c == '"' || c == '\''))
            {
                quote = c;
            }
            else if (c == quote)
            {
                quote = '\0';
            }
            else
            {
                word += c;
            }
        }
        if (quote != '\0')
        {
            return false;
        }
        words->push_back(std::move(word));
    }
    return true;
}

// What /proc says this process has used, for the log: a loop that spins shows in it.
unsigned long long CpuMilliseconds()
{
    char text[512];
    FeatherOS::User::ProcessInfo info = {};
    if (!FeatherOS::User::ReadSmallFile("/proc/self/status", text, sizeof(text)) ||
        !FeatherOS::User::ParseProcessStatus(text, &info))
    {
        return 0;
    }
    return info.cpu_milliseconds;
}

class TtyTerminal final : public Terminal
{
public:
    bool Save() override
    {
        m_saved = tcgetattr(STDIN_FILENO, &m_mode) == 0;
        return m_saved;
    }
    bool MakeDeaf() override
    {
        termios deaf = m_mode;
        deaf.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO | (m_signals ? 0 : ISIG));
        return m_saved && tcsetattr(STDIN_FILENO, TCSANOW, &deaf) == 0;
    }
    bool Restore() override
    {
        return m_saved && tcsetattr(STDIN_FILENO, TCSANOW, &m_mode) == 0;
    }
    bool FlushInput() override
    {
        return tcflush(STDIN_FILENO, TCIFLUSH) == 0;
    }
    bool HoldSwitch(bool on) override
    {
        return !FeatherOS::User::IsSyscallError(FeatherOS::User::TerminalControl(
            STDIN_FILENO, FeatherOS::User::TerminalControlHoldSwitch, on ? 1 : 0));
    }
    // A `--user` run is started from a shell and ended by its Ctrl+C.
    void KeepSignals()
    {
        m_signals = true;
    }

private:
    bool m_signals = false;
    termios m_mode = {};
    bool m_saved = false;
};

// FB_GET_INFO from tty1 moves the boot splash to its last stage (M38 1.7 rule 7).
void EndSplashStages()
{
    const int descriptor = open("/dev/fb0", O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return;
    }
    fb_info info = {};
    ioctl(descriptor, FB_GET_INFO, &info);
    close(descriptor);
}

class SystemHost final : public Host
{
public:
    SystemHost(bool log, int64_t grant_delay)
        : m_log(log), m_grant_delay(grant_delay), m_keeper(m_terminal)
    {
    }
    ~SystemHost() override
    {
        Close(&m_greeter);
        for (const Gate& gate : m_gates)
        {
            close(gate.write_end);
        }
        Close(&m_control);
        Close(&m_listener);
    }

    bool Spawn(const SpawnRequest& request, uint64_t* process) override;
    void OpenGate(uint64_t process) override;
    bool Reap(uint64_t* process, uint32_t* status) override;
    void Signal(uint64_t process, bool kill_it) override;
    int64_t Read(uint8_t* buffer, size_t capacity) override;
    int64_t Write(const uint8_t* bytes, size_t length) override;
    NameStatus BindName() override;
    bool IsSessionLeader() override;
    void Sync() override;
    bool Power(bool restart) override;
    bool LoadIdentity(uint32_t uid,
                      FeatherOS::Desktop::Session::SessionIdentity* identity) override;
    void Log(const char* text) override;
    bool GrantDrop(uint32_t uid, const DropGrant& drop) override;
    bool IdentifyDocument(int descriptor, const char* path, uint64_t* volume,
                          uint64_t* node) override;
    bool LoadGrants(uint32_t uid, GrantStore* store) override;
    bool SaveGrants(const SessionIdentity& identity, const GrantStore& store) override;
    bool PathExists(const std::string& path) override;
    void EndViewHolders(uint64_t origin) override;
    bool HasViewHolders(uint64_t origin) override;
    GrantFolder CheckGrantFolder(const std::string& path, std::string_view home) override;
    bool ViewHolds(uint64_t process, const std::vector<std::string>& paths) override;
    int64_t ReadGreeter(uint8_t* buffer, size_t capacity) override;
    int64_t WriteGreeter(const uint8_t* bytes, size_t length) override;
    bool LoadPerson(Person* person, uint32_t uid) override;
    int64_t Milliseconds() override
    {
        return NowMilliseconds();
    }
    bool DeafenConsole() override
    {
        return m_keeper.Deafen();
    }
    bool HoldConsoles(bool on) override
    {
        return m_keeper.Hold(on);
    }
    void PrepareLogin() override
    {
        m_keeper.PrepareLogin();
    }
    void CloseGreeter() override
    {
        Close(&m_greeter);
    }
    void Release()
    {
        m_keeper.Release();
    }
    void KeepSignals()
    {
        m_terminal.KeepSignals();
    }
    void SetGreeterAccount(uint32_t user, uint32_t group)
    {
        m_greeter_user = user;
        m_greeter_group = group;
    }
    int GreeterFd() const
    {
        return m_greeter;
    }

    int Control() const
    {
        return m_control;
    }
    int Listener() const
    {
        return m_listener;
    }
    // The end of a --grant-delay hold, 0 when there is none: until then Write takes nothing, so
    // polling for room to write would return at once, round after round.
    int64_t HoldUntil() const
    {
        return m_hold_until;
    }

private:
    struct Gate
    {
        pid_t process;
        int write_end;
    };

    static void Close(int* descriptor)
    {
        if (*descriptor >= 0)
        {
            close(*descriptor);
            *descriptor = -1;
        }
    }

    bool m_log;
    int64_t m_grant_delay;
    int64_t m_hold_until = 0;
    int m_control = -1;
    int m_listener = -1;
    int m_greeter = -1;
    uint32_t m_greeter_user = GreeterUser;
    uint32_t m_greeter_group = GreeterUser;
    TtyTerminal m_terminal;
    ConsoleKeeper m_keeper;
    std::vector<Gate> m_gates;
    std::vector<pid_t> m_live;
    pid_t m_text_shell = 0;
};

const char* KindWord(Kind kind)
{
    static const char* const Words[] = {"compositor", "shell",      "reader",
                                        "app",        "text shell", "greeter"};
    return Words[static_cast<size_t>(kind)];
}

// The entries of `grants` and libc's four devices; false when the kernel would refuse them.
bool SetView(posix_spawnattr_t* attributes, const std::vector<ViewGrant>& grants,
             feather_view_entry* out)
{
    feather_view_entry given[FEATHER_VIEW_MAXIMUM];
    if (grants.size() > FEATHER_VIEW_MAXIMUM)
    {
        return false;
    }
    for (size_t index = 0; index < grants.size(); ++index)
    {
        given[index] = {grants[index].path.c_str(), grants[index].access};
    }
    const int count = feather_view_with_devices(given, static_cast<int>(grants.size()), out,
                                                FEATHER_VIEW_MAXIMUM);
    return count > 0 && posix_spawnattr_setview_np(attributes, out, count) == 0;
}

// As the user, never as uid 0: `desktop` must not create inside a directory the user owns, where
// a link could send it elsewhere (S4 1.11). The exit status is ignored: a folder that exists
// fails harmlessly, and one that is missing makes the app's own spawn fail.
void MakeFolder(const SessionIdentity& identity, const std::string& path)
{
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    gid_t groups[FeatherOS::User::Auth::SessionGroupLimit] = {};
    for (size_t index = 0; index < identity.group_count; ++index)
    {
        groups[index] = identity.groups[index];
    }
    int error = posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    error = error != 0 ? error
                       : posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    error = error != 0 ? error
                       : posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    error = error != 0
                ? error
                : posix_spawnattr_setcredentials_np(&attributes, identity.account.uid,
                                                    identity.account.gid, groups,
                                                    static_cast<int>(identity.group_count), 077);
    error = error != 0 ? error : posix_spawnattr_setrights_np(&attributes, 0);
    error = error != 0 ? error : posix_spawnattr_setdirectory_np(&attributes, "/");
    char program[] = "/system/mkdir";
    std::string folder = path;
    char* arguments[] = {program, folder.data(), nullptr};
    char* environment[] = {nullptr};
    pid_t child = 0;
    if (error == 0 &&
        posix_spawn(&child, program, &actions, &attributes, arguments, environment) == 0)
    {
        int status = 0;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR)
        {
        }
    }
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
}

bool SystemHost::Spawn(const SpawnRequest& request, uint64_t* process)
{
    if (request.words.empty())
    {
        return false;
    }
    // The greeter is never uid 0, which `posix_spawn` would give it without credentials (security
    // 5.10): a refusal here, not a default.
    const bool greeter = request.kind == Kind::Greeter;
    if (greeter &&
        (m_greeter_user == 0 || m_greeter_group == 0 || StartUser(request.kind, 0) != GreeterUser))
    {
        printf("desktop: cannot start the greeter as uid 0\n");
        fflush(stdout);
        return false;
    }
    int channel_child = -1;
    int greeter_child = -1;
    int gate_read = -1;
    int gate_write = -1;
    if (request.control)
    {
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0)
        {
            return false;
        }
        const int mine = MoveToOwnRange(pair[0]);
        channel_child = MoveToOwnRange(pair[1]);
        const int flags = mine < 0 ? -1 : fcntl(mine, F_GETFL);
        if (mine < 0 || channel_child < 0 || flags < 0 ||
            fcntl(mine, F_SETFL, flags | O_NONBLOCK) != 0)
        {
            if (mine >= 0)
            {
                close(mine);
            }
            if (channel_child >= 0)
            {
                close(channel_child);
            }
            return false;
        }
        Close(&m_control);
        m_control = mine;
    }
    if (greeter)
    {
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0)
        {
            return false;
        }
        const int mine = MoveToOwnRange(pair[0]);
        greeter_child = MoveToOwnRange(pair[1]);
        const int flags = mine < 0 ? -1 : fcntl(mine, F_GETFL);
        if (mine < 0 || greeter_child < 0 || flags < 0 ||
            fcntl(mine, F_SETFL, flags | O_NONBLOCK) != 0)
        {
            if (mine >= 0)
            {
                close(mine);
            }
            if (greeter_child >= 0)
            {
                close(greeter_child);
            }
            return false;
        }
        Close(&m_greeter);
        m_greeter = mine;
    }
    if (request.gate)
    {
        int ends[2];
        if (pipe2(ends, O_CLOEXEC) != 0)
        {
            return false;
        }
        gate_read = MoveToOwnRange(ends[0]);
        gate_write = MoveToOwnRange(ends[1]);
        if (gate_read < 0 || gate_write < 0)
        {
            if (gate_read >= 0)
            {
                close(gate_read);
            }
            if (gate_write >= 0)
            {
                close(gate_write);
            }
            return false;
        }
        const char* bytes = request.gate_payload.data();
        size_t left = request.gate_payload.size();
        while (left > 0)
        {
            const ssize_t written = write(gate_write, bytes, left);
            if (written <= 0 && errno != EINTR)
            {
                close(gate_read);
                close(gate_write);
                return false;
            }
            if (written > 0)
            {
                bytes += written;
                left -= static_cast<size_t>(written);
            }
        }
    }
    const int gate_descriptor = GateDescriptor + static_cast<int>(request.documents.size());

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    int error = 0;
    const bool part_of_desktop =
        !request.as_user && (request.kind == Kind::Compositor || request.kind == Kind::Shell ||
                             request.kind == Kind::Reader);
    if (part_of_desktop)
    {
        // `desktop`'s own group, which holds the console: the screen can be taken only from the
        // foreground group, and Ctrl+C on this console reaches what it started, but not `desktop`
        // when it is the session's leader, which the kernel never interrupts.
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attributes, getpgrp());
    }
    if (request.kind == Kind::TextShell)
    {
        // A group of its own with the console: Ctrl+C and Ctrl+Z there are for the shell and what
        // it runs, not for `desktop`, which waits behind it.
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attributes, 0);
    }
    if (request.detached)
    {
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
        error = posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        error = error != 0
                    ? error
                    : posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        error = error != 0
                    ? error
                    : posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    }
    FeatherOS::User::ProcessCredentials own = {};
    if (FeatherOS::User::IsSyscallError(FeatherOS::User::ReadCredentials(&own)))
    {
        error = EIO;
    }
    else if (SetsRightsOnStart(request.kind, request.as_user))
    {
        error = posix_spawnattr_setrights_np(
            &attributes, RightsToStart(request.kind, own.rights, request.rights, request.as_user));
    }
    std::string home;
    if (error == 0 && request.as_user)
    {
        // I17: any failure here refuses the start; nothing falls back to `desktop`'s identity.
        const auto& identity = request.identity;
        const bool session_program = request.kind == Kind::Shell || request.kind == Kind::Reader ||
                                     request.kind == Kind::App;
        if (!session_program || identity.account.uid == 0 || identity.account.gid == 0 ||
            identity.group_count > FeatherOS::User::Auth::SessionGroupLimit)
        {
            error = EPERM;
        }
        else
        {
            gid_t groups[FeatherOS::User::Auth::SessionGroupLimit] = {};
            for (size_t index = 0; index < identity.group_count; ++index)
            {
                groups[index] = identity.groups[index];
            }
            error = posix_spawnattr_setcredentials_np(&attributes, identity.account.uid,
                                                      identity.account.gid, groups,
                                                      static_cast<int>(identity.group_count), 022);
        }
        if (error == 0)
        {
            home = identity.account.home[0] == '/' ? identity.account.home : "/";
            if (posix_spawnattr_setdirectory_np(&attributes, home.c_str()) != 0)
            {
                home = "/";
                error = posix_spawnattr_setdirectory_np(&attributes, "/");
            }
        }
    }
    feather_view_entry view_entries[FEATHER_VIEW_MAXIMUM];
    std::vector<ViewGrant> view = request.view;
    // The lock screen's clock reads the zone. A view entry of a missing path fails the spawn.
    if (greeter && access("/etc/timezone", F_OK) == 0)
    {
        view.push_back({"/etc/timezone", FeatherOS::User::ViewRead});
    }
    if (error == 0 && !view.empty() && !SetView(&attributes, view, view_entries))
    {
        error = EINVAL;
    }
    if (error == 0 && request.as_user)
    {
        for (const std::string& folder : request.folders)
        {
            MakeFolder(request.identity, folder);
        }
    }
    if (error == 0 && greeter)
    {
        error = posix_spawnattr_setcredentials_np(&attributes, m_greeter_user, m_greeter_group,
                                                  nullptr, 0, 077);
    }
    if (error == 0 && greeter_child >= 0)
    {
        error = posix_spawn_file_actions_adddup2(&actions, greeter_child, GreeterDescriptor);
    }
    if (error == 0 && channel_child >= 0)
    {
        error = posix_spawn_file_actions_adddup2(&actions, channel_child, ControlDescriptor);
    }
    for (size_t index = 0; error == 0 && index < request.documents.size(); ++index)
    {
        error = posix_spawn_file_actions_adddup2(&actions, request.documents[index],
                                                 GateDescriptor + static_cast<int>(index));
    }
    if (error == 0 && gate_read >= 0)
    {
        error = posix_spawn_file_actions_adddup2(&actions, gate_read, gate_descriptor);
    }

    // Nothing of the caller's environment but what a program of the session may see: a gate that
    // was set by whoever started `desktop` is not passed on, and this one names the pipe and this
    // process. The gate comes first, so that when the kernel's limits (1 KiB, 32 variables) leave
    // no room for all of the variables, the last ones are what goes.
    std::vector<std::string> variables;
    if (gate_read >= 0)
    {
        variables.push_back(std::string(GateVariable) + "=" +
                            GateValue(gate_descriptor, static_cast<long>(getpid())));
    }
    if (greeter_child >= 0)
    {
        variables.push_back(std::string(GreeterVariable) + "=" + std::to_string(GreeterDescriptor));
    }
    size_t home_variable = 0;
    if (request.as_user)
    {
        const auto& account = request.identity.account;
        home_variable = variables.size();
        variables.push_back("HOME=" + home);
        variables.push_back(std::string("USER=") + account.name);
        variables.push_back(std::string("LOGNAME=") + account.name);
        variables.push_back(std::string("SHELL=") + (account.shell[0] != '\0'
                                                         ? account.shell
                                                         : FeatherOS::User::Auth::DefaultShell));
        variables.push_back(std::string("PATH=") + FeatherOS::User::Auth::CommandPath);
    }
    for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry)
    {
        const std::string_view variable(*entry);
        const bool replaced =
            request.as_user && (variable.starts_with("HOME=") || variable.starts_with("USER=") ||
                                variable.starts_with("LOGNAME=") ||
                                variable.starts_with("SHELL=") || variable.starts_with("PATH="));
        if (!replaced && !variable.starts_with("FEATHER_GATE=") &&
            !variable.starts_with("FEATHER_GREETER="))
        {
            variables.emplace_back(variable);
        }
    }
    size_t dropped = 0;
    if (!FitEnvironment(&variables, &dropped))
    {
        error = E2BIG;
    }
    else if (dropped != 0)
    {
        printf("desktop: %zu variables of the environment left out of %s for the limits\n", dropped,
               KindWord(request.kind));
        fflush(stdout);
    }
    std::vector<char*> environment;
    environment.reserve(variables.size());
    for (std::string& variable : variables)
    {
        environment.push_back(variable.data());
    }
    environment.push_back(nullptr);
    std::vector<std::string> words = request.words;
    std::vector<char*> arguments;
    arguments.reserve(words.size());
    for (std::string& word : words)
    {
        arguments.push_back(word.data());
    }
    arguments.push_back(nullptr);

    pid_t child = 0;
    if (error == 0)
    {
        error = posix_spawn(&child, words[0].c_str(), &actions, &attributes, arguments.data(),
                            environment.data());
        // The kernel looks the home up as the child; one it cannot enter leaves the program at /.
        if (error != 0 && request.as_user && home != "/" &&
            posix_spawnattr_setdirectory_np(&attributes, "/") == 0)
        {
            std::string root_home = "HOME=/";
            environment[home_variable] = root_home.data();
            error = posix_spawn(&child, words[0].c_str(), &actions, &attributes, arguments.data(),
                                environment.data());
            if (error == 0)
            {
                Log("desktop: cannot enter the home of the session; started in /");
            }
        }
    }
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (channel_child >= 0)
    {
        close(channel_child);
    }
    if (greeter_child >= 0)
    {
        close(greeter_child);
    }
    if (gate_read >= 0)
    {
        close(gate_read);
    }
    if (error != 0)
    {
        if (greeter)
        {
            Close(&m_greeter);
        }
        if (gate_write >= 0)
        {
            close(gate_write);
        }
        if (request.control)
        {
            Close(&m_control);
        }
        printf("desktop: cannot start %s %s: %s\n", KindWord(request.kind), words[0].c_str(),
               strerror(error));
        fflush(stdout);
        return false;
    }
    if (gate_write >= 0)
    {
        m_gates.push_back({child, gate_write});
    }
    m_live.push_back(child);
    m_text_shell = request.kind == Kind::TextShell ? child : m_text_shell;
    if (gate_write >= 0 && m_grant_delay > 0)
    {
        m_hold_until = NowMilliseconds() + m_grant_delay;
    }
    *process = static_cast<uint64_t>(child);
    if (m_log)
    {
        printf("desktop: started %s %d\n", KindWord(request.kind), static_cast<int>(child));
        fflush(stdout);
    }
    return true;
}

void SystemHost::OpenGate(uint64_t process)
{
    for (size_t index = 0; index < m_gates.size(); ++index)
    {
        if (static_cast<uint64_t>(m_gates[index].process) == process)
        {
            close(m_gates[index].write_end);
            m_gates.erase(m_gates.begin() + static_cast<std::ptrdiff_t>(index));
            return;
        }
    }
}

bool SystemHost::Reap(uint64_t* process, uint32_t* status)
{
    for (size_t index = 0; index < m_live.size(); ++index)
    {
        const pid_t child = m_live[index];
        int raw = 0;
        const pid_t result = waitpid(child, &raw, WNOHANG | WUNTRACED);
        if (result == 0)
        {
            continue;
        }
        if (result == child && WIFSTOPPED(raw))
        {
            // The text shell is not a session leader, so Ctrl+Z at its prompt stops it, and
            // nothing else would ever continue it: this is the one place that waits for it.
            if (child == m_text_shell)
            {
                kill(child, SIGCONT);
            }
            continue;
        }
        uint32_t decoded = 255;
        if (result == child)
        {
            decoded = WIFSIGNALED(raw) ? 128 + static_cast<uint32_t>(WTERMSIG(raw))
                                       : static_cast<uint32_t>(WEXITSTATUS(raw));
        }
        if (m_log)
        {
            printf("desktop: process %d ended with %u\n", static_cast<int>(child), decoded);
            fflush(stdout);
        }
        m_live.erase(m_live.begin() + static_cast<std::ptrdiff_t>(index));
        m_text_shell = child == m_text_shell ? 0 : m_text_shell;
        OpenGate(static_cast<uint64_t>(child));
        *process = static_cast<uint64_t>(child);
        *status = std::min<uint32_t>(decoded, 255);
        return true;
    }
    return false;
}

void SystemHost::Signal(uint64_t process, bool kill_it)
{
    const pid_t child = static_cast<pid_t>(process);
    // Only a child that was started here and has not been reaped: never a group, never 0.
    if (child > 0 && std::find(m_live.begin(), m_live.end(), child) != m_live.end())
    {
        kill(child, kill_it ? SIGKILL : SIGTERM);
        if (!kill_it)
        {
            // A stopped process holds every signal but SIGKILL and SIGCONT until it continues.
            kill(child, SIGCONT);
        }
    }
}

int64_t SystemHost::Read(uint8_t* buffer, size_t capacity)
{
    if (m_control < 0)
    {
        return -1;
    }
    for (;;)
    {
        const ssize_t count = recv(m_control, buffer, capacity, MSG_DONTWAIT);
        if (count > 0)
        {
            return count;
        }
        if (count == 0)
        {
            return -1;
        }
        if (errno == EINTR)
        {
            continue;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    }
}

int64_t SystemHost::Write(const uint8_t* bytes, size_t length)
{
    if (m_control < 0)
    {
        return -1;
    }
    if (m_hold_until != 0 && NowMilliseconds() < m_hold_until)
    {
        return 0;
    }
    for (;;)
    {
        const ssize_t count = send(m_control, bytes, length, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (count >= 0)
        {
            return count;
        }
        if (errno == EINTR)
        {
            continue;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    }
}

int64_t SystemHost::ReadGreeter(uint8_t* buffer, size_t capacity)
{
    if (m_greeter < 0)
    {
        return -1;
    }
    for (;;)
    {
        const ssize_t count = recv(m_greeter, buffer, capacity, MSG_DONTWAIT);
        if (count > 0)
        {
            return count;
        }
        if (count == 0)
        {
            return -1;
        }
        if (errno == EINTR)
        {
            continue;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    }
}

int64_t SystemHost::WriteGreeter(const uint8_t* bytes, size_t length)
{
    if (m_greeter < 0)
    {
        return -1;
    }
    for (;;)
    {
        const ssize_t count = send(m_greeter, bytes, length, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (count >= 0)
        {
            return count;
        }
        if (errno == EINTR)
        {
            continue;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
    }
}

bool SystemHost::LoadPerson(Person* person, uint32_t uid)
{
    using namespace FeatherOS::User::Auth;
    static char passwd_text[AccountFileCapacity];
    static char group_text[AccountFileCapacity];
    static char shadow_text[AccountFileCapacity];
    const AccountFile passwd = ReadAccountFile("/etc/passwd", passwd_text, AccountBusyMilliseconds);
    const AccountFile group = ReadAccountFile("/etc/group", group_text, AccountBusyMilliseconds);
    const AccountFile shadow = ReadAccountFile("/etc/shadow", shadow_text, AccountBusyMilliseconds);
    const bool loaded = FeatherOS::Desktop::Session::LoadPerson(passwd, group, shadow, person, uid);
    SecureZero(shadow_text, sizeof(shadow_text));
    return loaded;
}

bool SystemHost::LoadIdentity(uint32_t uid, FeatherOS::Desktop::Session::SessionIdentity* identity)
{
    using namespace FeatherOS::User::Auth;
    static char passwd_text[AccountFileCapacity];
    static char group_text[AccountFileCapacity];
    const AccountFile passwd = ReadAccountFile("/etc/passwd", passwd_text, AccountBusyMilliseconds);
    const AccountFile group = ReadAccountFile("/etc/group", group_text, AccountBusyMilliseconds);
    return FeatherOS::Desktop::Session::LoadIdentity(passwd, group, uid, identity);
}

NameStatus SystemHost::BindName()
{
    if (m_listener >= 0)
    {
        return NameStatus::Bound;
    }
    const char* name = getenv("FEATHER_SESSION");
    if (name == nullptr || name[0] == '\0')
    {
        name = DefaultSessionName;
    }
    sockaddr_un address = {};
    const size_t length = strlen(name);
    if (length + 1 >= sizeof(address.sun_path))
    {
        return NameStatus::Failed;
    }
    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0)
    {
        return NameStatus::Failed;
    }
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, length);
    const auto size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length);
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), size) != 0 ||
        listen(listener, 16) != 0)
    {
        const bool taken = errno == EADDRINUSE;
        close(listener);
        return taken ? NameStatus::Taken : NameStatus::Failed;
    }
    m_listener = MoveToOwnRange(listener);
    // A connection that is gone by the time of the accept must not block the loop.
    const int flags = m_listener < 0 ? -1 : fcntl(m_listener, F_GETFL);
    if (flags < 0 || fcntl(m_listener, F_SETFL, flags | O_NONBLOCK) != 0)
    {
        Close(&m_listener);
        return NameStatus::Failed;
    }
    return NameStatus::Bound;
}

bool SystemHost::IsSessionLeader()
{
    return getsid(0) == getpid();
}

void SystemHost::Sync()
{
    sync();
}

bool SystemHost::Power(bool restart)
{
    return reboot(restart ? RB_AUTOBOOT : RB_POWER_OFF) == 0;
}

// One connection per drop, to the portal of the session's user only: a listener without
// `Service`, of another uid or with a view never gets the path.
bool SystemHost::GrantDrop(uint32_t uid, const DropGrant& drop)
{
    namespace UI = FeatherOS::UI;
    const int made = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (made < 0)
    {
        return false;
    }
    sockaddr_un name;
    memset(&name, 0, sizeof(name));
    name.sun_family = AF_UNIX;
    char text[48];
    const int length = snprintf(text, sizeof(text), "feather-user-portal-%u", uid);
    memcpy(name.sun_path + 1, text, static_cast<size_t>(length));
    FeatherOS::User::PeerCredentials credentials = {};
    socklen_t size = sizeof(credentials);
    const int result =
        connect(made, reinterpret_cast<sockaddr*>(&name),
                static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length)) == 0
            ? getsockopt(made, SOL_SOCKET, SO_PEERCRED_FEATHER, &credentials, &size)
            : -1;
    if (FeatherOS::Desktop::Portal::CheckListener(result, credentials, size, uid) !=
        FeatherOS::Desktop::Portal::PeerVerdict::Accepted)
    {
        close(made);
        Log("desktop: no portal took a drop grant");
        return false;
    }
    UI::PortalFrame frame = {static_cast<uint32_t>(UI::PortalOp::DropGrant),
                             sizeof(UI::PortalDropGrant)};
    UI::PortalDropGrant grant = {};
    grant.process = ProcessOf(drop.process_low, drop.process_high);
    grant.volume = (static_cast<uint64_t>(drop.volume_high) << 32) | drop.volume_low;
    grant.node = (static_cast<uint64_t>(drop.node_high) << 32) | drop.node_low;
    grant.drag = drop.drag;
    static_assert(sizeof(grant.path) == sizeof(drop.path));
    memcpy(grant.path, drop.path, sizeof(grant.path));
    char bytes[sizeof(frame) + sizeof(grant)];
    memcpy(bytes, &frame, sizeof(frame));
    memcpy(bytes + sizeof(frame), &grant, sizeof(grant));
    const bool sent =
        send(made, bytes, sizeof(bytes), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(bytes));
    if (!sent)
    {
        Log("desktop: a drop grant did not reach the portal");
    }
    close(made);
    return sent;
}

bool SystemHost::IdentifyDocument(int descriptor, const char* path, uint64_t* volume,
                                  uint64_t* node)
{
    struct stat held;
    struct stat named;
    if (fstat(descriptor, &held) != 0 || stat(path, &named) != 0 || held.st_dev != named.st_dev ||
        held.st_ino != named.st_ino || !S_ISREG(held.st_mode))
    {
        return false;
    }
    *volume = static_cast<uint64_t>(held.st_dev);
    *node = static_cast<uint64_t>(held.st_ino);
    return true;
}

namespace
{

constexpr size_t MaxGrantFileBytes = 16384;
constexpr size_t MaxViewText = 4096;
constexpr size_t MaxStatusText = 1024;
// About 10 s of passes 1 ms apart.
constexpr int MaxEndPasses = 10000;

std::string GrantFileOf(uint32_t uid)
{
    return std::string(GrantDirectory) + "/" + std::to_string(uid);
}

// The entry paths of /proc/<pid>/view; empty for none, an unconfined process or one that ended.
std::vector<std::string> ViewPathsOf(uint64_t process)
{
    const std::string path = "/proc/" + std::to_string(process) + "/view";
    const int descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return {};
    }
    std::string text;
    char chunk[512];
    ssize_t got = 0;
    while (text.size() < MaxViewText && (got = read(descriptor, chunk, sizeof(chunk))) > 0)
    {
        text.append(chunk, static_cast<size_t>(got));
    }
    close(descriptor);
    std::vector<std::string> paths;
    size_t start = 0;
    while (start < text.size())
    {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        // "rwx <path>"
        if (end > start + 4)
        {
            paths.emplace_back(text, start + 4, end - start - 4);
        }
        start = end + 1;
    }
    return paths;
}

// The ViewOrigin of a live process's /proc/<pid>/status; 0 for an unconfined process, one that
// ended or a zombie, which can start nothing.
uint64_t LiveViewOriginOf(long process)
{
    const std::string path = "/proc/" + std::to_string(process) + "/status";
    const int descriptor = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (descriptor < 0)
    {
        return 0;
    }
    char text[MaxStatusText] = {};
    size_t used = 0;
    ssize_t got = 0;
    while (used < sizeof(text) - 1 &&
           (got = read(descriptor, text + used, sizeof(text) - 1 - used)) > 0)
    {
        used += static_cast<size_t>(got);
    }
    close(descriptor);
    const char* state = strstr(text, "\nState:\t");
    const char* origin = strstr(text, "\nViewOrigin:\t");
    if (state == nullptr || origin == nullptr || state[sizeof("\nState:\t") - 1] == 'Z')
    {
        return 0;
    }
    return strtoull(origin + sizeof("\nViewOrigin:\t") - 1, nullptr, 10);
}

// Whether a live process with this view origin was seen; with `kill`, each one is sent SIGKILL.
bool ScanViewOrigin(uint64_t origin, bool kill_them)
{
    DIR* directory = opendir("/proc");
    if (directory == nullptr)
    {
        return false;
    }
    const long self = getpid();
    bool found = false;
    while (const dirent* entry = readdir(directory))
    {
        char* end = nullptr;
        const long pid = strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '\0' || pid <= 1 || pid == self ||
            LiveViewOriginOf(pid) != origin)
        {
            continue;
        }
        found = true;
        if (kill_them)
        {
            kill(static_cast<pid_t>(pid), SIGKILL);
        }
    }
    closedir(directory);
    return found;
}

} // namespace

bool SystemHost::LoadGrants(uint32_t uid, GrantStore* store)
{
    store->Parse({});
    const int descriptor = open(GrantFileOf(uid).c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (descriptor < 0)
    {
        return false;
    }
    struct stat status = {};
    std::string text;
    if (fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) && status.st_uid == 0)
    {
        char chunk[1024];
        ssize_t got = 0;
        while (text.size() < MaxGrantFileBytes &&
               (got = read(descriptor, chunk, sizeof(chunk))) > 0)
        {
            text.append(chunk, static_cast<size_t>(got));
        }
    }
    close(descriptor);
    if (store->Parse(text) != 0)
    {
        Log("desktop: a malformed grant line was skipped");
    }
    return true;
}

bool SystemHost::SaveGrants(const SessionIdentity& identity, const GrantStore& store)
{
    mkdir(GrantDirectory, 0755);
    struct stat folder = {};
    // Only a real directory of root's that nobody else may write: a rename into it cannot be sent
    // elsewhere.
    if (lstat(GrantDirectory, &folder) != 0 || !S_ISDIR(folder.st_mode) || folder.st_uid != 0 ||
        (folder.st_mode & 022) != 0)
    {
        return false;
    }
    const std::string target = GrantFileOf(identity.account.uid);
    const std::string temporary = target + ".new";
    unlink(temporary.c_str());
    const int descriptor =
        open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (descriptor < 0)
    {
        return false;
    }
    const std::string text = store.Format();
    size_t written = 0;
    while (written < text.size())
    {
        const ssize_t put = write(descriptor, text.data() + written, text.size() - written);
        if (put <= 0)
        {
            break;
        }
        written += static_cast<size_t>(put);
    }
    close(descriptor);
    if (written != text.size() || lchown(temporary.c_str(), 0, identity.account.gid) != 0 ||
        chmod(temporary.c_str(), 0640) != 0 || rename(temporary.c_str(), target.c_str()) != 0)
    {
        unlink(temporary.c_str());
        return false;
    }
    sync();
    return true;
}

bool SystemHost::PathExists(const std::string& path)
{
    struct stat status = {};
    return stat(path.c_str(), &status) == 0;
}

void SystemHost::EndViewHolders(uint64_t origin)
{
    if (origin == 0)
    {
        return;
    }
    // A holder may start another while /proc is read, so it is read again until a pass finds
    // none alive. A killed process can start nothing once it has died, so this ends.
    for (int pass = 0; ScanViewOrigin(origin, true); ++pass)
    {
        if (pass == MaxEndPasses)
        {
            Log("desktop: processes of a revoked view are still alive");
            return;
        }
        usleep(1000);
    }
}

GrantFolder SystemHost::CheckGrantFolder(const std::string& path, std::string_view home)
{
    std::string base(home);
    if (base.empty() || path.compare(0, base.size() + 1, base + "/") != 0)
    {
        base = "/media";
    }
    if (path.compare(0, base.size() + 1, base + "/") != 0)
    {
        return GrantFolder::Link;
    }
    size_t end = base.size();
    while (end < path.size())
    {
        end = path.find('/', end + 1);
        if (end == std::string::npos)
        {
            end = path.size();
        }
        struct stat status = {};
        if (lstat(path.substr(0, end).c_str(), &status) != 0)
        {
            return GrantFolder::Missing;
        }
        if (S_ISLNK(status.st_mode))
        {
            return GrantFolder::Link;
        }
    }
    return GrantFolder::Present;
}

bool SystemHost::ViewHolds(uint64_t process, const std::vector<std::string>& paths)
{
    const std::vector<std::string> held = ViewPathsOf(process);
    for (const std::string& path : paths)
    {
        if (std::find(held.begin(), held.end(), path) == held.end())
        {
            return false;
        }
    }
    return true;
}

bool SystemHost::HasViewHolders(uint64_t origin)
{
    return origin != 0 && ScanViewOrigin(origin, false);
}

void SystemHost::Log(const char* text)
{
    printf("%s\n", text);
    fflush(stdout);
}

struct Options
{
    std::string apps = DefaultApps;
    std::string compositor;
    std::string shell;
    std::string reader;
    std::vector<std::string> starts;
    bool watchdog = true;
    bool log = false;
    int64_t grant_delay = 0;
    bool shell_at_end = false;
    std::string user;
    std::string greeter_user;
    std::string greeter = "/system/greeter";
};

bool ParseOptions(int argc, char** argv, Options* options)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string key = argv[i];
        const bool has_value = i + 1 < argc;
        if (key == "--no-watchdog")
        {
            options->watchdog = false;
        }
        else if (key == "--log")
        {
            options->log = true;
        }
        else if (key == "--shell-at-end")
        {
            options->shell_at_end = true;
        }
        else if (key == "--grant-delay" && has_value)
        {
            unsigned long long milliseconds = 0;
            if (!FeatherOS::User::ParseUnsigned(argv[++i], &milliseconds) || milliseconds > 5000)
            {
                return false;
            }
            options->grant_delay = static_cast<int64_t>(milliseconds);
        }
        else if (key == "--user" && has_value)
        {
            options->user = argv[++i];
        }
        else if (key == "--greeter-user" && has_value)
        {
            options->greeter_user = argv[++i];
        }
        else if (key == "--greeter" && has_value)
        {
            options->greeter = argv[++i];
        }
        else if (key == "--apps" && has_value)
        {
            options->apps = argv[++i];
        }
        else if (key == "--compositor" && has_value)
        {
            options->compositor = argv[++i];
        }
        else if (key == "--shell" && has_value)
        {
            options->shell = argv[++i];
        }
        else if (key == "--start" && has_value)
        {
            // One or several ids, separated by commas.
            const std::string ids = argv[++i];
            for (size_t at = 0; at <= ids.size();)
            {
                size_t end = ids.find(',', at);
                end = end == std::string::npos ? ids.size() : end;
                options->starts.push_back(ids.substr(at, end - at));
                at = end + 1;
            }
        }
        else if (key == "--start-assistive" && has_value)
        {
            options->reader = argv[++i];
        }
        else
        {
            return false;
        }
    }
    return !options->apps.empty();
}

void RunTextShell(SystemHost& host)
{
    SpawnRequest request;
    request.kind = Kind::TextShell;
    request.words = {TextShellProgram};
    uint64_t process = 0;
    if (!host.Spawn(request, &process))
    {
        return;
    }
    // Not a blocking wait: the shell stops at Ctrl+Z at its prompt, and is continued here; a
    // SIGTERM to `desktop` reaches it, and a shell that does not end is killed.
    const auto child = static_cast<pid_t>(process);
    int64_t terminated_at = -1;
    bool killed = false;
    for (;;)
    {
        int status = 0;
        const pid_t result = waitpid(child, &status, WNOHANG | WUNTRACED);
        if (result == child && WIFSTOPPED(status))
        {
            kill(child, SIGCONT);
        }
        else if (result == child || (result < 0 && errno != EINTR))
        {
            return;
        }
        const int64_t now = NowMilliseconds();
        if (Terminated != 0 && terminated_at < 0)
        {
            terminated_at = now;
            kill(child, SIGTERM);
            kill(child, SIGCONT);
        }
        if (terminated_at >= 0 && !killed && now - terminated_at >= EndKillMilliseconds)
        {
            killed = true;
            kill(child, SIGKILL);
        }
        usleep(PollMilliseconds * 1000);
    }
}

bool BuildConfig(const Options& options, const Registry& registry, Config* config)
{
    config->watchdog = options.watchdog;
    config->compositor = {CompositorProgram, "--session-fd", std::to_string(ControlDescriptor)};
    if (const int32_t scale = ReadSessionScale(SessionConfigPath); scale != 1000)
    {
        config->compositor.insert(config->compositor.end(), {"--scale", std::to_string(scale)});
    }
    if (const uint8_t layout = ReadSessionKeymap(SessionConfigPath); layout != 0)
    {
        config->compositor.insert(config->compositor.end(),
                                  {"--keymap", FeatherOS::Keymap::LayoutName(layout)});
    }
    if (!Split(options.compositor, &config->compositor) || !Split(options.shell, &config->shell) ||
        !Split(options.reader, &config->reader) || !Split(options.greeter, &config->greeter))
    {
        fputs("desktop: an unclosed quote in an option\n", stderr);
        return false;
    }
    config->text_shell = {TextShellProgram};
    config->portal = {PortalProgram};
    if (!options.apps.empty() && options.apps[0] == '/')
    {
        config->portal.insert(config->portal.end(), {"--apps", options.apps});
    }
    for (const std::string& id : options.starts)
    {
        const AppEntry* entry = registry.Find(id);
        LaunchPlan plan;
        uint32_t status = 0;
        if (entry == nullptr || !PlanLaunch(*entry, 0, 0, &plan, &status))
        {
            printf("desktop: --start %s: %s\n", id.c_str(),
                   entry == nullptr ? "no such app" : "cannot be started");
            return false;
        }
        config->start.push_back(plan);
    }
    return true;
}

void LogAutologin(AutologinNote note, const char* name)
{
    switch (note)
    {
    case AutologinNote::None:
        return;
    case AutologinNote::Named:
        printf("desktop: automatic login of %s\n", name);
        break;
    case AutologinNote::Locked:
        printf("desktop: autologin=%s ignored: the account is locked\n", name);
        break;
    case AutologinNote::NotThePerson:
        printf("desktop: autologin=%s ignored: not the person of this desktop\n", name);
        break;
    case AutologinNote::Malformed:
        printf("desktop: autologin= ignored: malformed\n");
        break;
    case AutologinNote::NoAccounts:
        printf("desktop: autologin=%s ignored: the accounts could not be read\n", name);
        break;
    }
    fflush(stdout);
}

// docs/design/removable-mount.md: desktop's side of the removable executor, as uid 0 with Mount.
class SystemRemovableHost final : public RemovableHost
{
public:
    std::string Partitions() override
    {
        return ReadText("/proc/partitions");
    }

    std::string Mounts() override
    {
        return ReadText("/proc/mounts");
    }

    PathFacts Inspect(const char* path) override
    {
        PathFacts facts;
        struct stat status;
        if (lstat(path, &status) == 0)
        {
            facts.exists = true;
            facts.directory = S_ISDIR(status.st_mode);
            facts.owner = static_cast<uint32_t>(status.st_uid);
            facts.mode = static_cast<uint32_t>(status.st_mode & 07777);
        }
        return facts;
    }

    int MakeDirectory(const char* path) override
    {
        return mkdir(path, 0755) == 0 ? 0 : errno;
    }

    int RemoveDirectory(const char* path) override
    {
        return rmdir(path) == 0 ? 0 : errno;
    }

    int Mount(const MountPlan& plan) override
    {
        if (plan.flags != (FeatherOS::User::MountNoExecute | FeatherOS::User::MountOwner))
        {
            return EINVAL;
        }
        char owner[24];
        snprintf(owner, sizeof(owner), "owner=%u", plan.owner);
        const int result = mount(plan.source, plan.target, plan.type, MS_NOEXEC, owner);
        const int error = result == 0 ? 0 : errno;
        printf("desktop: mount %s at %s: %s\n", plan.source, plan.target,
               error == 0 ? "done" : strerror(error));
        fflush(stdout);
        return error;
    }

    int Unmount(const char* target) override
    {
        const int error = umount(target) == 0 ? 0 : errno;
        printf("desktop: unmount %s: %s\n", target, error == 0 ? "done" : strerror(error));
        fflush(stdout);
        return error;
    }

    int Eject(const char* disk) override
    {
        const int error = eject(disk) == 0 ? 0 : errno;
        printf("desktop: eject %s: %s\n", disk, error == 0 ? "done" : strerror(error));
        fflush(stdout);
        return error;
    }

private:
    static std::string ReadText(const char* path)
    {
        std::string text;
        const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
        if (descriptor < 0)
        {
            return text;
        }
        char buffer[1024];
        for (;;)
        {
            const ssize_t count = read(descriptor, buffer, sizeof(buffer));
            if (count <= 0 || text.size() > 65536)
            {
                break;
            }
            text.append(buffer, static_cast<size_t>(count));
        }
        close(descriptor);
        return text;
    }
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    // First thing: whatever descriptor the program that started `desktop` left open is not for
    // anything `desktop` starts, and is closed, not marked close-on-exec: the C library's spawn
    // puts an inherited number back with a plain dup2 after it acted on it, which would lose the
    // mark for the next program (3 is the one that matters). 0 to 2 are the console.
    for (int descriptor = 3; descriptor < MaxInheritedDescriptor; ++descriptor)
    {
        close(descriptor);
    }
    Options options;
    if (!ParseOptions(argc, argv, &options))
    {
        fputs(Usage, stderr);
        return 1;
    }
    // Nothing of a gate that whoever started `desktop` left in the environment is passed on.
    unsetenv(GateVariable);
    Registry registry;
    DirectorySource source(options.apps);
    registry.Load(source);
    if (options.log)
    {
        for (const std::string& problem : registry.Problems())
        {
            printf("desktop: %s\n", problem.c_str());
        }
    }
    Config config;
    if (!BuildConfig(options, registry, &config))
    {
        return 1;
    }
    struct sigaction action = {};
    action.sa_handler = OnTerminate;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);

    // The cap on live children starts at 16 and is not inherited; `Identity` raises it to the
    // 128 that MaxChildren counts against.
    const rlimit children = {MaxChildren, MaxChildren};
    if (setrlimit(RLIMIT_NPROC, &children) != 0)
    {
        printf("desktop: cannot raise the limit on children: %s\n", strerror(errno));
        fflush(stdout);
    }
    SystemHost host(options.log, options.grant_delay);
    if (!options.greeter_user.empty())
    {
        const passwd* account = getpwnam(options.greeter_user.c_str());
        if (account == nullptr || account->pw_uid == 0 || account->pw_gid == 0)
        {
            fputs("desktop: --greeter-user is not an account other than root\n", stderr);
            return 1;
        }
        host.SetGreeterAccount(account->pw_uid, account->pw_gid);
    }
    bool first_of_boot = false;
    if (options.user.empty())
    {
        first_of_boot = ClaimBootMarker(FeatherOS::User::Auth::AuthDirectory, "session", 0);
        EndSplashStages();
        config.boot_veil = true;
    }
    Person person;
    const bool person_loaded = host.LoadPerson(&person, FeatherOS::User::KeepId);
    if (!options.user.empty())
    {
        const passwd* account = getpwnam(options.user.c_str());
        if (account == nullptr)
        {
            fputs("desktop: --user names no account\n", stderr);
            return 1;
        }
        config.startup = {account->pw_uid, false, true};
        host.KeepSignals();
        config.can_unlock = person_loaded && person.account.uid == account->pw_uid &&
                            person.password == PersonPassword::Set;
    }
    else
    {
        const AutologinSetting setting = ReadSessionAutologin(SessionConfigPath);
        AutologinNote note = AutologinNote::None;
        const StartupLogin login =
            DecideStartup(setting, person_loaded, person, first_of_boot, &note);
        LogAutologin(note, setting.name);
        config.startup = {person_loaded ? person.account.uid : 0, login == StartupLogin::Automatic,
                          false};
    }
    FeatherOS::User::Auth::SecureZero(&person, sizeof(person));
    config.own_user = getuid();
    Supervisor supervisor(host, config);
    SystemRemovableHost removable;
    DesktopBackend backend(registry, supervisor, &removable);
    SessionServer server(backend);
    SessionSockets sockets(server);
    const int64_t started = NowMilliseconds();
    supervisor.Start(started);
    bool exit_asked = false;
    unsigned long long rounds = 0;
    for (;;)
    {
        ++rounds;
        int64_t now = NowMilliseconds();
        if (Terminated != 0 && !exit_asked)
        {
            exit_asked = true;
            supervisor.RequestExit(now);
        }
        supervisor.Step(now);
        now = NowMilliseconds();
        int code = 0;
        if (supervisor.Finished(now, &code))
        {
            // A `--user` run shares its terminal with whatever started it: the mode it had.
            if (config.startup.forced)
            {
                host.Release();
            }
            if (options.shell_at_end && code == 0 && Terminated == 0)
            {
                RunTextShell(host);
            }
            if (options.log)
            {
                printf("desktop: exit %d cpu %llu ms of %lld ms rounds %llu\n", code,
                       CpuMilliseconds(), static_cast<long long>(now - started), rounds);
                fflush(stdout);
            }
            return code;
        }
        // A grant that is held back (a test hook) waits for a time, not for room in the channel.
        const bool holding = now < host.HoldUntil();
        // Only a channel that can still carry something: a dead one reports hang-up at once, for
        // as long as it is open, and would turn the loop into a spin.
        std::vector<pollfd> waiting;
        waiting.push_back(
            {supervisor.ChannelOpen() ? host.Control() : -1,
             static_cast<short>(POLLIN | (supervisor.WantsWrite() && !holding ? POLLOUT : 0)), 0});
        sockets.Prepare(host.Listener(), now, &waiting);
        if (host.GreeterFd() >= 0)
        {
            waiting.push_back(
                {host.GreeterFd(),
                 static_cast<short>(POLLIN | (supervisor.GreeterWantsWrite() ? POLLOUT : 0)), 0});
        }
        // The children are polled, as `init` polls its services; the loop also wakes for the
        // channel, the connections and the supervisor's own deadlines.
        int timeout = MaxPollMilliseconds;
        for (const int64_t deadline :
             {supervisor.NextDeadline(), sockets.NextDeadline(), holding ? host.HoldUntil() : -1})
        {
            if (deadline >= 0)
            {
                timeout = std::min<int>(timeout, static_cast<int>(std::clamp<int64_t>(
                                                     deadline - now, 0, MaxPollMilliseconds)));
            }
        }
        const int ready = poll(waiting.data(), waiting.size(), timeout);
        if (ready < 0 && errno != EINTR)
        {
            printf("desktop: poll: %s\n", strerror(errno));
            return 1;
        }
        sockets.Dispatch(host.Listener(), waiting, NowMilliseconds());
    }
}

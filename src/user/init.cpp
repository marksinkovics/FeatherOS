#include "command_line.h"
#include "init_config.h"
#include "init_control.h"
#include "user/power_button.h"
#include "user/syscall_abi.h"
#include "user/auth/account_files.h"
#include "user/auth/first_accounts.h"
#include "user/auth/migration_files.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <spawn.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

using namespace FeatherOS::User;
using namespace FeatherOS::User::Init;

namespace
{

constexpr char BuiltInConfigPath[] = "/system/init.conf";
constexpr char DesktopConfigPath[] = "/system/init.desktop.conf";
constexpr char ServiceDirectory[] = "/etc/init.d";
constexpr char DisabledPath[] = "/etc/init.disabled";
constexpr char RetiredConfigPath[] = "/etc/init.conf";
constexpr uint64_t MaximumConfigSize = 2048;
constexpr uint32_t MaximumServiceFiles = 16;
constexpr uint64_t ServiceFileNameCapacity = 64;
constexpr uint64_t PollMilliseconds = 200;
constexpr char CrashesPath[] = "/proc/crashes";
constexpr char CrashHelperPath[] = "/system/hwreport";
constexpr unsigned CrashPollTicks = 5;
// Saves and attempts per boot: a stick that is full or missing cannot make init spawn forever.
constexpr unsigned MaximumCrashSaves = 5;
constexpr unsigned MaximumCrashAttempts = 20;
constexpr char EtcDirectory[] = "/etc";
constexpr char PasswdPath[] = "/etc/passwd";
constexpr char GroupPath[] = "/etc/group";
constexpr unsigned AccountBusyMilliseconds = 2000;
// The messages of a user= service, and nothing of tty1's keys.
constexpr char MessageConsole[] = "/dev/tty1";
constexpr char NullDevice[] = "/dev/null";
constexpr mode_t ServiceMask = 022;
constexpr char DisabledTemporaryPath[] = "/etc/init.disabled.tmp";
constexpr int ControlBacklog = 16;

const char* current_path = BuiltInConfigPath;
char config_text[MaximumConfigSize];
Configuration configuration;
Table control_table{&configuration, {}, 0};
Control control;
int control_listener = -1;
char passwd_text[Auth::AccountFileCapacity];
char group_text[Auth::AccountFileCapacity];
// Every service starts with the variables from the env lines. The entries point into the
// configuration's environment block.
char* environment_entries[MaximumEnvironmentVariables + 1];

void Report(const char* message, const Service& service)
{
    printf("init: %s%s\n", message, service.command);
}

enum class ReadResult : uint8_t
{
    Done,
    Missing,
    TooLarge,
};

ReadResult ReadConfig(const char* path, uint64_t* length_out)
{
    const int descriptor = open(path, O_RDONLY);
    if (descriptor < 0)
    {
        return ReadResult::Missing;
    }
    uint64_t length = 0;
    for (ssize_t count = 1; count > 0 && length < sizeof(config_text) - 1;
         length += static_cast<uint64_t>(count))
    {
        count = read(descriptor, config_text + length, sizeof(config_text) - 1 - length);
        if (count < 0)
        {
            count = 0;
        }
    }
    char extra = 0;
    const bool too_large = read(descriptor, &extra, 1) > 0;
    close(descriptor);
    *length_out = length;
    return too_large ? ReadResult::TooLarge : ReadResult::Done;
}

void IgnoreLine(void* /*context*/, uint64_t line_number)
{
    printf("init: %s: ignoring line %llu\n", current_path,
           static_cast<unsigned long long>(line_number));
}

void ReportDisabled(void* /*context*/, const Service& service)
{
    Report("/etc/init.disabled: not starting ", service);
    KeepDormant(&control_table, service);
}

const Reporter reporter{IgnoreLine, ReportDisabled, nullptr};

void ListEnvironment()
{
    uint64_t count = 0;
    char* const environment = configuration.environment;
    for (uint64_t offset = 0; environment[offset] != '\0';)
    {
        environment_entries[count++] = environment + offset;
        while (environment[offset++] != '\0')
        {
        }
    }
    environment_entries[count] = nullptr;
}

bool LoadBuiltIn(const char* path)
{
    current_path = path;
    uint64_t length = 0;
    const ReadResult result = ReadConfig(path, &length);
    if (result == ReadResult::TooLarge)
    {
        printf("init: %s: larger than %llu bytes\n", path,
               static_cast<unsigned long long>(MaximumConfigSize - 1));
        return false;
    }
    AddBuiltIn(&configuration, config_text, length, reporter);
    return configuration.service_count != 0;
}

bool LoadDesktopBuiltIn()
{
    if (LoadBuiltIn(DesktopConfigPath) && HoldsConsole(configuration))
    {
        return true;
    }
    printf("init: %s is missing or has no console; reading %s\n", DesktopConfigPath,
           BuiltInConfigPath);
    memset(&configuration, 0, sizeof(configuration));
    return false;
}

void LoadDisabled()
{
    current_path = DisabledPath;
    uint64_t length = 0;
    const ReadResult result = ReadConfig(DisabledPath, &length);
    if (result == ReadResult::TooLarge)
    {
        printf("init: %s: larger than %llu bytes; ignored\n", DisabledPath,
               static_cast<unsigned long long>(MaximumConfigSize - 1));
    }
    else if (result == ReadResult::Done)
    {
        DisableBuiltIns(&configuration, config_text, length, reporter);
    }
}

void LoadServiceFile(const char* name)
{
    char path[sizeof(ServiceDirectory) + ServiceFileNameCapacity];
    snprintf(path, sizeof(path), "%s/%s", ServiceDirectory, name);
    current_path = path;
    uint64_t length = 0;
    const ReadResult read_result = ReadConfig(path, &length);
    if (read_result == ReadResult::Missing)
    {
        printf("init: %s: cannot read it\n", path);
        return;
    }
    if (read_result == ReadResult::TooLarge)
    {
        printf("init: %s: larger than %llu bytes; skipped\n", path,
               static_cast<unsigned long long>(MaximumConfigSize - 1));
        return;
    }
    switch (AddServiceFile(&configuration, config_text, length, reporter))
    {
    case FileResult::Merged:
        break;
    case FileResult::Invalid:
        printf("init: %s: does not parse; skipped\n", path);
        break;
    case FileResult::TerminalTaken:
        printf("init: %s: a terminal is already held by another service; skipped\n", path);
        break;
    case FileResult::NoRoom:
        printf("init: %s: too many services or variables; skipped\n", path);
        break;
    }
}

void LoadServiceFiles()
{
    DIR* directory = opendir(ServiceDirectory);
    if (directory == nullptr)
    {
        return;
    }
    char names[MaximumServiceFiles][ServiceFileNameCapacity];
    uint32_t count = 0;
    while (const dirent* entry = readdir(directory))
    {
        if (entry->d_name[0] == '.' || entry->d_type == DT_DIR)
        {
            continue;
        }
        if (strlen(entry->d_name) >= ServiceFileNameCapacity || count == MaximumServiceFiles)
        {
            printf("init: %s/%s: too many files or a name too long; skipped\n", ServiceDirectory,
                   entry->d_name);
            continue;
        }
        uint32_t position = count++;
        for (; position != 0 && strcmp(names[position - 1], entry->d_name) > 0; --position)
        {
            strcpy(names[position], names[position - 1]);
        }
        strcpy(names[position], entry->d_name);
    }
    closedir(directory);
    for (uint32_t index = 0; index < count; ++index)
    {
        LoadServiceFile(names[index]);
    }
}

bool HasVariable(const char* name)
{
    const size_t length = strlen(name);
    const char* const environment = configuration.environment;
    for (uint64_t offset = 0; environment[offset] != '\0';)
    {
        if (strncmp(environment + offset, name, length) == 0 && environment[offset + length] == '=')
        {
            return true;
        }
        offset += strlen(environment + offset) + 1;
    }
    return false;
}

// As login does: the home directory when there is one, else the root. A HOME line in the
// configuration wins.
void SetHome()
{
    if (HasVariable("HOME"))
    {
        return;
    }
    struct stat status{};
    const bool has_home = stat("/home", &status) == 0 && S_ISDIR(status.st_mode);
    AppendVariable(configuration.environment, sizeof(configuration.environment),
                   &configuration.environment_used, &configuration.environment_count,
                   has_home ? "HOME=/home" : "HOME=/");
}

// A RAM root starts empty and no migration walks it, so the first user's home is made here.
void MakeRamHome()
{
    if (mkdir("/home/feather", 0755) == 0 && chown("/home/feather", 1000, 1000) != 0)
    {
        printf("init: cannot give /home/feather to its user: %s\n", strerror(errno));
    }
}

// Before any service: the accounts that user= is looked up in, and the directory of passwd's and
// sudo's locks, made before anyone else could make it.
void PrepareAccounts()
{
    if (Auth::CreateFirstAccounts(EtcDirectory) == Auth::FirstAccounts::Failed)
    {
        printf("init: cannot create the first accounts: %s\n", strerror(errno));
    }
    // It says itself what it could not do; the boot goes on. Not with the RAM /etc over the root:
    // the migration would walk a disk it cannot write the version to, at every boot.
    if (Auth::OnSameVolume("/", EtcDirectory))
    {
        Auth::MigrateDisk();
    }
    else
    {
        MakeRamHome();
    }
    if (!Auth::MakeAuthDirectory(Auth::AuthDirectory))
    {
        printf("init: cannot make %s\n", Auth::AuthDirectory);
    }
}

// The user, group and groups of user= as passwd and group have them now. False when there is no
// such user to be found: the service must not start as anyone else.
bool SetUser(posix_spawnattr_t* attributes, const char* name)
{
    const Auth::AccountFile passwd =
        Auth::ReadAccountFile(PasswdPath, passwd_text, AccountBusyMilliseconds);
    Auth::PasswdEntry account;
    if (!passwd.whole || !Auth::FindPasswdByName(passwd.text, passwd.length, name, &account))
    {
        return false;
    }
    const Auth::AccountFile group =
        Auth::ReadAccountFile(GroupPath, group_text, AccountBusyMilliseconds);
    uint32_t groups[Auth::SessionGroupLimit];
    const size_t count = Auth::SupplementaryGroups(group, account, groups);
    gid_t supplementary[Auth::SessionGroupLimit];
    for (size_t index = 0; index < count; ++index)
    {
        supplementary[index] = groups[index];
    }
    return posix_spawnattr_setcredentials_np(attributes, account.uid, account.gid, supplementary,
                                             static_cast<int>(count), ServiceMask) == 0;
}

// The view of view= and libc's devices. False when it cannot be built: the service must not
// start without the confinement it asked for. The arrays must live until the spawn.
bool SetView(posix_spawnattr_t* attributes, const char* text, ViewText* parsed,
             feather_view_entry* entries)
{
    if (!ParseView(text, strlen(text), parsed) || parsed->count > MaximumServiceViewEntries)
    {
        return false;
    }
    feather_view_entry given[MaximumServiceViewEntries];
    uint32_t used = 0;
    for (uint32_t index = 0; index < parsed->count; ++index)
    {
        // The RAM root of a boot without a disk has no /sbin; the kernel refuses a view naming a
        // missing path, so such an entry is left out rather than the service left unstarted.
        struct stat status;
        if (stat(parsed->entries[index].path, &status) != 0 && errno == ENOENT)
        {
            continue;
        }
        given[used++] = {parsed->entries[index].path, parsed->entries[index].access};
    }
    const int count = feather_view_with_devices(given, static_cast<int>(used), entries,
                                                static_cast<int>(MaximumViewEntries));
    return count > 0 && posix_spawnattr_setview_np(attributes, entries, count) == 0;
}

// 0 when /proc/power cannot be read.
unsigned long PowerButtonPresses()
{
    unsigned long presses = 0;
    return ReadPowerButton(&presses) ? presses : 0;
}

uint64_t MillisecondsSinceBoot()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

short SpawnFlags(Grouping grouping)
{
    switch (grouping)
    {
    case Grouping::Session:
        return POSIX_SPAWN_SETSID;
    case Grouping::OwnGroup:
        return POSIX_SPAWN_SETPGROUP;
    case Grouping::BackgroundGroup:
        return POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_BACKGROUND;
    case Grouping::Inherit:
        break;
    }
    return 0;
}

void Start(Service* service)
{
    char command[MaximumConsoleLineLength];
    memcpy(command, service->command, sizeof(command));
    char* words[MaximumArgumentCount + 1];
    size_t count = 0;
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    const Placement placement = PlacementOf(*service);
    posix_spawnattr_setflags(&attributes, SpawnFlags(placement.grouping));
    posix_spawn_file_actions_t file_actions;
    posix_spawn_file_actions_init(&file_actions);
    const bool has_user = service->user[0] != '\0';
    if (placement.stdio == Stdio::Terminal)
    {
        posix_spawn_file_actions_addopen(&file_actions, STDIN_FILENO, service->terminal, O_RDWR, 0);
        posix_spawn_file_actions_adddup2(&file_actions, STDIN_FILENO, STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&file_actions, STDIN_FILENO, STDERR_FILENO);
    }
    else if (placement.stdio == Stdio::NullAndConsole)
    {
        posix_spawn_file_actions_addopen(&file_actions, STDIN_FILENO, NullDevice, O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&file_actions, STDOUT_FILENO, MessageConsole, O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&file_actions, STDOUT_FILENO, STDERR_FILENO);
    }
    if (placement.only_stdio)
    {
        posix_spawnattr_setdescriptors_np(&attributes, STDERR_FILENO + 1);
    }
    if (service->has_rights)
    {
        posix_spawnattr_setrights_np(&attributes, service->rights);
    }
    ViewText view_text;
    feather_view_entry view_entries[MaximumViewEntries];
    const bool view_failed =
        service->view[0] != '\0' && !SetView(&attributes, service->view, &view_text, view_entries);
    pid_t process_id = 0;
    int error = 0;
    if (view_failed)
    {
        printf("init: no view for %s\n", service->command);
        error = EINVAL;
    }
    else if (has_user && !SetUser(&attributes, service->user))
    {
        printf("init: no user %s for %s\n", service->user, service->command);
        error = ENOENT;
    }
    else
    {
        const bool split = SplitCommandLine(command, words, MaximumArgumentCount + 1, &count) ==
                               SplitResult::Done &&
                           count != 0;
        error = split ? posix_spawnp(&process_id, words[0], &file_actions, &attributes, words,
                                     environment_entries)
                      : EINVAL;
    }
    posix_spawn_file_actions_destroy(&file_actions);
    posix_spawnattr_destroy(&attributes);
    if (error != 0)
    {
        // A shutdown that began since the service ended: nothing starts, and init is not told
        // why again.
        if (error != ESHUTDOWN)
        {
            printf("init: cannot start %s: %s\n", service->command, strerror(error));
        }
        if (service->keep && error != ESHUTDOWN)
        {
            DelayRestart(service, MillisecondsSinceBoot());
        }
        else
        {
            service->disabled = true;
        }
        return;
    }
    service->process_id = static_cast<uint64_t>(process_id);
    service->running = true;
}

// Saves a crash report to the log partition of a FeatherOS stick, if one is plugged in, when
// /proc/crashes counts a crash it has not seen. The helper runs on its own, so a slow stick never
// holds init up.
struct CrashWatch
{
    unsigned long long seen = 0;
    unsigned saves = 0;
    unsigned attempts = 0;
    unsigned ticks = 0;
    pid_t helper = 0;
};

bool ReadCrashTotal(unsigned long long* total)
{
    const int descriptor = open(CrashesPath, O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    char text[40];
    const ssize_t count = read(descriptor, text, sizeof(text) - 1);
    close(descriptor);
    if (count <= 0)
    {
        return false;
    }
    text[count] = '\0';
    constexpr char Prefix[] = "crashes ";
    if (strncmp(text, Prefix, sizeof(Prefix) - 1) != 0)
    {
        return false;
    }
    char* end = nullptr;
    *total = strtoull(text + sizeof(Prefix) - 1, &end, 10);
    return end != text + sizeof(Prefix) - 1;
}

void PollCrashes(CrashWatch* watch)
{
    if (watch->helper != 0)
    {
        int status = 0;
        if (waitpid(watch->helper, &status, WNOHANG) == 0)
        {
            return;
        }
        watch->helper = 0;
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        {
            ++watch->saves;
        }
    }
    if (++watch->ticks % CrashPollTicks != 0 || watch->saves >= MaximumCrashSaves ||
        watch->attempts >= MaximumCrashAttempts)
    {
        return;
    }
    unsigned long long total = 0;
    if (!ReadCrashTotal(&total) || total <= watch->seen)
    {
        return;
    }
    watch->seen = total;
    ++watch->attempts;
    char program[] = "hwreport";
    char option[] = "--crash";
    char* arguments[] = {program, option, nullptr};
    pid_t helper = 0;
    if (posix_spawn(&helper, CrashHelperPath, nullptr, nullptr, arguments, environment_entries) ==
        0)
    {
        watch->helper = helper;
    }
}

void ReportExit(const Service& service, int status)
{
    if (WIFSIGNALED(status))
    {
        printf("init: %s ended by signal %d\n", service.command, WTERMSIG(status));
        return;
    }
    printf("init: %s exited with status %d\n", service.command, WEXITSTATUS(status));
}

bool ControlStart(void* /*context*/, Service* service)
{
    Start(service);
    return service->running;
}

void ControlSignal(void* /*context*/, uint64_t process, bool force)
{
    kill(static_cast<pid_t>(process), force ? SIGKILL : SIGTERM);
}

bool ReadDisabled(void* /*context*/, char* text, uint64_t capacity, uint64_t* length)
{
    const int file = open(DisabledPath, O_RDONLY);
    if (file < 0)
    {
        *length = 0;
        return errno == ENOENT;
    }
    uint64_t used = 0;
    bool done = false;
    bool failed = false;
    while (!done && !failed)
    {
        const ssize_t count = read(file, text + used, static_cast<size_t>(capacity - used + 1));
        failed = count < 0;
        done = count == 0;
        used += failed ? 0 : static_cast<uint64_t>(count);
        // One byte more than the capacity read means the file is larger than init reads.
        failed = failed || used > capacity;
    }
    close(file);
    *length = used;
    return !failed;
}

bool WriteTemporary(void* /*context*/, const char* text, uint64_t length)
{
    const int file = open(DisabledTemporaryPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file < 0)
    {
        return false;
    }
    uint64_t written = 0;
    while (written < length)
    {
        const ssize_t count = write(file, text + written, static_cast<size_t>(length - written));
        if (count <= 0)
        {
            close(file);
            return false;
        }
        written += static_cast<uint64_t>(count);
    }
    return close(file) == 0;
}

bool ReplaceDisabled(void* /*context*/)
{
    return rename(DisabledTemporaryPath, DisabledPath) == 0;
}

void DiscardTemporary(void* /*context*/)
{
    unlink(DisabledTemporaryPath);
}

const Host control_host{nullptr,        ControlStart,    ControlSignal,   ReadDisabled,
                        WriteTemporary, ReplaceDisabled, DiscardTemporary};

int ControlAccept(void* /*context*/, bool* root)
{
    const int connection =
        accept4(control_listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (connection < 0)
    {
        return -1;
    }
    FeatherOS::User::PeerCredentials peer{};
    socklen_t size = sizeof(peer);
    *root = getsockopt(connection, SOL_SOCKET, SO_PEERCRED_FEATHER, &peer, &size) == 0 &&
            peer.user == 0 && peer.real_user == 0;
    return connection;
}

int64_t ControlRead(void* /*context*/, int connection, uint8_t* buffer, uint64_t capacity)
{
    const ssize_t count = recv(connection, buffer, static_cast<size_t>(capacity), MSG_DONTWAIT);
    if (count >= 0)
    {
        return count;
    }
    return errno == EAGAIN || errno == EWOULDBLOCK ? -1 : -2;
}

void ControlWrite(void* /*context*/, int connection, const uint8_t* reply, uint64_t length)
{
    send(connection, reply, static_cast<size_t>(length), MSG_DONTWAIT | MSG_NOSIGNAL);
}

void ControlClose(void* /*context*/, int connection)
{
    close(connection);
}

const Transport control_transport{nullptr, ControlAccept, ControlRead, ControlWrite, ControlClose};

void OpenControl()
{
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, ControlName, sizeof(ControlName) - 1);
    const auto size =
        static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + sizeof(ControlName) - 1);
    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener >= 0 && bind(listener, reinterpret_cast<sockaddr*>(&address), size) == 0 &&
        listen(listener, ControlBacklog) == 0)
    {
        control_listener = listener;
        return;
    }
    printf("init: no control socket: %s\n", strerror(errno));
    if (listener >= 0)
    {
        close(listener);
    }
}

} // namespace

constexpr char Help[] = "usage: init [desktop|recovery]\n"
                        "The first process: starts the services of the built-in\n"
                        "/system/init.conf and of each file in /etc/init.d/ (in name order, one\n"
                        "replacing the built-in service that runs the same program), minus the\n"
                        "built-in programs named in /etc/init.disabled, with their env\n"
                        "variables (HOME is /home when it exists, else /, unless a file sets\n"
                        "it), and restarts those that exit. Before them it writes the first\n"
                        "accounts into /etc if none were ever stored, and makes /tmp/.auth.\n"
                        "The kernel runs it at boot, with the word recovery when the kernel\n"
                        "command line has it: then init reads no configuration, makes no\n"
                        "accounts and starts only a uid 0 shell on /dev/tty1. With desktop (the\n"
                        "kernel's session=desktop) it reads /system/init.desktop.conf instead of\n"
                        "/system/init.conf when that has a console. Outside recovery it\n"
                        "listens on the abstract socket feather-init: `service` lists the\n"
                        "services for anyone and, for uid 0, starts, stops, restarts, enables\n"
                        "and disables the ones that are not consoles, logins or restart=keep.";

int main(int argc, char** argv)
{
    if (HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    const bool recovery = argc > 1 && strcmp(argv[1], "recovery") == 0;
    const bool desktop = argc > 1 && strcmp(argv[1], "desktop") == 0;
    if (recovery)
    {
        puts("init: recovery: a uid 0 shell on /dev/tty1, no services");
        AddBuiltIn(&configuration, RecoveryConfig, strlen(RecoveryConfig), reporter);
    }
    else
    {
        if (!(desktop && LoadDesktopBuiltIn()) && !LoadBuiltIn(BuiltInConfigPath))
        {
            printf("init: cannot use %s; starting a login\n", BuiltInConfigPath);
            AddBuiltIn(&configuration, FallbackConfig, strlen(FallbackConfig), reporter);
        }
        LoadDisabled();
        LoadServiceFiles();
        if (EnsureConsole(&configuration, reporter))
        {
            puts("init: no console service; starting a login on /dev/tty1");
        }
        struct stat retired{};
        if (stat(RetiredConfigPath, &retired) == 0)
        {
            printf("init: %s is not read any more; put services in %s/\n", RetiredConfigPath,
                   ServiceDirectory);
        }
    }
    SetHome();
    ListEnvironment();
    if (!recovery)
    {
        PrepareAccounts();
    }

    if (!recovery)
    {
        OpenControl();
    }

    // One-shot services run in order and keep the console while they do.
    for (uint32_t index = 0; index < configuration.service_count; ++index)
    {
        Service& service = configuration.services[index];
        if (service.policy != Policy::Once)
        {
            continue;
        }
        Start(&service);
        const auto process_id = static_cast<pid_t>(service.process_id);
        int status = 0;
        if (service.running && waitpid(process_id, &status, 0) == process_id && status != 0)
        {
            ReportExit(service, status);
        }
        service.running = false;
    }
    for (uint32_t index = 0; index < configuration.service_count; ++index)
    {
        if (configuration.services[index].policy != Policy::Once)
        {
            Start(&configuration.services[index]);
        }
    }

    // The desktop is to ask before shutting down; until it does, only a text session acts.
    const unsigned long presses_at_start = desktop ? 0 : PowerButtonPresses();
    CrashWatch crash_watch;
    for (;;)
    {
        usleep(PollMilliseconds * 1000);
        if (!recovery)
        {
            PollCrashes(&crash_watch);
        }
        if (!desktop && PowerButtonPresses() > presses_at_start)
        {
            puts("init: power button pressed; shutting down");
            reboot(RB_POWER_OFF);
        }
        if (control_listener >= 0)
        {
            Pump(&control, &control_table, control_host, control_transport,
                 MillisecondsSinceBoot());
        }
        SweepStops(&control_table, MillisecondsSinceBoot(), control_host);
        for (uint32_t index = 0; index < configuration.service_count; ++index)
        {
            Service& service = configuration.services[index];
            int status = 0;
            if (!service.running)
            {
                if (TakeDueRestart(&service, MillisecondsSinceBoot()))
                {
                    Report("restarting ", service);
                    Start(&service);
                }
                continue;
            }
            if (waitpid(static_cast<pid_t>(service.process_id), &status, WNOHANG) == 0)
            {
                continue;
            }
            service.running = false;
            ReportExit(service, status);
            switch (AfterExitOrStop(&service, MillisecondsSinceBoot()))
            {
            case Exit::Now:
                Report("restarting ", service);
                Start(&service);
                break;
            case Exit::Later:
                Report("restarted too often; waiting 10 s for ", service);
                break;
            case Exit::Never:
                Report("restarted too often; disabled ", service);
                service.disabled = true;
                break;
            case Exit::Stopped:
                break;
            }
        }
    }
}

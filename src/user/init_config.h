#ifndef FEATHEROS_USER_INIT_CONFIG_H
#define FEATHEROS_USER_INIT_CONFIG_H

#include "auth/accounts.h"
#include "process.h"
#include "security_names.h"

#include <stdint.h>

// The built-in /system/init.conf and each file of /etc/init.d/: one service per line as "<policy>
// <command line>", "console <terminal> <command line>" (or "login <terminal> ..."), or "env
// NAME=value" for a variable in every service's environment. Words of the form key=value before
// the command are options: user=<name>, rights=<list>, view=<path>:<rwx>,... (security_names.h)
// and restart=keep (docs/design/security.md 4.6; the view is docs/design/security-S4.md 9). '#'
// starts a comment line. /etc/init.disabled names built-in services not to start.
namespace FeatherOS::User::Init
{

enum class Policy : uint8_t
{
    // Runs to completion before the next line starts.
    Once,
    // Runs once in the background, started after every Once line has finished; not restarted.
    Later,
    // Runs in the background and restarts when it exits.
    Respawn,
    // Holds its terminal as a session leader and restarts when it exits; one per terminal.
    Console,
    // As Console, but it leads no session: its group is its own and the terminal is only its
    // descriptors 0 to 2.
    Login,
};

constexpr uint32_t MaximumServices = 16;
// A view of 16 entries holds libc's four devices as well (feather_view_with_devices).
constexpr uint32_t DeviceViewEntries = 4;
constexpr uint32_t MaximumServiceViewEntries = MaximumViewEntries - DeviceViewEntries;
constexpr uint64_t MaximumTerminalPathLength = 32;
// A service that exits this often within the window is disabled instead of restarted.
constexpr uint32_t MaximumRestarts = 5;
constexpr uint64_t RestartWindowMilliseconds = 10000;

struct Service
{
    Policy policy;
    char command[MaximumConsoleLineLength];
    // A console or login service's terminal, such as /dev/tty1; empty for the others.
    char terminal[MaximumTerminalPathLength];
    // user=; empty for uid 0. Looked up when the service starts.
    char user[Auth::MaximumNameLength + 1];
    // rights=, when has_rights; else what the kernel gives that user.
    uint64_t rights;
    bool has_rights;
    // view=, the text of at most MaximumServiceViewEntries entries; empty for no view (the
    // service is not confined). init adds the devices of libc's feather_view_with_devices.
    char view[MaximumViewTextLength];
    // restart=keep.
    bool keep;
    // A keep service that exits too often: when its next start is due (0: none waits), and
    // whether its last start waited.
    uint64_t restart_at;
    bool throttled;
    uint64_t process_id;
    uint64_t window_start;
    uint32_t restarts;
    bool running;
    bool disabled;
    // Comes from /system/init.conf, so /etc/init.disabled and a same-named /etc/init.d service can
    // remove it.
    bool built_in;
    // Named in /etc/init.disabled: not started at boot (init_control.h).
    bool boot_disabled;
    // Asked to stop: SIGTERM is sent, and SIGKILL once kill_at (milliseconds since boot) passes.
    bool stopping;
    bool restart_after_stop;
    uint64_t kill_at;
    // Stopped by request: not restarted.
    bool stopped;
};

struct Configuration
{
    Service services[MaximumServices];
    uint32_t service_count;
    // The kernel's environment format, which also enforces its limits.
    char environment[MaximumEnvironmentSize];
    uint64_t environment_used;
    uint64_t environment_count;
};

struct Reporter
{
    void (*ignored_line)(void* context, uint64_t line);
    void (*disabled)(void* context, const Service& service);
    void* context;
};

enum class FileResult : uint8_t
{
    Merged,
    // A line did not parse; the file contributes nothing.
    Invalid,
    // A console or login service names a terminal another /etc/init.d service holds.
    TerminalTaken,
    // More services or variables than fit.
    NoRoom,
};

enum class LineKind : uint8_t
{
    Empty,
    Service,
    // An env line; service->command holds its "NAME=value".
    Variable,
    Invalid,
};

bool Matches(const char* text, uint64_t length, const char* word);

// Parses line[0, length), which holds no newline.
LineKind ParseLine(const char* line, uint64_t length, Service* service);

// Appends entry to an environment block of capacity bytes holding used bytes before its final
// terminator. False if it does not fit.
bool AppendVariable(char* block, uint64_t capacity, uint64_t* used, uint64_t* count,
                    const char* entry);

// Replaces NAME's earlier value if there is one; false, leaving the block as it was, if it does
// not fit.
bool SetVariable(char* block, uint64_t capacity, uint64_t* used, uint64_t* count,
                 const char* entry);

// The program a service runs: the first word of its command without its directory.
void ProgramName(const Service& service, char* name, uint64_t capacity);

// What /etc/init.disabled and the control socket call a service: its terminal if it holds one, else
// its program name. Truncated to capacity - 1 bytes.
void ServiceName(const Service& service, char* name, uint64_t capacity);

// The one service of the recovery boot: /system comes first so a damaged /bin cannot supply the
// shell, and nothing asks who is at the keyboard (5.12 of docs/design/security.md).
extern const char RecoveryConfig[];

// What init starts when /system/init.conf cannot be used or no console is left: a login, never a
// uid 0 shell (I22), by a path that /bin cannot shadow.
extern const char FallbackConfig[];

// Adds the built-in services and variables of text one line at a time; a line that does not parse,
// repeats a terminal or does not fit is reported and skipped.
void AddBuiltIn(Configuration* config, const char* text, uint64_t length, const Reporter& reporter);

// Removes each built-in service named by a line of text (a program name, or a terminal such as
// /dev/tty2), reporting it. Returns how many were removed.
uint32_t DisableBuiltIns(Configuration* config, const char* text, uint64_t length,
                         const Reporter& reporter);

// Adds the services and variables of one /etc/init.d file in order, as a whole or not at all. A
// service replaces the built-in ones with the same program (a console or login: the same
// terminal); the
// variables replace earlier ones of the same name.
FileResult AddServiceFile(Configuration* config, const char* text, uint64_t length,
                          const Reporter& reporter);

// Adds a login on /dev/tty1 when no console or login service exists; true if it did. Never a
// uid 0 shell: that is what the word recovery is for.
bool EnsureConsole(Configuration* config, const Reporter& reporter);

// Whether any service holds a terminal, the test `init desktop` applies to
// /system/init.desktop.conf before using it instead of /system/init.conf.
bool HoldsConsole(const Configuration& config);

enum class Grouping : uint8_t
{
    Inherit,
    OwnGroup,
    // A group of its own that does not take the terminal.
    BackgroundGroup,
    Session,
};

enum class Stdio : uint8_t
{
    Inherit,
    // The service's terminal as 0, 1 and 2.
    Terminal,
    // /dev/null as 0 and the console, for writing only, as 1 and 2: messages stay and tty1's keys
    // do not reach the service.
    NullAndConsole,
};

struct Placement
{
    Grouping grouping;
    Stdio stdio;
    // Nothing of init's above descriptor 2 is passed on.
    bool only_stdio;
};

// Where a service's process starts (docs/design/security.md 4.6, 5.10).
Placement PlacementOf(const Service& service);

// Counts a restart at now (milliseconds since boot); false once the service exits too often.
bool AllowRestart(Service* service, uint64_t now);

enum class Restart : uint8_t
{
    Now,
    // TakeDueRestart says when.
    Later,
    Never,
};

// What to do with a service that ended at now. A keep service is never given up on: once it
// exits too often it starts once per RestartWindowMilliseconds.
Restart AfterExit(Service* service, uint64_t now);

// Makes a keep service's next start due RestartWindowMilliseconds from now.
void DelayRestart(Service* service, uint64_t now);

// True once when a delayed start is due at now.
bool TakeDueRestart(Service* service, uint64_t now);

} // namespace FeatherOS::User::Init

#endif

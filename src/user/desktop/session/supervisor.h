#ifndef FEATHEROS_USER_DESKTOP_SESSION_SUPERVISOR_H
#define FEATHEROS_USER_DESKTOP_SESSION_SUPERVISOR_H

#include "user/desktop/session/accounts.h"
#include "user/desktop/session/console_keeper.h"
#include "user/desktop/session/control.h"
#include "user/desktop/session/greeter_link.h"
#include "user/desktop/session/grant_store.h"
#include "user/desktop/session/launch_plan.h"
#include "user/desktop/session/session_state.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FeatherOS::Desktop::Session
{

// What `desktop` does with its children (design 1.2, "Supervision"), over a Host so that the whole
// table runs on a fake process table, a fake channel and a clock that is an argument. Nothing in
// here blocks: Step is called whenever the Host's channel is ready or NextDeadline has passed.
constexpr int64_t MinimumLifeMs = 3000;
constexpr int64_t ReadyTimeoutMs = 10000;
constexpr int64_t NameRetryMs = 10000;
constexpr int64_t NameRetryStepMs = 200;
constexpr int64_t PingIntervalMs = 4000;
constexpr int64_t PingTimeoutMs = 10000;
// A Step that comes this long after the one before is `desktop`'s own lateness, which a ping in
// flight is not charged for.
constexpr int64_t LateLoopMs = 2000;
constexpr int64_t SpawnRetryMs = 1000;
constexpr int64_t SpawnRetryMaxMs = 8000;
constexpr size_t SpawnFailuresAllowed = 4;
constexpr size_t MaxControlQueue = 16384;
constexpr int64_t RestartWindowMs = 60000;
constexpr size_t ShellFastRestarts = 4;
constexpr int64_t ShellSlowRestartMs = 30000;
constexpr size_t CompositorEndsAllowed = 2;
constexpr int64_t TermAfterMs = 2000;
constexpr int64_t KillAfterMs = 4000;
constexpr int64_t EndGraceMs = 5000;
constexpr int64_t EndKillMs = 2000;

enum class Kind : uint8_t
{
    Compositor,
    Shell,
    Reader,
    App,
    TextShell,
    // Only `_greeter` draws the lock (security I21): started by `desktop` as that user with no
    // rights, so `SystemHost` has no way to start one as uid 0.
    Greeter,
};

// What a launch brings besides the app: a cleaned note and up to MaxDocuments paths with their
// descriptors, which belong to the caller and stay open for the length of the call.
struct LaunchExtras
{
    std::string note;
    std::vector<std::string> documents;
    std::vector<int> descriptors;
    uint64_t asker = 0;
    bool asker_confined = false;
};

// kind says what the program is; the Host decides the rest of how it starts: Compositor gets the
// control channel's compositor end as descriptor 3, `gate` a pipe's read end after the documents
// (descriptor 3 without any) and FEATHER_GATE naming it, with `gate_payload` already written into
// it, `documents` as descriptors 3 and up, `detached` its own session and /dev/null on 0 to 2.
struct SpawnRequest
{
    Kind kind = Kind::App;
    std::vector<std::string> words;
    std::string gate_payload;
    std::vector<int> documents;
    bool gate = false;
    bool control = false;
    bool detached = false;
    // The most an App starts with (RightsToStart); the other kinds keep what `desktop` has.
    uint64_t rights = User::RightsAll;
    // The program runs as `identity`, with its environment and home; never set for the compositor,
    // the greeter or the text shell.
    bool as_user = false;
    SessionIdentity identity = {};
    // What the program may reach, before libc's four devices; empty for no view.
    std::vector<ViewGrant> view;
    // Made as the user, in order, before the spawn; an existing one is no failure.
    std::vector<std::string> folders;
};

// What lstat finds at a granted folder (docs/design/folder-grants.md 5): Link when the folder or a
// component between the home (or /media) and it is a link.
enum class GrantFolder : uint8_t
{
    Missing,
    Present,
    Link,
};

enum class NameStatus : uint8_t
{
    Bound,
    Taken,
    Failed,
};

class Host : public GreeterChannel, public AccountSource
{
public:
    Host() = default;
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    virtual ~Host() = default;

    // A request for the compositor starts a new control channel and drops the old one.
    virtual bool Spawn(const SpawnRequest& request, uint64_t* process) = 0;
    // Closes the gate's write end of the process, which lets it go on; nothing for one without.
    virtual void OpenGate(uint64_t process) = 0;
    // The next child that has ended, once each; false for none. status is the exit status, or 128
    // plus the signal.
    virtual bool Reap(uint64_t* process, uint32_t* status) = 0;
    // Only ever a process the supervisor spawned and has not seen end.
    virtual void Signal(uint64_t process, bool kill) = 0;

    // The channel to the compositor. Read: bytes, 0 for none now, negative for end or failure.
    // Write: bytes taken, 0 when full, negative for failure.
    virtual int64_t Read(uint8_t* buffer, size_t capacity) = 0;
    virtual int64_t Write(const uint8_t* bytes, size_t length) = 0;

    virtual NameStatus BindName() = 0;
    virtual bool IsSessionLeader() = 0;
    virtual void Sync() = 0;
    // Restart or power off, after a Sync; false when the kernel refuses.
    virtual bool Power(bool restart) = 0;
    // The identity of the account with `uid`, read afresh; false when there is none to trust.
    virtual bool LoadIdentity(uint32_t uid, SessionIdentity* identity) = 0;
    virtual void Log(const char* text) = 0;
    // Passes a checked DropGrant to the portal of `uid` (docs/design/drag-and-drop.md 9, G1); false
    // when no portal took it.
    virtual bool GrantDrop(uint32_t uid, const DropGrant& drop) = 0;
    // The node of `descriptor`; false unless `path` still names it.
    virtual bool IdentifyDocument(int descriptor, const char* path, uint64_t* volume,
                                  uint64_t* node) = 0;
    // docs/design/folder-grants.md D6: /etc/grants/<uid>. Load leaves *store empty and is false for
    // a file that is missing or unreadable; Save replaces it whole, false when that failed.
    virtual bool LoadGrants(uint32_t uid, GrantStore* store) = 0;
    virtual bool SaveGrants(const SessionIdentity& identity, const GrantStore& store) = 0;
    virtual bool PathExists(const std::string& path) = 0;
    virtual GrantFolder CheckGrantFolder(const std::string& path, std::string_view home) = 0;
    // Whether /proc/<process>/view has an entry for each of `paths` as given: the kernel resolved
    // none of them through a link that appeared after CheckGrantFolder.
    virtual bool ViewHolds(uint64_t process, const std::vector<std::string>& paths) = 0;
    // D9: a confined app's view origin is the pid desktop spawned it as; every descendant keeps it,
    // narrowed views included. End kills them all, again until a scan finds none; Has is whether
    // any is left.
    virtual void EndViewHolders(uint64_t origin) = 0;
    virtual bool HasViewHolders(uint64_t origin) = 0;

    virtual int64_t Milliseconds() = 0;
    // `tty1`, D10 and the hold (ConsoleKeeper); false when the kernel refused, which is logged
    // and changes nothing else.
    virtual bool DeafenConsole() = 0;
    virtual bool HoldConsoles(bool on) = 0;
    virtual void PrepareLogin() = 0;
    // The greeter's channel, when the greeter ends; a Spawn of Kind::Greeter opens a new one.
    virtual void CloseGreeter() = 0;
};

struct Config
{
    // The compositor's words, `--session-fd 3` included.
    std::vector<std::string> compositor;
    // Empty for none.
    std::vector<std::string> shell;
    std::vector<std::string> reader;
    // The portal of S8; empty for none.
    std::vector<std::string> portal;
    std::vector<std::string> text_shell;
    // The first compositor of this process gets --boot-veil (M43 1.8).
    bool boot_veil = false;
    // Empty for no greeter: a screen that needs one stays closed and bare.
    std::vector<std::string> greeter;
    // `--user` runs start the session at once (D19); the default is for runs that need no login.
    Startup startup = {0, false, true};
    // `desktop`'s own uid: a `--user` run that names it starts its session as `desktop` itself.
    uint32_t own_user = 0;
    // `--user` only: the person has a password that opens the lock.
    bool can_unlock = false;
    // Started once, by the user, when the compositor is first ready.
    std::vector<LaunchPlan> start;
    bool watchdog = true;
};

enum class EndKind : uint8_t
{
    LogOut = 1,
    Restart = 2,
    ShutDown = 3,
};

enum class EndResult : uint8_t
{
    Started,
    NotLeader,
    Busy,
};

struct Started
{
    uint32_t status = 0; // LaunchStatus
    uint64_t process = 0;
};

class Supervisor
{
public:
    Supervisor(Host& host, Config config);

    void Start(int64_t now);
    void Step(int64_t now);
    // The absolute time Step next needs to run at, -1 for none.
    int64_t NextDeadline() const;
    bool WantsWrite() const;
    // True once everything has ended and the minimum life has passed.
    bool Finished(int64_t now, int* code) const;

    // The app's process when it runs, else 0.
    uint64_t RunningApp(const char* app_id) const;
    // The roles `desktop` started a live child with; 0 for any other process. Process IDs are never
    // reused, so a process that ended and one that is new never share an answer.
    uint32_t RolesOf(uint64_t process) const;
    // docs/design/folder-grants.md 6: checks the asker's role, changes /etc/grants/<uid> and ends
    // the app where it lost something. opens_files is the app's registry entry's.
    bool ChangeGrant(const GrantChange& change, uint32_t asker_roles, uint64_t asker,
                     bool opens_files);
    // The programs the launch limit counts: the apps, and the compositor, the shell and the reader
    // whether they run or not.
    // Hands the documents, or else the note, to the running app (docs/design/open-running.md);
    // false when it cannot be done, so that the app is launched as usual.
    bool Deliver(uint64_t process, const LaunchExtras& extras, bool by_user);
    size_t LaunchLoad() const;
    Started Launch(const LaunchPlan& plan, bool by_user, int64_t now,
                   const LaunchExtras* extras = nullptr);
    // `anyway`: a refusal to quit does not cancel it.
    EndResult EndSession(EndKind kind, int64_t now, bool anyway = false);
    // SIGTERM of `desktop` itself: the same as a log out, from any state.
    void RequestExit(int64_t now);

    bool CompositorRunning() const;
    // A request on `feather-session` from a peer of this uid: uid 0, or the user of the session
    // that is open or locked.
    bool AdmitsUser(uint32_t uid) const;
    // 0 without a session, which no removable disk is mounted for.
    uint32_t SessionUser() const;
    // Launch can be tried: a session is open, the compositor runs and its channel can carry the
    // grant.
    bool AcceptsLaunch() const;
    // The channel to the compositor can still carry bytes either way: `desktop` polls it only
    // then, since a dead one reports hang-up at once and would spin the loop.
    bool ChannelOpen() const;
    // The greeter's channel wants to be polled for room to write.
    bool GreeterWantsWrite() const;
    bool InTextShell() const;
    size_t ChildCount() const;

private:
    enum class Phase : uint8_t
    {
        Idle,
        Starting,
        Running,
        Cleaning,
        Ending,
        TextShell,
        Done,
    };

    struct Child
    {
        uint64_t process = 0;
        Kind kind = Kind::App;
        std::string app_id;
        uint32_t roles = 0;
        // The Grant's, so a restarted compositor gets the same one again.
        uint32_t flags = 0;
        bool granted = false;
        // An app from a `confined=yes` entry: the only kind a drop may grant a file to.
        bool confined = false;
        bool gate_waiting = false;
        uint64_t grant_end = 0;
        bool term_sent = false;
        bool kill_sent = false;
        // The shell of an ended session: SIGKILL at this time; -1 for none.
        int64_t kill_at = -1;
    };

    struct Service
    {
        std::vector<std::string> words;
        Kind kind = Kind::Shell;
        uint32_t role = 0;
        const char* app_id = "";
        std::vector<int64_t> ends;
        int64_t restart_at = -1;
        uint64_t process = 0;
    };

    Child* FindChild(uint64_t process);
    void Forget(uint64_t process);
    bool StartCompositor(int64_t now);
    bool SendGrant(Child& child, uint64_t asker = 0);
    // The apps that outlived a compositor are named to the next one.
    void RegrantApps();
    bool StartService(Service& service, int64_t now);
    bool SpawnGranted(const SpawnRequest& request, Kind kind, const char* app_id, uint32_t roles,
                      uint32_t flags, uint64_t* process, uint64_t asker = 0);
    bool Enqueue(const uint8_t* bytes, size_t length);
    void QueueBare(ControlOp op);
    // The process of the last QuitRefused.
    uint64_t m_refuser = 0;
    void Execute(const Commands& commands, int64_t now);
    void StartGreeter(uint32_t number, int64_t now);
    void ShowGreeter(int64_t now);
    void PumpGreeter(int64_t now);
    void KillGreeter(bool force);
    bool SessionRuns() const;
    bool OpenSession(uint32_t uid);
    void CloseSession(int64_t now);
    void ApplyIdentity(SpawnRequest* request) const;
    uint32_t GrantSession() const;
    void SignalApps(bool force);
    bool HasChild(bool shell_too) const;
    void AdvanceEnd(int64_t now);
    void StartSessionPrograms(int64_t now);
    void SendScreen(const SetSession& screen);
    void Pump(int64_t now);
    void ReleaseGates();
    void ReadChannel(int64_t now);
    void OnMessage(const ControlMessage& message, int64_t now);
    void OnDropGrant(const DropGrant& drop);
    uint32_t m_delivery_grant = 0;
    void OnChildEnded(uint64_t process, uint32_t status, int64_t now);
    void CompositorEnded(const char* reason, int64_t now);
    void ChannelLost(const char* reason, int64_t now);
    void RunCleaning(int64_t now);
    void ServiceTimers(int64_t now);
    void BeginTeardown(int exit_code, EndKind kind, int64_t now);
    void RunEnding(int64_t now);
    void StartTextShell(int64_t now);
    void SpawnFailed(int64_t now);
    void RunPing(int64_t now);
    void Finish(int code);
    void PruneEnds(std::vector<int64_t>* ends, int64_t now) const;
    Service* ServiceOf(uint64_t process);
    bool ChannelUp() const;

    Host& m_host;
    Config m_config;
    Phase m_phase = Phase::Idle;
    int64_t m_started = 0;
    int64_t m_now = 0;
    bool m_names_bound = false;
    int64_t m_next_name = 0;

    std::vector<Child> m_children;
    // Confined launches (app id, view origin) whose processes may still run, the launched one
    // ended or not (D9).
    std::vector<std::pair<std::string, uint64_t>> m_view_origins;
    uint64_t m_compositor = 0;
    int64_t m_ready_by = -1;
    bool m_apps_started = false;
    Machine m_machine;
    GreeterLink m_link;
    bool m_veil_used = false;
    uint64_t m_greeter_process = 0;
    uint32_t m_greeter_number = 0;
    uint32_t m_greeter_deferred = 0;
    uint32_t m_greeter_shown = 0;
    uint32_t m_check_id = 0;
    // A session is open or locked and its programs may run.
    bool m_session_wanted = false;
    // Its programs run as m_identity, not as `desktop`.
    bool m_session_person = false;
    SessionIdentity m_identity = {};
    Service m_shell;
    Service m_reader;
    Service m_portal;
    std::vector<int64_t> m_compositor_ends;

    std::vector<uint8_t> m_queue;
    uint64_t m_queued_total = 0;
    uint64_t m_written_total = 0;
    bool m_channel_dead = false;
    uint32_t m_ping_serial = 0;
    bool m_ping_outstanding = false;
    int64_t m_ping_sent_at = 0;
    int64_t m_next_ping = -1;
    int64_t m_last_step = 0;
    size_t m_spawn_failures = 0;
    int64_t m_retry_at = -1;
    int64_t m_text_exit_at = -1;
    ControlDecoder m_decoder;

    int64_t m_clean_at = 0;
    int64_t m_end_at = 0;
    int m_end_code = 0;
    EndKind m_end_kind = EndKind::LogOut;
    bool m_quit_sent = false;
    int m_finish_code = 0;
    bool m_finished = false;
};

} // namespace FeatherOS::Desktop::Session

#endif

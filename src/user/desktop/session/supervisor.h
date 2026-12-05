#ifndef FEATHEROS_USER_DESKTOP_SESSION_SUPERVISOR_H
#define FEATHEROS_USER_DESKTOP_SESSION_SUPERVISOR_H

#include "user/desktop/session/control.h"
#include "user/desktop/session/launch_plan.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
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
};

// kind says what the program is; the Host decides the rest of how it starts: Compositor gets the
// control channel's compositor end as descriptor 3, `gate` a pipe's read end as descriptor 3 and
// FEATHER_GATE naming it, `detached` its own session and /dev/null on 0 to 2.
struct SpawnRequest
{
    Kind kind = Kind::App;
    std::vector<std::string> words;
    bool gate = false;
    bool control = false;
    bool detached = false;
};

enum class NameStatus : uint8_t
{
    Bound,
    Taken,
    Failed,
};

class Host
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
    // sync, then restart or power off; false when the kernel refuses.
    virtual bool Power(bool restart) = 0;
    virtual void Log(const char* text) = 0;
};

struct Config
{
    // The compositor's words, `--session-fd 3` included.
    std::vector<std::string> compositor;
    // Empty for none.
    std::vector<std::string> shell;
    std::vector<std::string> reader;
    std::vector<std::string> text_shell;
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
    // The programs the launch limit counts: the apps, and the compositor, the shell and the reader
    // whether they run or not.
    size_t LaunchLoad() const;
    Started Launch(const LaunchPlan& plan, bool by_user, int64_t now);
    EndResult EndSession(EndKind kind, int64_t now);
    // SIGTERM of `desktop` itself: the same as a log out, from any state.
    void RequestExit(int64_t now);

    bool CompositorRunning() const;
    // Launch can be tried: the compositor runs and its channel can carry the grant.
    bool AcceptsLaunch() const;
    // The channel to the compositor can still carry bytes either way: `desktop` polls it only
    // then, since a dead one reports hang-up at once and would spin the loop.
    bool ChannelOpen() const;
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
        bool granted = false;
        bool gate_waiting = false;
        uint64_t grant_end = 0;
        bool term_sent = false;
        bool kill_sent = false;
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
    bool StartService(Service& service, int64_t now);
    bool SpawnGranted(const SpawnRequest& request, Kind kind, const char* app_id, uint32_t roles,
                      uint32_t flags, uint64_t* process);
    bool Enqueue(const uint8_t* bytes, size_t length);
    void QueueBare(ControlOp op);
    void Pump(int64_t now);
    void ReleaseGates();
    void ReadChannel(int64_t now);
    void OnMessage(const ControlMessage& message, int64_t now);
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
    uint64_t m_compositor = 0;
    int64_t m_ready_by = -1;
    bool m_first_ready = true;
    Service m_shell;
    Service m_reader;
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

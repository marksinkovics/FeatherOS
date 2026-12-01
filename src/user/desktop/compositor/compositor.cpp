#include "user/command_line.h"
#include "user/desktop/compositor/clock.h"
#include "user/desktop/compositor/frame_stats.h"
#include "user/desktop/compositor/log_budget.h"
#include "user/desktop/compositor/output.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/server.h"
#include "user/desktop/compositor/stage.h"
#include "user/desktop/compositor/transport.h"
#include "user/proc_values.h"
#include "user/syscall.h"
#include "user/ui/card.h"

#include <featheros/framebuffer.h>
#include <featheros/input.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Desktop::KeyKind;
using FeatherOS::Desktop::Output;
using FeatherOS::Desktop::Seat;
using FeatherOS::Desktop::Server;
using FeatherOS::Desktop::SocketTransport;
using FeatherOS::Desktop::Stage;
using FeatherOS::Desktop::SurfaceId;
using FeatherOS::Desktop::WindowObserver;
using FeatherOS::Graphics::Event;
using FeatherOS::Graphics::EventKind;
using FeatherOS::Graphics::Status;

constexpr char Usage[] = "usage: compositor [--dev] [--theme id] [--log] [--stats] "
                         "[--ctrl-alt-super] [--start \"program args\"]\n";
constexpr char Help[] =
    "usage: compositor [--dev] [--theme id] [--log] [--stats] [--ctrl-alt-super]\n"
    "                  [--start \"program args\"]\n"
    "Takes the screen of the console it runs on and shows the desktop's wallpaper, the pointer\n"
    "and the windows of the programs that connect to the abstract socket FEATHER_DISPLAY (default\n"
    "feather-desktop). --dev ends it with Ctrl+Alt+Backspace; SIGTERM always does. --theme takes\n"
    "one of dusk, airy, ink, paper, ember, terra, hcd, hcl (default dusk). --ctrl-alt-super makes\n"
    "Control and Alt together count as Super. --start runs a program once the compositor is\n"
    "ready; repeat it for several. --log prints 'compositor: ready WxH' once the screen is\n"
    "taken, 'compositor: window N mapped X Y W H' and 'compositor: window N unmapped' as windows\n"
    "come and go, 'compositor: popup N mapped X Y W H' as a popup or tooltip opens or is placed\n"
    "anew, 'compositor: idle after F frames' whenever it has drawn and gone quiet, and\n"
    "'compositor: resources ...' after clients came or went or buffers were made or freed. No\n"
    "client can make it print fast: the window and popup lines have a burst of 256 and then ten a\n"
    "second, and what is over is dropped ('compositor: N log lines dropped' says how many came\n"
    "before the next); the idle and resources lines have a budget of their own and wait for it.\n"
    "--stats times the frames of a stretch the keys F9 (start) and F10 (end) mark, and neither\n"
    "key reaches a client. F10 prints 'compositor: stats drag frames F slipped S skipped K\n"
    "inputs I stored N' and one 'compositor: stats <name> n N median M p95 P max X' line each for\n"
    "frame_us (poll return to present done), paint_us, present_us, late_us (how late that poll\n"
    "returned after the frame was due, whatever ended it), timeout_us (the same, only for frames\n"
    "whose poll ran out its timeout), input_us (the oldest pointer report since the last frame,\n"
    "by its tick, to present done) and pixels (painted). A slipped frame is done more than 20 ms\n"
    "after it was due. skipped counts the 20 ms ticks between the due times of two frames in a\n"
    "row beyond the first, idle time included. Nothing is printed and no idle or resources line\n"
    "comes while the stretch runs; only the first 4096 frames of a stretch are timed.";

constexpr int MaxPresentFailures = 10;
// The screen, the pointer, the wake pipe and the listener, before the clients.
constexpr size_t FixedPolled = 4;
constexpr size_t MouseBatch = 64;
constexpr size_t MouseLimit = 2048;
constexpr uint32_t ControlAlt = FB_MOD_CONTROL | FB_MOD_ALT;
constexpr size_t StatsCapacity = 4096;

volatile sig_atomic_t Terminated = 0;
int WakeWriter = -1;

void OnTerminate(int)
{
    const int saved = errno;
    Terminated = 1;
    const char byte = 1;
    [[maybe_unused]] const ssize_t written = write(WakeWriter, &byte, 1);
    errno = saved;
}

struct Options
{
    bool dev = false;
    bool log = false;
    bool ctrl_alt_super = false;
    bool stats = false;
    FeatherOS::UI::ThemeId theme = FeatherOS::UI::ThemeId::Dusk;
    std::vector<std::string> starts;
};

bool ParseOptions(int argc, char** argv, Options* options)
{
    for (int i = 1; i < argc; ++i)
    {
        const char* key = argv[i];
        if (strcmp(key, "--dev") == 0)
        {
            options->dev = true;
        }
        else if (strcmp(key, "--log") == 0)
        {
            options->log = true;
        }
        else if (strcmp(key, "--stats") == 0)
        {
            options->stats = true;
        }
        else if (strcmp(key, "--ctrl-alt-super") == 0)
        {
            options->ctrl_alt_super = true;
        }
        else if (strcmp(key, "--start") == 0)
        {
            if (i + 1 >= argc || argv[i + 1][0] == '\0')
            {
                return false;
            }
            options->starts.emplace_back(argv[i + 1]);
            ++i;
        }
        else if (strcmp(key, "--theme") == 0)
        {
            if (i + 1 >= argc || !FeatherOS::UI::ParseThemeId(argv[i + 1], &options->theme))
            {
                return false;
            }
            ++i;
        }
        else
        {
            return false;
        }
    }
    return true;
}

int64_t NowMilliseconds()
{
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return 0;
    }
    return FeatherOS::Desktop::MillisecondsOf(now.tv_sec, now.tv_nsec);
}

int64_t NowMicroseconds()
{
    timespec now{};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    {
        return 0;
    }
    return static_cast<int64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}

uint32_t Clamp32(int64_t value)
{
    return value < 0 ? 0 : value > UINT32_MAX - 1 ? UINT32_MAX - 1 : static_cast<uint32_t>(value);
}

// In the unit of /dev/fb0's event times. Both come from the kernel's tick count, so the two
// streams sort against each other (M39 design 3.1).
uint32_t MouseTime(const input_event& record)
{
    const int64_t milliseconds = record.tv_sec * 1000 + record.tv_usec / 1000;
    return static_cast<uint32_t>(milliseconds);
}

struct Resources
{
    size_t objects;
    size_t descriptors;
    uint64_t shared_kilobytes;
};

// What a client that leaves must give back: its mappings in /proc/self/maps, the compositor's
// open descriptors and the memory objects' pages in /proc/meminfo.
Resources MeasureResources()
{
    Resources resources = {0, 0, FeatherOS::User::SharedKilobytes()};
    std::string maps;
    const int file = open("/proc/self/maps", O_RDONLY);
    if (file >= 0)
    {
        char chunk[1024];
        ssize_t count = 0;
        while ((count = read(file, chunk, sizeof(chunk))) > 0)
        {
            maps.append(chunk, static_cast<size_t>(count));
        }
        close(file);
    }
    for (size_t at = maps.find(" object "); at != std::string::npos;
         at = maps.find(" object ", at + 1))
    {
        ++resources.objects;
    }
    const long limit = sysconf(_SC_OPEN_MAX);
    for (long descriptor = 0; descriptor < limit; ++descriptor)
    {
        if (fcntl(static_cast<int>(descriptor), F_GETFD) >= 0)
        {
            ++resources.descriptors;
        }
    }
    return resources;
}

class Compositor final : private WindowObserver
{
public:
    explicit Compositor(const Options& options)
        : m_options(options), m_server(&m_transport, &m_stage.GetScene()),
          m_seat(m_server.Host(), options.ctrl_alt_super)
    {
        m_transport.BindServer(&m_server);
        m_server.SetObserver(this);
    }
    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;
    ~Compositor();

    int Run();

private:
    void WindowMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                      uint32_t height) override;
    void WindowUnmapped(SurfaceId surface) override;
    void PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                     uint32_t height) override;

    bool Start();
    void StartClients();
    void ReapClients();
    void FinishClients();
    void CloseMouse();
    bool DrainOutput();
    void DrainMouse();
    void Apply();
    void Settle();
    void ReadClients(int64_t now, const std::vector<SocketTransport::Entry>& clients,
                     const std::vector<pollfd>& polled);
    int32_t Timeout(int64_t now_us) const;
    void ApplyOutputEvent(const Event& event);
    void ApplyMouse(const input_event& record);
    void ReplayAbsolute(uint32_t time_ms);
    void Feed(int64_t now);
    void Frame(int64_t start_ms);
    void StatsKey(const Event& event);
    void StatsFrame(int64_t start_us, int64_t painted_us, int64_t presented_us, int64_t due_ms,
                    const FeatherOS::Graphics::Region& changed);
    void PrintStats() const;
    bool SpendWindowLine(int64_t now);
    void ReportIdle(int64_t now);
    void ReportResources(int64_t now);
    void PrintResources();

    // The order is the order of construction: the server works on the stage's scene and through
    // the transport, and the seat calls into the server.
    Options m_options;
    Stage m_stage;
    SocketTransport m_transport;
    Server m_server;
    Seat m_seat;
    Output m_output;
    FeatherOS::Desktop::FrameClock m_clock;
    int m_mouse = -1;
    int m_wake_reader = -1;
    int m_wake_writer = -1;
    uint64_t m_frames = 0;
    uint64_t m_frames_reported = 0;
    size_t m_clients_reported = 0;
    uint64_t m_gone_reported = 0;
    size_t m_buffers_reported = 0;
    // Two budgets, so that windows coming and going cannot use up the lines that report idle and
    // resources, nor the other way round.
    FeatherOS::Desktop::LogBudget m_window_lines;
    FeatherOS::Desktop::LogBudget m_report_lines;
    // When a report that found the budget spent can try again, -1 for none.
    int64_t m_log_retry = -1;
    std::vector<uint64_t> m_children;
    int m_present_failures = 0;
    bool m_quit = false;
    bool m_failed = false;
    // The tablet's last position while the screen was not shown (see ReplayAbsolute).
    int32_t m_away_x = 0;
    int32_t m_away_y = 0;
    bool m_has_away_x = false;
    bool m_has_away_y = false;
    // Set only with --stats, so a run without it reads no clock the loop did not read before.
    std::unique_ptr<FeatherOS::Desktop::FrameStats> m_stats;
    bool m_measuring = false;
    int64_t m_woke_us = 0;
    bool m_timed_out = false;
    bool m_has_input = false;
    bool m_moved = false;
    uint32_t m_input_ms = 0;
    std::vector<Event> m_output_events;
    std::vector<input_event> m_mouse_records;
};

Compositor::~Compositor()
{
    // The name and the screen go first, so a compositor started right after this one ends finds
    // both free; waiting for the clients comes last.
    m_transport.CloseListener();
    // The server's own destructor would report to an observer that is already half gone.
    m_server.SetObserver(nullptr);
    m_server.Shutdown();
    m_output.Close();
    CloseMouse();
    FinishClients();
    if (m_wake_reader >= 0)
    {
        close(m_wake_reader);
    }
    if (m_wake_writer >= 0)
    {
        close(m_wake_writer);
    }
    WakeWriter = -1;
}

void Compositor::CloseMouse()
{
    if (m_mouse >= 0)
    {
        close(m_mouse);
        m_mouse = -1;
    }
}

bool Compositor::Start()
{
    int pipes[2];
    if (pipe2(pipes, O_NONBLOCK | O_CLOEXEC) != 0)
    {
        printf("compositor: pipe: %s\n", strerror(errno));
        return false;
    }
    m_wake_reader = pipes[0];
    m_wake_writer = pipes[1];
    WakeWriter = m_wake_writer;
    struct sigaction action = {};
    action.sa_handler = OnTerminate;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);

    // The name comes before the screen: a second compositor must fail without taking it.
    const char* name = getenv("FEATHER_DISPLAY");
    if (name == nullptr || name[0] == '\0')
    {
        name = FeatherOS::Desktop::Wire::DefaultDisplayName;
    }
    const SocketTransport::ListenResult listened = m_transport.Listen(name);
    if (listened == SocketTransport::ListenResult::InUse)
    {
        puts("compositor: another compositor is running");
        return false;
    }
    if (listened != SocketTransport::ListenResult::Ok)
    {
        printf("compositor: listen: %s\n", strerror(m_transport.Error()));
        return false;
    }

    const Status opened = m_output.Open();
    if (opened != Status::Ok)
    {
        const int error = m_output.Error();
        if (opened == Status::AcquireFailed && error == EBUSY)
        {
            puts("compositor: another program has this console's screen");
        }
        else
        {
            printf("compositor: %s: %s\n", opened == Status::OpenFailed ? "/dev/fb0" : "FB_ACQUIRE",
                   strerror(error));
        }
        return false;
    }
    // Opened after the screen, so a failure here leaves nothing to undo but the pointer.
    m_mouse = open("/dev/mouse", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (m_mouse < 0)
    {
        printf("compositor: /dev/mouse: %s; no pointer\n", strerror(errno));
    }
    m_stage.SetOutput(m_output.Width(), m_output.Height());
    m_stage.SetTheme(m_options.theme, FeatherOS::UI::AccentId::Default);
    m_seat.SetOutput(m_output.Width(), m_output.Height());
    m_server.SetOutput(m_output.Width(), m_output.Height());
    m_server.SetTheme(static_cast<uint32_t>(m_options.theme),
                      static_cast<uint32_t>(FeatherOS::UI::AccentId::Default), 0);
    return true;
}

void Compositor::StartClients()
{
    for (const std::string& command : m_options.starts)
    {
        const uint64_t child = FeatherOS::User::Spawn(command.c_str());
        if (FeatherOS::User::IsSyscallError(child))
        {
            printf("compositor: cannot start \"%s\"\n", command.c_str());
            continue;
        }
        m_children.push_back(child);
    }
}

void Compositor::ReapClients()
{
    for (size_t index = m_children.size(); index > 0; --index)
    {
        int status = 0;
        if (waitpid(static_cast<pid_t>(m_children[index - 1]), &status, WNOHANG) != 0)
        {
            m_children.erase(m_children.begin() + static_cast<std::ptrdiff_t>(index - 1));
        }
    }
}

// Their sockets are closed by now: the ones still running get a moment to leave, then are killed.
void Compositor::FinishClients()
{
    constexpr int GraceMilliseconds = 1000;
    constexpr int StepMilliseconds = 20;
    for (int waited = 0; !m_children.empty() && waited < GraceMilliseconds;
         waited += StepMilliseconds)
    {
        ReapClients();
        if (!m_children.empty())
        {
            usleep(StepMilliseconds * 1000);
        }
    }
    for (const uint64_t child : m_children)
    {
        kill(static_cast<pid_t>(child), SIGKILL);
        int status = 0;
        waitpid(static_cast<pid_t>(child), &status, 0);
    }
    m_children.clear();
}

void Compositor::WindowMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                              uint32_t height)
{
    if (!m_options.log)
    {
        return;
    }
    if (!SpendWindowLine(NowMilliseconds()))
    {
        return;
    }
    printf("compositor: window %u mapped %d %d %u %u\n", surface, x, y, width, height);
    fflush(stdout);
}

void Compositor::WindowUnmapped(SurfaceId surface)
{
    if (!m_options.log)
    {
        return;
    }
    if (!SpendWindowLine(NowMilliseconds()))
    {
        return;
    }
    printf("compositor: window %u unmapped\n", surface);
    fflush(stdout);
}

void Compositor::PopupMapped(SurfaceId surface, int32_t x, int32_t y, uint32_t width,
                             uint32_t height)
{
    if (!m_options.log)
    {
        return;
    }
    if (!SpendWindowLine(NowMilliseconds()))
    {
        return;
    }
    printf("compositor: popup %u mapped %d %d %u %u\n", surface, x, y, width, height);
    fflush(stdout);
}

bool Compositor::DrainOutput()
{
    m_output_events.clear();
    for (;;)
    {
        Event event = {};
        const Output::Read result = m_output.Next(&event);
        if (result == Output::Read::Failed)
        {
            printf("compositor: /dev/fb0: read: %s\n", strerror(m_output.Error()));
            return false;
        }
        if (result == Output::Read::Empty)
        {
            break;
        }
        m_output_events.push_back(event);
    }
    return true;
}

void Compositor::DrainMouse()
{
    m_mouse_records.clear();
    while (m_mouse >= 0 && m_mouse_records.size() < MouseLimit)
    {
        input_event batch[MouseBatch];
        const ssize_t bytes = read(m_mouse, batch, sizeof(batch));
        if (bytes < 0 && (errno == EAGAIN || errno == EINTR))
        {
            break;
        }
        if (bytes <= 0 || bytes % static_cast<ssize_t>(sizeof(input_event)) != 0)
        {
            printf("compositor: /dev/mouse: %s; no pointer\n",
                   bytes < 0 ? strerror(errno) : "unexpected end");
            CloseMouse();
            break;
        }
        const auto count = static_cast<size_t>(bytes) / sizeof(input_event);
        m_mouse_records.insert(m_mouse_records.end(), batch, batch + count);
    }
}

void Compositor::ApplyOutputEvent(const Event& event)
{
    switch (event.kind)
    {
    case EventKind::Shown:
        m_output.SetShown(true);
        m_seat.Shown();
        ReplayAbsolute(event.time_ms);
        m_clock.Suspend(false);
        // What was damaged meanwhile stays damaged; the screen has to come back whole.
        m_stage.SetOutput(m_output.Width(), m_output.Height());
        break;
    case EventKind::Hidden:
        m_output.SetShown(false);
        m_seat.Hidden(event.time_ms);
        m_server.EndPopups(0);
        m_clock.Suspend(true);
        break;
    case EventKind::Press:
    case EventKind::Repeat:
    case EventKind::Release:
        if (m_stats && (event.code == KEY_F9 || event.code == KEY_F10))
        {
            StatsKey(event);
            break;
        }
        if (m_options.dev && event.kind == EventKind::Press && event.code == KEY_BACKSPACE &&
            (event.modifiers & ControlAlt) == ControlAlt)
        {
            m_quit = true;
            break;
        }
        m_seat.KeyEvent(event.code, static_cast<KeyKind>(event.kind), event.modifiers,
                        event.time_ms);
        break;
    case EventKind::Unknown:
        break;
    }
}

// A tablet reports only the axes that changed, so an axis it moved on while the screen was away
// would stay wrong until it moves on that axis again. The pointer takes the tablet's place at
// once.
void Compositor::ReplayAbsolute(uint32_t time_ms)
{
    if (!m_has_away_x && !m_has_away_y)
    {
        return;
    }
    if (m_has_away_x)
    {
        m_seat.MouseRecord(EV_ABS, ABS_X, m_away_x, time_ms);
    }
    if (m_has_away_y)
    {
        m_seat.MouseRecord(EV_ABS, ABS_Y, m_away_y, time_ms);
    }
    m_seat.MouseRecord(EV_SYN, SYN_REPORT, 0, time_ms);
    m_has_away_x = false;
    m_has_away_y = false;
}

void Compositor::ApplyMouse(const input_event& record)
{
    // A hidden console's pointer does not move.
    if (!m_output.Shown())
    {
        if (record.type == EV_ABS && record.code == ABS_X)
        {
            m_away_x = record.value;
            m_has_away_x = true;
        }
        else if (record.type == EV_ABS && record.code == ABS_Y)
        {
            m_away_y = record.value;
            m_has_away_y = true;
        }
        return;
    }
    if (record.type == EV_SYN && record.code == SYN_DROPPED)
    {
        m_seat.LostInput(MouseTime(record));
        return;
    }
    if (m_measuring && record.type == EV_ABS)
    {
        m_moved = true;
    }
    else if (m_measuring && m_moved && record.type == EV_SYN && record.code == SYN_REPORT)
    {
        m_moved = false;
        m_stats->CountInput();
        if (!m_has_input)
        {
            m_has_input = true;
            m_input_ms = MouseTime(record);
        }
    }
    m_seat.MouseRecord(record.type, record.code, record.value, MouseTime(record));
}

// Both lists are in time order, so merging them gives the order things happened in. A key before
// a click at the same tick goes first, so the click sees its modifiers.
void Compositor::Apply()
{
    size_t next_output = 0;
    size_t next_mouse = 0;
    while (!m_quit && (next_output < m_output_events.size() || next_mouse < m_mouse_records.size()))
    {
        const bool output_first =
            next_output < m_output_events.size() &&
            (next_mouse >= m_mouse_records.size() ||
             !FeatherOS::Desktop::TimeBefore(MouseTime(m_mouse_records[next_mouse]),
                                             m_output_events[next_output].time_ms));
        if (output_first)
        {
            ApplyOutputEvent(m_output_events[next_output++]);
        }
        else
        {
            ApplyMouse(m_mouse_records[next_mouse++]);
        }
        Settle();
    }
}

// What the server decided while the seat called it, or while a request changed the windows, is
// told to the seat between two seat calls, never inside one.
void Compositor::Settle()
{
    m_server.ApplySeatActions(&m_seat);
}

void Compositor::Feed(int64_t now)
{
    FeatherOS::Desktop::Cursor& cursor = m_stage.GetCursor();
    cursor.SetVisible(m_seat.PointerSeen());
    cursor.SetPosition(m_seat.X(), m_seat.Y());
    if (!m_stage.GetScene().Damaged().Empty())
    {
        m_clock.Damaged(now);
    }
    else if (cursor.Changed())
    {
        m_clock.PointerMoved(now);
    }
    // A client that asked for a frame is answered by presenting one even when nothing changed.
    if (m_server.NeedsFrame())
    {
        m_clock.Damaged(now);
    }
}

void Compositor::StatsKey(const Event& event)
{
    if (event.kind != EventKind::Press)
    {
        return;
    }
    if (event.code == KEY_F9)
    {
        m_stats->Reset();
        m_has_input = false;
        m_moved = false;
        m_measuring = true;
        return;
    }
    if (m_measuring)
    {
        m_measuring = false;
        PrintStats();
    }
}

void Compositor::StatsFrame(int64_t start_us, int64_t painted_us, int64_t presented_us,
                            int64_t due_ms, const FeatherOS::Graphics::Region& changed)
{
    uint64_t pixels = 0;
    for (size_t index = 0; index < changed.RectangleCount(); ++index)
    {
        const FeatherOS::Graphics::Rectangle rectangle = changed.RectangleAt(index);
        pixels += static_cast<uint64_t>(rectangle.width) * static_cast<uint64_t>(rectangle.height);
    }
    FeatherOS::Desktop::FrameSample sample = {};
    sample.frame_us = Clamp32(presented_us - m_woke_us);
    sample.paint_us = Clamp32(painted_us - start_us);
    sample.present_us = Clamp32(presented_us - painted_us);
    sample.pixels = pixels > UINT32_MAX - 1 ? UINT32_MAX - 1 : static_cast<uint32_t>(pixels);
    const bool has_due = due_ms != FeatherOS::Desktop::NoDeadline;
    sample.late_us = has_due ? Clamp32(m_woke_us - due_ms * 1000) : 0;
    sample.timeout_us = FeatherOS::Desktop::NoTimeout;
    if (has_due)
    {
        m_stats->CountDue(due_ms);
        if (m_timed_out)
        {
            sample.timeout_us = sample.late_us;
        }
    }
    sample.slipped = has_due && presented_us - due_ms * 1000 > FeatherOS::Desktop::FrameGrid * 1000;
    sample.input_us = FeatherOS::Desktop::NoInput;
    if (m_has_input)
    {
        // Event times are milliseconds modulo 2^32, so the age is taken in that arithmetic.
        const auto now_ms = static_cast<uint32_t>(presented_us / 1000);
        sample.input_us =
            Clamp32(static_cast<int64_t>(now_ms - m_input_ms) * 1000 + presented_us % 1000);
        m_has_input = false;
    }
    m_stats->Record(sample);
}

void Compositor::PrintStats() const
{
    using FeatherOS::Desktop::Metric;
    printf("compositor: stats drag frames %llu slipped %llu skipped %llu inputs %llu stored %zu\n",
           static_cast<unsigned long long>(m_stats->Frames()),
           static_cast<unsigned long long>(m_stats->Slipped()),
           static_cast<unsigned long long>(m_stats->Skipped()),
           static_cast<unsigned long long>(m_stats->Inputs()), m_stats->Stored());
    const struct
    {
        const char* name;
        Metric metric;
    } lines[] = {{"frame_us", Metric::Frame},     {"paint_us", Metric::Paint},
                 {"present_us", Metric::Present}, {"late_us", Metric::Late},
                 {"timeout_us", Metric::Timeout}, {"input_us", Metric::Input},
                 {"pixels", Metric::Pixels}};
    for (const auto& line : lines)
    {
        const FeatherOS::Desktop::Summary summary = m_stats->Summarize(line.metric);
        printf("compositor: stats %s n %zu median %u p95 %u max %u\n", line.name, summary.count,
               summary.median, summary.p95, summary.max);
    }
    fflush(stdout);
}

void Compositor::Frame(int64_t start_ms)
{
    int64_t start_us = 0;
    int64_t due_ms = FeatherOS::Desktop::NoDeadline;
    if (m_measuring)
    {
        start_us = NowMicroseconds();
        due_ms = m_clock.DueAt(start_us / 1000);
    }
    const FeatherOS::Graphics::Region changed = m_stage.Compose(m_output.Screen());
    const int64_t painted_us = m_measuring ? NowMicroseconds() : 0;
    const Status status = m_output.Present(changed);
    if (m_measuring && status == Status::Ok)
    {
        StatsFrame(start_us, painted_us, NowMicroseconds(), due_ms, changed);
    }
    const int64_t now = NowMilliseconds();
    m_clock.Presented(start_ms, now);
    if (status == Status::Ok)
    {
        m_present_failures = 0;
        ++m_frames;
        m_server.Presented(static_cast<uint32_t>(now));
        return;
    }
    // The painted pixels are in the back buffer and Output keeps what was not presented; try
    // again on the next tick.
    printf("compositor: FB_PRESENT: %s\n", strerror(m_output.Error()));
    if (++m_present_failures >= MaxPresentFailures)
    {
        m_failed = true;
        return;
    }
    m_clock.Damaged(now);
}

// A window line that finds the budget spent is lost, and the next one that is printed says how
// many were.
bool Compositor::SpendWindowLine(int64_t now)
{
    if (!m_window_lines.Take(now))
    {
        m_window_lines.CountDropped();
        return false;
    }
    const uint64_t dropped = m_window_lines.TakeDropped();
    if (dropped != 0)
    {
        printf("compositor: %llu log lines dropped\n", static_cast<unsigned long long>(dropped));
    }
    return true;
}

void Compositor::ReportIdle(int64_t now)
{
    if (!m_options.log || m_measuring || m_frames == m_frames_reported || !m_output.Shown() ||
        m_output.Behind() || m_stage.Pending() ||
        m_clock.DueAt(now) != FeatherOS::Desktop::NoDeadline)
    {
        return;
    }
    if (!m_report_lines.Take(now))
    {
        m_log_retry = m_report_lines.NextAt(now);
        return;
    }
    m_frames_reported = m_frames;
    printf("compositor: idle after %llu frames\n", static_cast<unsigned long long>(m_frames));
    fflush(stdout);
}

// After the idle line, so the last client's frame is on the screen and its process has had the
// frame's time to finish exiting.
void Compositor::ReportResources(int64_t now)
{
    if (!m_options.log || m_measuring ||
        (m_server.ClientCount() == m_clients_reported &&
         m_server.ClientsGone() == m_gone_reported &&
         m_server.TotalBuffers() == m_buffers_reported) ||
        m_stage.Pending())
    {
        return;
    }
    if (!m_report_lines.Take(now))
    {
        m_log_retry = m_report_lines.NextAt(now);
        return;
    }
    PrintResources();
}

void Compositor::PrintResources()
{
    m_clients_reported = m_server.ClientCount();
    m_gone_reported = m_server.ClientsGone();
    m_buffers_reported = m_server.TotalBuffers();
    const Resources resources = MeasureResources();
    printf("compositor: resources clients %zu objects %zu fds %zu shared %llu gone %llu\n",
           m_clients_reported, resources.objects, resources.descriptors,
           static_cast<unsigned long long>(resources.shared_kilobytes),
           static_cast<unsigned long long>(m_gone_reported));
    fflush(stdout);
}

// Only the frame's wait is rounded down (it may spin for the last millisecond); the others round
// up, so that nothing else spins.
int32_t Compositor::Timeout(int64_t now_us) const
{
    const int64_t now = now_us / 1000;
    int32_t timeout = m_clock.TimeoutMs(now_us);
    const auto earlier = [&timeout, now](int64_t deadline)
    {
        if (deadline < 0)
        {
            return;
        }
        const int64_t wait = deadline > now ? deadline - now : 0;
        const auto limited = static_cast<int32_t>(wait > INT32_MAX ? INT32_MAX : wait);
        if (timeout < 0 || limited < timeout)
        {
            timeout = limited;
        }
    };
    earlier(m_server.NextDeadline());
    earlier(m_transport.ResumeAt(now));
    earlier(m_log_retry);
    return timeout;
}

// Each ready client in turn, at most MaxReadPerWake bytes of it (I5). A hang-up or an error is
// read too: the read finds the end and the transport reports the client gone.
void Compositor::ReadClients(int64_t now, const std::vector<SocketTransport::Entry>& clients,
                             const std::vector<pollfd>& polled)
{
    for (size_t index = 0; index < clients.size(); ++index)
    {
        if ((polled[FixedPolled + index].revents & ~POLLOUT) != 0)
        {
            m_transport.ReadClient(clients[index].id, now);
            Settle();
        }
    }
}

int Compositor::Run()
{
    if (!Start())
    {
        return 1;
    }
    if (m_options.log)
    {
        printf("compositor: ready %dx%d\n", m_output.Width(), m_output.Height());
        fflush(stdout);
        PrintResources();
    }
    if (m_options.stats)
    {
        m_stats = std::make_unique<FeatherOS::Desktop::FrameStats>(StatsCapacity);
    }
    StartClients();
    std::vector<SocketTransport::Entry> clients;
    std::vector<pollfd> descriptors;
    while (!m_quit && !m_failed && Terminated == 0)
    {
        const int64_t now_us = NowMicroseconds();
        const int64_t now = now_us / 1000;
        if (!m_children.empty())
        {
            ReapClients();
        }
        m_log_retry = -1;
        int32_t timeout = Timeout(now_us);
        if (timeout != 0)
        {
            ReportIdle(now);
            ReportResources(now);
            timeout = Timeout(now_us);
        }
        // POLLOUT only for a client with something queued, or poll would return at once for every
        // writable socket.
        m_transport.Clients(&clients);
        descriptors.clear();
        descriptors.push_back({m_output.Descriptor(), POLLIN, 0});
        descriptors.push_back({m_mouse, POLLIN, 0});
        descriptors.push_back({m_wake_reader, POLLIN, 0});
        descriptors.push_back({m_transport.ListenerDescriptor(now), POLLIN, 0});
        for (const SocketTransport::Entry& client : clients)
        {
            const short wanted = m_server.QueuedBytes(client.id) > 0 ? POLLIN | POLLOUT : POLLIN;
            descriptors.push_back({client.descriptor, wanted, 0});
        }
        const int ready = poll(descriptors.data(), descriptors.size(), timeout);
        if (ready < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            printf("compositor: poll: %s\n", strerror(errno));
            return 1;
        }
        if (m_stats)
        {
            m_woke_us = NowMicroseconds();
            m_timed_out = ready == 0;
        }
        constexpr int lost = POLLERR | POLLHUP | POLLNVAL;
        if ((descriptors[0].revents & lost) != 0)
        {
            puts("compositor: the screen was taken away");
            return 1;
        }
        if ((descriptors[1].revents & lost) != 0)
        {
            puts("compositor: /dev/mouse went away; no pointer");
            CloseMouse();
        }
        if ((descriptors[2].revents & POLLIN) != 0)
        {
            break;
        }
        const int64_t woke = NowMilliseconds();
        m_server.Tick(woke);
        Settle();
        if (descriptors[3].revents != 0)
        {
            m_transport.AcceptPending(woke);
        }
        if (!DrainOutput())
        {
            return 1;
        }
        const bool read_events = !m_output_events.empty();
        DrainMouse();
        Apply();
        // Events that did not fit were the newest, so this comes after the ones that did.
        if (read_events && m_output.LostEvents())
        {
            m_seat.LostInput(m_output_events.back().time_ms);
            Settle();
        }
        ReadClients(woke, clients, descriptors);
        const int64_t after = NowMilliseconds();
        Feed(after);
        if (!m_quit && m_output.Shown() && m_clock.Due(after))
        {
            Frame(after);
        }
        m_server.Flush();
        Settle();
        // Flush may have ended clients, whose windows leave damage behind.
        Feed(NowMilliseconds());
    }
    return m_failed ? 1 : 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        puts(Help);
        return 0;
    }
    Options options;
    if (!ParseOptions(argc, argv, &options))
    {
        fputs(Usage, stderr);
        return 1;
    }
    Compositor compositor(options);
    return compositor.Run();
}

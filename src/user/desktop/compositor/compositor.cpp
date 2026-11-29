#include "user/command_line.h"
#include "user/desktop/compositor/clock.h"
#include "user/desktop/compositor/output.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/compositor/stage.h"
#include "user/ui/card.h"

#include <featheros/framebuffer.h>
#include <featheros/input.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <vector>

namespace
{

using FeatherOS::Desktop::KeyKind;
using FeatherOS::Desktop::Output;
using FeatherOS::Desktop::Seat;
using FeatherOS::Desktop::SeatHost;
using FeatherOS::Desktop::Stage;
using FeatherOS::Graphics::Event;
using FeatherOS::Graphics::EventKind;
using FeatherOS::Graphics::Status;

constexpr char Usage[] = "usage: compositor [--dev] [--theme id] [--log] [--ctrl-alt-super]\n";
constexpr char Help[] =
    "usage: compositor [--dev] [--theme id] [--log] [--ctrl-alt-super]\n"
    "Takes the screen of the console it runs on and shows the desktop's wallpaper and the\n"
    "pointer. --dev ends it with Ctrl+Alt+Backspace; SIGTERM always does. --theme takes one of\n"
    "dusk, airy, ink, paper, ember, terra, hcd, hcl (default dusk). --ctrl-alt-super makes\n"
    "Control and Alt together count as Super. --log prints 'compositor: ready WxH' once the\n"
    "screen is taken and 'compositor: idle after F frames' whenever it has drawn and gone quiet.";

constexpr int MaxPresentFailures = 10;
constexpr size_t MouseBatch = 64;
constexpr size_t MouseLimit = 2048;
constexpr uint32_t ControlAlt = FB_MOD_CONTROL | FB_MOD_ALT;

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
    FeatherOS::UI::ThemeId theme = FeatherOS::UI::ThemeId::Dusk;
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
        else if (strcmp(key, "--ctrl-alt-super") == 0)
        {
            options->ctrl_alt_super = true;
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

// In the unit of /dev/fb0's event times. Both come from the kernel's tick count, so the two
// streams sort against each other (M39 design 3.1).
uint32_t MouseTime(const input_event& record)
{
    const int64_t milliseconds = record.tv_sec * 1000 + record.tv_usec / 1000;
    return static_cast<uint32_t>(milliseconds);
}

// There are no windows yet (B3): nothing takes input.
class NoSurfaces final : public SeatHost
{
public:
    FeatherOS::Desktop::SurfaceId SurfaceAt(int32_t, int32_t) override
    {
        return 0;
    }
    bool SurfaceOrigin(FeatherOS::Desktop::SurfaceId, int32_t*, int32_t*) override
    {
        return false;
    }
    void PointerEnter(FeatherOS::Desktop::SurfaceId, int32_t, int32_t) override {}
    void PointerLeave(FeatherOS::Desktop::SurfaceId) override {}
    void PointerMotion(FeatherOS::Desktop::SurfaceId, int32_t, int32_t, uint32_t) override {}
    void PointerButton(FeatherOS::Desktop::SurfaceId, uint32_t, bool, uint32_t, uint32_t) override
    {
    }
    void PointerScroll(FeatherOS::Desktop::SurfaceId, int32_t, int32_t, uint32_t) override {}
    void KeyEnter(FeatherOS::Desktop::SurfaceId, uint32_t) override {}
    void KeyLeave(FeatherOS::Desktop::SurfaceId) override {}
    void Key(FeatherOS::Desktop::SurfaceId, uint32_t, KeyKind, uint32_t, uint32_t) override {}
    void Raise(FeatherOS::Desktop::SurfaceId) override {}
    void MoveWindow(FeatherOS::Desktop::SurfaceId, int32_t, int32_t) override {}
    void MoveWindowEnd(FeatherOS::Desktop::SurfaceId) override {}
};

class Compositor
{
public:
    explicit Compositor(const Options& options)
        : m_options(options), m_seat(&m_host, options.ctrl_alt_super)
    {
    }
    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;
    ~Compositor();

    int Run();

private:
    bool Start();
    void CloseMouse();
    bool DrainOutput();
    void DrainMouse();
    void Apply();
    void ApplyOutputEvent(const Event& event);
    void ApplyMouse(const input_event& record);
    void ReplayAbsolute(uint32_t time_ms);
    void Feed(int64_t now);
    void Frame();
    void ReportIdle(int64_t now);

    Options m_options;
    NoSurfaces m_host;
    Stage m_stage;
    Seat m_seat;
    Output m_output;
    FeatherOS::Desktop::FrameClock m_clock;
    int m_mouse = -1;
    int m_wake_reader = -1;
    int m_wake_writer = -1;
    uint64_t m_frames = 0;
    uint64_t m_frames_reported = 0;
    int m_present_failures = 0;
    bool m_quit = false;
    bool m_failed = false;
    // The tablet's last position while the screen was not shown (see ReplayAbsolute).
    int32_t m_away_x = 0;
    int32_t m_away_y = 0;
    bool m_has_away_x = false;
    bool m_has_away_y = false;
    std::vector<Event> m_output_events;
    std::vector<input_event> m_mouse_records;
};

Compositor::~Compositor()
{
    m_output.Close();
    CloseMouse();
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
    m_mouse = open("/dev/mouse", O_RDONLY | O_NONBLOCK);
    if (m_mouse < 0)
    {
        printf("compositor: /dev/mouse: %s; no pointer\n", strerror(errno));
    }
    m_stage.SetOutput(m_output.Width(), m_output.Height());
    m_stage.SetTheme(m_options.theme, FeatherOS::UI::AccentId::Default);
    m_seat.SetOutput(m_output.Width(), m_output.Height());
    return true;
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
        m_clock.Suspend(true);
        break;
    case EventKind::Press:
    case EventKind::Repeat:
    case EventKind::Release:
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
    }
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
}

void Compositor::Frame()
{
    const FeatherOS::Graphics::Region changed = m_stage.Compose(m_output.Screen());
    const Status status = m_output.Present(changed);
    const int64_t now = NowMilliseconds();
    m_clock.Presented(now);
    if (status == Status::Ok)
    {
        m_present_failures = 0;
        ++m_frames;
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

void Compositor::ReportIdle(int64_t now)
{
    if (!m_options.log || m_frames == m_frames_reported || !m_output.Shown() || m_output.Behind() ||
        m_stage.Pending() || m_clock.DueAt(now) != FeatherOS::Desktop::NoDeadline)
    {
        return;
    }
    m_frames_reported = m_frames;
    printf("compositor: idle after %llu frames\n", static_cast<unsigned long long>(m_frames));
    fflush(stdout);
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
    }
    while (!m_quit && !m_failed && Terminated == 0)
    {
        const int64_t now = NowMilliseconds();
        const int32_t timeout = m_clock.TimeoutMs(now);
        if (timeout != 0)
        {
            ReportIdle(now);
        }
        pollfd descriptors[3] = {
            {m_output.Descriptor(), POLLIN, 0}, {m_mouse, POLLIN, 0}, {m_wake_reader, POLLIN, 0}};
        if (poll(descriptors, 3, timeout) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            printf("compositor: poll: %s\n", strerror(errno));
            return 1;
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
        }
        const int64_t after = NowMilliseconds();
        Feed(after);
        if (!m_quit && m_output.Shown() && m_clock.Due(after))
        {
            Frame();
        }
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

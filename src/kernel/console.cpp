#include "console.h"

#include "kernel/arch/fine_counter.h"
#include "kernel/arch/serial.h"
#include "kernel/cpu.h"
#include "kernel/display/backend.h"
#include "kernel/files.h"
#include "kernel/filesystem/devices.h"
#include "kernel/filesystem/initramfs.h"
#include "kernel/framebuffer/framebuffer.h"
#include "kernel/framebuffer/graphics_mode.h"
#include "kernel/framebuffer/term.h"
#include "kernel/input/input.h"
#include "kernel/log_ring.h"
#include "kernel/network/interface.h"
#include "kernel/panic.h"
#include "kernel/poll.h"
#include "kernel/process.h"
#include "kernel/scheduler.h"
#include "kernel/smp.h"
#include "kernel/splash/log_view.h"
#include "kernel/splash/player.h"
#include "kernel/string/format.h"
#include "kernel/sync/spinlock.h"
#include "kernel/terminal/switch_hold.h"
#include "kernel/terminal/terminal.h"
#include "kernel/time/timer.h"
#include "kernel/time/wall_clock.h"
#include "user/boot_picture/painter.h"
#include "user/calendar.h"

#include <atomic>
#include <optional>

namespace FeatherOS::Console
{
namespace
{

// A console's screen. Only the first console also writes to serial.
struct Screen
{
    uint32_t index;
    Term* term;
};

Screen screens[Count] = {{0, nullptr}, {1, nullptr}, {2, nullptr}, {3, nullptr}};
// The consoles share one framebuffer, and programs on different CPUs one screen.
constinit Sync::SpinLock display_lock;
// Changes under display_lock.
uint32_t shown_console GUARDED_BY(display_lock) = 0;
// Which open file has taken which console's screen.
GraphicsMode::Owners owners GUARDED_BY(display_lock);
// Readers of an owner's events, woken under display_lock by every push and release.
constinit Scheduler::WaitQueue event_waiters[Count];
// Set once in Initialize, before any program runs.
Framebuffer* display_framebuffer = nullptr;

// The boot splash. Everything but splash_up and the two counters is under display_lock, which the
// tick takes with TryLock, so a holder on another CPU costs it one frame and nothing else.
constexpr char SplashFileName[] = "gui/boot.ffbp";
std::atomic<bool> splash_up = false;
// Console 0's screen, which screens[0] only gets in Initialize.
Term* splash_term GUARDED_BY(display_lock) = nullptr;
// A host window resizes after our own SetMode; following that would bounce the mode.
constexpr uint64_t FollowQuietMs = 3000;
uint64_t follow_quiet_until_ms GUARDED_BY(display_lock) = 0;
Framebuffer* splash_framebuffer GUARDED_BY(display_lock) = nullptr;
constinit Splash::Player splash_player GUARDED_BY(display_lock);
// Not on the stack: the tick runs on a 16 KiB one.
constinit std::optional<BootPicture::Painter> splash_painter GUARDED_BY(display_lock);
BootPicture::State splash_shown GUARDED_BY(display_lock) = {0, 0, BootPicture::Stage::Processors};
uint64_t splash_next_draw_ms GUARDED_BY(display_lock) = 0;
// The tick found the end; the status task carries it out, and splash_up goes on until then.
bool splash_ending GUARDED_BY(display_lock) = false;
uint32_t splash_frames GUARDED_BY(display_lock) = 0;
uint64_t splash_longest_us GUARDED_BY(display_lock) = 0;
std::atomic<uint32_t> splash_skipped = 0;
// A Splash::End, set with splash_ending.
std::atomic<uint8_t> splash_end_request = 0;

// The log Esc opens under the picture (design 1.6.4). The key handler only counts presses; the
// status task opens, closes and draws, one row per hold of display_lock.
constexpr uint32_t SplashLogColor = 0x8E99A9;
constexpr uint32_t SplashLogBytes = 8192;
constexpr uint32_t SplashLogMaxRows = 128;
static_assert(BootPicture::LogLineHeight == TermConfig::CellHeight);
std::atomic<uint32_t> splash_esc_presses = 0;
bool splash_log_open GUARDED_BY(display_lock) = false;
// splash_log_open, for the status task's wait and its early returns.
std::atomic<bool> splash_log_visible = false;
// The status task's only, the snapshot and rows it draws.
char splash_log_text[SplashLogBytes];
Splash::LogRow splash_log_rows[SplashLogMaxRows];
uint32_t splash_esc_handled = 0;
uint64_t splash_log_hash = 0;
uint64_t splash_log_next_tick = 0;

// The panic reveal (design 1.8) takes no lock and allocates nothing: it reads these and the Terms.
std::atomic<Term*> panic_terms = nullptr;
// The CPU that started the reveal, plus 1.
std::atomic<uint32_t> panic_cpu = 0;
enum class PanicStage : uint8_t
{
    Idle,
    Stopping,
    Drawing,
};
std::atomic<PanicStage> panic_stage = PanicStage::Idle;
// After the reveal nothing draws, so a CPU that missed the spin limit cannot paint over the reason.
bool Panicked()
{
    return panic_cpu.load(std::memory_order_relaxed) != 0;
}

#if defined(FEATHEROS_KERNEL_TESTS)
// Test hooks. The animation's clock is the tick clock less the time held, in every call into the
// player, so a hold does not age it (and cannot stall it). The skip window simulates ticks that
// find the lock taken; the log line at the end reports the splash's length in that clock.
constexpr uint64_t NoTime = ~uint64_t{0};
constexpr uint64_t TestSkipFromMs = 800;
constexpr uint64_t TestSkipToMs = 1100;
std::atomic<bool> splash_test_holding = false;
// Armed by RunSplashHolds only, so other test modes play the whole animation.
std::atomic<bool> splash_test_skipping = false;
std::atomic<uint32_t> splash_test_panic_sample = 0;
std::atomic<bool> splash_test_damaged = false;
std::atomic<uint64_t> splash_test_held_ms = 0;
std::atomic<uint64_t> splash_test_hold_began_ms = NoTime;
std::atomic<uint64_t> splash_test_first_ms = NoTime;
std::atomic<uint64_t> splash_test_text_ms = NoTime;
std::atomic<uint64_t> splash_test_end_ms = NoTime;
// While set, a tick that finds the end for an owner goes on playing: the owner's keys and presents
// are tried while it waits, and a serial byte opens the gate.
std::atomic<bool> splash_test_gate = false;
std::atomic<uint64_t> splash_test_desktop_ms = NoTime;
std::atomic<uint64_t> splash_test_owner_ms = NoTime;
std::atomic<uint64_t> splash_test_shown_ms = NoTime;

uint64_t SplashClock(uint64_t uptime_ms)
{
    return uptime_ms - splash_test_held_ms.load(std::memory_order_relaxed);
}

bool SplashTestSkipsTick(uint64_t now_ms)
{
    if (!splash_test_skipping.load(std::memory_order_relaxed))
    {
        return false;
    }
    const uint64_t first = splash_test_first_ms.load(std::memory_order_relaxed);
    if (first == NoTime)
    {
        return false;
    }
    const uint64_t age = SplashClock(now_ms) - first;
    return age >= TestSkipFromMs && age < TestSkipToMs;
}
#else
uint64_t SplashClock(uint64_t uptime_ms)
{
    return uptime_ms;
}
#endif

struct SplashReport
{
    Splash::End end;
    uint32_t frames;
    uint32_t skipped;
    uint64_t longest_us;
    // An owner was given the screen: its events were pushed, and Poll::Notify is owed.
    bool owner_shown;
};
// An end the tick carried out itself, before the status task ran and could log it.
std::atomic<bool> splash_report_pending = false;
SplashReport splash_report GUARDED_BY(display_lock) = {Splash::End::None, 0, 0, 0, false};

constinit Sync::SpinLock status_lock;
constinit Scheduler::WaitQueue status_waiters;
bool status_changed GUARDED_BY(status_lock) = false;
// Set once at boot, then read without the lock.
std::atomic<bool> status_running = false;

Screen& ScreenOf(void* context)
{
    return *static_cast<Screen*>(context);
}

void WriteToDisplayLocked(const Screen& screen, const char* text, size_t length)
{
    char chunk[65];
    while (length > 0)
    {
        const size_t used = length < sizeof(chunk) - 1 ? length : sizeof(chunk) - 1;
        for (size_t index = 0; index < used; ++index)
        {
            chunk[index] = text[index];
        }
        chunk[used] = '\0';
        if (screen.index == 0)
        {
            Serial::Write(chunk);
        }
        if (screen.term != nullptr && !Panicked())
        {
            screen.term->Print(chunk);
        }
        text += used;
        length -= used;
    }
}

void DeviceWrite(void* context, const char* text, size_t length)
{
    Sync::SpinLockGuard guard(display_lock);
    WriteToDisplayLocked(ScreenOf(context), text, length);
}

void DeviceEraseCharacter(void* context)
{
    const Screen& screen = ScreenOf(context);
    Sync::SpinLockGuard guard(display_lock);
    if (screen.index == 0)
    {
        Serial::Write("\b \b");
    }
    if (screen.term != nullptr)
    {
        screen.term->EraseCharacter();
    }
}

void DeviceSetCursorVisible(void* context, bool visible)
{
    const Screen& screen = ScreenOf(context);
    Sync::SpinLockGuard guard(display_lock);
    if (visible && screen.index == 0 && splash_up.load(std::memory_order_relaxed))
    {
        const uint64_t now_ms = SplashClock(Time::UptimeMilliseconds());
#if defined(FEATHEROS_KERNEL_TESTS)
        uint64_t unset = NoTime;
        splash_test_text_ms.compare_exchange_strong(unset, now_ms, std::memory_order_relaxed);
#endif
        splash_player.TextWanted(now_ms);
    }
    if (screen.term != nullptr)
    {
        screen.term->SetCursorVisible(visible);
    }
}

void DeviceResetModes(void* context)
{
    const Screen& screen = ScreenOf(context);
    Sync::SpinLockGuard guard(display_lock);
    if (screen.term != nullptr)
    {
        screen.term->ResetModes();
    }
}

uint64_t DeviceOutputCount(void* context)
{
    const Screen& screen = ScreenOf(context);
    return screen.term == nullptr ? 0 : screen.term->OutputCount();
}

void DeviceStartFreshRow(void* context)
{
    const Screen& screen = ScreenOf(context);
    Sync::SpinLockGuard guard(display_lock);
    if (screen.term != nullptr && screen.term->CursorColumn() != 0)
    {
        WriteToDisplayLocked(screen, "\n", 1);
    }
}

void DevicePoll(void*)
{
    Input::Poll();
}

constexpr Terminals::Device MakeDevice(Screen* screen)
{
    return {
        .context = screen,
        .write = DeviceWrite,
        .write_output = nullptr,
        .erase_character = DeviceEraseCharacter,
        .set_cursor_visible = DeviceSetCursorVisible,
        .reset_modes = DeviceResetModes,
        .output_count = DeviceOutputCount,
        .start_fresh_row = DeviceStartFreshRow,
        .poll = DevicePoll,
    };
}

constexpr Terminals::Device ConsoleDevices[Count] = {
    MakeDevice(&screens[0]),
    MakeDevice(&screens[1]),
    MakeDevice(&screens[2]),
    MakeDevice(&screens[3]),
};

// Usable from the start: input may arrive, and be echoed, before Initialize.
// Read by Show with no other lock held: it asks a terminal for its session before this, and a
// terminal calls into display_lock under its own lock.
constinit Terminals::SwitchHold switch_hold;

constinit Terminals::Terminal console_terminals[Count] = {
    Terminals::Terminal(&ConsoleDevices[0]),
    Terminals::Terminal(&ConsoleDevices[1]),
    Terminals::Terminal(&ConsoleDevices[2]),
    Terminals::Terminal(&ConsoleDevices[3]),
};
constinit Terminals::Terminal* const terminal_pointers[Count] = {
    &console_terminals[0],
    &console_terminals[1],
    &console_terminals[2],
    &console_terminals[3],
};

struct CpuSample
{
    uint64_t ticks[Cpu::MaximumCpus];
    uint64_t busy_ticks[Cpu::MaximumCpus];
};

CpuSample TakeCpuSample()
{
    CpuSample sample;
    for (uint32_t cpu = 0; cpu < Cpu::MaximumCpus; ++cpu)
    {
        sample.ticks[cpu] = Time::CpuTickCount(cpu);
        sample.busy_ticks[cpu] = Scheduler::BusyTickCount(cpu);
    }
    return sample;
}

// A CPU counts as busy when it ran tasks for at least half of the interval.
uint32_t CountBusyCpus(const CpuSample& before, const CpuSample& after)
{
    uint32_t busy_cpus = 0;
    for (uint32_t cpu = 0; cpu < Cpu::MaximumCpus; ++cpu)
    {
        const uint64_t elapsed = after.ticks[cpu] - before.ticks[cpu];
        const uint64_t busy = after.busy_ticks[cpu] - before.busy_ticks[cpu];
        if (elapsed > 0 && busy * 2 >= elapsed)
        {
            ++busy_cpus;
        }
    }
    return busy_cpus;
}

void DrawStatus(uint32_t busy_cpus)
{
    if (Panicked())
    {
        return;
    }
    const uint32_t console = __atomic_load_n(&shown_console, __ATOMIC_ACQUIRE);
    char program[33];
    Process::ForegroundProgramName(console_terminals[console].ForegroundGroup(), program,
                                   sizeof(program));
    char left[40];
    char status[48];
    const char network[] = {Network::HasRoute() ? Term::StatusGreenDot : Term::StatusRedDot, '\0'};
    bool formatted;
    uint64_t nanoseconds;
    if (Time::ReadWallClock(&nanoseconds))
    {
        const uint64_t seconds = nanoseconds / 1000000000;
        char clock_text[User::ShortCalendarTimeLength];
        User::FormatShortCalendarTime(seconds, clock_text);
        formatted = String::FormatTo(status, sizeof(status), "{}/{}  {}  {}", busy_cpus,
                                     Smp::OnlineCpuCount(), static_cast<const char*>(network),
                                     static_cast<const char*>(clock_text));
    }
    else
    {
        formatted = String::FormatTo(status, sizeof(status), "{}/{}  {}", busy_cpus,
                                     Smp::OnlineCpuCount(), static_cast<const char*>(network));
    }
    if (!formatted || !String::FormatTo(left, sizeof(left), "tty{}  {}", console + 1,
                                        static_cast<const char*>(program)))
    {
        Panic("Status bar formatting failed");
    }
    // Shown again later, the console was drawn with its old bar, and this task notified.
    Sync::SpinLockGuard guard(display_lock);
    screens[console].term->SetStatus(left, status);
}

uint32_t EventTime();

class SplashTarget final : public BootPicture::Target
{
public:
    explicit SplashTarget(Framebuffer& framebuffer) : m_framebuffer(framebuffer) {}

    void PutRow(int32_t x, int32_t y, const uint32_t* colors, uint32_t count) override
    {
        m_framebuffer.presentRow(x, static_cast<uint32_t>(y), colors, count);
    }

    void Flush(int32_t x, int32_t y, uint32_t width, uint32_t height) override
    {
        m_framebuffer.draw(static_cast<uint32_t>(x), static_cast<uint32_t>(y), width, height);
    }

private:
    Framebuffer& m_framebuffer;
};

// 0 where the fine counter is not usable: the budget then lets every second tick draw.
uint64_t SplashCounterNow()
{
    return Arch::FineCounter::Frequency() == 0 ? 0 : Arch::FineCounter::Read();
}

uint64_t SplashMicrosecondsSince(uint64_t start)
{
    const uint64_t frequency = Arch::FineCounter::Frequency();
    if (frequency == 0)
    {
        return 0;
    }
    constexpr uint64_t Limit = uint64_t{1} << 40;
    const uint64_t now = Arch::FineCounter::Read();
    const uint64_t elapsed = now > start ? now - start : 0;
    return (elapsed > Limit ? Limit : elapsed) * 1000000 / frequency;
}

Splash::End SplashTickLocked(uint64_t now_ms) REQUIRES(display_lock)
{
    if (splash_ending)
    {
        return Splash::End::None;
    }
    const uint64_t player_ms = SplashClock(now_ms);
#if defined(FEATHEROS_KERNEL_TESTS)
    splash_player.HoldOwnerEnd(splash_test_gate.load(std::memory_order_relaxed));
#endif
    const Splash::Tick tick = splash_player.Advance(player_ms);
    const Splash::End end = tick.end;
#if defined(FEATHEROS_KERNEL_TESTS)
    if (splash_player.GetPhase() != Splash::Phase::Prepared)
    {
        uint64_t unset = NoTime;
        splash_test_first_ms.compare_exchange_strong(unset, player_ms, std::memory_order_relaxed);
    }
    if (end != Splash::End::None)
    {
        uint64_t unset = NoTime;
        splash_test_end_ms.compare_exchange_strong(unset, player_ms, std::memory_order_relaxed);
    }
#endif
#if defined(FEATHEROS_KERNEL_TESTS)
    const uint32_t panic_sample = splash_test_panic_sample.load(std::memory_order_relaxed);
    if (panic_sample != 0 && tick.state.sample >= panic_sample)
    {
        Panic("Splash panic test");
    }
#endif
    if (end != Splash::End::None)
    {
        splash_ending = true;
        splash_end_request.store(static_cast<uint8_t>(end), std::memory_order_release);
        return end;
    }
    // A late or contended tick draws the sample for its time, never the next in line (I8).
    if (!splash_painter.has_value() || now_ms < splash_next_draw_ms || tick.state == splash_shown)
    {
        return Splash::End::None;
    }
    SplashTarget target(*splash_framebuffer);
    const uint64_t start = SplashCounterNow();
    splash_painter->PaintChange(splash_shown, tick.state, target);
    splash_shown = tick.state;
    const uint64_t duration = SplashMicrosecondsSince(start);
    splash_next_draw_ms = Splash::NextDrawAt(now_ms, duration);
    ++splash_frames;
    if (duration > splash_longest_us)
    {
        splash_longest_us = duration;
    }
    return Splash::End::None;
}

struct LogGeometry
{
    uint32_t x;
    uint32_t y;
    uint32_t columns;
    uint32_t rows;
};

// Where the log is, whether or not the splash is ending: the end must clean it up.
bool SplashLogRectLocked(LogGeometry* geometry) REQUIRES(display_lock)
{
    if (!splash_painter.has_value())
    {
        return false;
    }
    const BootPicture::Layout& layout = splash_painter->GetLayout();
    const uint32_t width = splash_framebuffer->GetWidth();
    if (layout.log_top < 0 || width <= 2 * static_cast<uint32_t>(BootPicture::LogLeft))
    {
        return false;
    }
    geometry->x = static_cast<uint32_t>(BootPicture::LogLeft);
    geometry->y = static_cast<uint32_t>(layout.log_top);
    geometry->columns = (width - 2 * geometry->x) / TermConfig::CellWidth;
    const auto rows = static_cast<uint32_t>(layout.log_rows < 0 ? 0 : layout.log_rows);
    geometry->rows = rows < SplashLogMaxRows ? rows : SplashLogMaxRows;
    return true;
}

// Console 0 is shown to a program that holds it only when no splash is up; Term::Shown is true
// throughout the splash, which is not the program's yet (design 1.7).
bool ShownToOwnerLocked(uint32_t console) REQUIRES(display_lock)
{
    return console == shown_console && screens[console].term != nullptr &&
           screens[console].term->Shown() &&
           !(console == 0 && splash_up.load(std::memory_order_relaxed));
}

// The one place that clears splash_up, under the lock, so an end happens once. A program that
// holds console 0 gets the finished picture and Shown, whatever the end (also init's failure and
// Esc on a screen without room for the log: the screen is the owner's, and I5 holds), unless the
// screen is going to another console (screen_leaves); otherwise the console is repainted. An
// owner that went after the tick decided the end and before this ran leaves the console to be
// repainted and the end is named Console: the design's "the splash plays on" holds only before
// the decision.
SplashReport FinishSplashLocked(Splash::End end, bool screen_leaves = false) REQUIRES(display_lock)
{
    const bool owner = !screen_leaves && owners.Acquired(0);
    if (end == Splash::End::Owner && !owner)
    {
        end = Splash::End::Console;
    }
    const SplashReport report = {end, splash_frames, splash_skipped.exchange(0), splash_longest_us,
                                 owner};
    if (owner && owners.KeepScreen(0) && splash_painter.has_value())
    {
        // The log's rows are the status task's, drawn in holds of their own, so one may be open.
        SplashTarget target(*splash_framebuffer);
        const BootPicture::State final_state = BootPicture::FinalState(splash_painter->GetLayout());
        LogGeometry log = {};
        if (splash_log_open && SplashLogRectLocked(&log))
        {
            const uint32_t width = log.columns * TermConfig::CellWidth;
            const uint32_t height = log.rows * TermConfig::CellHeight;
            splash_framebuffer->drawRectangle(log.x, log.y, width, height,
                                              BootPicture::BackgroundColor);
            splash_framebuffer->draw(log.x, log.y, width, height);
            splash_painter->PaintAll(final_state, target);
        }
        else
        {
            splash_painter->PaintChange(splash_shown, final_state, target);
        }
    }
    splash_up.store(false, std::memory_order_release);
    splash_player.Ended();
    splash_painter.reset();
    splash_shown = {0, 0, BootPicture::Stage::Processors};
    splash_next_draw_ms = 0;
    splash_ending = false;
    splash_frames = 0;
    splash_longest_us = 0;
    splash_end_request.store(0, std::memory_order_release);
    splash_log_open = false;
    splash_log_visible.store(false, std::memory_order_release);
    if (owner)
    {
        if (!owners.KeepScreen(0))
        {
            // Still in graphics mode, so this blanks the screen: what the owner asked for.
            splash_term->SetShown(true);
        }
        owners.Show(0, EventTime());
        Scheduler::WakeAll(event_waiters[0]);
#if defined(FEATHEROS_KERNEL_TESTS)
        splash_test_shown_ms.store(SplashClock(Time::UptimeMilliseconds()),
                                   std::memory_order_relaxed);
#endif
    }
    else if (splash_term != nullptr && !owners.Acquired(0))
    {
        splash_term->SetGraphics(false);
    }
    return report;
}

#if defined(FEATHEROS_KERNEL_TESTS)
// Signed, since an event can come before the animation's first tick; "none" if it never came.
void FormatSplashSince(char* text, size_t capacity, uint64_t when, uint64_t first)
{
    if (when == NoTime || first == NoTime)
    {
        String::FormatTo(text, capacity, "none");
        return;
    }
    String::FormatTo(text, capacity, "{}",
                     static_cast<long long>(static_cast<int64_t>(when - first)));
}
#endif

void LogSplashEnd(const SplashReport& report)
{
    char message[128];
    if (String::FormatTo(message, sizeof(message),
                         "KERN/I: Splash: {}, {} frames drawn, {} skipped, longest {} us",
                         Splash::EndName(report.end), report.frames, report.skipped,
                         report.longest_us))
    {
        WriteLine(message);
    }
#if defined(FEATHEROS_KERNEL_TESTS)
    const uint64_t first = splash_test_first_ms.load(std::memory_order_relaxed);
    const uint64_t text = splash_test_text_ms.load(std::memory_order_relaxed);
    const uint64_t end = splash_test_end_ms.load(std::memory_order_relaxed);
    if (first != NoTime && end != NoTime &&
        String::FormatTo(message, sizeof(message),
                         "KERN/SPLASH: ended {} after {} ms, text wanted at {} ms, held {} ms",
                         Splash::EndName(report.end), end - first,
                         text == NoTime ? uint64_t{0} : text - first,
                         splash_test_held_ms.load(std::memory_order_relaxed)))
    {
        WriteSerialLine(message);
    }
    const uint64_t shown = splash_test_shown_ms.load(std::memory_order_relaxed);
    char owner_text[24];
    char desktop_text[24];
    FormatSplashSince(owner_text, sizeof(owner_text),
                      splash_test_owner_ms.load(std::memory_order_relaxed), first);
    FormatSplashSince(desktop_text, sizeof(desktop_text),
                      splash_test_desktop_ms.load(std::memory_order_relaxed), first);
    if (first != NoTime && shown != NoTime &&
        String::FormatTo(message, sizeof(message),
                         "KERN/SPLASH: owner arrived at {} ms, desktop stage at {} ms, shown at "
                         "{} ms",
                         static_cast<const char*>(owner_text),
                         static_cast<const char*>(desktop_text),
                         static_cast<long long>(static_cast<int64_t>(shown - first))))
    {
        WriteSerialLine(message);
    }
#endif
}

// Runs in the status task, and once from Initialize for an end the tick carried out before that
// task existed.
void SplashEndHousekeeping()
{
    if (splash_end_request.load(std::memory_order_acquire) == 0 &&
        !splash_report_pending.load(std::memory_order_acquire))
    {
        return;
    }
    SplashReport report = {};
    bool finished = false;
    {
        Sync::SpinLockGuard guard(display_lock);
        if (splash_up.load(std::memory_order_relaxed) && splash_ending)
        {
            report = FinishSplashLocked(
                static_cast<Splash::End>(splash_end_request.load(std::memory_order_acquire)));
            finished = true;
        }
        else if (splash_report_pending.load(std::memory_order_relaxed))
        {
            report = splash_report;
            splash_report_pending.store(false, std::memory_order_relaxed);
            finished = true;
        }
    }
    if (finished)
    {
        if (report.owner_shown)
        {
            Poll::Notify();
        }
        LogSplashEnd(report);
    }
}

bool SplashLogGeometryLocked(LogGeometry* geometry) REQUIRES(display_lock)
{
    if (!splash_up.load(std::memory_order_relaxed) || splash_ending)
    {
        return false;
    }
    return SplashLogRectLocked(geometry);
}

// One row, in a hold of its own; false once the log is gone (closed, or the splash over).
bool SplashLogRow(const LogGeometry& geometry, uint32_t row, const char* text, uint32_t length,
                  bool open)
{
    Sync::SpinLockGuard guard(display_lock);
    if (!splash_up.load(std::memory_order_relaxed) || splash_ending || splash_log_open != open)
    {
        return false;
    }
    splash_term->DrawPlainRow(geometry.x, geometry.y + row * TermConfig::CellHeight, text, length,
                              geometry.columns, SplashLogColor, BootPicture::BackgroundColor);
    return true;
}

// An Esc: the log opens and closes, or a screen too low for one ends the splash.
void SplashToggleLog(LogGeometry* geometry, bool* opened)
{
    {
        Sync::SpinLockGuard guard(display_lock);
        if (!SplashLogGeometryLocked(geometry))
        {
            return;
        }
        if (splash_log_open)
        {
            splash_log_open = false;
            splash_log_visible.store(false, std::memory_order_release);
        }
        else if (geometry->rows < 3)
        {
            splash_report = FinishSplashLocked(Splash::End::Switch);
            splash_report_pending.store(true, std::memory_order_release);
            return;
        }
        else
        {
            splash_log_open = true;
            splash_log_visible.store(true, std::memory_order_release);
            *opened = true;
            return;
        }
    }
    for (uint32_t row = 0; row < geometry->rows; ++row)
    {
        if (!SplashLogRow(*geometry, row, "", 0, false))
        {
            return;
        }
    }
}

uint64_t HashBytes(const char* bytes, size_t length)
{
    uint64_t hash = 14695981039346656037ULL;
    for (size_t index = 0; index < length; ++index)
    {
        hash = (hash ^ static_cast<uint8_t>(bytes[index])) * 1099511628211ULL;
    }
    return hash;
}

// Status task only. Redraws the log when it was just opened or, every 100 ms, when it changed.
void SplashLogHousekeeping()
{
    LogGeometry geometry = {};
    bool opened = false;
    // A burst of presses is one step: an even number changes nothing.
    const uint32_t presses = splash_esc_presses.load(std::memory_order_acquire);
    const bool toggle = ((presses - splash_esc_handled) & 1U) != 0;
    splash_esc_handled = presses;
    if (toggle)
    {
        SplashToggleLog(&geometry, &opened);
    }
    if (!splash_log_visible.load(std::memory_order_acquire))
    {
        return;
    }
    if (!opened && Time::TickCount() < splash_log_next_tick)
    {
        return;
    }
    splash_log_next_tick = Time::TickCount() + Time::TicksPerSecond() / 10;
    const size_t length = KernelLog::Snapshot(splash_log_text, sizeof(splash_log_text));
    const uint64_t hash = HashBytes(splash_log_text, length);
    if (!opened && hash == splash_log_hash)
    {
        return;
    }
    {
        Sync::SpinLockGuard guard(display_lock);
        if (!splash_log_open || !SplashLogGeometryLocked(&geometry))
        {
            return;
        }
    }
    splash_log_hash = hash;
    const uint32_t count = Splash::WrapLogTail(splash_log_text, length, geometry.columns,
                                               splash_log_rows, geometry.rows);
    for (uint32_t row = 0; row < geometry.rows; ++row)
    {
        const bool filled = row < count;
        if (!SplashLogRow(geometry, row,
                          filled ? splash_log_text + splash_log_rows[row].offset : "",
                          filled ? splash_log_rows[row].length : 0, true))
        {
            return;
        }
    }
}

void SplashHousekeeping()
{
    SplashLogHousekeeping();
    SplashEndHousekeeping();
}

uint64_t StatusTaskMain(void*)
{
    const uint64_t ticks_per_second = Time::TicksPerSecond();
    CpuSample previous = TakeCpuSample();
    uint32_t busy_cpus = 0;
    uint64_t next_sample_tick = Time::TickCount() + ticks_per_second;
    for (;;)
    {
        SplashHousekeeping();
        FollowDisplayHost();
        if (Time::TickCount() >= next_sample_tick)
        {
            const CpuSample current = TakeCpuSample();
            busy_cpus = CountBusyCpus(previous, current);
            previous = current;
            next_sample_tick = Time::TickCount() + ticks_per_second;
        }
        DrawStatus(busy_cpus);
        const uint64_t flags = status_lock.LockIrqSave();
        if (!status_changed)
        {
            // An open log is looked at again in 100 ms.
            uint64_t wake = next_sample_tick;
            if (splash_log_visible.load(std::memory_order_acquire) &&
                Time::TickCount() + ticks_per_second / 10 < wake)
            {
                wake = Time::TickCount() + ticks_per_second / 10;
            }
            Scheduler::WaitOn(status_waiters, status_lock, wake);
        }
        status_changed = false;
        status_lock.UnlockIrqRestore(flags);
    }
}

void ReleaseOwner(const void* owner)
{
    ReleaseDisplay(owner);
}

uint32_t EventTime()
{
    return static_cast<uint32_t>(Time::UptimeMilliseconds());
}

// The signal goes before the event, so a reader that misses the signal's wakeup is woken by the
// push. SignalForeground takes process_lock, which is never taken under display_lock.
bool TakeKey(const Input::KeyEvent& event)
{
    if (event.code == Input::KeyCode::Escape && splash_up.load(std::memory_order_relaxed))
    {
        if (event.transition == Input::KeyTransition::Press)
        {
            splash_esc_presses.fetch_add(1, std::memory_order_release);
            NotifyStatusChanged();
        }
        return true;
    }
    uint32_t console;
    bool raw_keys;
    {
        Sync::SpinLockGuard guard(display_lock);
        console = shown_console;
        if (!owners.Acquired(console))
        {
            return false;
        }
        // A program waiting for the splash to end gets nothing, and neither does the terminal,
        // whose Ctrl+C would signal the program's own group (design 1.7, I10).
        if (console == 0 && splash_up.load(std::memory_order_relaxed))
        {
            return true;
        }
        raw_keys = owners.RawKeys(console);
    }
    const bool interrupt = !raw_keys && Input::IsInterruptKey(event);
    if (interrupt)
    {
        console_terminals[console].SignalForeground(User::SignalInterrupt);
    }
    bool delivered = false;
    {
        Sync::SpinLockGuard guard(display_lock);
        if (shown_console == console && owners.DeliverKey(console, event, EventTime()))
        {
            delivered = true;
            Scheduler::WakeAll(event_waiters[console]);
        }
    }
    Poll::Notify();
    return delivered || interrupt;
}

} // namespace

Terminals::Terminal* Terminal()
{
    return &console_terminals[0];
}

Terminals::Terminal* Terminal(uint32_t console)
{
    return console < Count ? &console_terminals[console] : nullptr;
}

void Initialize(Term* terms, Framebuffer* framebuffer)
{
    Devices::SetConsoles(terminal_pointers, Count);
    Input::SetConsoleSwitch(Show);
    if (terms == nullptr)
    {
        return;
    }
    display_framebuffer = framebuffer;
    if (framebuffer != nullptr)
    {
        Devices::SetFramebuffer(true);
        Files::SetFramebufferRelease(ReleaseOwner);
        Input::SetGraphicsKeys(TakeKey);
    }
    for (uint32_t console = 0; console < Count; ++console)
    {
        Sync::SpinLockGuard guard(display_lock);
        screens[console].term = &terms[console];
        if (terms[console].ContentRows() != 0)
        {
            console_terminals[console].SetSize(terms[console].ContentRows(),
                                               terms[console].Columns());
        }
    }
    if (Time::TicksPerSecond() == 0)
    {
        return;
    }
    Scheduler::TaskId status_task;
    if (!Scheduler::CreateTask(StatusTaskMain, nullptr, &status_task) ||
        !Scheduler::SetPriority(status_task, Scheduler::TaskPriority::High))
    {
        Panic("Could not start the status bar task");
    }
    status_running.store(true, std::memory_order_release);
    SplashEndHousekeeping();
}

void Show(uint32_t console)
{
    if (console >= Count || Panicked())
    {
        return;
    }
    if (switch_hold.Held() && !switch_hold.Permits(console_terminals[console].Session()))
    {
        return;
    }
    {
        Sync::SpinLockGuard guard(display_lock);
        if (console == shown_console)
        {
            return;
        }
        const uint32_t now = EventTime();
        if (owners.Acquired(shown_console))
        {
            owners.Hide(shown_console, Input::CurrentModifiers(), now);
            Scheduler::WakeAll(event_waiters[shown_console]);
        }
        if (screens[shown_console].term != nullptr)
        {
            screens[shown_console].term->SetShown(false);
        }
        // Console 0's term is hidden now, so leaving graphics mode draws nothing.
        if (splash_up.load(std::memory_order_relaxed))
        {
            splash_report = FinishSplashLocked(Splash::End::Switch, true);
            splash_report_pending.store(true, std::memory_order_release);
        }
        __atomic_store_n(&shown_console, console, __ATOMIC_RELEASE);
        if (screens[console].term != nullptr)
        {
            screens[console].term->SetShown(true);
        }
        if (owners.Acquired(console))
        {
            owners.Show(console, now);
            Scheduler::WakeAll(event_waiters[console]);
        }
        Input::SetKeyboardTerminal(&console_terminals[console]);
    }
    Poll::Notify();
    NotifyStatusChanged();
}

uint64_t HoldSwitch(const void* holder, uint64_t session, uint32_t console)
{
    if (console >= Count)
    {
        return User::SyscallErrorNotTerminal;
    }
    const uint64_t taken = switch_hold.Take(holder, session);
    if (taken == 0)
    {
        Show(console);
    }
    return taken;
}

uint64_t ReleaseSwitchHold(const void* holder)
{
    return switch_hold.Release(holder);
}

void EndSwitchHold(const void* holder)
{
    switch_hold.End(holder);
}

uint32_t Shown()
{
    return __atomic_load_n(&shown_console, __ATOMIC_ACQUIRE);
}

uint32_t IndexOf(const Terminals::Terminal* terminal)
{
    for (uint32_t console = 0; console < Count; ++console)
    {
        if (terminal != nullptr && terminal == &console_terminals[console])
        {
            return console;
        }
    }
    return Count;
}

void DisplaySize(uint32_t* width, uint32_t* height)
{
    *width = display_framebuffer == nullptr ? 0 : display_framebuffer->GetWidth();
    *height = display_framebuffer == nullptr ? 0 : display_framebuffer->GetHeight();
}

namespace
{

// The back buffer and the backend's pixels are one size at a time, so the consoles, the owners and
// the framebuffer change together under display_lock.
uint64_t ApplyModeLocked(Display::Size size) REQUIRES(display_lock)
{
    Display::Backend* backend =
        display_framebuffer == nullptr ? nullptr : display_framebuffer->backend();
    if (backend == nullptr || !backend->CanChangeMode())
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (splash_up.load(std::memory_order_relaxed))
    {
        return User::SyscallErrorBusy;
    }
    const uint64_t bytes = backend->BackBufferBytes(size);
    if (bytes == 0 || bytes > display_framebuffer->capacity())
    {
        return User::SyscallErrorInvalidArgument;
    }
    Display::Screen screen{};
    if (backend->SetMode(size, &screen) != Display::Refusal::None)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (!display_framebuffer->resize(screen))
    {
        Panic("Display mode does not fit the back buffer");
    }
    const uint32_t now = EventTime();
    for (uint32_t console = 0; console < Count; ++console)
    {
        if (screens[console].term != nullptr)
        {
            screens[console].term->Resize();
        }
        owners.Resized(console, now);
        Scheduler::WakeAll(event_waiters[console]);
    }
    return 0;
}

void AnnounceModeChange()
{
    for (uint32_t console = 0; console < Count; ++console)
    {
        const Term* term = screens[console].term;
        if (term != nullptr && term->ContentRows() != 0)
        {
            console_terminals[console].SetSize(term->ContentRows(), term->Columns());
        }
    }
    Poll::Notify();
    NotifyStatusChanged();
}

} // namespace

void DisplayModes(User::FramebufferModes* modes)
{
    *modes = {};
    Sync::SpinLockGuard guard(display_lock);
    const Display::Backend* backend =
        display_framebuffer == nullptr ? nullptr : display_framebuffer->backend();
    if (backend != nullptr && backend->CanChangeMode())
    {
        modes->changeable = 1;
        for (uint32_t index = 0;
             index < backend->ModeCount() && modes->count < User::MaximumFramebufferModes; ++index)
        {
            Display::Size size{};
            if (backend->ModeAt(index, &size))
            {
                modes->modes[modes->count++] = {size.width, size.height};
            }
        }
        return;
    }
    if (display_framebuffer != nullptr)
    {
        modes->count = 1;
        modes->modes[0] = {display_framebuffer->GetWidth(), display_framebuffer->GetHeight()};
    }
}

uint64_t SetDisplayMode(const void* owner, uint32_t width, uint32_t height)
{
    {
        Sync::SpinLockGuard guard(display_lock);
        if (owners.ConsoleOf(owner) == Count)
        {
            return User::SyscallErrorInvalidArgument;
        }
        const uint64_t result = ApplyModeLocked({width, height});
        if (result != 0)
        {
            return result;
        }
        follow_quiet_until_ms = Time::UptimeMilliseconds() + FollowQuietMs;
    }
    AnnounceModeChange();
    return 0;
}

void FollowDisplayHost()
{
    if (display_framebuffer == nullptr || Panicked() || splash_up.load(std::memory_order_relaxed))
    {
        return;
    }
    {
        Sync::SpinLockGuard guard(display_lock);
        Display::Backend* backend = display_framebuffer->backend();
        Display::Size size{};
        if (backend != nullptr && Time::UptimeMilliseconds() < follow_quiet_until_ms)
        {
            backend->AcceptHostSize();
            return;
        }
        if (backend == nullptr || !backend->CanChangeMode() || !backend->PollPreferredMode(&size) ||
            ApplyModeLocked(size) != 0)
        {
            return;
        }
    }
    AnnounceModeChange();
}

uint64_t AcquireDisplay(uint32_t console, const void* owner, uint64_t flags)
{
    Sync::SpinLockGuard guard(display_lock);
    if (console >= Count || screens[console].term == nullptr)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint64_t acquired =
        owners.Acquire(console, owner, ShownToOwnerLocked(console), EventTime(), flags);
    if (acquired == 0)
    {
        // The splash has put the term into graphics mode, so this keeps the screen whatever the
        // flags say; the end blanks it for an owner that did not ask to keep it.
        screens[console].term->SetGraphics(true, (flags & User::FramebufferAcquireKeepScreen) != 0);
        if (console == 0 && splash_up.load(std::memory_order_relaxed))
        {
            const uint64_t now_ms = SplashClock(Time::UptimeMilliseconds());
#if defined(FEATHEROS_KERNEL_TESTS)
            uint64_t unset = NoTime;
            splash_test_owner_ms.compare_exchange_strong(unset, now_ms, std::memory_order_relaxed);
#endif
            splash_player.OwnerArrived(now_ms);
        }
    }
    return acquired;
}

uint64_t ReleaseDisplay(const void* owner)
{
    {
        Sync::SpinLockGuard guard(display_lock);
        const uint32_t console = owners.Release(owner);
        if (console == Count)
        {
            return User::SyscallErrorInvalidArgument;
        }
        if (console == 0 && splash_up.load(std::memory_order_relaxed))
        {
            // The splash goes on; nothing may repaint the console over it (I4).
            splash_player.OwnerGone(SplashClock(Time::UptimeMilliseconds()));
        }
        else
        {
            screens[console].term->SetGraphics(false);
        }
        Scheduler::WakeAll(event_waiters[console]);
    }
    Poll::Notify();
    return 0;
}

bool OwnsDisplay(const void* owner)
{
    Sync::SpinLockGuard guard(display_lock);
    return owners.ConsoleOf(owner) != Count;
}

uint64_t TakeEvents(const void* owner, User::FramebufferEvent* events, uint32_t capacity)
{
    Sync::SpinLockGuard guard(display_lock);
    return owners.TakeEvents(owner, events, capacity);
}

void WaitForEvents(const void* owner)
{
    const uint64_t flags = display_lock.LockIrqSave();
    const uint32_t console = owners.ConsoleOf(owner);
    if (console != Count && owners.PendingEvents(owner) == 0)
    {
        Scheduler::WaitOn(event_waiters[console], display_lock);
    }
    display_lock.UnlockIrqRestore(flags);
}

int16_t PollEvents(const void* owner)
{
    Sync::SpinLockGuard guard(display_lock);
    if (owners.ConsoleOf(owner) == Count)
    {
        return User::PollError;
    }
    return owners.PendingEvents(owner) != 0 ? User::PollReadable : 0;
}

uint32_t DroppedEvents(const void* owner)
{
    Sync::SpinLockGuard guard(display_lock);
    return owners.DroppedEvents(owner);
}

bool PresentRow(const void* owner, uint32_t screen_x, uint32_t y, const uint32_t* pixels,
                uint32_t count)
{
    Sync::SpinLockGuard guard(display_lock);
    const uint32_t console = owners.ConsoleOf(owner);
    if (console == Count)
    {
        return false;
    }
    if (Panicked())
    {
        return true;
    }
    if (ShownToOwnerLocked(console))
    {
        display_framebuffer->presentRow(screen_x, y, pixels, count);
        display_framebuffer->draw(screen_x, y, count, 1);
    }
    return true;
}

bool DirectPresentSupported()
{
    return display_framebuffer != nullptr && display_framebuffer->acceptsDirectRows();
}

DirectPresent PresentRowDirect(const void* owner, uint32_t screen_x, uint32_t y, uint32_t count,
                               RowFill fill, void* context)
{
    Sync::SpinLockGuard guard(display_lock);
    const uint32_t console = owners.ConsoleOf(owner);
    if (console == Count)
    {
        return DirectPresent::NotOwner;
    }
    if (Panicked() || !ShownToOwnerLocked(console))
    {
        return DirectPresent::Presented;
    }
    uint8_t* destination = display_framebuffer->directRow(screen_x, y, count);
    if (destination == nullptr)
    {
        return DirectPresent::Unsupported;
    }
    if (!fill(context, destination))
    {
        return DirectPresent::FillFailed;
    }
    display_framebuffer->draw(screen_x, y, count, 1);
    return DirectPresent::Presented;
}

void NotifyStatusChanged()
{
    if (!status_running.load(std::memory_order_acquire))
    {
        return;
    }
    const uint64_t flags = status_lock.LockIrqSave();
    status_changed = true;
    Scheduler::WakeAll(status_waiters);
    status_lock.UnlockIrqRestore(flags);
}

namespace
{

// The kernel has no theme, so the panic screen's colours are constants.
constexpr uint32_t PanicRuleColor = 0xC0392B;
constexpr uint32_t PanicNoteColor = 0x808080;
// The header's rows, above the log.
constexpr uint32_t PanicHeaderRows = 6;
char panic_log[8 * 1024];

// The newest log lines that fit in `rows` rows of `columns`, without a newline after the last.
void PrintPanicLog(Term& term, uint32_t rows, uint32_t columns)
{
    size_t length = KernelLog::SnapshotForPanic(panic_log, sizeof(panic_log));
    while (length > 0 && panic_log[length - 1] == '\n')
    {
        panic_log[--length] = '\0';
    }
    size_t start = length;
    for (uint32_t used = 0; start > 0;)
    {
        const size_t end = start == length ? start : start - 1;
        size_t begin = end;
        while (begin > 0 && panic_log[begin - 1] != '\n')
        {
            --begin;
        }
        const size_t needed = end == begin ? 1 : (end - begin + columns - 1) / columns;
        if (used + needed > rows)
        {
            break;
        }
        used += static_cast<uint32_t>(needed);
        start = begin;
    }
    for (size_t index = start; index < length; ++index)
    {
        // A logged escape sequence must not move the cursor over the reason.
        if (panic_log[index] != '\n' && static_cast<uint8_t>(panic_log[index]) < 0x20)
        {
            panic_log[index] = '?';
        }
    }
    term.Print(panic_log + start);
}

// Allocates nothing and takes no lock. Term 0 is shown, in text mode and with its modes reset.
void DrawPanicScreen(Term& term, const char* reason)
{
    term.Print("\x1b[?25l\x1b[H\x1b[2J\n");
    term.PrintLn("FeatherOS stopped");
    term.PrintLn(reason);
    term.PrintLn("Nothing more is saved. Hold the power button to turn the computer off.");
    term.Print("\n");
    const uint32_t rows = term.ContentRows();
    if (rows > PanicHeaderRows + 1 && term.Columns() != 0)
    {
        PrintPanicLog(term, rows - PanicHeaderRows, term.Columns());
    }
    term.DrawRule(0, PanicRuleColor);
    term.DrawRule(PanicHeaderRows - 2, PanicNoteColor);
}

} // namespace

void SetPanicScreen(Term* terms)
{
    panic_terms.store(terms, std::memory_order_release);
}

void RevealForPanic(const char* reason)
{
    Term* terms = panic_terms.load(std::memory_order_acquire);
    if (terms == nullptr)
    {
        return;
    }
    const uint32_t self = Cpu::CurrentIndex() + 1;
    uint32_t expected = 0;
    if (panic_cpu.compare_exchange_strong(expected, self, std::memory_order_acq_rel))
    {
        panic_stage.store(PanicStage::Stopping, std::memory_order_release);
        Smp::StopOtherCpus(Smp::PanicSpinLimit);
    }
    else if (expected != self)
    {
        Smp::NoteParked();
        HaltCpu();
    }
    else if (panic_stage.load(std::memory_order_acquire) == PanicStage::Drawing)
    {
        HaltCpu();
    }
    // Here a panic inside StopOtherCpus lands too, and goes on with the drawing.
    panic_stage.store(PanicStage::Drawing, std::memory_order_release);
    splash_up.store(false, std::memory_order_release);
    for (uint32_t console = 0; console < Count; ++console)
    {
        terms[console].SetShown(false);
    }
    terms[0].SetGraphics(false);
    // A program's colours, alternate screen or half-written escape sequence must not hide or eat
    // the reason; hidden, so this draws nothing.
    terms[0].ResetModes();
    terms[0].SetShown(true);
    DrawPanicScreen(terms[0], reason);
    if (display_framebuffer != nullptr)
    {
        display_framebuffer->flush();
    }
}

void PrepareSplash(Term* term, Framebuffer* framebuffer)
{
    Sync::SpinLockGuard guard(display_lock);
    splash_term = term;
    splash_framebuffer = framebuffer;
    term->SetGraphics(true, true);
    framebuffer->clear(BootPicture::BackgroundColor);
    framebuffer->draw();
    splash_player.Prepare();
    splash_up.store(true, std::memory_order_release);
}

void StartSplash(char* reason, size_t capacity)
{
    reason[0] = '\0';
    if (!splash_up.load(std::memory_order_relaxed))
    {
        return;
    }
    Initramfs::File file;
    BootPicture::FileView view;
    if (!Initramfs::Open("system", SplashFileName, &file))
    {
        String::FormatTo(reason, capacity, "boot.ffbp is missing");
    }
    else
    {
        const uint8_t* data = file.data;
        size_t size = static_cast<size_t>(file.size);
#if defined(FEATHEROS_KERNEL_TESTS)
        if (splash_test_damaged.load(std::memory_order_relaxed) && size > 1)
        {
            ++data;
            --size;
        }
#endif
        const BootPicture::FileStatus status = BootPicture::FileView::Parse(data, size, &view);
        if (status != BootPicture::FileStatus::Ok)
        {
            String::FormatTo(reason, capacity, "boot.ffbp is damaged ({})",
                             BootPicture::FileStatusName(status));
        }
    }
    Sync::SpinLockGuard guard(display_lock);
    if (reason[0] != '\0')
    {
        FinishSplashLocked(Splash::End::Failure);
        return;
    }
    splash_painter.emplace(view, splash_framebuffer->GetWidth(), splash_framebuffer->GetHeight());
    splash_shown = {0, 0, BootPicture::Stage::Processors};
    splash_player.Start(static_cast<uint32_t>(splash_painter->GetLayout().track_width));
    SplashTarget target(*splash_framebuffer);
    splash_painter->PaintAll(splash_shown, target);
}

void BootStage(BootPicture::Stage stage)
{
    if (!splash_up.load(std::memory_order_relaxed))
    {
        return;
    }
    Sync::SpinLockGuard guard(display_lock);
    if (splash_up.load(std::memory_order_relaxed))
    {
#if defined(FEATHEROS_KERNEL_TESTS)
        if (stage == BootPicture::Stage::Desktop)
        {
            uint64_t unset = NoTime;
            splash_test_desktop_ms.compare_exchange_strong(
                unset, SplashClock(Time::UptimeMilliseconds()), std::memory_order_relaxed);
        }
#endif
        splash_player.StageReached(stage, SplashClock(Time::UptimeMilliseconds()));
    }
}

bool SplashUp()
{
    return splash_up.load(std::memory_order_relaxed);
}

void SplashTick(uint64_t now_ms)
{
    if (!splash_up.load(std::memory_order_relaxed) || now_ms % BootPicture::SampleMs != 0)
    {
        return;
    }
#if defined(FEATHEROS_KERNEL_TESTS)
    if (splash_test_holding.load(std::memory_order_acquire))
    {
        return;
    }
    if (SplashTestSkipsTick(now_ms))
    {
        splash_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
#endif
    if (!display_lock.TryLock())
    {
        splash_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const Splash::End end = SplashTickLocked(now_ms);
    const bool for_status_task =
        end != Splash::End::None && status_running.load(std::memory_order_acquire);
    if (end != Splash::End::None && !for_status_task)
    {
        // No task can run to end it, so the tick does; the log line waits for the status task.
        splash_report = FinishSplashLocked(end);
        splash_report_pending.store(true, std::memory_order_release);
    }
    display_lock.Unlock();
    if (for_status_task)
    {
        NotifyStatusChanged();
    }
}

void SplashFailed()
{
    if (!splash_up.load(std::memory_order_relaxed))
    {
        return;
    }
    Sync::SpinLockGuard guard(display_lock);
    if (splash_up.load(std::memory_order_relaxed))
    {
        splash_player.Failed();
    }
}

void WriteCharacter(char character)
{
    DeviceWrite(&screens[0], &character, 1);
    console_terminals[0].NotifyOutput();
}

void WriteLine(const char* text)
{
    if (text[0] == 'K' && text[1] == 'E' && text[2] == 'R' && text[3] == 'N' && text[4] == '/')
    {
        KernelLog::Append(text);
    }
    {
        Sync::SpinLockGuard guard(display_lock);
        // A program's unfinished escape sequence must not hide a kernel line.
        if (screens[0].term != nullptr)
        {
            screens[0].term->EndSequence();
        }
        size_t length = 0;
        while (text[length] != '\0')
        {
            ++length;
        }
        if (length < 64)
        {
            char line[65];
            for (size_t index = 0; index < length; ++index)
            {
                line[index] = text[index];
            }
            line[length] = '\n';
            WriteToDisplayLocked(screens[0], line, length + 1);
        }
        else
        {
            WriteToDisplayLocked(screens[0], text, length);
            WriteToDisplayLocked(screens[0], "\n", 1);
        }
    }
    console_terminals[0].NotifyOutput();
}

#if defined(FEATHEROS_KERNEL_TESTS)
void WriteSerialLine(const char* text)
{
    Sync::SpinLockGuard guard(display_lock);
    Serial::Write(text);
    Serial::Write("\n");
}

void SplashTestPanicAt(uint32_t sample)
{
    splash_test_panic_sample.store(sample, std::memory_order_relaxed);
}

void SplashTestShortStall(uint64_t stall_ms)
{
    Sync::SpinLockGuard guard(display_lock);
    splash_player.SetStallMs(stall_ms);
}

void SplashTestDamageFile()
{
    splash_test_damaged.store(true, std::memory_order_relaxed);
}

void SplashTestSkipWindow()
{
    splash_test_skipping.store(true, std::memory_order_relaxed);
}

bool SplashTestHold(const BootPicture::State& state)
{
    Sync::SpinLockGuard guard(display_lock);
    if (!splash_up.load(std::memory_order_relaxed) || !splash_painter.has_value() || splash_ending)
    {
        return false;
    }
    if (!splash_test_holding.load(std::memory_order_relaxed))
    {
        splash_test_hold_began_ms.store(Time::UptimeMilliseconds(), std::memory_order_relaxed);
        splash_test_holding.store(true, std::memory_order_release);
    }
    SplashTarget target(*splash_framebuffer);
    splash_painter->PaintChange(splash_shown, state, target);
    splash_shown = state;
    return true;
}

void SplashTestGateOwnerEnd(bool closed)
{
    splash_test_gate.store(closed, std::memory_order_release);
}

void SplashTestRelease()
{
    Sync::SpinLockGuard guard(display_lock);
    const uint64_t began = splash_test_hold_began_ms.exchange(NoTime, std::memory_order_relaxed);
    if (began != NoTime)
    {
        splash_test_held_ms.fetch_add(Time::UptimeMilliseconds() - began,
                                      std::memory_order_relaxed);
    }
    splash_test_holding.store(false, std::memory_order_release);
}
#endif

} // namespace FeatherOS::Console

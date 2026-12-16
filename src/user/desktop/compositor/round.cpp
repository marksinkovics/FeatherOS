#include "user/desktop/compositor/round.h"

#include "user/desktop/wire/messages.h"

#include <algorithm>

namespace FeatherOS::Desktop
{

namespace
{

constexpr int MaxPresentFailures = 10;
// Flush and Settle passes after the round's first one while a Configure still waits.
constexpr int MaxConfigureRounds = 4;

} // namespace

bool ReadBudget::Left(uint64_t mapped) const
{
    return m_left > 0 && mapped < Wire::MaxMappedPerWake;
}

size_t ReadBudget::Capacity(size_t chunk) const
{
    return chunk < m_left ? chunk : m_left;
}

void ReadBudget::Charge(size_t bytes, size_t descriptors)
{
    const size_t charge = Wire::ReadCharge(bytes, descriptors);
    m_left -= charge < m_left ? charge : m_left;
}

void RoundHost::ReportRoles() {}
void RoundHost::ShortcutsIgnored(uint64_t) {}
void RoundHost::VeilGone() {}
void RoundHost::VeilFirstFrame(const Veil&, const Graphics::Surface&) {}
void RoundHost::Composing() {}
void RoundHost::Composed() {}
void RoundHost::FrameShown(const Graphics::Region&) {}
void RoundHost::BudgetEnded(uint64_t, int64_t) {}
void RoundHost::Held(const std::vector<std::string>&) {}
void RoundHost::PresentFailed() {}
void RoundHost::CaptureStarts() {}
void RoundHost::CaptureEnded() {}

Round::Round(RoundHost* host, Stage* stage, Server* server, Desk* desk, ShellLink* shell_link,
             Seat* seat, int32_t scale)
    : m_host(host), m_stage(stage), m_server(server), m_desk(desk), m_shell_link(shell_link),
      m_seat(seat), m_scale(scale), m_veil(&stage->GetScene())
{
}

int64_t Round::UiAt(int64_t real)
{
    const int64_t ui = m_server->TimePacer().Now(real);
    m_server->SetUiNow(ui);
    return ui;
}

void Round::Tick(int64_t now)
{
    m_seat->Tick(now);
    m_server->Tick(now);
    if (m_idle.Fire(now))
    {
        m_server->CloseForLock();
    }
    if (m_screen_off.Fire(now))
    {
        m_stage->SetBlank(true);
    }
    m_host->ReportRoles();
    const int64_t ui = UiAt(now);
    m_desk->Tick(ui);
    if (!m_server->TimePacer().Held())
    {
        m_server->TimeReached(ui);
    }
    Settle();
}

void Round::ApplyInput()
{
    while (m_host->ApplyNextInput())
    {
        m_idle.Activity(m_host->Time());
        m_screen_off.Activity(m_host->Time());
        m_stage->SetBlank(false);
        Settle();
    }
    // Injected reports are not activity: only a person at a device keeps the screen open.
    // Injected reports go between the devices' whole ones, and few enough not to stall a frame.
    for (uint32_t count = 0; count < Injector::PerWake && m_server->InjectionPending(); ++count)
    {
        m_server->ApplyInjection(m_seat);
        Settle();
    }
}

void Round::ReadClient(ClientId client, int64_t now)
{
    m_host->ReadClient(client, now);
    Settle();
}

void Round::Finish(const std::vector<ClientId>& ready, int64_t woke)
{
    m_wake_frames = m_frames;
    for (const ClientId client : ready)
    {
        ReadClient(client, woke);
    }
    // The user's key can make the shell stuck; `desktop` is told at once, not at the next wake.
    m_host->ReportRoles();
    const int64_t ui = UiAt(m_host->Time());
    Feed(ui);
    if (FrameDue(ui))
    {
        Frame(ui);
    }
    RunCapture();
    m_server->Flush();
    Settle();
    // What that Settle asked of a client (a focus or zone state, a resend after an answer) goes
    // out now, not at some later wake: its patience starts when it is asked for. Each pass
    // appends what waits, so this ends; the rounds are few and the loop's timeout takes up what is
    // left.
    for (int round = 0; round < MaxConfigureRounds && m_server->ConfigureWaiting(); ++round)
    {
        m_server->Flush();
        Settle();
    }
    // What the round changed goes to the shell as the newest state (M42 1.5), after the last
    // Settle, so that nothing waits for the next wake.
    m_shell_link->Flush(m_host->Time());
    m_server->Flush();
    Settle();
    // Flush may have ended clients, whose windows leave damage behind.
    Feed(UiAt(m_host->Time()));
    Pace(m_host->Time());
}

int32_t Round::Timeout(int64_t now_us) const
{
    const int64_t now = now_us / 1000;
    const Pacer& pacer = m_server->TimePacer();
    // Held time moves only inside an Advance, so no ui-domain deadline can wake the loop; after a
    // hold ended, ui runs `offset` ahead of real time.
    const bool held = pacer.Held();
    const int64_t offset = pacer.Offset();
    int32_t timeout = held ? -1 : m_clock.TimeoutMs(now_us + offset * 1000);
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
    const auto earlier_ui = [&earlier, offset](int64_t deadline)
    {
        if (deadline >= 0)
        {
            earlier(std::max<int64_t>(deadline - offset, 0));
        }
    };
    earlier(m_server->NextDeadline());
    earlier(m_shell_link->NextDeadline());
    earlier(m_idle.Deadline());
    earlier(m_screen_off.Deadline());
    earlier(m_server->FrameWake());
    earlier(m_seat->NextRepeat());
    // State for the shell that did not fit its queue, which has room again.
    if (m_shell_link->Waiting())
    {
        timeout = 0;
    }
    // A Configure the last Settle asked for and the loop has not sent (its rounds ran out): the
    // queue is empty, so the next Flush appends it and this stops.
    if (m_server->ConfigureWaiting())
    {
        timeout = 0;
    }
    // One capture runs per wake, so another one waiting is owed a wake of its own.
    ClientId capturer = 0;
    Wire::Capture capture = {};
    if (m_server->NextCapture(&capturer, &capture))
    {
        timeout = 0;
    }
    if (m_server->InjectionPending())
    {
        timeout = 0;
    }
    if (held)
    {
        const Server::ActiveAdvance& advance = m_server->CurrentAdvance();
        if (CanPace())
        {
            timeout = 0;
        }
        else if (advance.active)
        {
            earlier(advance.stall_since + AdvanceStallMs);
        }
    }
    else
    {
        const int64_t ui_now = now + offset;
        earlier_ui(m_desk->NextDeadline());
        earlier_ui(m_desk->AnimationWake(ui_now));
        earlier_ui(m_desk->ThumbnailWake(ui_now));
        earlier_ui(m_veil.Deadline());
        if (const int64_t wake = m_server->NextWake(); wake >= 0)
        {
            earlier(pacer.RealOf(wake, now));
        }
    }
    return timeout;
}

bool Round::CanPace() const
{
    // An Advance sent after an injection does not end before the injection is applied.
    return m_server->CurrentAdvance().active && !m_server->AdvanceAwaitsInjection() &&
           m_server->AllQuiet() && !m_server->OutputPending();
}

bool Round::FrameDue(int64_t ui) const
{
    return m_host->MayPresent() && m_clock.Due(ui);
}

void Round::AnswerAdvance(uint32_t status, uint32_t flags, const char* app_id)
{
    m_server->AnswerAdvance(status, flags, app_id);
    m_server->Flush();
    m_pace_live = false;
}

void Round::Pace(int64_t real)
{
    // The stall limit starts over whenever a client that was not quiet sends a request.
    const uint64_t busy = m_server->BusyRequests();
    const bool busy_moved = busy != m_busy_seen;
    m_busy_seen = busy;
    const Server::ActiveAdvance& advance = m_server->CurrentAdvance();
    if (!advance.active)
    {
        m_pace_live = false;
        return;
    }
    if (!m_pace_live)
    {
        m_pace_live = true;
        m_pace_frames = m_wake_frames;
        m_pace_transition = false;
    }
    if (busy_moved)
    {
        m_server->RestartStall(real);
    }
    m_pace_transition = m_pace_transition || m_desk->Animating();
    const auto flags = [this]
    {
        uint32_t flags = 0;
        if (m_server->TimedRequests() > m_server->CurrentAdvance().timed_base ||
            m_frames > m_pace_frames || m_pace_transition)
        {
            flags |= Wire::AdvancedWorked;
        }
        if (m_server->NeedsFrame() || !m_stage->GetScene().Damaged().Empty())
        {
            flags |= Wire::AdvancedFrameOwed;
        }
        if (m_desk->Animating())
        {
            flags |= Wire::AdvancedTransition;
        }
        return flags;
    };
    int64_t ui = m_server->UiNow();
    if (m_server->AdvanceAwaitsInjection())
    {
        return;
    }
    // a
    if (!m_server->AllQuiet())
    {
        if (real - advance.stall_since >= AdvanceStallMs)
        {
            char app[Wire::AppIdLength] = {};
            m_server->ExcludeBusy(app);
            AnswerAdvance(Wire::AdvanceStalled, flags(), app);
        }
        return;
    }
    // Output a client's full queue holds back is not its own fault to wait for forever.
    if (m_server->OutputPending())
    {
        if (real - advance.stall_since >= AdvanceStallMs)
        {
            char app[Wire::AppIdLength] = {};
            const bool named = m_server->PendingOwner(app);
            AnswerAdvance(Wire::AdvanceStalled, flags(), named ? app : nullptr);
        }
        return;
    }
    // b
    if (FrameDue(ui))
    {
        Frame(ui);
        m_server->Flush();
        Settle();
        return;
    }
    // c
    // A wake that was set after the last step reached it is owed its Time before time goes on.
    if (m_server->TimeReached(ui))
    {
        m_server->Flush();
        Settle();
        return;
    }
    int64_t next = advance.target;
    const auto consider = [&next, ui](int64_t wake)
    {
        if (wake > ui && wake < next)
        {
            next = wake;
        }
    };
    consider(m_server->NextWake());
    if (m_host->MayPresent())
    {
        consider(m_clock.DueAt(ui));
    }
    consider(m_desk->AnimationWake(ui));
    consider(m_desk->NextDeadline());
    consider(m_veil.Deadline());
    consider(m_desk->ThumbnailWake(ui));
    // d
    if (next <= ui)
    {
        // What a Settle asked of a client, or output that has not gone out, is part of the quiet.
        if (!m_server->ConfigureWaiting())
        {
            AnswerAdvance(Wire::AdvanceDone, flags(), nullptr);
        }
        return;
    }
    // e
    m_server->CountAdvanceStep();
    if (advance.steps > MaxAdvanceSteps)
    {
        char app[Wire::AppIdLength] = {};
        const bool named = m_server->WakeOwner(next, app);
        AnswerAdvance(Wire::AdvanceSteps, flags(), named ? app : nullptr);
        return;
    }
    ui = next;
    m_server->SetUiNow(ui);
    m_desk->Tick(ui);
    Settle();
    m_server->TimeReached(ui);
    Feed(ui);
    m_server->Flush();
    Settle();
}

void Round::Settle()
{
    m_desk->Settle(m_seat);
    Wire::SetLook look;
    if (m_desk->TakeLook(&look))
    {
        m_stage->SetTheme(static_cast<UI::ThemeId>(look.theme),
                          static_cast<UI::AccentId>(look.accent));
        m_stage->SetPlainWallpaper((look.flags & Wire::LookPlainWallpaper) != 0);
        m_stage->GetCursor().SetSize(Wm::Px(static_cast<int32_t>(look.pointer_size), m_scale));
        m_seat->SetNaturalScroll((look.flags & Wire::LookScrollTraditional) == 0);
        m_seat->SetPointerSpeed(look.pointer_speed);
        m_seat->SetSwapButtons((look.flags & Wire::LookSwapButtons) != 0);
        const uint32_t delay = ((look.flags >> Wire::LookRepeatDelayShift) & 0xFF) * 10;
        const uint32_t rate = (look.flags >> Wire::LookRepeatRateShift) & 0xFF;
        m_seat->SetKeyRepeat(rate == 0 ? 0 : delay, rate);
        m_idle.Configure(look.idle_seconds, m_host->Time());
        const uint32_t screen_off =
            ((look.flags >> Wire::LookScreenOffShift) & Wire::LookScreenOffMask) *
            Wire::ScreenOffStepSeconds;
        m_screen_off.Configure(screen_off, m_host->Time());
        if (screen_off == 0)
        {
            m_stage->SetBlank(false);
        }
    }
    // A registration the server ignored (a key of the window table, a key held twice, past 32).
    if (m_server->ShortcutsRefused() != m_shortcuts_reported)
    {
        m_shortcuts_reported = m_server->ShortcutsRefused();
        m_host->ShortcutsIgnored(m_shortcuts_reported);
    }
}

bool Round::Blanked() const
{
    return m_stage->Blank();
}

Veil& Round::BootVeil()
{
    return m_veil;
}

const Veil& Round::BootVeil() const
{
    return m_veil;
}

FrameClock& Round::Clock()
{
    return m_clock;
}

const FrameClock& Round::Clock() const
{
    return m_clock;
}

uint64_t Round::Frames() const
{
    return m_frames;
}

bool Round::Failed() const
{
    return m_failed;
}

void Round::Feed(int64_t ui)
{
    if (m_veil.Up())
    {
        m_veil.Advance(m_server->ScreenWhole(), ui);
        if (!m_veil.Up())
        {
            m_host->VeilGone();
        }
    }
    Cursor& cursor = m_stage->GetCursor();
    cursor.SetVisible(m_seat->PointerSeen() && !m_desk->PointerHidden() && !m_stage->Blank());
    cursor.SetPosition(m_seat->X(), m_seat->Y());
    cursor.SetShape(m_desk->Pointer());
    cursor.SetFrame(m_desk->PointerFrame());
    if (!m_stage->GetScene().Damaged().Empty())
    {
        m_clock.Damaged(ui);
    }
    else if (cursor.Changed())
    {
        m_clock.PointerMoved(ui);
    }
    // A client that asked for a frame is answered by presenting one even when nothing changed.
    // A running transition wants every tick of the grid; Damaged keeps the earliest time asked, so
    // asking again before the frame leaves its tick where it was.
    // A held spinner needs the frame that shows it, which names it in the log. A thumbnail being
    // drawn is advanced at the start of each frame, one slice at a tick of the grid.
    if (m_server->NeedsFrame() || m_desk->Animating() || m_desk->HoldDue() || m_veil.Lifting() ||
        m_desk->ThumbnailsWorking(ui))
    {
        m_clock.Damaged(ui);
    }
}

void Round::Frame(int64_t ui)
{
    const bool animated = m_desk->Animating();
    const bool held = m_server->TimePacer().Held();
    m_desk->Advance(ui);
    m_host->Composing();
    const Graphics::Region changed = m_stage->Compose(m_host->Target());
    m_host->Composed();
    const bool presented = m_host->Present(changed);
    if (m_veil.Up() && !m_veil_reported && presented)
    {
        m_veil_reported = true;
        m_host->VeilFirstFrame(m_veil, *m_host->Target());
        m_veil.Presented();
    }
    if (presented)
    {
        m_host->FrameShown(changed);
    }
    // Held time does not run while a frame is composed, so the frame took none of it.
    const int64_t real = m_host->Time();
    const int64_t now = held ? ui : UiAt(real);
    m_clock.Presented(ui, now);
    const uint64_t budget_ends = m_desk->BudgetEnds();
    m_desk->FrameDone(animated, now - ui);
    if (m_desk->BudgetEnds() != budget_ends)
    {
        m_host->BudgetEnded(m_desk->BudgetEnds(), real);
    }
    if (presented)
    {
        m_present_failures = 0;
        ++m_frames;
        m_server->Presented(static_cast<uint32_t>(now));
        m_host->Held(m_desk->TakeHeld());
        return;
    }
    // The painted pixels are in the back buffer and Output keeps what was not presented; try
    // again on the next tick.
    m_host->PresentFailed();
    if (++m_present_failures >= MaxPresentFailures)
    {
        m_failed = true;
        return;
    }
    m_clock.Damaged(now);
}

void Round::RunCapture()
{
    ClientId client = 0;
    Wire::Capture capture = {};
    if (!m_server->NextCapture(&client, &capture))
    {
        return;
    }
    m_host->CaptureStarts();
    m_server->AnswerCapture(client, DrawCapture(client, capture));
    m_host->CaptureEnded();
}

Wire::Captured Round::DrawCapture(ClientId client, const Wire::Capture& capture)
{
    Wire::Captured answer = {};
    answer.serial = capture.serial;
    const auto refused = [&answer](uint32_t status)
    {
        answer.status = status;
        return answer;
    };
    // Checked now, when the pixels are read, not when they were asked for.
    if (m_server->Closed() || !m_host->MayPresent())
    {
        return refused(Wire::CaptureClosed);
    }
    uint32_t* pixels = nullptr;
    uint64_t room = 0;
    if (!m_server->CaptureTarget(client, capture.buffer, &pixels, &room))
    {
        return refused(Wire::CaptureGone);
    }
    Scene& scene = m_stage->GetScene();
    Graphics::Region cut(m_server->OutputBounds());
    std::vector<NodeId> nodes;
    bool opaque = true;
    if (capture.kind == Wire::CaptureWindow)
    {
        Graphics::Rectangle box = {};
        if (!m_desk->CaptureNodes(capture.window, (capture.flags & Wire::CaptureNoShadow) == 0,
                                  &nodes, &box, &opaque))
        {
            return refused(Wire::CaptureNoWindow);
        }
        cut.Intersect(box);
    }
    else
    {
        if (capture.kind == Wire::CaptureRectangle)
        {
            cut.Intersect(Graphics::Rectangle{capture.x, capture.y, capture.width, capture.height});
        }
        nodes = scene.VisibleNodes();
    }
    if (cut.Empty())
    {
        return refused(Wire::CaptureEmpty);
    }
    const Graphics::Rectangle area = cut.Bounds();
    const auto width = static_cast<uint32_t>(area.width);
    const auto height = static_cast<uint32_t>(area.height);
    // No buffer has a side above MaxBufferSide, whatever its pixel count.
    if (width > Wire::MaxBufferSide || height > Wire::MaxBufferSide ||
        uint64_t{width} * height > room)
    {
        answer.width = width;
        answer.height = height;
        return refused(Wire::CaptureTooSmall);
    }
    // A window lies over transparency; the screen is opaque and has to be Paint's pixels.
    const bool window = capture.kind == Wire::CaptureWindow;
    Graphics::Surface view = Graphics::Surface::View(
        pixels, area.width, area.height,
        window ? Graphics::PixelFormat::PremultipliedArgb : Graphics::PixelFormat::Xrgb);
    const bool drawn = window
                           ? scene.Snapshot(nodes.data(), nodes.size(), area.x, area.y, &view)
                           : scene.SnapshotXrgb(nodes.data(), nodes.size(), area.x, area.y, &view);
    if (!drawn)
    {
        return refused(Wire::CaptureGone);
    }
    if (!window)
    {
        for (size_t at = 0; at < size_t{width} * height; ++at)
        {
            pixels[at] |= 0xFF000000U;
        }
    }
    answer.status = Wire::CaptureDone;
    answer.x = area.x;
    answer.y = area.y;
    answer.width = width;
    answer.height = height;
    answer.flags = opaque ? Wire::CapturedOpaque : 0;
    return answer;
}

} // namespace FeatherOS::Desktop

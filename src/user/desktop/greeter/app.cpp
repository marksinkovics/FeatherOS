#include "user/ui/scale.h"
#include "user/desktop/greeter/app.h"

#include "user/desktop/session/session_wire.h"
#include "user/auth/sha256.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/shell/status.h"
#include "user/ui/layer_host.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/window.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop::Greeter
{

namespace
{

constexpr uint32_t TickMs = 25;

UI::Size MeasureCard(const Model& model, int32_t output_width, int32_t scale)
{
    UI::OffscreenHost host({1, 1});
    host.SetScale(scale);
    UI::Window window(host);
    CardView probe(window, model, CardBoxWidth(output_width, scale), {});
    probe.SetDetachedScale(scale);
    return probe.BufferSize();
}

} // namespace

GreeterApp::GreeterApp(UI::Application& application, Desktop::Connection& connection,
                       AppOptions options)
    : m_application(application), m_connection(connection), m_options(std::move(options)),
      m_decoder(std::make_unique<Session::GreeterDecoder>(Session::GreeterDirection::ToGreeter))
{
}

GreeterApp::~GreeterApp()
{
    User::Auth::SecureZero(m_out, sizeof(m_out));
}

bool GreeterApp::Start()
{
    if (m_options.channel < 0)
    {
        return false;
    }
    uint8_t frame[Session::MaxFrameSize];
    const size_t size = Session::EncodeGreeterReady(frame, sizeof(frame));
    SendFrame(frame, size);
    m_application.SetTick(TickMs, [this] { Tick(); });
    return true;
}

int32_t GreeterApp::Scale() const
{
    return UI::SupportedScale(static_cast<int32_t>(m_connection.OutputScale()));
}

int32_t GreeterApp::OutputWidth() const
{
    return static_cast<int32_t>(m_connection.OutputWidth());
}

int32_t GreeterApp::OutputHeight() const
{
    return static_cast<int32_t>(m_connection.OutputHeight());
}

int64_t GreeterApp::WallSeconds() const
{
    int64_t fixed = 0;
    if (!m_options.clock.empty() && Shell::ParseClock(m_options.clock, &fixed))
    {
        return fixed;
    }
    return static_cast<int64_t>(time(nullptr));
}

void GreeterApp::SendFrame(const uint8_t* frame, size_t size)
{
    if (size == 0 || size > sizeof(m_out) || m_out_size != m_out_sent)
    {
        return;
    }
    memcpy(m_out, frame, size);
    m_out_size = size;
    m_out_sent = 0;
    Flush();
}

void GreeterApp::Flush()
{
    while (m_out_sent < m_out_size)
    {
        const ssize_t count = send(m_options.channel, m_out + m_out_sent, m_out_size - m_out_sent,
                                   MSG_DONTWAIT | MSG_NOSIGNAL);
        if (count > 0)
        {
            m_out_sent += static_cast<size_t>(count);
            continue;
        }
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            return;
        }
        m_ended = true;
        break;
    }
    User::Auth::SecureZero(m_out, sizeof(m_out));
    m_out_size = 0;
    m_out_sent = 0;
}

void GreeterApp::Receive()
{
    uint8_t buffer[512];
    for (;;)
    {
        const ssize_t count = recv(m_options.channel, buffer, sizeof(buffer), MSG_DONTWAIT);
        if (count > 0)
        {
            m_decoder->Feed(buffer, static_cast<size_t>(count));
            Session::GreeterMessage message;
            Wire::DecodeStatus status = m_decoder->Next(&message);
            while (status == Wire::DecodeStatus::Ready)
            {
                Apply(message);
                status = m_decoder->Next(&message);
            }
            if (status == Wire::DecodeStatus::Bad)
            {
                m_ended = true;
                return;
            }
            continue;
        }
        if (count == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
        {
            m_ended = true;
        }
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        return;
    }
}

void GreeterApp::Apply(const Session::GreeterMessage& message)
{
    const uint64_t now = m_application.Hub().NowMs();
    switch (message.op)
    {
    case Session::GreeterOp::Person:
        if (m_show_applied)
        {
            m_model = Model();
            m_show_applied = false;
        }
        m_model.AddPerson(message.body.person);
        break;
    case Session::GreeterOp::Show:
        m_model.Show(message.body.show, now);
        m_show_applied = true;
        Rebuild();
        break;
    case Session::GreeterOp::Verdict:
        m_model.Verdict(message.body.verdict, now);
        SyncCard(now);
        break;
    default:
        break;
    }
}

void GreeterApp::CloseLayers()
{
    for (UI::Window* window :
         {m_clock_window, m_card_window, m_foot_window, m_ending_window, m_dialog_window})
    {
        if (window != nullptr)
        {
            m_application.Close(window);
        }
    }
    m_clock_window = nullptr;
    m_card_window = nullptr;
    m_foot_window = nullptr;
    m_ending_window = nullptr;
    m_dialog_window = nullptr;
    m_card_host = nullptr;
    m_clock_host = nullptr;
    m_clock = nullptr;
    m_card = nullptr;
    m_shown_time.clear();
}

UI::Window* GreeterApp::Open(const LayerPlan& layer, UI::LayerHost** host)
{
    UI::Window* window = m_application.OpenLayer(layer.placement, layer.size);
    if (host != nullptr)
    {
        *host = window != nullptr ? m_application.LayerOf(window) : nullptr;
    }
    return window;
}

void GreeterApp::Rebuild()
{
    CloseLayers();
    const int32_t width = OutputWidth();
    const int32_t height = OutputHeight();
    m_shake = 0;
    if (width <= 0 || height <= 0 || m_model.CurrentScreen() == Screen::Waiting)
    {
        return;
    }
    if (m_model.CurrentScreen() == Screen::Ending)
    {
        EndingView probe;
        probe.SetDetachedScale(Scale());
        probe.SetText(m_model.EndingText());
        const LayerPlan plan = EndingPlan(width, probe.LineHeight(), Scale());
        m_ending_window = Open(plan, nullptr);
        if (m_ending_window != nullptr)
        {
            auto view = std::make_unique<EndingView>();
            view->SetText(m_model.EndingText());
            m_ending_window->GetRoot().SetContent(std::move(view));
        }
        return;
    }

    ClockView clock_probe;
    clock_probe.SetDetachedScale(Scale());
    m_clock_height = clock_probe.BoxHeight();
    const UI::Size card_size = MeasureCard(m_model, width, Scale());
    m_clock_window =
        Open(ClockPlan(width, height, m_clock_height, card_size, Scale()), &m_clock_host);
    if (m_clock_window != nullptr)
    {
        auto view = std::make_unique<ClockView>();
        m_clock = view.get();
        m_clock_window->GetRoot().SetContent(std::move(view));
    }
    m_card_window =
        Open(CardPlan(width, height, m_clock_height, card_size, 0, Scale()), &m_card_host);
    if (m_card_window != nullptr)
    {
        CardView::Callbacks callbacks;
        callbacks.submit = [this] { OnSubmit(); };
        auto view = std::make_unique<CardView>(*m_card_window, m_model,
                                               CardBoxWidth(width, Scale()), std::move(callbacks));
        m_card = view.get();
        m_card_window->GetRoot().SetContent(std::move(view));
        m_card_window->SetFocus(m_model.FieldEnabled()
                                    ? static_cast<UI::Widget*>(&m_card->Field())
                                    : static_cast<UI::Widget*>(&m_card->Button()));
    }
    m_foot_window = Open(FootPlan(width, Scale()), nullptr);
    if (m_foot_window != nullptr)
    {
        FootView::Callbacks callbacks;
        callbacks.restart = [this] { OpenDialog(Session::EndRestart); };
        callbacks.shutdown = [this] { OpenDialog(Session::EndShutDown); };
        m_foot_window->GetRoot().SetContent(std::make_unique<FootView>(std::move(callbacks)));
    }
    Tick();
}

void GreeterApp::SyncCard(uint64_t now)
{
    if (m_card == nullptr)
    {
        return;
    }
    if (m_model.TakeClearField())
    {
        m_card->Field().Wipe();
    }
    if (m_card->Sync(now))
    {
        Replace();
    }
    if (m_card_window != nullptr && m_model.FieldEnabled() && !m_model.FieldReadOnly() &&
        m_card_window->Focus() != &m_card->Field() && !m_card->Button().Focused())
    {
        m_card_window->SetFocus(&m_card->Field());
    }
}

void GreeterApp::Replace()
{
    if (m_card == nullptr || m_card_host == nullptr)
    {
        return;
    }
    const int32_t width = OutputWidth();
    const int32_t height = OutputHeight();
    const UI::Size size = m_card->BufferSize();
    const LayerPlan card = CardPlan(width, height, m_clock_height, size, m_shake, Scale());
    if (m_card_host->Resize(size, card.placement))
    {
        m_card_window->Resized();
    }
    if (m_clock_host != nullptr)
    {
        m_clock_host->Place(ClockPlan(width, height, m_clock_height, size, Scale()).placement,
                            true);
    }
}

void GreeterApp::OnSubmit()
{
    // A dialog without a scrim leaves the card within the pointer's reach.
    if (m_card == nullptr || m_dialog_window != nullptr)
    {
        return;
    }
    const uint64_t now = m_application.Hub().NowMs();
    Session::GreeterAttempt attempt = {};
    if (SubmitField(m_model, m_card->Field(), now, &attempt) == Submit::Send)
    {
        uint8_t frame[Session::MaxFrameSize];
        const size_t size = Session::EncodeGreeter(attempt, frame, sizeof(frame));
        User::Auth::SecureZero(&attempt, sizeof(attempt));
        SendFrame(frame, size);
        User::Auth::SecureZero(frame, sizeof(frame));
    }
    SyncCard(now);
}

void GreeterApp::OpenDialog(uint32_t kind)
{
    if (m_dialog_window != nullptr || m_card == nullptr)
    {
        return;
    }
    const PowerDialog words = PowerDialogFor(kind, m_model.SessionExists());
    const LayerPlan plan =
        DialogPlan(OutputWidth(), OutputHeight(), m_card->BufferSize(), m_clock_height, Scale());
    m_dialog_window = Open(plan, nullptr);
    if (m_dialog_window == nullptr)
    {
        return;
    }
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, [this] { CloseDialog(); }});
    buttons.push_back({words.action, UI::ButtonKind::Destructive, [this, kind]
                       {
                           CloseDialog();
                           Session::GreeterPower power = {};
                           power.kind = kind;
                           uint8_t frame[Session::MaxFrameSize];
                           SendFrame(frame, Session::EncodeGreeter(power, frame, sizeof(frame)));
                       }});
    m_dialog_window->SetDialogScrim(plan.placement.edges != 0);
    m_dialog_window->ShowDialog(words.title, words.body, std::move(buttons),
                                [this] { CloseDialog(); });
}

void GreeterApp::CloseDialog()
{
    UI::Window* window = m_dialog_window;
    m_dialog_window = nullptr;
    if (window != nullptr)
    {
        m_application.Close(window);
    }
}

void GreeterApp::Tick()
{
    Receive();
    Flush();
    if (m_ended)
    {
        m_application.Quit();
        return;
    }
    const uint64_t now = m_application.Hub().NowMs();
    if (m_card != nullptr)
    {
        if (m_model.Tick(now))
        {
            SyncCard(now);
        }
        const int32_t shake = m_model.ShakeAt(now);
        if (shake != m_shake && m_card_host != nullptr)
        {
            m_shake = shake;
            const LayerPlan plan = CardPlan(OutputWidth(), OutputHeight(), m_clock_height,
                                            m_card->BufferSize(), shake, Scale());
            m_card_host->Place(plan.placement, true);
        }
    }
    if (m_clock != nullptr)
    {
        const int64_t seconds = WallSeconds();
        const std::string time = Shell::ClockTime(seconds);
        if (time != m_shown_time)
        {
            m_shown_time = time;
            m_clock->SetTexts(time, Shell::ClockDate(seconds));
        }
    }
}

} // namespace FeatherOS::Desktop::Greeter

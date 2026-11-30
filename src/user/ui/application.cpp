#include "application.h"

#include "keymap.h"
#include "tokens.h"

#include <limits>
#include <utility>

namespace FeatherOS::UI
{

Application::Application(Desktop::Connection& connection)
    : m_connection(connection), m_quits_with_last_window(false), m_still(false), m_quit(false),
      m_disconnected(false), m_close_requested(false)
{
}

Application::~Application()
{
    CloseWindow();
}

bool Application::QuitsWithLastWindow() const
{
    return m_quits_with_last_window;
}

void Application::SetQuitsWithLastWindow(bool quits)
{
    m_quits_with_last_window = quits;
}

void Application::SetStill(bool still)
{
    m_still = still;
}

Window* Application::GetWindow() const
{
    return m_window.get();
}

WindowHost* Application::GetHost() const
{
    return m_host.get();
}

bool Application::Disconnected() const
{
    return m_disconnected;
}

void Application::Quit()
{
    m_quit = true;
}

void Application::ApplyTheme(ThemeId theme, AccentId accent, bool reduce_motion)
{
    m_window->SetReduceMotion(reduce_motion || m_still);
    m_window->SetTheme(WithAccent(BaseTheme(theme), accent));
}

Window* Application::OpenWindow(const char* title, Size size)
{
    if (m_window != nullptr)
    {
        return nullptr;
    }
    auto host = std::make_unique<WindowHost>(m_connection);
    if (!host->Open(size))
    {
        return nullptr;
    }
    host->SetTitle(title);
    m_host = std::move(host);
    m_window = std::make_unique<Window>(*m_host);
    m_window->SetTextSource(&KeyToCodePoint);
    m_window->SetCloseHandler([this] { m_close_requested = true; });
    m_close_requested = false;
    ThemeId theme = ThemeId::Dusk;
    AccentId accent = AccentId::Default;
    bool reduce_motion = false;
    m_host->CurrentTheme(&theme, &accent, &reduce_motion);
    ApplyTheme(theme, accent, reduce_motion);
    return m_window.get();
}

bool Application::WindowClosing() const
{
    return m_window != nullptr && (m_close_requested || m_window->Quitting());
}

void Application::CloseWindow()
{
    m_window.reset();
    m_host.reset();
    m_close_requested = false;
}

int Application::Run()
{
    while (!m_quit && !m_disconnected)
    {
        if (m_window == nullptr)
        {
            if (m_quits_with_last_window)
            {
                break;
            }
            // Nothing is listening, so events are dropped and only the end of the connection
            // matters.
            m_disconnected = m_connection.Dispatch(-1) < 0;
            continue;
        }
        m_window->Run(m_host->NowMs());
        if (!WindowClosing())
        {
            uint64_t deadline = std::numeric_limits<uint64_t>::max();
            m_window->NextTimerDeadline(&deadline);
            HostEvent event;
            if (m_host->Wait(deadline, &event))
            {
                if (event.kind == HostEventKind::Disconnected)
                {
                    m_disconnected = true;
                }
                else if (event.kind == HostEventKind::ThemeChanged)
                {
                    ApplyTheme(event.theme, event.accent, event.reduce_motion);
                    continue;
                }
                m_window->Dispatch(event, m_host->NowMs());
            }
        }
        if (WindowClosing())
        {
            CloseWindow();
            if (m_quits_with_last_window)
            {
                m_quit = true;
            }
        }
    }
    return m_disconnected ? 1 : 0;
}

} // namespace FeatherOS::UI

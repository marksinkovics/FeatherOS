#include "user/apps/terminal/pane.h"

namespace FeatherOS::Apps::Terminal
{

bool Pane::NoServices::NewWindow()
{
    return false;
}

void Pane::NoServices::SetTitle(const std::string&) {}

void Pane::NoServices::LogScreen(const std::string&) {}

Pane::Pane(UI::Window& window, std::unique_ptr<Pty> pty, std::function<void()> finish)
    : m_pty(std::move(pty)), m_emulator(InitialRows, InitialColumns), m_session(*m_pty, m_emulator),
      m_app(window, m_session, m_emulator, m_services, std::move(finish), App::Mode::Embedded)
{
    m_app.Start({});
}

Pane::~Pane() = default;

std::unique_ptr<TerminalView> Pane::TakeView()
{
    return m_app.TakeView();
}

TerminalView& Pane::View()
{
    return m_app.View();
}

void Pane::Serve()
{
    m_app.Serve();
}

void Pane::Type(const char* bytes, size_t length)
{
    m_app.Type(bytes, length);
}

std::string Pane::ScreenText() const
{
    return m_app.ScreenText();
}

} // namespace FeatherOS::Apps::Terminal

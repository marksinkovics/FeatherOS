#ifndef FEATHEROS_APPS_TERMINAL_PANE_H
#define FEATHEROS_APPS_TERMINAL_PANE_H

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>

#include "user/apps/terminal/app.h"
#include "user/apps/terminal/emulator.h"
#include "user/apps/terminal/session.h"

namespace FeatherOS::Apps::Terminal
{

// A terminal inside another program's window: the pseudo-terminal, emulator, session and app
// behind one view the host places where it likes. The host calls Serve regularly, since the
// window's single watch belongs to the host.
class Pane
{
public:
    static constexpr uint32_t InitialRows = 24;
    static constexpr uint32_t InitialColumns = 80;

    // `finish` runs when the shell left with status 0; the host may then drop the pane.
    Pane(UI::Window& window, std::unique_ptr<Pty> pty, std::function<void()> finish);
    ~Pane();
    Pane(const Pane&) = delete;
    Pane& operator=(const Pane&) = delete;

    std::unique_ptr<TerminalView> TakeView();
    TerminalView& View();
    void Serve();
    void Type(const char* bytes, size_t length);
    std::string ScreenText() const;

private:
    class NoServices final : public Services
    {
    public:
        bool NewWindow() override;
        void SetTitle(const std::string& title) override;
        void LogScreen(const std::string& text) override;
    };

    std::unique_ptr<Pty> m_pty;
    Emulator m_emulator;
    Session m_session;
    NoServices m_services;
    App m_app;
};

} // namespace FeatherOS::Apps::Terminal

#endif

#include "user/desktop/session/console_keeper.h"

namespace FeatherOS::Desktop::Session
{

bool ConsoleKeeper::Deafen()
{
    if (!m_saved)
    {
        m_saved = m_terminal.Save();
    }
    const bool deaf = m_saved && m_terminal.MakeDeaf();
    m_deaf = m_deaf || deaf;
    const bool flushed = m_terminal.FlushInput();
    return deaf && flushed;
}

bool ConsoleKeeper::Hold(bool on)
{
    return m_terminal.HoldSwitch(on);
}

bool ConsoleKeeper::PrepareLogin()
{
    const bool restored = !m_deaf || m_terminal.Restore();
    m_deaf = m_deaf && !restored;
    const bool flushed = m_terminal.FlushInput();
    return restored && flushed;
}

void ConsoleKeeper::Release()
{
    if (m_deaf && m_terminal.Restore())
    {
        m_deaf = false;
    }
}

} // namespace FeatherOS::Desktop::Session

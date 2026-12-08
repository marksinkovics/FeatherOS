#ifndef FEATHEROS_USER_DESKTOP_SESSION_CONSOLE_KEEPER_H
#define FEATHEROS_USER_DESKTOP_SESSION_CONSOLE_KEEPER_H

namespace FeatherOS::Desktop::Session
{

// What the keeper does to `tty1`'s terminal and to the kernel's hold on the other consoles
// (M43 1.3, D8 to D10), so that the order of its calls runs on a fake.
class Terminal
{
public:
    Terminal() = default;
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    virtual ~Terminal() = default;

    virtual bool Save() = 0;
    // No canonical mode, no echo, no signals.
    virtual bool MakeDeaf() = 0;
    virtual bool Restore() = 0;
    // Drops the input the terminal has not given out yet.
    virtual bool FlushInput() = 0;
    virtual bool HoldSwitch(bool on) = 0;
};

class ConsoleKeeper
{
public:
    explicit ConsoleKeeper(Terminal& terminal) : m_terminal(terminal) {}

    // Deaf first, then the flush: a byte that arrives in between is not echoed and is dropped.
    // False when the mode could not be changed; the input is flushed all the same.
    bool Deafen();
    bool Hold(bool on);
    // Before a `login` takes `tty1` (D11): the saved mode back, then an empty input (I12).
    bool PrepareLogin();
    // Only for a run that shares its terminal with a shell (`--user`): puts the mode back.
    void Release();

private:
    Terminal& m_terminal;
    bool m_saved = false;
    bool m_deaf = false;
};

} // namespace FeatherOS::Desktop::Session

#endif

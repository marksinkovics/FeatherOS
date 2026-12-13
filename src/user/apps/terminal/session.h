#ifndef FEATHEROS_APPS_TERMINAL_SESSION_H
#define FEATHEROS_APPS_TERMINAL_SESSION_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>

#include "user/apps/terminal/emulator.h"

namespace FeatherOS::Apps::Terminal
{

// The master side of a pseudo-terminal and the shell on its slave, as the session needs them.
// Nothing here may block.
class Pty
{
public:
    enum class Io : uint8_t
    {
        Done,       // count is set and not 0
        WouldBlock, // nothing moved
        Closed,     // the other side is gone
    };

    virtual ~Pty() = default;
    virtual Io Read(char* buffer, size_t capacity, size_t* count) = 0;
    virtual Io Write(const char* bytes, size_t length, size_t* count) = 0;
    virtual void SetSize(uint32_t rows, uint32_t columns) = 0;
    // The slave's foreground process group, 0 when it cannot be told.
    virtual int64_t ForegroundGroup() = 0;
    // The process group the shell leads.
    virtual int64_t ShellGroup() = 0;
    virtual std::string ForegroundName() = 0;
    // True once, with the shell's exit code (128 and the signal for a signal), when it has ended.
    virtual bool Poll(int* status) = 0;
};

// What a text drop types: cut to what a paste carries and filtered, and without bracketed paste
// no line break is left at the end to run it.
std::string DroppedText(std::string_view text, bool bracketed);

// One window's traffic with its shell (design M44 1.3, invariant I8): the master is read in
// bounded rounds and written only as far as it takes bytes, so a flood, a master that takes
// nothing or a stopped shell never holds up the window's other work.
class Session
{
public:
    static constexpr size_t ReadPerRound = size_t{64} * 1024;
    static constexpr size_t QueueBytes = 4096;
    static constexpr size_t PasteBytes = size_t{64} * 1024;
    static constexpr size_t NoteBytes = 255;

    enum class State : uint8_t
    {
        Running,
        // The shell left with a status other than 0: the window stays and says so.
        Ended,
        // The shell left with 0: the window closes.
        Closed,
    };

    Session(Pty& pty, Emulator& emulator);

    // Tells the pseudo-terminal the emulator's size.
    void Start();
    // Reads at most ReadPerRound bytes into the emulator and queues its replies; returns the
    // bytes fed.
    size_t Pump();
    // Writes the queued bytes the master takes; true while some remain.
    bool Flush();
    bool WantsWrite() const;
    // The master read end of file or an error: no more output will come.
    bool HungUp() const;

    // Typed bytes may fill the queue, replies only half of it; what does not fit is dropped, and
    // the window says "input lost" once.
    void Type(const char* bytes, size_t length);
    // Text to type into the shell: control characters removed, at most NoteBytes, then Enter.
    void TypeNote(std::string_view note);
    // Pasted text as D13 asks, queued whole and written in pieces; false when it was refused
    // (empty, or the last paste has not gone out yet).
    bool Paste(std::string_view text);
    // The emulator first, then the pseudo-terminal, so that the shell redraws for the new size.
    void Resize(uint32_t rows, uint32_t columns);

    // Polls the shell; once it has left, reads what it left and changes the state.
    void CheckExit();
    State GetState() const;
    int Status() const;
    // Whether the foreground group is the shell's (or unknown).
    bool ShellInForeground();
    std::string ForegroundName();

private:
    Pty& m_pty;
    Emulator& m_emulator;
    std::string m_output;
    std::string m_paste;
    size_t m_paste_sent = 0;
    State m_state = State::Running;
    int m_status = 0;
    bool m_hung_up = false;
    bool m_lost_said = false;

    void QueueReplies();
    bool FlushPaste();
};

} // namespace FeatherOS::Apps::Terminal

#endif

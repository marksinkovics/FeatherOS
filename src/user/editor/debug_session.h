#ifndef FEATHEROS_USER_EDITOR_DEBUG_SESSION_H
#define FEATHEROS_USER_EDITOR_DEBUG_SESSION_H

#include "../thread_safety.h"
#include "debug_backend.h"

#include <stddef.h>
#include <stdint.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace FeatherOS::Editor
{

struct DebugLocation
{
    std::string file;
    // 0-based, as the editor numbers lines.
    size_t line = 0;

    bool operator==(const DebugLocation& other) const = default;
};

// One debugging run of a program under an editor: a worker thread owns the backend and blocks in
// it, the editor's thread polls Tick and never waits. Commands are valid while the program is
// stopped; Stop works in every state. Breakpoints belong to the session, outlive a run and are
// applied to the next one; a change made while the program runs takes effect at its next stop.
class DebugSession
{
public:
    enum class State
    {
        Idle,
        Running,
        Stopped,
        Ended,
    };

    using Factory = std::function<std::unique_ptr<DebugBackend>()>;

    explicit DebugSession(Factory factory);
    DebugSession(const DebugSession&) = delete;
    DebugSession& operator=(const DebugSession&) = delete;
    ~DebugSession();

    // False when a run is active or the backend could not be created.
    bool Start(std::string* error);
    // Ends the program, if any, and starts again.
    bool Restart(std::string* error);
    void Stop();

    bool Continue();
    bool StepOver();
    bool StepInto();
    bool Finish();
    bool RunToCursor(const std::string& file, size_t line);
    void SelectFrame(size_t frame);

    void SetBreakpoints(std::vector<DebugLocation> breakpoints);
    const std::vector<DebugLocation>& Breakpoints() const;

    bool SendInput(const std::string& text);

    // Takes what the worker published; true when anything shown changed.
    bool Tick();

    State GetState() const;
    // Running or stopped under the debugger.
    bool Active() const;
    const std::vector<DebugFrame>& Frames() const;
    size_t SelectedFrame() const;
    const std::vector<DebugVariable>& Variables() const;
    const std::vector<DebugRegister>& Registers() const;
    // The selected frame's source position; line is 0-based, file empty when unknown.
    const std::string& CurrentFile() const;
    size_t CurrentLine() const;
    const std::string& Output() const;
    // "Stopped at breakpoint", "Exited with status 0", ...
    const std::string& Summary() const;
    bool Exited() const;
    uint64_t ExitStatus() const;
    // Breakpoints the debugger could not place in this run (no line information, no code on the
    // line); the reason is in Output.
    const std::vector<DebugLocation>& Unverified() const;
    // The latest thing that went wrong in plain words ("breakpoint main.cpp:16 not set: ...",
    // "no debug info in ..."); empty when nothing did.
    const std::string& Problem() const;
    // Adds a line to the output; the worker and the owner of the session may both call it.
    void Note(const std::string& text);
    // Bumped by every stop and every start.
    uint64_t Generation() const;

private:
    struct Command
    {
        enum class Kind
        {
            Continue,
            StepOver,
            StepInto,
            Finish,
            RunTo,
            SetBreakpoint,
            ClearBreakpoint,
            Select,
            Kill,
        };
        Kind kind = Kind::Continue;
        DebugLocation where;
        size_t frame = 0;
    };

    struct Published
    {
        State state = State::Idle;
        std::vector<DebugFrame> frames;
        size_t selected = 0;
        std::vector<DebugVariable> variables;
        std::vector<DebugRegister> registers;
        std::string summary;
        std::string notes;
        std::vector<DebugLocation> unverified;
        std::string problem;
        bool exited = false;
        uint64_t status = 0;
        uint64_t generation = 0;
    };

    void Work(DebugBackend* backend, const std::vector<DebugLocation>& initial);
    Command NextCommand();
    void Execute(DebugBackend* backend, const Command& command, bool* alive);
    void PublishStop(DebugBackend* backend, const DebugEvent& event);
    void SetProblem(const std::string& text);
    void MarkUnverified(const DebugLocation& where, bool unverified);
    void Post(Command command);
    bool Resume(Command::Kind kind);
    void Join();

    Factory m_factory;
    std::unique_ptr<DebugBackend> m_backend;
    std::thread m_worker;
    std::vector<DebugLocation> m_breakpoints;

    std::mutex m_lock;
    std::condition_variable m_wake;
    std::deque<Command> m_queue GUARDED_BY(m_lock);
    Published m_shared GUARDED_BY(m_lock);
    bool m_stopping GUARDED_BY(m_lock) = false;

    // The editor thread's copy, taken in Tick.
    Published m_seen;
    std::string m_output;
    std::string m_file;
    size_t m_line = 0;
    State m_state = State::Idle;
};

} // namespace FeatherOS::Editor

#endif
